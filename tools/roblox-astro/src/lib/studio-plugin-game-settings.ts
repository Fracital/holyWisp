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

export type GameSettingsCategory = GameSettingsCategoryId;

export type WorldPresetId = 'classic' | 'realistic' | 'action';
export type AvatarTypeMode = 'R6' | 'R15' | 'PlayerChoice';
export type AvatarCollisionMode = 'InnerBox' | 'OuterBox';
export type AvatarAnimationMode = 'Standard' | 'PlayerChoice';
export type AvatarClothingMode = 'Default' | 'PlayerChoice';
export type AvatarBodyPartsMode = 'Standard' | 'PlayerChoice';
export type AvatarScalePresetId =
  | 'default'
  | 'classic_scale'
  | 'full_classic'
  | 'rthro'
  | 'player_choice';

export interface WorldSyncPayload {
  workspace: {
    Gravity: number;
  };
  starterPlayer: {
    CharacterUseJumpPower: boolean;
    CharacterJumpHeight: number;
    CharacterJumpPower: number;
    CharacterWalkSpeed: number;
    CharacterMaxSlopeAngle: number;
  };
}

export interface AvatarSettingsSummary {
  rigType: AvatarTypeMode;
  animation: AvatarAnimationMode;
  collision: AvatarCollisionMode;
  clothing: AvatarClothingMode;
  bodyParts: AvatarBodyPartsMode;
  scale: {
    HeightScale: number;
    WidthScale: number;
    HeadScale: number;
    BodyTypeScale: number;
    ProportionScale: number;
  };
}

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

export interface GameSettingsPassEntry {
  id: string;
  name: string;
  price: number | null;
  isForSale?: boolean;
}

export interface GameSettingsDevProductEntry {
  id: string;
  name: string;
  price: number | null;
  description?: string;
}

export interface GameSettingsPrivateServerEntry {
  id: string;
  name: string;
  active: boolean;
  maxPlayers?: number;
}

export interface GameSettingsBadgeEntry {
  id: string;
  name: string;
  enabled: boolean;
  awardedCount?: number;
}

export interface UniverseMonetizationCatalog {
  gamePasses: GameSettingsPassEntry[];
  developerProducts: GameSettingsDevProductEntry[];
  privateServers: GameSettingsPrivateServerEntry[];
  badges?: GameSettingsBadgeEntry[];
  freeBadgesQuota?: number | null;
}

export interface GameSettingsApiOptions {
  baseUrl?: string;
  fetchImpl?: typeof fetch;
  signal?: AbortSignal;
}

export interface GameSettingsDataStoreEntry {
  name: string;
  createdTime?: string;
}

export interface GameSettingsCollaboratorEntry {
  subjectId: number;
  username: string;
  action: string;
}

export interface GameSettingsState {
  activeCategory: GameSettingsCategoryId;
  universeId?: string | number;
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
    passes?: GameSettingsPassEntry[];
    developerProducts?: GameSettingsDevProductEntry[];
    privateServers?: GameSettingsPrivateServerEntry[];
    badges?: GameSettingsBadgeEntry[];
    freeBadgesQuota?: number | null;
  };
  security: {
    allowHttpRequests: boolean;
    enableStudioAccessToApiServices: boolean;
    allowThirdPartySales: boolean;
    allowThirdPartyTeleports: boolean;
    allowClientSideTeleports?: boolean;
    allowMeshTextureApis?: boolean;
    localSecrets?: GameSettingsLocalSecret[];
    datastores?: GameSettingsDataStoreEntry[];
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
    clothing?: AvatarClothingMode;
    bodyParts?: AvatarBodyPartsMode;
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
  onSyncWorldProperties?: (payload: WorldSyncPayload) => void;
  onSave?: (state: GameSettingsState) => void;
  onCancel?: () => void;
  onClose?: () => void;
  iconSrc?: string;
  onAddPlace?: () => void;
  onShutdownServers?: () => void;
  onRestartServers?: () => void;
  universeId?: string | number;
  apiBaseUrl?: string;
  fetchImpl?: typeof fetch;
  syncWithApi?: boolean;
  onSaveError?: (message: string) => void;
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
  apiBaseUrl?: string;
  fetchImpl?: typeof fetch;
  syncWithApi?: boolean;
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

export const STUDS_TO_METERS = 0.28;

export function studsToMeters(studs: number): number {
  if (!Number.isFinite(studs)) return 0;
  return Math.round(studs * STUDS_TO_METERS * 100) / 100;
}

export function metersToStuds(meters: number): number {
  if (!Number.isFinite(meters)) return 0;
  return Math.round((meters / STUDS_TO_METERS) * 100) / 100;
}

export function toWorkspaceStarterPlayerProps(
  world: GameSettingsState['world']
): WorldSyncPayload {
  return {
    workspace: {
      Gravity: Number.isFinite(world.gravity) ? world.gravity : 196.2,
    },
    starterPlayer: {
      CharacterUseJumpPower: Boolean(world.useJumpPower),
      CharacterJumpHeight: Number.isFinite(world.jumpHeight) ? world.jumpHeight : 7.2,
      CharacterJumpPower: Number.isFinite(world.jumpPower) ? world.jumpPower : 50,
      CharacterWalkSpeed: Number.isFinite(world.walkSpeed) ? world.walkSpeed : 16,
      CharacterMaxSlopeAngle: Number.isFinite(world.maxSlopeAngle) ? world.maxSlopeAngle : 89,
    },
  };
}

export function fromWorkspaceStarterPlayerProps(
  props: Partial<{
    workspace?: Partial<WorldSyncPayload['workspace']>;
    starterPlayer?: Partial<WorldSyncPayload['starterPlayer']>;
  }>,
  current?: GameSettingsState['world']
): GameSettingsState['world'] {
  const base: GameSettingsState['world'] = current
    ? { ...current }
    : {
        preset: 'classic',
        gravity: 196.2,
        useJumpPower: true,
        jumpHeight: 7.2,
        jumpPower: 50,
        walkSpeed: 16,
        maxSlopeAngle: 89,
      };
  if (typeof props.workspace?.Gravity === 'number' && Number.isFinite(props.workspace.Gravity)) {
    base.gravity = Math.min(1000, Math.max(0, props.workspace.Gravity));
  }
  const sp = props.starterPlayer;
  if (sp) {
    if (typeof sp.CharacterUseJumpPower === 'boolean') {
      base.useJumpPower = sp.CharacterUseJumpPower;
    }
    if (typeof sp.CharacterJumpHeight === 'number' && Number.isFinite(sp.CharacterJumpHeight)) {
      base.jumpHeight = Math.min(500, Math.max(0, sp.CharacterJumpHeight));
    }
    if (typeof sp.CharacterJumpPower === 'number' && Number.isFinite(sp.CharacterJumpPower)) {
      base.jumpPower = Math.min(1000, Math.max(0, sp.CharacterJumpPower));
    }
    if (typeof sp.CharacterWalkSpeed === 'number' && Number.isFinite(sp.CharacterWalkSpeed)) {
      base.walkSpeed = Math.min(500, Math.max(0, sp.CharacterWalkSpeed));
    }
    if (typeof sp.CharacterMaxSlopeAngle === 'number' && Number.isFinite(sp.CharacterMaxSlopeAngle)) {
      base.maxSlopeAngle = Math.min(89, Math.max(0, sp.CharacterMaxSlopeAngle));
    }
  }
  base.preset = detectWorldPreset(base);
  return base;
}

export const AVATAR_SCALE_SLIDERS: readonly {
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

export const AVATAR_SCALE_PRESETS: readonly {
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

export function toAvatarSettingsSummary(
  avatar: GameSettingsState['avatar']
): AvatarSettingsSummary {
  const norm = normalizeAvatarScale(avatar.scale);
  return {
    rigType: avatar.avatarType,
    animation: avatar.animation,
    collision: avatar.collision,
    clothing: avatar.clothing ?? 'PlayerChoice',
    bodyParts: avatar.bodyParts ?? 'PlayerChoice',
    scale: {
      HeightScale: Math.round(norm.height) / 100,
      WidthScale: Math.round(norm.width) / 100,
      HeadScale: Math.round(norm.head) / 100,
      BodyTypeScale: Math.round(norm.bodyType) / 100,
      ProportionScale: Math.round(norm.proportions) / 100,
    },
  };
}

const LOCALE_OPTIONS: readonly { code: string; label: string }[] = [
  { code: 'en-us', label: 'English (en-us)' },
  { code: 'es-es', label: 'Spanish (es-es)' },
  { code: 'fr-fr', label: 'French (fr-fr)' },
  { code: 'de-de', label: 'German (de-de)' },
  { code: 'it-it', label: 'Italian (it-it)' },
  { code: 'pt-br', label: 'Portuguese (pt-br)' },
  { code: 'ru-ru', label: 'Russian (ru-ru)' },
  { code: 'ja-jp', label: 'Japanese (ja-jp)' },
  { code: 'ko-kr', label: 'Korean (ko-kr)' },
  { code: 'zh-cn', label: 'Chinese Simplified (zh-cn)' },
  { code: 'zh-tw', label: 'Chinese Traditional (zh-tw)' },
  { code: 'pl-pl', label: 'Polish (pl-pl)' },
  { code: 'tr-tr', label: 'Turkish (tr-tr)' },
  { code: 'id-id', label: 'Indonesian (id-id)' },
  { code: 'th-th', label: 'Thai (th-th)' },
  { code: 'vi-vn', label: 'Vietnamese (vi-vn)' },
];

const PLAYABILITY_DESCRIPTIONS: Record<PlayabilityMode, string> = {
  Public: 'Everyone on Roblox can play this experience.',
  Friends: 'Only your friends can play this experience.',
  Private: 'Only you and authorized developers can play this experience.',
};

const STYLE_ELEMENT_ID = 'st-gs-plugin-styles';

const SCOPED_CSS = `
.st-gs-dialog {
  display: flex;
  flex-direction: column;
  width: 760px;
  max-width: 100%;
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
.st-gs-switch:disabled {
  opacity: 0.5;
  cursor: not-allowed;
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
.st-gs-char-count.is-over {
  color: #d13438;
  font-weight: 600;
}
.st-gs-icon-preview {
  width: 64px;
  height: 64px;
  border-radius: 4px;
  border: 1px solid var(--st-input-border, #cfd0d4);
  object-fit: cover;
  display: block;
  background: var(--st-dock-row-alt, #f0f0f0);
}
.st-gs-collab-list {
  display: flex;
  flex-direction: column;
  gap: 6px;
  max-width: 420px;
}
.st-gs-collab-item {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  padding: 5px 8px;
  border: 1px solid var(--st-group-sep, #e3e3e3);
  border-radius: 2px;
  background: var(--st-dock-row-alt, #f7f7f7);
  font-size: 12px;
}
.st-gs-collab-add {
  display: flex;
  gap: 6px;
  max-width: 420px;
  margin-bottom: 8px;
}
.st-gs-btn-sm {
  height: 22px;
  padding: 0 8px;
  font-size: 11px;
}
.st-gs-unit-row {
  display: inline-flex;
  align-items: center;
  gap: 8px;
}
.st-gs-is-disabled {
  opacity: 0.55;
}
.st-gs-dirty-badge {
  font-size: 11px;
  color: var(--st-muted, #61656b);
}
.st-gs-secret-add {
  display: flex;
  gap: 6px;
  margin-top: 8px;
  max-width: 480px;
}
.st-gs-target-filter {
  margin-bottom: 10px;
}
.st-gs-input:disabled,
.st-gs-textarea:disabled,
.st-gs-select:disabled,
.st-gs-slider:disabled {
  opacity: 0.55;
  cursor: not-allowed;
}
`;

export function ensureGameSettingsStyles(doc?: Document | null): void {
  const targetDoc = doc ?? (typeof document !== 'undefined' ? document : null);
  if (!targetDoc || !targetDoc.head) return;
  if (targetDoc.getElementById(STYLE_ELEMENT_ID)) return;
  const style = targetDoc.createElement('style');
  style.id = STYLE_ELEMENT_ID;
  style.textContent = SCOPED_CSS;
  targetDoc.head.appendChild(style);
}

let activeRenderDoc: Document | null = null;

function currentDoc(): Document {
  return activeRenderDoc ?? document;
}

function el<K extends keyof HTMLElementTagNameMap>(
  tag: K,
  className?: string,
  text?: string
): HTMLElementTagNameMap[K] {
  const node = currentDoc().createElement(tag);
  if (className) node.className = className;
  if (text !== undefined) node.textContent = text;
  return node;
}

function isEditableTextTarget(target: EventTarget | null): boolean {
  if (!target || typeof (target as HTMLElement).tagName !== 'string') return false;
  const elem = target as HTMLElement;
  if (elem.isContentEditable) return true;
  if (elem.getAttribute?.('role') === 'textbox') return true;
  if (elem.tagName === 'TEXTAREA') return true;
  if (elem.tagName === 'INPUT') {
    const type = ((elem as HTMLInputElement).type || 'text').toLowerCase();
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
  const doc = currentDoc();
  if (iconSrc) {
    const img = doc.createElement('img');
    img.src = iconSrc;
    img.alt = '';
    img.width = 16;
    img.height = 16;
    titleEl.appendChild(img);
  }
  titleEl.appendChild(doc.createTextNode(title));
  header.appendChild(titleEl);

  if (onClose) {
    const closeBtn = el('button', 'st-gs-close');
    closeBtn.type = 'button';
    closeBtn.title = 'Close (Esc)';
    closeBtn.setAttribute('aria-label', 'Close');
    const ns = 'http://www.w3.org/2000/svg';
    const svg = doc.createElementNS(ns, 'svg');
    svg.setAttribute('viewBox', '0 0 10 10');
    svg.setAttribute('width', '10');
    svg.setAttribute('height', '10');
    svg.setAttribute('aria-hidden', 'true');
    const path = doc.createElementNS(ns, 'path');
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

function isImeComposing(ev: KeyboardEvent): boolean {
  return Boolean(ev.isComposing || ev.keyCode === 229 || ev.key === 'Process' || ev.key === 'Dead');
}

function escapeAttrSelector(val: string): string {
  if (typeof CSS !== 'undefined' && typeof CSS.escape === 'function') {
    return CSS.escape(val);
  }
  return val.replace(/["\\]/g, '\\$&');
}

function createSwitch(
  checked: boolean,
  ariaLabel: string,
  onToggle: (next: boolean) => void,
  focusKey?: string
): HTMLButtonElement {
  const btn = el('button', checked ? 'st-gs-switch is-on' : 'st-gs-switch');
  btn.type = 'button';
  btn.setAttribute('role', 'switch');
  btn.setAttribute('aria-checked', checked ? 'true' : 'false');
  btn.setAttribute('aria-label', ariaLabel);
  btn.setAttribute('data-focus-key', focusKey ?? `switch:${ariaLabel}`);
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
  onToggle: (next: boolean) => void,
  disabled = false,
  focusKey?: string
): HTMLDivElement {
  const row = el('div', disabled ? 'st-gs-toggle-row st-gs-is-disabled' : 'st-gs-toggle-row');
  const info = el('div', 'st-gs-toggle-info');
  info.appendChild(el('div', 'st-gs-toggle-label', label));
  if (description) {
    info.appendChild(el('p', 'st-gs-desc', description));
  }
  row.appendChild(info);
  const sw = createSwitch(checked, label, onToggle, focusKey);
  if (disabled) sw.disabled = true;
  row.appendChild(sw);
  return row;
}

let formControlIdSeq = 0;

function createFormRow(label: string, control: HTMLElement, desc?: string): HTMLDivElement {
  const row = el('div', 'st-gs-row');
  const lbl = el('label', 'st-gs-label', label);
  const tag = control.tagName;
  const isDirectFocusable =
    (tag === 'INPUT' &&
      (control as HTMLInputElement).type !== 'radio' &&
      (control as HTMLInputElement).type !== 'checkbox') ||
    tag === 'TEXTAREA' ||
    tag === 'SELECT';
  const focusable = isDirectFocusable
    ? (control as HTMLInputElement | HTMLTextAreaElement | HTMLSelectElement)
    : control.querySelector<HTMLInputElement | HTMLTextAreaElement | HTMLSelectElement>(
        'input:not([type="radio"]):not([type="checkbox"]), textarea, select'
      );
  if (focusable) {
    if (!focusable.id) {
      formControlIdSeq += 1;
      focusable.id = `st-gs-ctrl-${formControlIdSeq}`;
    }
    lbl.htmlFor = focusable.id;
  }
  const right = el('div');
  right.appendChild(control);
  if (desc) right.appendChild(el('p', 'st-gs-desc', desc));
  row.appendChild(lbl);
  row.appendChild(right);
  return row;
}

function normalizePlayableDevices(
  devices: Partial<Record<PlayableDeviceId, boolean>> | undefined
): Record<PlayableDeviceId, boolean> {
  return {
    Computer: Boolean(devices?.Computer),
    Phone: Boolean(devices?.Phone),
    Tablet: Boolean(devices?.Tablet),
    Console: Boolean(devices?.Console),
    VR: Boolean(devices?.VR),
  };
}

function cloneGameSettingsState(state: GameSettingsState): GameSettingsState {
  const validCategory = GAME_SETTINGS_CATEGORIES.some((c) => c.id === state.activeCategory)
    ? state.activeCategory
    : 'basic_info';
  return {
    ...state,
    activeCategory: validCategory,
    basicInfo: {
      ...state.basicInfo,
      playableDevices: normalizePlayableDevices(state.basicInfo.playableDevices),
    },
    permissions: {
      ...state.permissions,
      collaborators: [...state.permissions.collaborators],
    },
    monetization: {
      ...state.monetization,
      passes: state.monetization.passes
        ? state.monetization.passes.map((p) => ({ ...p }))
        : undefined,
      developerProducts: state.monetization.developerProducts
        ? state.monetization.developerProducts.map((p) => ({ ...p }))
        : undefined,
      privateServers: state.monetization.privateServers
        ? state.monetization.privateServers.map((s) => ({ ...s }))
        : undefined,
      badges: state.monetization.badges
        ? state.monetization.badges.map((b) => ({ ...b }))
        : undefined,
    },
    security: {
      ...state.security,
      localSecrets: state.security.localSecrets
        ? state.security.localSecrets.map((s) => ({ ...s }))
        : undefined,
      datastores: state.security.datastores
        ? state.security.datastores.map((d) => ({ ...d }))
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
  const validMode: PublishFlowMode = state.mode === 'overwrite' ? 'overwrite' : 'create';
  return {
    ...state,
    mode: validMode,
    creators: [...state.creators],
    genres: state.genres ? [...state.genres] : undefined,
    playableDevices: normalizePlayableDevices(state.playableDevices),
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
  const doc = currentDoc();
  const grid = el('div', 'st-gs-check-grid');
  for (const dev of PLAYABLE_DEVICES) {
    const label = el('label', 'st-gs-check-label');
    const cb = doc.createElement('input');
    cb.type = 'checkbox';
    cb.checked = Boolean(devices[dev.id]);
    cb.addEventListener('change', () => {
      onToggle(dev.id, cb.checked);
    });
    label.appendChild(cb);
    label.appendChild(doc.createTextNode(dev.label));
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
  const seen = new Set<string>();
  const options: string[] = [];
  if (selected && !genres.includes(selected)) {
    seen.add(selected);
    options.push(selected);
  }
  for (const g of genres) {
    if (!g || seen.has(g)) continue;
    seen.add(g);
    options.push(g);
  }
  for (const g of options) {
    const opt = currentDoc().createElement('option');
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
  let lastValid = Number.isFinite(value) ? Math.min(max, Math.max(min, value)) : min;
  input.value = String(lastValid);
  input.addEventListener('input', () => {
    const trimmed = input.value.trim();
    if (!trimmed || trimmed === '-' || trimmed === '.' || trimmed === '-.') return;
    const parsed = Number(trimmed);
    if (!Number.isFinite(parsed) || parsed < min || parsed > max) return;
    lastValid = parsed;
    onChange(parsed);
  });
  input.addEventListener('change', () => {
    const trimmed = input.value.trim();
    if (!trimmed) {
      input.value = String(lastValid);
      return;
    }
    const parsed = Number(trimmed);
    if (!Number.isFinite(parsed)) {
      input.value = String(lastValid);
      return;
    }
    const clamped = Math.min(max, Math.max(min, parsed));
    lastValid = clamped;
    input.value = String(clamped);
    onChange(clamped);
  });
  return input;
}

function normalizeAvatarScaleValue(
  raw: number,
  slider: { min: number; max: number }
): number {
  if (!Number.isFinite(raw)) return slider.min;
  const scaled = slider.min >= 70 && raw > 0 && raw <= 2 ? Math.round(raw * 100) : Math.round(raw);
  return Math.min(slider.max, Math.max(slider.min, scaled));
}

export function normalizeAvatarScale(scale: AvatarScaleValues): AvatarScaleValues {
  const out = { ...scale };
  for (const slider of AVATAR_SCALE_SLIDERS) {
    out[slider.key] = normalizeAvatarScaleValue(scale[slider.key], slider);
  }
  return out;
}

export function detectAvatarScalePreset(scale: AvatarScaleValues): AvatarScalePresetId | undefined {
  const norm = normalizeAvatarScale(scale);
  for (const preset of AVATAR_SCALE_PRESETS) {
    if (
      norm.height === preset.values.height &&
      norm.width === preset.values.width &&
      norm.head === preset.values.head &&
      norm.bodyType === preset.values.bodyType &&
      norm.proportions === preset.values.proportions
    ) {
      return preset.id;
    }
  }
  return undefined;
}

export function computeJumpPowerFromHeight(jumpHeight: number, gravity: number): number {
  if (!Number.isFinite(jumpHeight) || !Number.isFinite(gravity) || jumpHeight <= 0 || gravity <= 0) {
    return 0;
  }
  return Math.round(Math.sqrt(2 * gravity * jumpHeight) * 100) / 100;
}

export function computeJumpHeightFromPower(jumpPower: number, gravity: number): number {
  if (!Number.isFinite(jumpPower) || !Number.isFinite(gravity) || jumpPower <= 0 || gravity <= 0) {
    return 0;
  }
  return Math.round(((jumpPower * jumpPower) / (2 * gravity)) * 100) / 100;
}

export function detectWorldPreset(world: GameSettingsState['world']): WorldPresetId | null {
  const near = (a: number, b: number): boolean => Math.abs(a - b) <= 0.05;
  for (const preset of WORLD_PRESETS) {
    if (
      near(world.gravity, preset.gravity) &&
      near(world.walkSpeed, preset.walkSpeed) &&
      near(world.maxSlopeAngle, preset.maxSlopeAngle) &&
      (world.useJumpPower
        ? near(world.jumpPower, preset.jumpPower)
        : near(world.jumpHeight, preset.jumpHeight))
    ) {
      return preset.id;
    }
  }
  return null;
}

export function toApiUniverseAvatarType(
  mode: AvatarTypeMode
): 'MorphToR6' | 'MorphToR15' | 'PlayerChoice' {
  if (mode === 'R6') return 'MorphToR6';
  if (mode === 'R15') return 'MorphToR15';
  return 'PlayerChoice';
}

export function fromApiUniverseAvatarType(raw: unknown): AvatarTypeMode {
  const s = String(raw ?? '').trim().toLowerCase();
  if (s === 'r6' || s === 'morphtor6') return 'R6';
  if (s === 'r15' || s === 'morphtor15') return 'R15';
  return 'PlayerChoice';
}

function normalizeApiPlayability(raw: unknown): PlayabilityMode {
  const s = String(raw ?? '').trim().toLowerCase();
  if (s === 'public') return 'Public';
  if (s === 'friends') return 'Friends';
  return 'Private';
}

function resolveNumericUniverseId(raw: string | number | undefined): number {
  if (raw === undefined || raw === null) return 0;
  const n = Number(String(raw).trim());
  return Number.isFinite(n) && n > 0 ? Math.floor(n) : 0;
}

function joinApiUrl(baseUrl: string | undefined, path: string): string {
  const base = (baseUrl ?? '').replace(/\/+$/, '');
  return `${base}${path}`;
}

async function fetchJsonValueSafe(
  url: string,
  init: RequestInit,
  opts?: GameSettingsApiOptions
): Promise<unknown> {
  const fn = opts?.fetchImpl ?? (typeof fetch === 'function' ? fetch : null);
  if (!fn) return null;
  try {
    const res = await fn(url, {
      ...init,
      signal: opts?.signal,
    });
    if (!res.ok) return null;
    return await res.json();
  } catch {
    return null;
  }
}

async function fetchJsonSafe(
  url: string,
  init: RequestInit,
  opts?: GameSettingsApiOptions
): Promise<Record<string, unknown> | null> {
  const data = await fetchJsonValueSafe(url, init, opts);
  return data && typeof data === 'object' ? (data as Record<string, unknown>) : null;
}

export interface RemoteUniverseGameSettings {
  name?: string;
  description?: string;
  genre?: string;
  playability?: PlayabilityMode;
  avatarType?: AvatarTypeMode;
  paidAccessEnabled?: boolean;
  enableStudioAccessToApiServices?: boolean;
  privateServersEnabled?: boolean;
  allowCopying?: boolean;
  collaborativeEditing?: boolean;
  collaborators?: string[];
  collaboratorEntries?: GameSettingsCollaboratorEntry[];
  autoTextCapture?: boolean;
  autoTranslate?: boolean;
  playableDevices?: Record<PlayableDeviceId, boolean>;
  maxPlayers?: number;
  canManage?: boolean;
  canCloudEdit?: boolean;
}

export async function fetchUniverseGameSettings(
  universeId: string | number,
  opts?: GameSettingsApiOptions
): Promise<RemoteUniverseGameSettings | null> {
  const uid = resolveNumericUniverseId(universeId);
  if (uid <= 0) return null;

  const [cfg, tc, place, collabJson, locJson, permJson] = await Promise.all([
    fetchJsonSafe(
      joinApiUrl(opts?.baseUrl, `/develop/v2/universes/${uid}/configuration`),
      { method: 'GET' },
      opts
    ),
    fetchJsonSafe(
      joinApiUrl(opts?.baseUrl, `/team-create-api/v1/universes/${uid}/settings`),
      { method: 'GET' },
      opts
    ),
    fetchJsonSafe(
      joinApiUrl(opts?.baseUrl, `/develop/v2/places/${uid}`),
      { method: 'GET' },
      opts
    ),
    fetchJsonSafe(
      joinApiUrl(opts?.baseUrl, `/team-create-api/v1/universes/${uid}/collaborators`),
      { method: 'GET' },
      opts
    ),
    fetchJsonSafe(
      joinApiUrl(
        opts?.baseUrl,
        `/localization-tables-api/v1/auto-localization-table/games/${uid}/auto-localization-table`
      ),
      { method: 'GET' },
      opts
    ),
    fetchJsonSafe(
      joinApiUrl(opts?.baseUrl, `/develop/v1/universes/${uid}/permissions`),
      { method: 'GET' },
      opts
    ),
  ]);

  if (!cfg && !tc && !place && !collabJson && !locJson && !permJson) return null;

  const out: RemoteUniverseGameSettings = {};
  if (cfg) {
    if (typeof cfg.name === 'string') out.name = cfg.name;
    if (typeof cfg.description === 'string') out.description = cfg.description;
    if (typeof cfg.genre === 'string') out.genre = cfg.genre;
    if (cfg.privacyType !== undefined) out.playability = normalizeApiPlayability(cfg.privacyType);
    if (cfg.universeAvatarType !== undefined) {
      out.avatarType = fromApiUniverseAvatarType(cfg.universeAvatarType);
    }
    if (typeof cfg.isForSale === 'boolean') out.paidAccessEnabled = cfg.isForSale;
    if (typeof cfg.studioAccessToApisAllowed === 'boolean') {
      out.enableStudioAccessToApiServices = cfg.studioAccessToApisAllowed;
    }
    if (typeof cfg.allowPrivateServers === 'boolean') {
      out.privateServersEnabled = cfg.allowPrivateServers;
    }
    if (typeof cfg.isCopyingAllowed === 'boolean') out.allowCopying = cfg.isCopyingAllowed;
    if (Array.isArray(cfg.playableDevices)) {
      const devices: Record<PlayableDeviceId, boolean> = {
        Computer: false,
        Phone: false,
        Tablet: false,
        Console: false,
        VR: false,
      };
      for (const rawDev of cfg.playableDevices) {
        const key = String(rawDev) as PlayableDeviceId;
        if (key in devices) devices[key] = true;
      }
      if (countSelectedDevices(devices) > 0) {
        out.playableDevices = devices;
      }
    }
  }
  if (tc && typeof tc.isEnabled === 'boolean') {
    out.collaborativeEditing = tc.isEnabled;
  }
  if (place && typeof place.maxPlayerCount === 'number' && Number.isFinite(place.maxPlayerCount)) {
    out.maxPlayers = Math.min(700, Math.max(1, Math.round(place.maxPlayerCount)));
  }
  if (collabJson && Array.isArray(collabJson.data)) {
    const names: string[] = [];
    const entries: GameSettingsCollaboratorEntry[] = [];
    for (const entry of collabJson.data) {
      if (typeof entry === 'string' && entry.trim()) {
        names.push(entry.trim());
      } else if (entry && typeof entry === 'object') {
        const obj = entry as Record<string, unknown>;
        const uname = obj.username ?? obj.name ?? obj.displayName;
        if (typeof uname === 'string' && uname.trim()) {
          const clean = uname.trim();
          names.push(clean);
          const sid = Number(obj.subjectId ?? obj.userId ?? 0);
          entries.push({
            subjectId: Number.isFinite(sid) && sid > 0 ? Math.floor(sid) : 0,
            username: clean,
            action: typeof obj.action === 'string' && obj.action ? obj.action : 'Edit',
          });
        }
      }
    }
    if (names.length > 0) out.collaborators = names;
    if (entries.length > 0) out.collaboratorEntries = entries;
  }
  if (locJson) {
    if (typeof locJson.isAutoLocalizationTableEnabled === 'boolean') {
      out.autoTextCapture = locJson.isAutoLocalizationTableEnabled;
    }
    if (typeof locJson.shouldUseCloudTable === 'boolean') {
      out.autoTranslate = locJson.shouldUseCloudTable;
    }
  }
  if (permJson) {
    if (typeof permJson.canManage === 'boolean') out.canManage = permJson.canManage;
    if (typeof permJson.canCloudEdit === 'boolean') out.canCloudEdit = permJson.canCloudEdit;
  }
  return out;
}

export async function saveUniverseGameSettings(
  universeId: string | number,
  state: GameSettingsState,
  opts?: GameSettingsApiOptions
): Promise<boolean> {
  const uid = resolveNumericUniverseId(universeId);
  if (uid <= 0) return false;

  const startPlace = state.places.find((p) => p.isStartPlace) ?? state.places[0];
  const placeId = resolveNumericUniverseId(startPlace?.id) || uid;
  const playableDevices = PLAYABLE_DEVICES.filter((d) => state.basicInfo.playableDevices[d.id]).map(
    (d) => d.id
  );
  const headers = { 'Content-Type': 'application/json' };

  const requests: Promise<Record<string, unknown> | null>[] = [
    fetchJsonSafe(
      joinApiUrl(opts?.baseUrl, `/develop/v2/universes/${uid}/configuration`),
      {
        method: 'PATCH',
        headers,
        body: JSON.stringify({
          name: state.basicInfo.name,
          description: state.basicInfo.description,
          genre: state.basicInfo.genre,
          privacyType: state.permissions.playability,
          universeAvatarType: toApiUniverseAvatarType(state.avatar.avatarType),
          isForSale: state.monetization.paidAccessEnabled,
          studioAccessToApisAllowed: state.security.enableStudioAccessToApiServices,
          allowPrivateServers: state.monetization.privateServersEnabled,
          isCopyingAllowed: state.other.allowCopying,
          playableDevices,
        }),
      },
      opts
    ),
    fetchJsonSafe(
      joinApiUrl(opts?.baseUrl, `/team-create-api/v1/universes/${uid}/settings`),
      {
        method: 'PATCH',
        headers,
        body: JSON.stringify({
          isEnabled: state.other.collaborativeEditing,
        }),
      },
      opts
    ),
  ];
  const patchedPlaceIds = new Set<number>();
  const placesToPatch =
    state.places.length > 0
      ? state.places
      : [{ id: String(uid), name: state.basicInfo.name, isStartPlace: true, maxPlayers: 50 }];
  for (const place of placesToPatch) {
    const pid = resolveNumericUniverseId(place.id) || (place.isStartPlace ? uid : 0);
    if (pid <= 0 || patchedPlaceIds.has(pid)) continue;
    patchedPlaceIds.add(pid);
    const isStart = Boolean(place.isStartPlace) || pid === placeId;
    requests.push(
      fetchJsonSafe(
        joinApiUrl(opts?.baseUrl, `/develop/v2/places/${pid}`),
        {
          method: 'PATCH',
          headers,
          body: JSON.stringify({
            name: isStart ? state.basicInfo.name : place.name,
            ...(isStart ? { description: state.basicInfo.description } : {}),
            maxPlayerCount: place.maxPlayers ?? 50,
            allowCopying: state.other.allowCopying,
            allowPrivateServers: state.monetization.privateServersEnabled,
          }),
        },
        opts
      )
    );
  }

  if (state.permissions.playability === 'Public' || state.permissions.playability === 'Private') {
    const act = state.permissions.playability === 'Public' ? 'activate' : 'deactivate';
    requests.push(
      fetchJsonSafe(
        joinApiUrl(opts?.baseUrl, `/develop/v1/universes/${uid}/${act}`),
        { method: 'POST' },
        opts
      )
    );
  }

  const results = await Promise.all(requests);
  return results.some(Boolean);
}

export async function fetchPublishTargets(
  opts?: GameSettingsApiOptions
): Promise<PublishPlaceAsTarget[]> {
  const json = await fetchJsonSafe(
    joinApiUrl(opts?.baseUrl, '/universes/v1/search'),
    { method: 'GET' },
    opts
  );
  const rawList = Array.isArray(json?.data) ? json.data : [];
  const targets: PublishPlaceAsTarget[] = [];
  for (const item of rawList) {
    if (!item || typeof item !== 'object') continue;
    const obj = item as Record<string, unknown>;
    const id = String(obj.rootPlaceId ?? obj.id ?? '').trim();
    if (!id) continue;
    const creatorObj =
      obj.creator && typeof obj.creator === 'object'
        ? (obj.creator as Record<string, unknown>)
        : null;
    const creator = String(obj.creatorName ?? creatorObj?.name ?? 'Me');
    targets.push({
      id,
      name: String(obj.name ?? `Place ${id}`),
      creator,
      updatedAt: typeof obj.updated === 'string' ? obj.updated : undefined,
    });
  }
  return targets;
}

function parseCollaboratorsResponse(
  json: Record<string, unknown> | null
): GameSettingsCollaboratorEntry[] {
  const raw = Array.isArray(json?.data) ? json.data : [];
  const entries: GameSettingsCollaboratorEntry[] = [];
  for (const item of raw) {
    if (!item || typeof item !== 'object') continue;
    const obj = item as Record<string, unknown>;
    const username = String(obj.username ?? obj.name ?? obj.displayName ?? '').trim();
    if (!username) continue;
    const sid = Number(obj.subjectId ?? obj.userId ?? 0);
    entries.push({
      subjectId: Number.isFinite(sid) && sid > 0 ? Math.floor(sid) : 0,
      username,
      action: typeof obj.action === 'string' && obj.action ? obj.action : 'Edit',
    });
  }
  return entries;
}

export async function fetchUniverseCollaborators(
  universeId: string | number,
  opts?: GameSettingsApiOptions
): Promise<GameSettingsCollaboratorEntry[]> {
  const uid = resolveNumericUniverseId(universeId);
  if (uid <= 0) return [];
  const json = await fetchJsonSafe(
    joinApiUrl(opts?.baseUrl, `/team-create-api/v1/universes/${uid}/collaborators`),
    { method: 'GET' },
    opts
  );
  return parseCollaboratorsResponse(json);
}

export async function addUniverseCollaborator(
  universeId: string | number,
  input: { username?: string; subjectId?: number; action?: string },
  opts?: GameSettingsApiOptions
): Promise<GameSettingsCollaboratorEntry[] | null> {
  const uid = resolveNumericUniverseId(universeId);
  if (uid <= 0) return null;
  const json = await fetchJsonSafe(
    joinApiUrl(opts?.baseUrl, `/team-create-api/v1/universes/${uid}/collaborators`),
    {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({
        ...(input.subjectId && input.subjectId > 0 ? { subjectId: input.subjectId } : {}),
        ...(input.username ? { username: input.username } : {}),
        action: input.action ?? 'Edit',
      }),
    },
    opts
  );
  if (!json) return null;
  return parseCollaboratorsResponse(json);
}

export async function removeUniverseCollaborator(
  universeId: string | number,
  subjectId: number,
  opts?: GameSettingsApiOptions
): Promise<boolean> {
  const uid = resolveNumericUniverseId(universeId);
  if (uid <= 0 || !Number.isFinite(subjectId) || subjectId <= 0) return false;
  const sid = Math.floor(subjectId);
  const json = await fetchJsonSafe(
    joinApiUrl(
      opts?.baseUrl,
      `/team-create-api/v1/universes/${uid}/collaborators?subjectId=${sid}`
    ),
    {
      method: 'DELETE',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ subjectId: sid }),
    },
    opts
  );
  return Boolean(json);
}

export async function createUniverseDeveloperProduct(
  universeId: string | number,
  input: { name: string; description?: string; priceInRobux: number },
  opts?: GameSettingsApiOptions
): Promise<GameSettingsDevProductEntry | null> {
  const uid = resolveNumericUniverseId(universeId);
  const cleanName = input.name.trim();
  if (uid <= 0 || !cleanName) return null;
  const price = Number.isFinite(input.priceInRobux)
    ? Math.max(0, Math.round(input.priceInRobux))
    : 0;
  const json = await fetchJsonSafe(
    joinApiUrl(opts?.baseUrl, `/developer-products/v1/universes/${uid}/developerproducts`),
    {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({
        name: cleanName,
        description: input.description ?? '',
        priceInRobux: price,
      }),
    },
    opts
  );
  if (!json) return null;
  const rawPrice = json.PriceInRobux ?? json.priceInRobux ?? price;
  return {
    id: String(json.ProductId ?? json.DeveloperProductId ?? json.id ?? ''),
    name: String(json.Name ?? json.name ?? cleanName),
    price: typeof rawPrice === 'number' && Number.isFinite(rawPrice) ? rawPrice : price,
    description:
      typeof json.Description === 'string'
        ? json.Description
        : typeof json.description === 'string'
          ? json.description
          : input.description,
  };
}

export async function fetchUniversePlaces(
  universeId: string | number,
  opts?: GameSettingsApiOptions
): Promise<GameSettingsPlaceEntry[]> {
  const uid = resolveNumericUniverseId(universeId);
  if (uid <= 0) return [];
  const json =
    (await fetchJsonSafe(
      joinApiUrl(opts?.baseUrl, `/develop/v1/universes/${uid}/places?limit=50`),
      { method: 'GET' },
      opts
    )) ??
    (await fetchJsonSafe(
      joinApiUrl(opts?.baseUrl, `/v1/universes/${uid}/places?limit=50`),
      { method: 'GET' },
      opts
    ));
  const raw = Array.isArray(json?.data) ? json.data : [];
  const places: GameSettingsPlaceEntry[] = [];
  for (const item of raw) {
    if (!item || typeof item !== 'object') continue;
    const obj = item as Record<string, unknown>;
    const id = String(obj.id ?? obj.placeId ?? '').trim();
    if (!id) continue;
    const maxRaw = obj.maxPlayerCount ?? obj.maxPlayers;
    places.push({
      id,
      name: String(obj.name ?? `Place ${id}`),
      isStartPlace: Boolean(obj.isRootPlace ?? obj.isStartPlace ?? id === String(uid)),
      maxPlayers:
        typeof maxRaw === 'number' && Number.isFinite(maxRaw)
          ? Math.min(700, Math.max(1, Math.round(maxRaw)))
          : undefined,
    });
  }
  return places;
}

export async function fetchUniverseSecrets(
  universeId: string | number,
  opts?: GameSettingsApiOptions
): Promise<GameSettingsLocalSecret[]> {
  const uid = resolveNumericUniverseId(universeId);
  if (uid <= 0) return [];
  const json = await fetchJsonSafe(
    joinApiUrl(opts?.baseUrl, `/secrets-store/v1/universes/${uid}/secrets`),
    { method: 'GET' },
    opts
  );
  const raw = Array.isArray(json?.secrets)
    ? json.secrets
    : Array.isArray(json?.data)
      ? json.data
      : [];
  const out: GameSettingsLocalSecret[] = [];
  for (const item of raw) {
    if (!item || typeof item !== 'object') continue;
    const obj = item as Record<string, unknown>;
    const name = String(obj.name ?? obj.key ?? '').trim();
    if (!name) continue;
    const domain = String(obj.domain ?? '*').trim() || '*';
    const hasValue =
      typeof obj.hasValue === 'boolean'
        ? obj.hasValue
        : Boolean(obj.value ?? true);
    out.push({ name, domain, hasValue });
  }
  return out;
}

export async function fetchUniverseDataStores(
  universeId: string | number,
  opts?: GameSettingsApiOptions
): Promise<GameSettingsDataStoreEntry[]> {
  const uid = resolveNumericUniverseId(universeId);
  if (uid <= 0) return [];
  const json = await fetchJsonSafe(
    joinApiUrl(opts?.baseUrl, `/datastores/v1/universes/${uid}/standard-datastores`),
    { method: 'GET' },
    opts
  );
  const raw = Array.isArray(json?.datastores) ? json.datastores : [];
  const out: GameSettingsDataStoreEntry[] = [];
  for (const item of raw) {
    if (typeof item === 'string' && item.trim()) {
      out.push({ name: item.trim() });
    } else if (item && typeof item === 'object') {
      const obj = item as Record<string, unknown>;
      const name = String(obj.name ?? '').trim();
      if (name) {
        out.push({
          name,
          createdTime: typeof obj.createdTime === 'string' ? obj.createdTime : undefined,
        });
      }
    }
  }
  return out;
}

export async function fetchPublishCreators(
  opts?: GameSettingsApiOptions
): Promise<string[]> {
  const json = await fetchJsonSafe(
    joinApiUrl(opts?.baseUrl, '/creator-home-api/v1/groups'),
    { method: 'GET' },
    opts
  );
  const rawList = Array.isArray(json?.groups)
    ? json.groups
    : Array.isArray(json?.data)
      ? json.data
      : [];
  const seen = new Set<string>();
  const names: string[] = [];
  for (const item of rawList) {
    if (!item || typeof item !== 'object') continue;
    const obj = item as Record<string, unknown>;
    const name = String(obj.name ?? obj.groupName ?? '').trim();
    if (!name || seen.has(name.toLowerCase())) continue;
    seen.add(name.toLowerCase());
    names.push(name);
  }
  return names;
}

export async function fetchUniverseMonetizationCatalog(
  universeId: string | number,
  opts?: GameSettingsApiOptions
): Promise<UniverseMonetizationCatalog> {
  const uid = resolveNumericUniverseId(universeId);
  if (uid <= 0) {
    return {
      gamePasses: [],
      developerProducts: [],
      privateServers: [],
      badges: [],
      freeBadgesQuota: null,
    };
  }

  const [passesJson, devProdsJson, privServersJson, badgesJson, quotaJson] = await Promise.all([
    fetchJsonSafe(
      joinApiUrl(opts?.baseUrl, `/game-passes/v1/universes/${uid}/game-passes`),
      { method: 'GET' },
      opts
    ),
    fetchJsonSafe(
      joinApiUrl(opts?.baseUrl, `/developer-products/v1/universes/${uid}/developerproducts`),
      { method: 'GET' },
      opts
    ),
    fetchJsonSafe(
      joinApiUrl(opts?.baseUrl, `/private-servers/v1/universes/${uid}/private-servers`),
      { method: 'GET' },
      opts
    ),
    fetchJsonSafe(
      joinApiUrl(opts?.baseUrl, `/badges/v1/universes/${uid}/badges`),
      { method: 'GET' },
      opts
    ),
    fetchJsonValueSafe(
      joinApiUrl(opts?.baseUrl, `/badges/v1/universes/${uid}/free-badges-quota`),
      { method: 'GET' },
      opts
    ),
  ]);

  const rawPasses = Array.isArray(passesJson?.data)
    ? passesJson.data
    : Array.isArray(passesJson?.gamePasses)
      ? passesJson.gamePasses
      : [];
  const gamePasses: GameSettingsPassEntry[] = rawPasses
    .filter((item): item is Record<string, unknown> => Boolean(item && typeof item === 'object'))
    .map((item) => ({
      id: String(item.id ?? item.productId ?? ''),
      name: String(item.displayName ?? item.name ?? 'Unnamed Pass'),
      price: typeof item.price === 'number' && Number.isFinite(item.price) ? item.price : null,
      isForSale: typeof item.isForSale === 'boolean' ? item.isForSale : undefined,
    }));

  const rawProds = Array.isArray(devProdsJson?.DeveloperProducts)
    ? devProdsJson.DeveloperProducts
    : Array.isArray(devProdsJson?.data)
      ? devProdsJson.data
      : [];
  const developerProducts: GameSettingsDevProductEntry[] = rawProds
    .filter((item): item is Record<string, unknown> => Boolean(item && typeof item === 'object'))
    .map((item) => {
      const rawPrice = item.PriceInRobux ?? item.priceInRobux ?? item.price;
      return {
        id: String(item.ProductId ?? item.id ?? ''),
        name: String(item.Name ?? item.name ?? 'Unnamed Product'),
        price: typeof rawPrice === 'number' && Number.isFinite(rawPrice) ? rawPrice : null,
        description:
          typeof item.Description === 'string'
            ? item.Description
            : typeof item.description === 'string'
              ? item.description
              : undefined,
      };
    });

  const rawServers = Array.isArray(privServersJson?.data) ? privServersJson.data : [];
  const privateServers: GameSettingsPrivateServerEntry[] = rawServers
    .filter((item): item is Record<string, unknown> => Boolean(item && typeof item === 'object'))
    .map((item) => ({
      id: String(item.vipServerId ?? item.id ?? ''),
      name: String(item.name ?? 'Private Server'),
      active: Boolean(item.active ?? true),
      maxPlayers:
        typeof item.maxPlayers === 'number' && Number.isFinite(item.maxPlayers)
          ? item.maxPlayers
          : undefined,
    }));

  const rawBadges = Array.isArray(badgesJson?.data) ? badgesJson.data : [];
  const badges: GameSettingsBadgeEntry[] = rawBadges
    .filter((item): item is Record<string, unknown> => Boolean(item && typeof item === 'object'))
    .map((item) => {
      const stats =
        item.statistics && typeof item.statistics === 'object'
          ? (item.statistics as Record<string, unknown>)
          : null;
      return {
        id: String(item.id ?? ''),
        name: String(item.displayName ?? item.name ?? 'Unnamed Badge'),
        enabled: item.enabled !== false,
        awardedCount:
          typeof stats?.awardedCount === 'number' && Number.isFinite(stats.awardedCount)
            ? stats.awardedCount
            : undefined,
      };
    });

  const rawQuota =
    typeof quotaJson === 'number'
      ? quotaJson
      : quotaJson && typeof quotaJson === 'object'
        ? ((quotaJson as Record<string, unknown>).quota ??
          (quotaJson as Record<string, unknown>).freeBadgesQuota)
        : null;
  const freeBadgesQuota =
    typeof rawQuota === 'number' && Number.isFinite(rawQuota) ? rawQuota : null;

  return { gamePasses, developerProducts, privateServers, badges, freeBadgesQuota };
}

export interface PlayTestGameSettingsSnapshot {
  httpEnabled: boolean;
  studioApiAccess: boolean;
  thirdPartySales: boolean;
  thirdPartyTeleports: boolean;
  clientSideTeleports: boolean;
  meshTextureApis: boolean;
  localSecrets: GameSettingsLocalSecret[];
  maxPlayers: number;
  allowCopying: boolean;
  collaborativeEditing: boolean;
  draftsMode: boolean;
  localization: GameSettingsState['localization'];
  avatar: AvatarSettingsSummary;
  world: WorldSyncPayload;
}

export function toPlayTestGameSettingsSnapshot(
  state: GameSettingsState
): PlayTestGameSettingsSnapshot {
  const startPlace = state.places.find((p) => p.isStartPlace) ?? state.places[0];
  const rawMax = startPlace?.maxPlayers;
  const maxPlayers =
    typeof rawMax === 'number' && Number.isFinite(rawMax)
      ? Math.min(700, Math.max(1, Math.round(rawMax)))
      : 50;
  return {
    httpEnabled: Boolean(state.security.allowHttpRequests),
    studioApiAccess: Boolean(state.security.enableStudioAccessToApiServices),
    thirdPartySales: Boolean(state.security.allowThirdPartySales),
    thirdPartyTeleports: Boolean(state.security.allowThirdPartyTeleports),
    clientSideTeleports: state.security.allowClientSideTeleports !== false,
    meshTextureApis: Boolean(state.security.allowMeshTextureApis),
    localSecrets: (state.security.localSecrets ?? []).map((s) => ({ ...s })),
    maxPlayers,
    allowCopying: Boolean(state.other.allowCopying),
    collaborativeEditing: Boolean(state.other.collaborativeEditing),
    draftsMode: Boolean(state.other.collaborativeEditing && state.other.draftsMode),
    localization: { ...state.localization },
    avatar: toAvatarSettingsSummary(state.avatar),
    world: toWorkspaceStarterPlayerProps(state.world),
  };
}

export function renderGameSettingsDialog(
  container: HTMLElement,
  state: GameSettingsState,
  callbacks: GameSettingsCallbacks = {}
): StudioDialogHandle {
  ensureGameSettingsStyles(container.ownerDocument);
  const draft = cloneGameSettingsState(state);
  draft.avatar.scale = normalizeAvatarScale(draft.avatar.scale);
  if (draft.avatar.preset === undefined) {
    draft.avatar.preset = detectAvatarScalePreset(draft.avatar.scale);
  }
  if (draft.world.preset === null) {
    draft.world.preset = detectWorldPreset(draft.world);
  }

  const remoteUniverseId = resolveNumericUniverseId(
    callbacks.universeId ?? state.universeId
  );
  const remoteSyncEnabled =
    remoteUniverseId > 0 && callbacks.syncWithApi !== false;
  let disposed = false;
  const abortController =
    typeof AbortController !== 'undefined' ? new AbortController() : null;
  const apiOpts: GameSettingsApiOptions = {
    baseUrl: callbacks.apiBaseUrl,
    fetchImpl: callbacks.fetchImpl,
    signal: abortController?.signal,
  };
  let monetizationCatalogLoaded = false;
  let monetizationCatalogLoading = false;
  let datastoresLoaded = false;
  let datastoresLoading = false;
  let secretsLoaded = false;
  let secretsLoading = false;
  let placesLoaded = false;
  let placesLoading = false;
  let remoteStartMaxPlayers: number | null = null;
  let canManageUniverse = true;
  let localDevProductSeq = 1;
  const collaboratorSubjectIds = new Map<string, number>();
  const collaboratorActions = new Map<string, string>();

  const validateGameSettings = (): string | null => {
    if (!draft.basicInfo.name.trim()) {
      return 'Name cannot be empty.';
    }
    if (draft.basicInfo.name.length > 50) {
      return 'Name must be 50 characters or fewer.';
    }
    if (draft.basicInfo.description.length > 1000) {
      return 'Description must be 1000 characters or fewer.';
    }
    if (countSelectedDevices(draft.basicInfo.playableDevices) === 0) {
      return 'You must select at least one playable device.';
    }
    return null;
  };

  let saveBtnRef: HTMLButtonElement | null = null;
  let revertBtnRef: HTMLButtonElement | null = null;
  let errorBannerRef: HTMLDivElement | null = null;
  let dirtyBadgeRef: HTMLSpanElement | null = null;
  let savedSnapshot = cloneGameSettingsState(draft);

  const syncValidationUi = (): void => {
    if (saveBtnRef) {
      saveBtnRef.disabled = !canManageUniverse || Boolean(draft.validationError);
    }
    if (errorBannerRef) {
      if (draft.validationError) {
        errorBannerRef.textContent = draft.validationError;
        errorBannerRef.hidden = false;
      } else {
        errorBannerRef.textContent = '';
        errorBannerRef.hidden = true;
      }
    }
  };

  const syncDirtyUi = (): void => {
    if (dirtyBadgeRef) {
      dirtyBadgeRef.textContent = draft.isDirty ? 'Unsaved changes' : '';
      dirtyBadgeRef.hidden = !draft.isDirty;
    }
    if (revertBtnRef) {
      revertBtnRef.disabled = !draft.isDirty;
    }
  };

  const emitChange = (rerender = false): void => {
    draft.isDirty = true;
    syncDirtyUi();
    callbacks.onChange?.(cloneGameSettingsState(draft));
    if (rerender) render();
  };

  const renderCategoryContent = (content: HTMLElement): void => {
    const cat = GAME_SETTINGS_CATEGORIES.find((c) => c.id === draft.activeCategory)
      ?? GAME_SETTINGS_CATEGORIES[0];
    content.appendChild(el('h2', 'st-gs-page-title', cat.label));

    const errBanner = el('div', 'st-gs-error', draft.validationError ?? '');
    errBanner.setAttribute('role', 'alert');
    errBanner.setAttribute('aria-live', 'polite');
    errBanner.hidden = !draft.validationError;
    errorBannerRef = errBanner;
    content.appendChild(errBanner);

    if (!canManageUniverse) {
      content.appendChild(
        el(
          'div',
          'st-gs-warning',
          'You do not have permission to edit settings for this experience.'
        )
      );
    }

    switch (draft.activeCategory) {
      case 'basic_info': {
        const nameWrap = el('div');
        const nameInput = el('input', 'st-gs-input');
        nameInput.type = 'text';
        nameInput.maxLength = 50;
        nameInput.value = draft.basicInfo.name;
        const nameInvalid = !draft.basicInfo.name.trim() || draft.basicInfo.name.length > 50;
        if (nameInvalid && draft.validationError) {
          nameInput.setAttribute('aria-invalid', 'true');
        }
        const nameCount = el(
          'div',
          draft.basicInfo.name.length > 50 ? 'st-gs-char-count is-over' : 'st-gs-char-count',
          `${draft.basicInfo.name.length}/50`
        );
        nameInput.addEventListener('input', () => {
          const prevName = draft.basicInfo.name;
          draft.basicInfo.name = nameInput.value;
          const startPlace = draft.places.find((p) => p.isStartPlace);
          if (startPlace && (!startPlace.name || startPlace.name === prevName)) {
            startPlace.name = nameInput.value;
          }
          nameCount.textContent = `${draft.basicInfo.name.length}/50`;
          nameCount.classList.toggle('is-over', draft.basicInfo.name.length > 50);
          const invalid = !draft.basicInfo.name.trim() || draft.basicInfo.name.length > 50;
          if (invalid) {
            nameInput.setAttribute('aria-invalid', 'true');
          } else {
            nameInput.removeAttribute('aria-invalid');
          }
          draft.validationError = validateGameSettings();
          syncValidationUi();
          emitChange(false);
        });
        nameWrap.appendChild(nameInput);
        nameWrap.appendChild(nameCount);
        content.appendChild(createFormRow('Name', nameWrap));

        const descWrap = el('div');
        const descInput = el('textarea', 'st-gs-textarea');
        descInput.maxLength = 1000;
        descInput.value = draft.basicInfo.description;
        if (draft.basicInfo.description.length > 1000) {
          descInput.setAttribute('aria-invalid', 'true');
        }
        const descCount = el(
          'div',
          draft.basicInfo.description.length > 1000 ? 'st-gs-char-count is-over' : 'st-gs-char-count',
          `${draft.basicInfo.description.length}/1000`
        );
        descInput.addEventListener('input', () => {
          draft.basicInfo.description = descInput.value;
          descCount.textContent = `${draft.basicInfo.description.length}/1000`;
          descCount.classList.toggle('is-over', draft.basicInfo.description.length > 1000);
          if (draft.basicInfo.description.length > 1000) {
            descInput.setAttribute('aria-invalid', 'true');
          } else {
            descInput.removeAttribute('aria-invalid');
          }
          draft.validationError = validateGameSettings();
          syncValidationUi();
          emitChange(false);
        });
        descWrap.appendChild(descInput);
        descWrap.appendChild(descCount);
        content.appendChild(createFormRow('Description', descWrap));

        const creatorLabel = el('div', 'st-gs-meta', draft.basicInfo.creator);
        creatorLabel.style.paddingTop = '4px';
        content.appendChild(createFormRow('Game Owner', creatorLabel));

        if (draft.basicInfo.iconUrl) {
          const iconImg = currentDoc().createElement('img');
          iconImg.className = 'st-gs-icon-preview';
          iconImg.src = draft.basicInfo.iconUrl;
          iconImg.alt = `${draft.basicInfo.name || 'Experience'} icon`;
          iconImg.addEventListener('error', () => {
            iconImg.style.display = 'none';
          });
          content.appendChild(createFormRow('Game Icon', iconImg));
        }

        const genreSelect = createGenreSelect(draft.basicInfo.genre, STUDIO_GENRES, (g) => {
          draft.basicInfo.genre = g;
          emitChange(false);
        });
        content.appendChild(createFormRow('Genre', genreSelect));

        if (draft.basicInfo.subgenre !== undefined) {
          const subgenreInput = el('input', 'st-gs-input');
          subgenreInput.type = 'text';
          subgenreInput.maxLength = 50;
          subgenreInput.value = draft.basicInfo.subgenre;
          subgenreInput.placeholder = 'Optional subgenre';
          subgenreInput.addEventListener('input', () => {
            draft.basicInfo.subgenre = subgenreInput.value;
            emitChange(false);
          });
          content.appendChild(createFormRow('Subgenre', subgenreInput));
        }

        const devWrap = el('div');
        const formatDeviceNote = (): string => {
          const notes: string[] = [];
          if (draft.basicInfo.playableDevices.Console) {
            notes.push('Console experiences require gamepad navigation and console content compliance.');
          }
          if (draft.basicInfo.playableDevices.VR) {
            notes.push('VR enabled for supported headsets.');
          }
          return notes.join(' ');
        };
        const devNote = el('p', 'st-gs-desc', formatDeviceNote());
        devNote.hidden = !devNote.textContent;
        const devGrid = createDeviceCheckboxes(draft.basicInfo.playableDevices, (id, next) => {
          draft.basicInfo.playableDevices[id] = next;
          const note = formatDeviceNote();
          devNote.textContent = note;
          devNote.hidden = !note;
          draft.validationError = validateGameSettings();
          syncValidationUi();
          emitChange(false);
        });
        devWrap.appendChild(devGrid);
        devWrap.appendChild(devNote);
        content.appendChild(createFormRow('Playable Devices', devWrap));
        break;
      }

      case 'permissions': {
        const playabilityWrap = el('div');
        const group = el('div', 'st-gs-radio-group');
        const playabilityDesc = el(
          'p',
          'st-gs-desc',
          PLAYABILITY_DESCRIPTIONS[draft.permissions.playability] ?? ''
        );
        for (const mode of ['Public', 'Friends', 'Private'] as PlayabilityMode[]) {
          const label = el('label', 'st-gs-radio-label');
          const radio = currentDoc().createElement('input');
          radio.type = 'radio';
          radio.name = 'st-gs-playability';
          radio.value = mode;
          radio.checked = draft.permissions.playability === mode;
          radio.addEventListener('change', () => {
            if (!radio.checked) return;
            draft.permissions.playability = mode;
            playabilityDesc.textContent = PLAYABILITY_DESCRIPTIONS[mode] ?? '';
            emitChange(false);
          });
          label.appendChild(radio);
          label.appendChild(currentDoc().createTextNode(mode));
          group.appendChild(label);
        }
        playabilityWrap.appendChild(group);
        playabilityWrap.appendChild(playabilityDesc);
        content.appendChild(createFormRow('Playability', playabilityWrap));

        const collabWrap = el('div');
        const addRow = el('div', 'st-gs-collab-add');
        const collabInput = el('input', 'st-gs-input');
        collabInput.type = 'text';
        collabInput.placeholder = 'Add collaborator username...';
        collabInput.setAttribute('aria-label', 'Add collaborator username');
        const roleSelect = el('select', 'st-gs-select');
        roleSelect.style.width = '88px';
        roleSelect.style.flex = '0 0 auto';
        roleSelect.setAttribute('aria-label', 'Collaborator permission');
        for (const role of ['Edit', 'Play'] as const) {
          const opt = currentDoc().createElement('option');
          opt.value = role;
          opt.textContent = role;
          roleSelect.appendChild(opt);
        }
        const addCollab = (): void => {
          const name = collabInput.value.trim();
          if (!name) return;
          const action = roleSelect.value === 'Play' ? 'Play' : 'Edit';
          const exists = draft.permissions.collaborators.some(
            (c) => c.toLowerCase() === name.toLowerCase()
          );
          if (exists) {
            collabInput.value = '';
            return;
          }
          draft.permissions.collaborators.push(name);
          collaboratorActions.set(name.toLowerCase(), action);
          if (remoteSyncEnabled) {
            void addUniverseCollaborator(
              remoteUniverseId,
              { username: name, action },
              apiOpts
            ).then((entries) => {
              if (disposed || !entries) return;
              for (const entry of entries) {
                if (entry.subjectId > 0) {
                  collaboratorSubjectIds.set(entry.username.toLowerCase(), entry.subjectId);
                }
                if (entry.action) {
                  collaboratorActions.set(entry.username.toLowerCase(), entry.action);
                }
              }
            });
          }
          emitChange(true);
        };
        collabInput.addEventListener('keydown', (ev) => {
          if (isImeComposing(ev)) return;
          if (ev.key === 'Enter') {
            ev.preventDefault();
            addCollab();
          }
        });
        const addCollabBtn = el('button', 'st-gs-btn', 'Add');
        addCollabBtn.type = 'button';
        addCollabBtn.addEventListener('click', addCollab);
        addRow.appendChild(collabInput);
        addRow.appendChild(roleSelect);
        addRow.appendChild(addCollabBtn);
        collabWrap.appendChild(addRow);

        if (draft.permissions.collaborators.length === 0) {
          collabWrap.appendChild(el('p', 'st-gs-desc', 'No collaborators added.'));
        } else {
          const list = el('div', 'st-gs-collab-list');
          draft.permissions.collaborators.forEach((name, idx) => {
            const item = el('div', 'st-gs-collab-item');
            const isOwner =
              Boolean(draft.basicInfo.creator) &&
              name.toLowerCase() === draft.basicInfo.creator.toLowerCase();
            const currentRole = collaboratorActions.get(name.toLowerCase()) ?? 'Edit';
            item.appendChild(
              el('span', undefined, isOwner ? `${name} (Owner)` : name)
            );
            if (!isOwner) {
              const rowControls = el('div');
              rowControls.style.display = 'inline-flex';
              rowControls.style.alignItems = 'center';
              rowControls.style.gap = '6px';

              const itemRoleSelect = el('select', 'st-gs-select');
              itemRoleSelect.style.width = '76px';
              itemRoleSelect.style.padding = '2px 5px';
              itemRoleSelect.setAttribute('aria-label', `Permission for ${name}`);
              for (const r of ['Edit', 'Play'] as const) {
                const opt = currentDoc().createElement('option');
                opt.value = r;
                opt.textContent = r;
                if (r === currentRole) opt.selected = true;
                itemRoleSelect.appendChild(opt);
              }
              itemRoleSelect.addEventListener('change', () => {
                const nextAction = itemRoleSelect.value === 'Play' ? 'Play' : 'Edit';
                collaboratorActions.set(name.toLowerCase(), nextAction);
                if (remoteSyncEnabled) {
                  const sid = collaboratorSubjectIds.get(name.toLowerCase());
                  void addUniverseCollaborator(
                    remoteUniverseId,
                    {
                      username: name,
                      ...(sid && sid > 0 ? { subjectId: sid } : {}),
                      action: nextAction,
                    },
                    apiOpts
                  );
                }
                emitChange(false);
              });

              const removeBtn = el('button', 'st-gs-btn st-gs-btn-sm', 'Remove');
              removeBtn.type = 'button';
              removeBtn.setAttribute('aria-label', `Remove ${name}`);
              removeBtn.addEventListener('click', () => {
                draft.permissions.collaborators.splice(idx, 1);
                collaboratorActions.delete(name.toLowerCase());
                if (remoteSyncEnabled) {
                  const sid = collaboratorSubjectIds.get(name.toLowerCase());
                  if (sid && sid > 0) {
                    collaboratorSubjectIds.delete(name.toLowerCase());
                    void removeUniverseCollaborator(remoteUniverseId, sid, apiOpts);
                  }
                }
                emitChange(true);
              });
              rowControls.appendChild(itemRoleSelect);
              rowControls.appendChild(removeBtn);
              item.appendChild(rowControls);
            }
            list.appendChild(item);
          });
          collabWrap.appendChild(list);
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
              if (
                next &&
                (!Number.isFinite(draft.monetization.paidAccessPrice) ||
                  draft.monetization.paidAccessPrice < 25)
              ) {
                draft.monetization.paidAccessPrice = 25;
              }
              emitChange(true);
            }
          )
        );
        if (draft.monetization.paidAccessEnabled) {
          const paidPrice = Number.isFinite(draft.monetization.paidAccessPrice)
            ? Math.min(1000, Math.max(25, Math.round(draft.monetization.paidAccessPrice)))
            : 25;
          draft.monetization.paidAccessPrice = paidPrice;
          const paidWrap = el('div');
          const paidHint = el(
            'p',
            'st-gs-desc',
            `You earn ${Math.floor(paidPrice * 0.7)} Robux per purchase (70% after 30% marketplace fee).`
          );
          paidWrap.appendChild(
            createNumberInput(paidPrice, 25, 1000, 1, (v) => {
              const rounded = Math.round(v);
              draft.monetization.paidAccessPrice = rounded;
              paidHint.textContent = `You earn ${Math.floor(rounded * 0.7)} Robux per purchase (70% after 30% marketplace fee).`;
              emitChange(false);
            })
          );
          paidWrap.appendChild(paidHint);
          content.appendChild(createFormRow('Price (Robux)', paidWrap));
        }
        content.appendChild(
          createToggleRow(
            'Private Servers',
            'Allow players to create private servers for this experience.',
            draft.monetization.privateServersEnabled,
            (next) => {
              draft.monetization.privateServersEnabled = next;
              if (
                next &&
                (!Number.isFinite(draft.monetization.privateServerPrice) ||
                  draft.monetization.privateServerPrice < 0)
              ) {
                draft.monetization.privateServerPrice = 0;
              }
              emitChange(true);
            }
          )
        );
        if (draft.monetization.privateServersEnabled) {
          const psPrice = Number.isFinite(draft.monetization.privateServerPrice)
            ? Math.min(10000, Math.max(0, Math.round(draft.monetization.privateServerPrice)))
            : 0;
          draft.monetization.privateServerPrice = psPrice;
          const formatPsHint = (p: number): string =>
            p === 0
              ? 'Free private servers (0 Robux/month).'
              : `You earn ${Math.floor(p * 0.7)} Robux/month per server (70% after 30% marketplace fee).`;
          const psWrap = el('div');
          const psHint = el('p', 'st-gs-desc', formatPsHint(psPrice));
          psWrap.appendChild(
            createNumberInput(psPrice, 0, 10000, 1, (v) => {
              const rounded = Math.round(v);
              draft.monetization.privateServerPrice = rounded;
              psHint.textContent = formatPsHint(rounded);
              emitChange(false);
            })
          );
          psWrap.appendChild(psHint);
          content.appendChild(createFormRow('Monthly Price (Robux)', psWrap));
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

        const renderCatalogSection = (
          title: string,
          columns: readonly string[],
          rows: readonly (readonly string[])[],
          emptyText: string
        ): void => {
          const sec = el('div', 'st-gs-section');
          sec.style.marginTop = '14px';
          sec.appendChild(el('h3', 'st-gs-section-title', title));
          if (monetizationCatalogLoading && rows.length === 0) {
            sec.appendChild(el('p', 'st-gs-desc', `Loading ${title.toLowerCase()}...`));
          } else if (rows.length === 0) {
            sec.appendChild(el('p', 'st-gs-desc', emptyText));
          } else {
            const table = el('table', 'st-gs-table');
            const thead = currentDoc().createElement('thead');
            const hr = currentDoc().createElement('tr');
            for (const col of columns) hr.appendChild(el('th', undefined, col));
            thead.appendChild(hr);
            table.appendChild(thead);
            const tbody = currentDoc().createElement('tbody');
            for (const row of rows) {
              const tr = currentDoc().createElement('tr');
              for (const cell of row) tr.appendChild(el('td', undefined, cell));
              tbody.appendChild(tr);
            }
            table.appendChild(tbody);
            sec.appendChild(table);
          }
          content.appendChild(sec);
        };

        if (
          remoteSyncEnabled ||
          draft.monetization.passes !== undefined ||
          draft.monetization.developerProducts !== undefined ||
          draft.monetization.privateServers !== undefined
        ) {
          const passes = draft.monetization.passes ?? [];
          renderCatalogSection(
            'Passes',
            ['Name', 'ID', 'Price'],
            passes.map((p) => [p.name, p.id, p.price === null ? 'Off Sale' : `${p.price} R$`]),
            'No passes configured for this experience.'
          );
          const products = draft.monetization.developerProducts ?? [];
          renderCatalogSection(
            'Developer Products',
            ['Name', 'Product ID', 'Price'],
            products.map((p) => [p.name, p.id, p.price === null ? 'Off Sale' : `${p.price} R$`]),
            'No developer products configured for this experience.'
          );
          if (canManageUniverse) {
            const addProdRow = el('div', 'st-gs-secret-add');
            const pNameInput = el('input', 'st-gs-input');
            pNameInput.type = 'text';
            pNameInput.placeholder = 'New developer product name';
            pNameInput.setAttribute('aria-label', 'Developer product name');
            const pPriceInput = el('input', 'st-gs-input st-gs-input-num');
            pPriceInput.type = 'number';
            pPriceInput.min = '0';
            pPriceInput.max = '1000000';
            pPriceInput.step = '1';
            pPriceInput.value = '50';
            pPriceInput.setAttribute('aria-label', 'Developer product price in Robux');
            const createProd = (): void => {
              const pname = pNameInput.value.trim();
              if (!pname) return;
              const rawPrice = Number(pPriceInput.value);
              const price = Number.isFinite(rawPrice) ? Math.max(0, Math.round(rawPrice)) : 0;
              if (remoteSyncEnabled) {
                addProdBtn.disabled = true;
                void createUniverseDeveloperProduct(
                  remoteUniverseId,
                  { name: pname, priceInRobux: price },
                  apiOpts
                ).then((created) => {
                  if (disposed) return;
                  if (created) {
                    const list = draft.monetization.developerProducts ?? [];
                    list.push(created);
                    draft.monetization.developerProducts = list;
                    emitChange(true);
                  } else {
                    addProdBtn.disabled = false;
                  }
                });
              } else {
                const list = draft.monetization.developerProducts ?? [];
                list.push({
                  id: `local-${localDevProductSeq++}`,
                  name: pname,
                  price,
                });
                draft.monetization.developerProducts = list;
                emitChange(true);
              }
            };
            const addProdBtn = el('button', 'st-gs-btn', 'Create');
            addProdBtn.type = 'button';
            addProdBtn.addEventListener('click', createProd);
            const onProdKeyDown = (ev: KeyboardEvent): void => {
              if (isImeComposing(ev)) return;
              if (ev.key === 'Enter') {
                ev.preventDefault();
                createProd();
              }
            };
            pNameInput.addEventListener('keydown', onProdKeyDown);
            pPriceInput.addEventListener('keydown', onProdKeyDown);
            addProdRow.appendChild(pNameInput);
            addProdRow.appendChild(pPriceInput);
            addProdRow.appendChild(addProdBtn);
            content.appendChild(addProdRow);
          }
          const pServers = draft.monetization.privateServers ?? [];
          renderCatalogSection(
            'Active Private Servers',
            ['Name', 'Server ID', 'Status'],
            pServers.map((s) => [s.name, s.id, s.active ? 'Active' : 'Inactive']),
            'No active private servers.'
          );
          const badges = draft.monetization.badges ?? [];
          const quotaSuffix =
            typeof draft.monetization.freeBadgesQuota === 'number'
              ? ` (${draft.monetization.freeBadgesQuota} free daily remaining)`
              : '';
          renderCatalogSection(
            `Badges${quotaSuffix}`,
            ['Name', 'Badge ID', 'Awarded', 'Status'],
            badges.map((b) => [
              b.name,
              b.id,
              b.awardedCount !== undefined ? String(b.awardedCount) : '-',
              b.enabled ? 'Enabled' : 'Disabled',
            ]),
            'No badges configured for this experience.'
          );
        }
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
        if (remoteSyncEnabled || draft.security.localSecrets !== undefined) {
          if (!draft.security.localSecrets) {
            draft.security.localSecrets = [];
          }
          const secrets = draft.security.localSecrets;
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
          const thead = currentDoc().createElement('thead');
          const hr = currentDoc().createElement('tr');
          hr.appendChild(el('th', undefined, 'Name'));
          hr.appendChild(el('th', undefined, 'Domain'));
          hr.appendChild(el('th', undefined, 'Value'));
          hr.appendChild(el('th', undefined, ''));
          thead.appendChild(hr);
          table.appendChild(thead);
          const tbody = currentDoc().createElement('tbody');
          if (secrets.length === 0) {
            const emptyTr = currentDoc().createElement('tr');
            const emptyTd = el(
              'td',
              'st-gs-meta',
              secretsLoading ? 'Loading local secrets...' : 'No local secrets configured.'
            );
            emptyTd.colSpan = 4;
            emptyTr.appendChild(emptyTd);
            tbody.appendChild(emptyTr);
          } else {
            secrets.forEach((item, idx) => {
              const tr = currentDoc().createElement('tr');
              tr.appendChild(el('td', undefined, item.name));
              tr.appendChild(el('td', undefined, item.domain));
              tr.appendChild(el('td', undefined, item.hasValue ? 'hidden' : ''));
              const actTd = currentDoc().createElement('td');
              const rmBtn = el('button', 'st-gs-btn st-gs-btn-sm', 'Remove');
              rmBtn.type = 'button';
              rmBtn.setAttribute('aria-label', `Remove secret ${item.name}`);
              rmBtn.addEventListener('click', () => {
                secrets.splice(idx, 1);
                emitChange(true);
              });
              actTd.appendChild(rmBtn);
              tr.appendChild(actTd);
              tbody.appendChild(tr);
            });
          }
          table.appendChild(tbody);
          sec.appendChild(table);

          const addSecretRow = el('div', 'st-gs-secret-add');
          const sNameInput = el('input', 'st-gs-input');
          sNameInput.type = 'text';
          sNameInput.placeholder = 'Secret name';
          sNameInput.setAttribute('aria-label', 'Local secret name');
          const sDomainInput = el('input', 'st-gs-input');
          sDomainInput.type = 'text';
          sDomainInput.placeholder = 'Domain (e.g. *.example.com)';
          sDomainInput.setAttribute('aria-label', 'Local secret domain');
          const sValueInput = el('input', 'st-gs-input');
          sValueInput.type = 'password';
          sValueInput.placeholder = 'Secret value';
          sValueInput.setAttribute('aria-label', 'Local secret value');
          const addSecret = (): void => {
            const name = sNameInput.value.trim();
            const domain = sDomainInput.value.trim() || '*';
            if (!name) return;
            const hasVal = sValueInput.value.length > 0 || true;
            const existing = secrets.find((s) => s.name === name);
            if (existing) {
              existing.domain = domain;
              existing.hasValue = hasVal;
            } else {
              secrets.push({ name, domain, hasValue: hasVal });
            }
            emitChange(true);
          };
          const addSecretBtn = el('button', 'st-gs-btn', 'Add');
          addSecretBtn.type = 'button';
          addSecretBtn.addEventListener('click', addSecret);
          const onSecretKeyDown = (ev: KeyboardEvent): void => {
            if (isImeComposing(ev)) return;
            if (ev.key === 'Enter') {
              ev.preventDefault();
              addSecret();
            }
          };
          sNameInput.addEventListener('keydown', onSecretKeyDown);
          sDomainInput.addEventListener('keydown', onSecretKeyDown);
          sValueInput.addEventListener('keydown', onSecretKeyDown);
          addSecretRow.appendChild(sNameInput);
          addSecretRow.appendChild(sDomainInput);
          addSecretRow.appendChild(sValueInput);
          addSecretRow.appendChild(addSecretBtn);
          sec.appendChild(addSecretRow);

          content.appendChild(sec);
        }
        if (remoteSyncEnabled || draft.security.datastores !== undefined) {
          const dsSec = el('div', 'st-gs-section');
          dsSec.style.marginTop = '14px';
          dsSec.appendChild(el('h3', 'st-gs-section-title', 'Standard DataStores'));
          const dsList = draft.security.datastores ?? [];
          if (datastoresLoading && dsList.length === 0) {
            dsSec.appendChild(el('p', 'st-gs-desc', 'Loading standard datastores...'));
          } else if (dsList.length === 0) {
            dsSec.appendChild(el('p', 'st-gs-desc', 'No standard DataStores found for this experience.'));
          } else {
            const dsTable = el('table', 'st-gs-table');
            const dsHead = currentDoc().createElement('thead');
            const dsHr = currentDoc().createElement('tr');
            dsHr.appendChild(el('th', undefined, 'Name'));
            dsHr.appendChild(el('th', undefined, 'Created'));
            dsHead.appendChild(dsHr);
            dsTable.appendChild(dsHead);
            const dsBody = currentDoc().createElement('tbody');
            for (const ds of dsList) {
              const tr = currentDoc().createElement('tr');
              tr.appendChild(el('td', undefined, ds.name));
              tr.appendChild(el('td', undefined, ds.createdTime ?? '-'));
              dsBody.appendChild(tr);
            }
            dsTable.appendChild(dsBody);
            dsSec.appendChild(dsTable);
          }
          content.appendChild(dsSec);
        }
        break;
      }

      case 'places': {
        const headerActions = el('div', 'st-gs-section');
        const addBtn = el('button', 'st-gs-btn', 'Add New');
        addBtn.type = 'button';
        if (callbacks.onAddPlace) {
          addBtn.addEventListener('click', () => callbacks.onAddPlace?.());
        } else {
          addBtn.disabled = true;
          addBtn.title = 'Available when connected to a published experience';
        }
        headerActions.appendChild(addBtn);
        content.appendChild(headerActions);

        const table = el('table', 'st-gs-table');
        const thead = currentDoc().createElement('thead');
        const hr = currentDoc().createElement('tr');
        hr.appendChild(el('th', undefined, 'Name'));
        hr.appendChild(el('th', undefined, 'Place ID'));
        hr.appendChild(el('th', undefined, 'Max Players'));
        hr.appendChild(el('th', undefined, 'Role'));
        thead.appendChild(hr);
        table.appendChild(thead);
        const tbody = currentDoc().createElement('tbody');
        if (draft.places.length === 0) {
          const emptyRow = currentDoc().createElement('tr');
          const emptyCell = el(
            'td',
            'st-gs-meta',
            placesLoading ? 'Loading places...' : 'No places configured.'
          );
          emptyCell.colSpan = 4;
          emptyRow.appendChild(emptyCell);
          tbody.appendChild(emptyRow);
        } else {
          for (const place of draft.places) {
            const tr = currentDoc().createElement('tr');
            tr.appendChild(el('td', undefined, place.name));
            tr.appendChild(el('td', undefined, place.id));
            const maxTd = currentDoc().createElement('td');
            const initialMax =
              Number.isFinite(place.maxPlayers) && (place.maxPlayers as number) >= 1
                ? Math.min(700, Math.round(place.maxPlayers as number))
                : 50;
            place.maxPlayers = initialMax;
            const maxInput = createNumberInput(initialMax, 1, 700, 1, (v) => {
              place.maxPlayers = Math.round(v);
              emitChange(false);
            });
            maxInput.style.width = '76px';
            maxInput.setAttribute('aria-label', `Max players for ${place.name}`);
            maxTd.appendChild(maxInput);
            tr.appendChild(maxTd);
            tr.appendChild(el('td', undefined, place.isStartPlace ? 'Start Place' : 'Place'));
            tbody.appendChild(tr);
          }
        }
        table.appendChild(tbody);
        content.appendChild(table);
        break;
      }

      case 'localization': {
        const localeSelect = el('select', 'st-gs-select');
        const normalizedLocale = (draft.localization.sourceLocale || 'en-us')
          .trim()
          .toLowerCase()
          .replace(/_/g, '-');
        const matchedLocale = LOCALE_OPTIONS.find((o) => o.code === normalizedLocale);
        if (matchedLocale) {
          draft.localization.sourceLocale = matchedLocale.code;
        } else if (draft.localization.sourceLocale) {
          const customOpt = currentDoc().createElement('option');
          customOpt.value = draft.localization.sourceLocale;
          customOpt.textContent = draft.localization.sourceLocale;
          customOpt.selected = true;
          localeSelect.appendChild(customOpt);
        }
        for (const loc of LOCALE_OPTIONS) {
          const opt = currentDoc().createElement('option');
          opt.value = loc.code;
          opt.textContent = loc.label;
          if (loc.code === draft.localization.sourceLocale) opt.selected = true;
          localeSelect.appendChild(opt);
        }
        localeSelect.addEventListener('change', () => {
          draft.localization.sourceLocale = localeSelect.value;
          emitChange(false);
        });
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
          const radio = currentDoc().createElement('input');
          radio.type = 'radio';
          radio.name = 'st-gs-avatar-type';
          radio.value = opt.id;
          radio.checked = draft.avatar.avatarType === opt.id;
          radio.setAttribute('data-focus-key', `avatar-type:${opt.id}`);
          radio.addEventListener('change', () => {
            if (!radio.checked) return;
            draft.avatar.avatarType = opt.id;
            emitChange(true);
          });
          label.appendChild(radio);
          label.appendChild(currentDoc().createTextNode(opt.label));
          typeGroup.appendChild(label);
        }
        content.appendChild(createFormRow('Avatar Type', typeGroup));

        const isR6 = draft.avatar.avatarType === 'R6';
        const animGroup = el('div', isR6 ? 'st-gs-radio-group st-gs-is-disabled' : 'st-gs-radio-group');
        const animOpts: { id: AvatarAnimationMode; label: string }[] = [
          { id: 'Standard', label: 'Standard' },
          { id: 'PlayerChoice', label: 'Player Choice' },
        ];
        for (const opt of animOpts) {
          const label = el('label', 'st-gs-radio-label');
          const radio = currentDoc().createElement('input');
          radio.type = 'radio';
          radio.name = 'st-gs-avatar-anim';
          radio.value = opt.id;
          radio.disabled = isR6;
          radio.checked = draft.avatar.animation === opt.id;
          radio.addEventListener('change', () => {
            if (!radio.checked) return;
            draft.avatar.animation = opt.id;
            emitChange(false);
          });
          label.appendChild(radio);
          label.appendChild(currentDoc().createTextNode(opt.label));
          animGroup.appendChild(label);
        }
        content.appendChild(
          createFormRow(
            'Animation',
            animGroup,
            isR6 ? 'Custom R15 animation packs only apply to R15 and Player Choice avatars.' : undefined
          )
        );

        const collisionGroup = el(
          'div',
          isR6 ? 'st-gs-radio-group st-gs-is-disabled' : 'st-gs-radio-group'
        );
        const collisionOpts: { id: AvatarCollisionMode; label: string }[] = [
          { id: 'OuterBox', label: 'Outer Box' },
          { id: 'InnerBox', label: 'Inner Box' },
        ];
        for (const opt of collisionOpts) {
          const label = el('label', 'st-gs-radio-label');
          const radio = currentDoc().createElement('input');
          radio.type = 'radio';
          radio.name = 'st-gs-avatar-collision';
          radio.value = opt.id;
          radio.disabled = isR6;
          radio.checked = draft.avatar.collision === opt.id;
          radio.addEventListener('change', () => {
            if (!radio.checked) return;
            draft.avatar.collision = opt.id;
            emitChange(false);
          });
          label.appendChild(radio);
          label.appendChild(currentDoc().createTextNode(opt.label));
          collisionGroup.appendChild(label);
        }
        content.appendChild(
          createFormRow(
            'Collision',
            collisionGroup,
            isR6 ? 'Inner Box / Outer Box collision modes only apply to R15 and Player Choice avatars.' : undefined
          )
        );

        if (draft.avatar.clothing !== undefined) {
          const clothingGroup = el('div', 'st-gs-radio-group');
          const clothingOpts: { id: AvatarClothingMode; label: string }[] = [
            { id: 'Default', label: 'Default' },
            { id: 'PlayerChoice', label: 'Player Choice' },
          ];
          for (const opt of clothingOpts) {
            const label = el('label', 'st-gs-radio-label');
            const radio = currentDoc().createElement('input');
            radio.type = 'radio';
            radio.name = 'st-gs-avatar-clothing';
            radio.value = opt.id;
            radio.checked = draft.avatar.clothing === opt.id;
            radio.addEventListener('change', () => {
              if (!radio.checked) return;
              draft.avatar.clothing = opt.id;
              emitChange(false);
            });
            label.appendChild(radio);
            label.appendChild(currentDoc().createTextNode(opt.label));
            clothingGroup.appendChild(label);
          }
          content.appendChild(createFormRow('Clothing', clothingGroup));
        }

        if (draft.avatar.bodyParts !== undefined) {
          const bodyPartsGroup = el('div', 'st-gs-radio-group');
          const bodyPartOpts: { id: AvatarBodyPartsMode; label: string }[] = [
            { id: 'Standard', label: 'Standard' },
            { id: 'PlayerChoice', label: 'Player Choice' },
          ];
          for (const opt of bodyPartOpts) {
            const label = el('label', 'st-gs-radio-label');
            const radio = currentDoc().createElement('input');
            radio.type = 'radio';
            radio.name = 'st-gs-avatar-bodyparts';
            radio.value = opt.id;
            radio.checked = draft.avatar.bodyParts === opt.id;
            radio.addEventListener('change', () => {
              if (!radio.checked) return;
              draft.avatar.bodyParts = opt.id;
              emitChange(false);
            });
            label.appendChild(radio);
            label.appendChild(currentDoc().createTextNode(opt.label));
            bodyPartsGroup.appendChild(label);
          }
          content.appendChild(createFormRow('Body Parts', bodyPartsGroup));
        }

        const presetBar = el('div', 'st-gs-preset-group');
        const avatarPresetBtns: { id: AvatarScalePresetId; btn: HTMLButtonElement }[] = [];
        for (const p of AVATAR_SCALE_PRESETS) {
          const isSelected = !isR6 && draft.avatar.preset === p.id;
          const btn = el(
            'button',
            isSelected ? 'st-gs-btn is-selected' : 'st-gs-btn',
            p.label
          );
          btn.type = 'button';
          btn.disabled = isR6;
          btn.setAttribute('aria-pressed', isSelected ? 'true' : 'false');
          btn.setAttribute('data-focus-key', `avatar-preset:${p.id}`);
          btn.addEventListener('click', () => {
            draft.avatar.preset = p.id;
            draft.avatar.scale = { ...p.values };
            emitChange(true);
          });
          avatarPresetBtns.push({ id: p.id, btn });
          presetBar.appendChild(btn);
        }
        content.appendChild(
          createFormRow(
            'Presets',
            presetBar,
            isR6 ? 'Avatar scaling presets only apply to R15 and Player Choice avatars.' : undefined
          )
        );

        const scaleWrap = el('div', isR6 ? 'st-gs-section st-gs-is-disabled' : 'st-gs-section');
        scaleWrap.appendChild(el('h3', 'st-gs-section-title', 'Scale'));
        for (const slider of AVATAR_SCALE_SLIDERS) {
          const sRow = el('div', 'st-gs-slider-row');
          sRow.appendChild(el('span', undefined, slider.label));
          const range = el('input', 'st-gs-slider');
          range.type = 'range';
          range.min = String(slider.min);
          range.max = String(slider.max);
          range.step = '1';
          range.disabled = isR6;
          range.setAttribute('aria-label', slider.label);
          const currentVal = normalizeAvatarScaleValue(draft.avatar.scale[slider.key], slider);
          draft.avatar.scale[slider.key] = currentVal;
          range.value = String(currentVal);
          const valOut = el(
            'span',
            'st-gs-slider-val',
            `${currentVal}% (${(currentVal / 100).toFixed(2)}x)`
          );
          valOut.style.minWidth = '86px';
          sRow.style.gridTemplateColumns = '120px minmax(0, 1fr) 88px';
          range.addEventListener('input', () => {
            const v = Number(range.value);
            draft.avatar.scale[slider.key] = v;
            const matched = detectAvatarScalePreset(draft.avatar.scale);
            draft.avatar.preset = matched;
            for (const entry of avatarPresetBtns) {
              const active = entry.id === matched;
              entry.btn.classList.toggle('is-selected', active);
              entry.btn.setAttribute('aria-pressed', active ? 'true' : 'false');
            }
            valOut.textContent = `${v}% (${(v / 100).toFixed(2)}x)`;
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
        const worldPresetBtns: { id: WorldPresetId; btn: HTMLButtonElement }[] = [];
        const syncWorldPresetSelection = (): void => {
          const matched = detectWorldPreset(draft.world);
          draft.world.preset = matched;
          for (const entry of worldPresetBtns) {
            const active = entry.id === matched;
            entry.btn.classList.toggle('is-selected', active);
            entry.btn.setAttribute('aria-pressed', active ? 'true' : 'false');
          }
        };
        for (const preset of WORLD_PRESETS) {
          const isSelected = draft.world.preset === preset.id;
          const btn = el(
            'button',
            isSelected ? 'st-gs-btn is-selected' : 'st-gs-btn',
            preset.label
          );
          btn.type = 'button';
          btn.title = preset.tooltip;
          btn.setAttribute('aria-pressed', isSelected ? 'true' : 'false');
          btn.setAttribute('data-focus-key', `world-preset:${preset.id}`);
          btn.addEventListener('click', () => {
            draft.world.preset = preset.id;
            draft.world.gravity = preset.gravity;
            draft.world.jumpHeight = preset.jumpHeight;
            draft.world.jumpPower = preset.jumpPower;
            draft.world.walkSpeed = preset.walkSpeed;
            draft.world.maxSlopeAngle = preset.maxSlopeAngle;
            callbacks.onApplyWorldPreset?.(preset);
            callbacks.onSyncWorldProperties?.(toWorkspaceStarterPlayerProps(draft.world));
            emitChange(true);
          });
          worldPresetBtns.push({ id: preset.id, btn });
          presetBar.appendChild(btn);
        }
        content.appendChild(createFormRow('Presets', presetBar));

        const wrapUnit = (input: HTMLInputElement, unit: string): HTMLDivElement => {
          const wrap = el('div', 'st-gs-unit-row');
          const unitSpan = el('span', 'st-gs-meta', unit);
          wrap.appendChild(input);
          wrap.appendChild(unitSpan);
          return wrap;
        };

        const gravityUnitWrap = wrapUnit(
          createNumberInput(draft.world.gravity, 0, 1000, 0.1, (v) => {
            draft.world.gravity = v;
            const gSpan = gravityUnitWrap.querySelector<HTMLElement>('.st-gs-meta');
            if (gSpan) gSpan.textContent = `studs/s^2 (${studsToMeters(v).toFixed(2)} m/s^2)`;
            updateJumpEquiv();
            syncWorldPresetSelection();
            callbacks.onSyncWorldProperties?.(toWorkspaceStarterPlayerProps(draft.world));
            emitChange(false);
          }),
          `studs/s^2 (${studsToMeters(draft.world.gravity).toFixed(2)} m/s^2)`
        );

        const jumpEquivNote = el('p', 'st-gs-desc');
        const updateJumpEquiv = (): void => {
          if (draft.world.gravity <= 0) {
            jumpEquivNote.textContent = 'Zero gravity: jump arc is unbounded.';
            return;
          }
          if (draft.world.useJumpPower) {
            const h = computeJumpHeightFromPower(draft.world.jumpPower, draft.world.gravity);
            jumpEquivNote.textContent = `Equivalent Jump Height: ${h.toFixed(2)} studs (${studsToMeters(h).toFixed(2)} m)`;
          } else {
            const p = computeJumpPowerFromHeight(draft.world.jumpHeight, draft.world.gravity);
            jumpEquivNote.textContent = `Equivalent Jump Power: ${p.toFixed(2)} studs/s (${studsToMeters(p).toFixed(2)} m/s)`;
          }
        };
        updateJumpEquiv();

        content.appendChild(createFormRow('Workspace Gravity:', gravityUnitWrap));

        content.appendChild(
          createToggleRow(
            'Use Jump Power',
            'Switch between Jump Height (studs) and legacy Jump Power.',
            draft.world.useJumpPower,
            (next) => {
              draft.world.useJumpPower = next;
              draft.world.preset = detectWorldPreset(draft.world);
              callbacks.onSyncWorldProperties?.(toWorkspaceStarterPlayerProps(draft.world));
              emitChange(true);
            }
          )
        );

        if (draft.world.useJumpPower) {
          const jpWrap = el('div');
          const jpUnitWrap = wrapUnit(
            createNumberInput(draft.world.jumpPower, 0, 1000, 0.1, (v) => {
              draft.world.jumpPower = v;
              const uSpan = jpUnitWrap.querySelector<HTMLElement>('.st-gs-meta');
              if (uSpan) uSpan.textContent = `studs/s (${studsToMeters(v).toFixed(2)} m/s)`;
              updateJumpEquiv();
              syncWorldPresetSelection();
              callbacks.onSyncWorldProperties?.(toWorkspaceStarterPlayerProps(draft.world));
              emitChange(false);
            }),
            `studs/s (${studsToMeters(draft.world.jumpPower).toFixed(2)} m/s)`
          );
          jpWrap.appendChild(jpUnitWrap);
          jpWrap.appendChild(jumpEquivNote);
          content.appendChild(createFormRow('Jump Power:', jpWrap));
        } else {
          const jhWrap = el('div');
          const jhUnitWrap = wrapUnit(
            createNumberInput(draft.world.jumpHeight, 0, 500, 0.1, (v) => {
              draft.world.jumpHeight = v;
              const uSpan = jhUnitWrap.querySelector<HTMLElement>('.st-gs-meta');
              if (uSpan) uSpan.textContent = `studs (${studsToMeters(v).toFixed(2)} m)`;
              updateJumpEquiv();
              syncWorldPresetSelection();
              callbacks.onSyncWorldProperties?.(toWorkspaceStarterPlayerProps(draft.world));
              emitChange(false);
            }),
            `studs (${studsToMeters(draft.world.jumpHeight).toFixed(2)} m)`
          );
          jhWrap.appendChild(jhUnitWrap);
          jhWrap.appendChild(jumpEquivNote);
          content.appendChild(createFormRow('Jump Height:', jhWrap));
        }

        const wsUnitWrap = wrapUnit(
          createNumberInput(draft.world.walkSpeed, 0, 500, 0.1, (v) => {
            draft.world.walkSpeed = v;
            const uSpan = wsUnitWrap.querySelector<HTMLElement>('.st-gs-meta');
            if (uSpan) uSpan.textContent = `studs/s (${studsToMeters(v).toFixed(2)} m/s)`;
            syncWorldPresetSelection();
            callbacks.onSyncWorldProperties?.(toWorkspaceStarterPlayerProps(draft.world));
            emitChange(false);
          }),
          `studs/s (${studsToMeters(draft.world.walkSpeed).toFixed(2)} m/s)`
        );
        content.appendChild(createFormRow('Walk Speed:', wsUnitWrap));

        content.appendChild(
          createFormRow(
            'Max Slope Angle:',
            wrapUnit(
              createNumberInput(draft.world.maxSlopeAngle, 0, 89, 1, (v) => {
                draft.world.maxSlopeAngle = v;
                syncWorldPresetSelection();
                callbacks.onSyncWorldProperties?.(toWorkspaceStarterPlayerProps(draft.world));
                emitChange(false);
              }),
              'degrees'
            )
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
              if (!next) {
                draft.other.draftsMode = false;
              }
              emitChange(true);
            }
          )
        );
        content.appendChild(
          createToggleRow(
            'Enable Drafts Mode',
            draft.other.collaborativeEditing
              ? 'Keep script edits as local drafts until explicitly committed.'
              : 'Requires Collaborative Editing to be enabled.',
            draft.other.collaborativeEditing && draft.other.draftsMode,
            (next) => {
              draft.other.draftsMode = next;
              emitChange(true);
            },
            !draft.other.collaborativeEditing
          )
        );

        const serverActions = el('div', 'st-gs-preset-group');
        serverActions.style.marginTop = '14px';
        const restartBtn = el('button', 'st-gs-btn', 'Restart Servers');
        restartBtn.type = 'button';
        if (callbacks.onRestartServers) {
          restartBtn.addEventListener('click', () => callbacks.onRestartServers?.());
        } else {
          restartBtn.disabled = true;
          restartBtn.title = 'Requires a published experience with active servers';
        }
        const shutdownBtn = el('button', 'st-gs-btn', 'Shutdown All Servers');
        shutdownBtn.type = 'button';
        if (callbacks.onShutdownServers) {
          shutdownBtn.addEventListener('click', () => callbacks.onShutdownServers?.());
        } else {
          shutdownBtn.disabled = true;
          shutdownBtn.title = 'Requires a published experience with active servers';
        }
        serverActions.appendChild(restartBtn);
        serverActions.appendChild(shutdownBtn);
        content.appendChild(serverActions);
        break;
      }
    }
  };

  let lastRenderedCategory: GameSettingsCategoryId = draft.activeCategory;
  const ownerDoc = container.ownerDocument ?? (typeof document !== 'undefined' ? document : null);

  const render = (): void => {
    const prevDoc = activeRenderDoc;
    activeRenderDoc = ownerDoc;
    try {
    const prevContent = container.querySelector<HTMLElement>('.st-gs-content');
    const prevScrollTop =
      prevContent && lastRenderedCategory === draft.activeCategory ? prevContent.scrollTop : 0;
    const activeEl =
      ownerDoc &&
      ownerDoc.activeElement &&
      typeof (ownerDoc.activeElement as HTMLElement).getAttribute === 'function' &&
      container.contains(ownerDoc.activeElement)
        ? (ownerDoc.activeElement as HTMLElement)
        : null;
    const prevFocusKey = activeEl?.getAttribute('data-focus-key') ?? null;

    lastRenderedCategory = draft.activeCategory;
    container.replaceChildren();
    const handleSave = (): void => {
      if (!canManageUniverse) return;
      const err = validateGameSettings();
      if (err) {
        draft.validationError = err;
        syncValidationUi();
        return;
      }
      draft.validationError = null;
      draft.isDirty = false;
      syncValidationUi();
      syncDirtyUi();
      const snapshot = cloneGameSettingsState(draft);
      savedSnapshot = cloneGameSettingsState(snapshot);
      callbacks.onSyncWorldProperties?.(toWorkspaceStarterPlayerProps(snapshot.world));
      if (remoteSyncEnabled) {
        void saveUniverseGameSettings(remoteUniverseId, snapshot, apiOpts).then((ok) => {
          if (disposed || ok) return;
          const msg = 'Failed to sync settings to Roblox API.';
          draft.validationError = msg;
          syncValidationUi();
          callbacks.onSaveError?.(msg);
        });
      }
      callbacks.onSave?.(snapshot);
    };

    const root = el('div', 'st-gs-dialog');
    root.setAttribute('role', 'dialog');
    root.setAttribute('aria-label', draft.title ?? 'Game Settings');
    root.addEventListener('contextmenu', (ev) => {
      if (isEditableTextTarget(ev.target)) return;
      ev.preventDefault();
    });
    root.addEventListener('keydown', (ev) => {
      if (isImeComposing(ev)) return;
      if ((ev.ctrlKey || ev.metaKey) && !ev.altKey && ev.key?.toLowerCase() === 's') {
        ev.preventDefault();
        ev.stopPropagation();
        handleSave();
      }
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

    const selectCategory = (catId: GameSettingsCategoryId, focusNav: boolean): void => {
      draft.activeCategory = catId;
      if (catId === 'monetization') {
        ensureMonetizationCatalog();
      } else if (catId === 'security') {
        ensureDataStores();
        ensureSecrets();
      } else if (catId === 'places') {
        ensurePlaces();
      }
      callbacks.onSelectCategory?.(catId);
      render();
      if (focusNav) {
        const activeBtn = container.querySelector<HTMLButtonElement>(
          `.st-gs-nav-btn[data-category="${catId}"]`
        );
        activeBtn?.focus();
      }
    };

    GAME_SETTINGS_CATEGORIES.forEach((item, idx) => {
      const isActive = item.id === draft.activeCategory;
      const btn = el(
        'button',
        isActive ? 'st-gs-nav-btn is-active' : 'st-gs-nav-btn',
        item.label
      );
      btn.type = 'button';
      btn.setAttribute('data-category', item.id);
      if (isActive) btn.setAttribute('aria-current', 'page');
      btn.addEventListener('click', () => selectCategory(item.id, false));
      btn.addEventListener('keydown', (ev) => {
        if (isImeComposing(ev)) return;
        let nextIdx = -1;
        if (ev.key === 'ArrowDown') {
          nextIdx = (idx + 1) % GAME_SETTINGS_CATEGORIES.length;
        } else if (ev.key === 'ArrowUp') {
          nextIdx = (idx - 1 + GAME_SETTINGS_CATEGORIES.length) % GAME_SETTINGS_CATEGORIES.length;
        } else if (ev.key === 'Home') {
          nextIdx = 0;
        } else if (ev.key === 'End') {
          nextIdx = GAME_SETTINGS_CATEGORIES.length - 1;
        }
        if (nextIdx >= 0) {
          ev.preventDefault();
          selectCategory(GAME_SETTINGS_CATEGORIES[nextIdx].id, true);
        }
      });
      nav.appendChild(btn);
    });

    const content = el('div', 'st-gs-content');
    renderCategoryContent(content);
    if (!canManageUniverse) {
      const controls = content.querySelectorAll<
        HTMLInputElement | HTMLTextAreaElement | HTMLSelectElement | HTMLButtonElement
      >('input, textarea, select, button');
      for (const ctrl of controls) {
        ctrl.disabled = true;
      }
    }

    body.appendChild(nav);
    body.appendChild(content);
    root.appendChild(body);

    const footer = el('div', 'st-gs-footer');
    const dirtyBadge = el('span', 'st-gs-dirty-badge', draft.isDirty ? 'Unsaved changes' : '');
    dirtyBadge.hidden = !draft.isDirty;
    dirtyBadgeRef = dirtyBadge;
    footer.appendChild(dirtyBadge);
    const actions = el('div', 'st-gs-footer-actions');

    const cancelBtn = el('button', 'st-gs-btn', 'Cancel');
    cancelBtn.type = 'button';
    cancelBtn.addEventListener('click', () => callbacks.onCancel?.());

    const revertBtn = el('button', 'st-gs-btn', 'Revert');
    revertBtn.type = 'button';
    revertBtn.disabled = !draft.isDirty;
    revertBtn.title = 'Discard unsaved edits and restore saved values';
    revertBtnRef = revertBtn;
    revertBtn.addEventListener('click', () => {
      if (!draft.isDirty) return;
      const keepCat = draft.activeCategory;
      const restored = cloneGameSettingsState(savedSnapshot);
      restored.activeCategory = keepCat;
      restored.isDirty = false;
      restored.validationError = null;
      Object.assign(draft, restored);
      callbacks.onSyncWorldProperties?.(toWorkspaceStarterPlayerProps(draft.world));
      callbacks.onChange?.(cloneGameSettingsState(draft));
      render();
    });

    const saveBtn = el('button', 'st-gs-btn st-gs-btn-primary', 'Save');
    saveBtn.type = 'button';
    saveBtn.disabled = !canManageUniverse || Boolean(draft.validationError);
    saveBtnRef = saveBtn;
    saveBtn.addEventListener('click', handleSave);

    actions.appendChild(revertBtn);
    actions.appendChild(cancelBtn);
    actions.appendChild(saveBtn);
    footer.appendChild(actions);
    root.appendChild(footer);

    container.appendChild(root);
    if (prevScrollTop > 0) {
      content.scrollTop = prevScrollTop;
    }
    if (prevFocusKey) {
      const nextFocus = container.querySelector<HTMLElement>(
        `[data-focus-key="${escapeAttrSelector(prevFocusKey)}"]`
      );
      nextFocus?.focus();
    }
    } finally {
      activeRenderDoc = prevDoc;
    }
  };

  const ensureMonetizationCatalog = (): void => {
    if (!remoteSyncEnabled || monetizationCatalogLoaded || monetizationCatalogLoading) return;
    monetizationCatalogLoading = true;
    void fetchUniverseMonetizationCatalog(remoteUniverseId, apiOpts).then((catalog) => {
      monetizationCatalogLoading = false;
      monetizationCatalogLoaded = true;
      if (disposed) return;
      draft.monetization.passes = catalog.gamePasses;
      draft.monetization.developerProducts = catalog.developerProducts;
      draft.monetization.privateServers = catalog.privateServers;
      draft.monetization.badges = catalog.badges ?? [];
      draft.monetization.freeBadgesQuota = catalog.freeBadgesQuota ?? null;
      if (draft.activeCategory === 'monetization') {
        render();
      }
    });
  };

  const ensureDataStores = (): void => {
    if (!remoteSyncEnabled || datastoresLoaded || datastoresLoading) return;
    datastoresLoading = true;
    void fetchUniverseDataStores(remoteUniverseId, apiOpts).then((list) => {
      datastoresLoading = false;
      datastoresLoaded = true;
      if (disposed) return;
      draft.security.datastores = list;
      if (draft.activeCategory === 'security') {
        render();
      }
    });
  };

  const ensureSecrets = (): void => {
    if (!remoteSyncEnabled || secretsLoaded || secretsLoading) return;
    secretsLoading = true;
    void fetchUniverseSecrets(remoteUniverseId, apiOpts).then((remoteSecrets) => {
      secretsLoading = false;
      secretsLoaded = true;
      if (disposed) return;
      if (remoteSecrets.length > 0) {
        const merged = [...(draft.security.localSecrets ?? [])];
        for (const rs of remoteSecrets) {
          if (!merged.some((s) => s.name === rs.name)) {
            merged.push(rs);
          }
        }
        draft.security.localSecrets = merged;
      }
      if (draft.activeCategory === 'security') {
        render();
      }
    });
  };

  const ensurePlaces = (): void => {
    if (!remoteSyncEnabled || placesLoaded || placesLoading) return;
    placesLoading = true;
    void fetchUniversePlaces(remoteUniverseId, apiOpts).then((remotePlaces) => {
      placesLoading = false;
      placesLoaded = true;
      if (disposed) return;
      if (remotePlaces.length > 0) {
        const merged = [...draft.places];
        for (const rp of remotePlaces) {
          if (!merged.some((p) => p.id === rp.id)) {
            merged.push({
              ...rp,
              maxPlayers:
                rp.maxPlayers ??
                (rp.isStartPlace && remoteStartMaxPlayers !== null
                  ? remoteStartMaxPlayers
                  : undefined),
            });
          }
        }
        draft.places = merged;
      }
      if (draft.activeCategory === 'places') {
        render();
      }
    });
  };

  if (remoteSyncEnabled) {
    void fetchUniverseGameSettings(remoteUniverseId, apiOpts).then((remote) => {
      if (disposed || !remote) return;
      if (remote.canManage !== undefined) {
        canManageUniverse = remote.canManage;
      }
      if (draft.isDirty) {
        syncValidationUi();
        return;
      }
      if (remote.name !== undefined) draft.basicInfo.name = remote.name;
      if (remote.description !== undefined) draft.basicInfo.description = remote.description;
      if (remote.genre !== undefined) draft.basicInfo.genre = remote.genre;
      if (remote.playableDevices) draft.basicInfo.playableDevices = remote.playableDevices;
      if (remote.playability !== undefined) draft.permissions.playability = remote.playability;
      if (remote.avatarType !== undefined) draft.avatar.avatarType = remote.avatarType;
      if (remote.paidAccessEnabled !== undefined) {
        draft.monetization.paidAccessEnabled = remote.paidAccessEnabled;
      }
      if (remote.privateServersEnabled !== undefined) {
        draft.monetization.privateServersEnabled = remote.privateServersEnabled;
      }
      if (remote.enableStudioAccessToApiServices !== undefined) {
        draft.security.enableStudioAccessToApiServices = remote.enableStudioAccessToApiServices;
      }
      if (remote.allowCopying !== undefined) draft.other.allowCopying = remote.allowCopying;
      if (remote.collaborativeEditing !== undefined) {
        draft.other.collaborativeEditing = remote.collaborativeEditing;
      }
      if (remote.collaboratorEntries) {
        for (const entry of remote.collaboratorEntries) {
          if (entry.subjectId > 0) {
            collaboratorSubjectIds.set(entry.username.toLowerCase(), entry.subjectId);
          }
          if (entry.action) {
            collaboratorActions.set(entry.username.toLowerCase(), entry.action);
          }
        }
      }
      if (remote.collaborators && remote.collaborators.length > 0) {
        const merged = [...draft.permissions.collaborators];
        for (const name of remote.collaborators) {
          if (!merged.some((c) => c.toLowerCase() === name.toLowerCase())) {
            merged.push(name);
          }
        }
        draft.permissions.collaborators = merged;
      }
      if (remote.autoTextCapture !== undefined) {
        draft.localization.autoTextCapture = remote.autoTextCapture;
      }
      if (remote.autoTranslate !== undefined) {
        draft.localization.autoTranslate = remote.autoTranslate;
      }
      if (remote.maxPlayers !== undefined) {
        remoteStartMaxPlayers = remote.maxPlayers;
        if (draft.places.length > 0) {
          const startPlace = draft.places.find((p) => p.isStartPlace) ?? draft.places[0];
          if (startPlace) startPlace.maxPlayers = remote.maxPlayers;
        }
      }
      render();
    });
    if (draft.activeCategory === 'monetization') {
      ensureMonetizationCatalog();
    } else if (draft.activeCategory === 'security') {
      ensureDataStores();
      ensureSecrets();
    } else if (draft.activeCategory === 'places') {
      ensurePlaces();
    }
  }

  render();

  return {
    destroy: () => {
      disposed = true;
      abortController?.abort();
      saveBtnRef = null;
      revertBtnRef = null;
      errorBannerRef = null;
      dirtyBadgeRef = null;
      container.replaceChildren();
    },
  };
}

export function renderPublishPlaceAsDialog(
  container: HTMLElement,
  state: PublishPlaceAsState,
  callbacks: PublishPlaceAsCallbacks = {}
): StudioDialogHandle {
  ensureGameSettingsStyles(container.ownerDocument);
  const draft = clonePublishState(state);
  let targetFilterQuery = '';
  let targetsLoading = false;
  let disposed = false;
  const abortController =
    typeof AbortController !== 'undefined' ? new AbortController() : null;

  const hasValidSelectedTarget = (): boolean => {
    if (!draft.selectedTargetId) return false;
    return (draft.existingPlaces ?? []).some((t) => t.id === draft.selectedTargetId);
  };
  if (draft.selectedTargetId && !hasValidSelectedTarget()) {
    draft.selectedTargetId = null;
  }

  const emitChange = (rerender = false): void => {
    callbacks.onChange?.(clonePublishState(draft));
    if (rerender) render();
  };

  const validateCreate = (): string | null => {
    if (!draft.name.trim()) return 'Name cannot be empty.';
    if (draft.name.length > 50) return 'Name must be 50 characters or fewer.';
    if (draft.description.length > 1000) return 'Description must be 1000 characters or fewer.';
    if (countSelectedDevices(draft.playableDevices) === 0) {
      return 'You must select at least one playable device.';
    }
    return null;
  };

  let lastRenderedMode: PublishFlowMode = draft.mode;
  const ownerDoc = container.ownerDocument ?? (typeof document !== 'undefined' ? document : null);

  const render = (): void => {
    const prevDoc = activeRenderDoc;
    activeRenderDoc = ownerDoc;
    try {
    const prevContent = container.querySelector<HTMLElement>('.st-gs-content');
    const prevScrollTop =
      prevContent && lastRenderedMode === draft.mode ? prevContent.scrollTop : 0;
    const activeEl =
      ownerDoc &&
      ownerDoc.activeElement &&
      typeof (ownerDoc.activeElement as HTMLElement).getAttribute === 'function' &&
      container.contains(ownerDoc.activeElement)
        ? (ownerDoc.activeElement as HTMLElement)
        : null;
    const prevFocusKey = activeEl?.getAttribute('data-focus-key') ?? null;

    lastRenderedMode = draft.mode;
    container.replaceChildren();
    const handlePublishSubmit = (): void => {
      if (draft.isSubmitting) return;
      if (draft.mode === 'create') {
        const err = validateCreate();
        if (err) {
          draft.errorMessage = err;
          render();
          return;
        }
        draft.errorMessage = null;
        callbacks.onCreate?.(clonePublishState(draft));
      } else if (hasValidSelectedTarget() && draft.selectedTargetId) {
        draft.errorMessage = null;
        callbacks.onOverwrite?.(clonePublishState(draft), draft.selectedTargetId);
      }
    };

    const root = el('div', 'st-gs-dialog');
    root.setAttribute('role', 'dialog');
    root.setAttribute('aria-label', 'Publish Place As');
    root.addEventListener('contextmenu', (ev) => {
      if (isEditableTextTarget(ev.target)) return;
      ev.preventDefault();
    });
    root.addEventListener('keydown', (ev) => {
      if (isImeComposing(ev)) return;
      if ((ev.ctrlKey || ev.metaKey) && !ev.altKey && ev.key === 'Enter') {
        ev.preventDefault();
        ev.stopPropagation();
        handlePublishSubmit();
      }
    });

    const header = createDialogHeader(
      'Publish Place As',
      callbacks.iconSrc ?? '/studio-icons/file_publishas.png',
      callbacks.onClose ?? callbacks.onCancel,
    );
    root.appendChild(header);

    const content = el('div', 'st-gs-content');

    const switchMode = (nextMode: PublishFlowMode, focusTab: boolean): void => {
      draft.mode = nextMode;
      draft.errorMessage = null;
      callbacks.onModeChange?.(nextMode);
      render();
      if (focusTab) {
        const tabBtn = container.querySelector<HTMLButtonElement>(
          `.st-gs-mode-tabs [data-mode="${nextMode}"]`
        );
        tabBtn?.focus();
      }
    };

    const modeTabs = el('div', 'st-gs-mode-tabs');
    modeTabs.setAttribute('role', 'tablist');
    const createTab = el(
      'button',
      draft.mode === 'create' ? 'st-gs-btn is-selected' : 'st-gs-btn',
      'Create new experience...'
    );
    createTab.type = 'button';
    createTab.disabled = Boolean(draft.isSubmitting);
    createTab.setAttribute('role', 'tab');
    createTab.setAttribute('data-mode', 'create');
    createTab.setAttribute('aria-selected', draft.mode === 'create' ? 'true' : 'false');
    createTab.addEventListener('click', () => switchMode('create', false));
    createTab.addEventListener('keydown', (ev) => {
      if (draft.isSubmitting || isImeComposing(ev)) return;
      if (ev.key === 'ArrowRight' || ev.key === 'ArrowLeft') {
        ev.preventDefault();
        switchMode('overwrite', true);
      }
    });

    const overwriteTab = el(
      'button',
      draft.mode === 'overwrite' ? 'st-gs-btn is-selected' : 'st-gs-btn',
      'Update existing experience...'
    );
    overwriteTab.type = 'button';
    overwriteTab.disabled = Boolean(draft.isSubmitting);
    overwriteTab.setAttribute('role', 'tab');
    overwriteTab.setAttribute('data-mode', 'overwrite');
    overwriteTab.setAttribute('aria-selected', draft.mode === 'overwrite' ? 'true' : 'false');
    overwriteTab.addEventListener('click', () => switchMode('overwrite', false));
    overwriteTab.addEventListener('keydown', (ev) => {
      if (draft.isSubmitting || isImeComposing(ev)) return;
      if (ev.key === 'ArrowRight' || ev.key === 'ArrowLeft') {
        ev.preventDefault();
        switchMode('create', true);
      }
    });

    modeTabs.appendChild(createTab);
    modeTabs.appendChild(overwriteTab);
    content.appendChild(modeTabs);

    const errBanner = el('div', 'st-gs-error', draft.errorMessage ?? '');
    errBanner.setAttribute('role', 'alert');
    errBanner.setAttribute('aria-live', 'polite');
    errBanner.hidden = !draft.errorMessage;
    content.appendChild(errBanner);
    const syncPublishError = (): void => {
      if (draft.errorMessage) {
        errBanner.textContent = draft.errorMessage;
        errBanner.hidden = false;
      } else {
        errBanner.textContent = '';
        errBanner.hidden = true;
      }
    };

    if (draft.statusMessage) {
      content.appendChild(el('div', 'st-gs-warning', draft.statusMessage));
    }

    if (draft.mode === 'create') {
      const nameWrap = el('div');
      const nameInput = el('input', 'st-gs-input');
      nameInput.type = 'text';
      nameInput.maxLength = 50;
      nameInput.value = draft.name;
      if ((!draft.name.trim() || draft.name.length > 50) && draft.errorMessage) {
        nameInput.setAttribute('aria-invalid', 'true');
      }
      const nameCount = el(
        'div',
        draft.name.length > 50 ? 'st-gs-char-count is-over' : 'st-gs-char-count',
        `${draft.name.length}/50`
      );
      nameInput.addEventListener('input', () => {
        draft.name = nameInput.value;
        nameCount.textContent = `${draft.name.length}/50`;
        nameCount.classList.toggle('is-over', draft.name.length > 50);
        if (!draft.name.trim() || draft.name.length > 50) {
          nameInput.setAttribute('aria-invalid', 'true');
        } else {
          nameInput.removeAttribute('aria-invalid');
        }
        if (draft.errorMessage && !validateCreate()) {
          draft.errorMessage = null;
          syncPublishError();
        }
        emitChange(false);
      });
      nameWrap.appendChild(nameInput);
      nameWrap.appendChild(nameCount);
      content.appendChild(createFormRow('Name', nameWrap));

      const descWrap = el('div');
      const descInput = el('textarea', 'st-gs-textarea');
      descInput.maxLength = 1000;
      descInput.value = draft.description;
      if (draft.description.length > 1000) {
        descInput.setAttribute('aria-invalid', 'true');
      }
      const descCount = el(
        'div',
        draft.description.length > 1000 ? 'st-gs-char-count is-over' : 'st-gs-char-count',
        `${draft.description.length}/1000`
      );
      descInput.addEventListener('input', () => {
        draft.description = descInput.value;
        descCount.textContent = `${draft.description.length}/1000`;
        descCount.classList.toggle('is-over', draft.description.length > 1000);
        if (draft.description.length > 1000) {
          descInput.setAttribute('aria-invalid', 'true');
        } else {
          descInput.removeAttribute('aria-invalid');
        }
        if (draft.errorMessage && !validateCreate()) {
          draft.errorMessage = null;
          syncPublishError();
        }
        emitChange(false);
      });
      descWrap.appendChild(descInput);
      descWrap.appendChild(descCount);
      content.appendChild(createFormRow('Description', descWrap));

      const fallbackCreator = draft.creator.trim() || 'Me';
      if (!draft.creator.trim()) draft.creator = fallbackCreator;
      const creatorList = draft.creators.filter((c) => c && c.trim()).length > 0
        ? draft.creators
        : [fallbackCreator];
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

      const devWrap = el('div');
      const formatPubDeviceNote = (): string => {
        const notes: string[] = [];
        if (draft.playableDevices.Console) {
          notes.push('Console experiences require gamepad navigation and console content compliance.');
        }
        if (draft.playableDevices.VR) {
          notes.push('VR enabled for supported headsets.');
        }
        return notes.join(' ');
      };
      const pubDevNote = el('p', 'st-gs-desc', formatPubDeviceNote());
      pubDevNote.hidden = !pubDevNote.textContent;
      const devGrid = createDeviceCheckboxes(draft.playableDevices, (id, next) => {
        draft.playableDevices[id] = next;
        const note = formatPubDeviceNote();
        pubDevNote.textContent = note;
        pubDevNote.hidden = !note;
        if (draft.errorMessage && !validateCreate()) {
          draft.errorMessage = null;
          syncPublishError();
        }
        emitChange(false);
      });
      devWrap.appendChild(devGrid);
      devWrap.appendChild(pubDevNote);
      content.appendChild(createFormRow('Playable Devices', devWrap));

      if (draft.playability !== undefined) {
        const playabilityGroup = el('div', 'st-gs-radio-group');
        for (const mode of ['Public', 'Friends', 'Private'] as PlayabilityMode[]) {
          const label = el('label', 'st-gs-radio-label');
          const radio = currentDoc().createElement('input');
          radio.type = 'radio';
          radio.name = 'st-gs-publish-playability';
          radio.value = mode;
          radio.checked = draft.playability === mode;
          radio.addEventListener('change', () => {
            if (!radio.checked) return;
            draft.playability = mode;
            emitChange(false);
          });
          label.appendChild(radio);
          label.appendChild(currentDoc().createTextNode(mode));
          playabilityGroup.appendChild(label);
        }
        content.appendChild(createFormRow('Playability', playabilityGroup));
      }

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
        content.appendChild(
          el(
            'p',
            'st-gs-desc',
            targetsLoading
              ? 'Loading existing experiences...'
              : 'No existing experiences available.'
          )
        );
      } else {
        const filterInput = el('input', 'st-gs-input st-gs-target-filter');
        filterInput.type = 'search';
        filterInput.placeholder = 'Search existing experiences...';
        filterInput.setAttribute('aria-label', 'Search existing experiences');
        filterInput.value = targetFilterQuery;
        content.appendChild(filterInput);

        const list = el('div', 'st-gs-target-list');
        const renderTargetList = (): void => {
          list.replaceChildren();
          const q = targetFilterQuery.trim().toLowerCase();
          const filtered = q
            ? targets.filter(
                (t) =>
                  t.name.toLowerCase().includes(q) ||
                  t.creator.toLowerCase().includes(q) ||
                  t.id.toLowerCase().includes(q)
              )
            : targets;
          if (filtered.length === 0) {
            list.appendChild(
              el('p', 'st-gs-desc', `No experiences match "${targetFilterQuery.trim()}".`)
            );
            return;
          }
          filtered.forEach((t, idx) => {
            const isSelected = draft.selectedTargetId === t.id;
            const item = el(
              'button',
              isSelected ? 'st-gs-target-item is-selected' : 'st-gs-target-item'
            );
            item.type = 'button';
            item.setAttribute('aria-pressed', isSelected ? 'true' : 'false');
            item.setAttribute('data-focus-key', `target:${t.id}`);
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
            item.addEventListener('dblclick', () => {
              if (draft.isSubmitting) return;
              draft.selectedTargetId = t.id;
              draft.errorMessage = null;
              callbacks.onOverwrite?.(clonePublishState(draft), t.id);
            });
            item.addEventListener('keydown', (ev) => {
              if (isImeComposing(ev)) return;
              let nextIdx = -1;
              if (ev.key === 'ArrowDown') {
                nextIdx = (idx + 1) % filtered.length;
              } else if (ev.key === 'ArrowUp') {
                nextIdx = (idx - 1 + filtered.length) % filtered.length;
              } else if (ev.key === 'Home') {
                nextIdx = 0;
              } else if (ev.key === 'End') {
                nextIdx = filtered.length - 1;
              }
              if (nextIdx >= 0) {
                ev.preventDefault();
                const nextTarget = filtered[nextIdx];
                draft.selectedTargetId = nextTarget.id;
                emitChange(true);
                const nextBtn = container.querySelector<HTMLButtonElement>(
                  `[data-focus-key="${escapeAttrSelector(`target:${nextTarget.id}`)}"]`
                );
                nextBtn?.focus();
              }
            });
            list.appendChild(item);
          });
        };
        filterInput.addEventListener('input', () => {
          targetFilterQuery = filterInput.value;
          renderTargetList();
        });
        filterInput.addEventListener('keydown', (ev) => {
          if (isImeComposing(ev)) return;
          if (ev.key === 'Escape' && filterInput.value) {
            ev.preventDefault();
            ev.stopPropagation();
            filterInput.value = '';
            targetFilterQuery = '';
            renderTargetList();
          }
        });
        renderTargetList();
        content.appendChild(list);
        const selectedTarget = targets.find((t) => t.id === draft.selectedTargetId);
        if (selectedTarget) {
          const selNote = el(
            'p',
            'st-gs-desc',
            `Selected target: ${selectedTarget.name} (${selectedTarget.id})`
          );
          selNote.style.marginTop = '8px';
          content.appendChild(selNote);
        }
      }
    }

    root.appendChild(content);

    const footer = el('div', 'st-gs-footer');
    if (callbacks.onSaveToFile) {
      const fileBtn = el('button', 'st-gs-btn', 'Save to file...');
      fileBtn.type = 'button';
      fileBtn.disabled = Boolean(draft.isSubmitting);
      fileBtn.addEventListener('click', () => {
        if (draft.isSubmitting) return;
        callbacks.onSaveToFile?.(clonePublishState(draft));
      });
      footer.appendChild(fileBtn);
    }

    const actions = el('div', 'st-gs-footer-actions');
    const cancelBtn = el('button', 'st-gs-btn', 'Cancel');
    cancelBtn.type = 'button';
    cancelBtn.addEventListener('click', () => callbacks.onCancel?.());

    const submitLabel = draft.isSubmitting
      ? 'Publishing...'
      : draft.mode === 'create'
        ? 'Create'
        : 'Overwrite';
    const submitBtn = el('button', 'st-gs-btn st-gs-btn-primary', submitLabel);
    submitBtn.type = 'button';
    submitBtn.disabled =
      Boolean(draft.isSubmitting) ||
      (draft.mode === 'overwrite' && !hasValidSelectedTarget());
    submitBtn.addEventListener('click', handlePublishSubmit);

    actions.appendChild(cancelBtn);
    actions.appendChild(submitBtn);
    footer.appendChild(actions);
    root.appendChild(footer);

    container.appendChild(root);
    if (prevScrollTop > 0) {
      content.scrollTop = prevScrollTop;
    }
    if (prevFocusKey) {
      const nextFocus = container.querySelector<HTMLElement>(
        `[data-focus-key="${escapeAttrSelector(prevFocusKey)}"]`
      );
      nextFocus?.focus();
    }
    } finally {
      activeRenderDoc = prevDoc;
    }
  };

  if (callbacks.syncWithApi) {
    const pubApiOpts: GameSettingsApiOptions = {
      baseUrl: callbacks.apiBaseUrl,
      fetchImpl: callbacks.fetchImpl,
      signal: abortController?.signal,
    };
    targetsLoading = true;
    void fetchPublishTargets(pubApiOpts).then((remoteTargets) => {
      targetsLoading = false;
      if (disposed) return;
      if (remoteTargets.length > 0) {
        const existing = draft.existingPlaces ?? [];
        const merged = [...existing];
        for (const t of remoteTargets) {
          if (!merged.some((e) => e.id === t.id)) {
            merged.push(t);
          }
        }
        draft.existingPlaces = merged;
      }
      if (draft.mode === 'overwrite') {
        render();
      }
    });
    void fetchPublishCreators(pubApiOpts).then((groups) => {
      if (disposed || groups.length === 0) return;
      const merged = draft.creators.length > 0 ? [...draft.creators] : [draft.creator];
      for (const g of groups) {
        if (!merged.some((c) => c.toLowerCase() === g.toLowerCase())) {
          merged.push(g);
        }
      }
      draft.creators = merged;
      if (draft.mode === 'create') {
        render();
      }
    });
  }

  render();

  return {
    destroy: () => {
      disposed = true;
      abortController?.abort();
      container.replaceChildren();
    },
  };
}
