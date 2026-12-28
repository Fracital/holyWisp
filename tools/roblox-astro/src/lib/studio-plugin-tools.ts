// Faithful 1:1 Roblox Studio built-in plugin tool renderers:
//   1. AlignmentTool (AlignmentTool.rbxm)
//   2. RigGenerator (RigGenerator.rbxm)
//   3. DeviceEmulator (DeviceEmulator.rbxm)
//   4. PlayerEmulator (PlayerEmulator.rbxm)
//
// Scoped theme-aware .st-pt-* CSS is injected once into document.head.

import {
  AlignToolEngine,
  type AlignMode,
  type AlignPreviewPlane,
  type AlignReference,
  type AlignResult,
  type DraggerAxis,
  type DraggerPart,
} from './studio-dragger-qol';

export const PLUGIN_TOOLS_STYLE_ID = 'st-pt-styles';

export type AlignSpace = 'World' | 'Local';

export interface AlignmentToolContext {
  getSelectedParts?: () => DraggerPart[];
  getActivePartId?: () => number | null;
  onAlign?: (results: AlignResult[], previewPlanes: AlignPreviewPlane[]) => void;
  onPreviewChange?: (previewPlanes: AlignPreviewPlane[]) => void;
  onStatus?: (message: string, isError?: boolean) => void;
  initialMode?: AlignMode;
  initialSpace?: AlignSpace;
  initialRelativeTo?: AlignReference;
  initialAxes?: Partial<Record<DraggerAxis, boolean>>;
}

export type RigType = 'R15' | 'R6';

export type RigBodyShape =
  | 'Block Avatar'
  | 'Mesh Avatar'
  | 'Skinned Avatar'
  | 'My Avatar'
  | 'Man'
  | 'Woman'
  | 'Boy'
  | 'Girl';

export interface RigPresetDefinition {
  id: RigBodyShape;
  label: string;
  rbxmLabel: string;
  description: string;
  bodyProportion: 'classic' | 'masculine' | 'feminine' | 'youth' | 'skinned' | 'user';
  supportedRigTypes: readonly RigType[];
}

export interface RigInsertPayload {
  rigType: RigType;
  bodyShape: RigBodyShape;
  rbxmLabel: string;
  modelName: string;
  humanoidRigType: 'R15' | 'R6';
}

export interface RigGeneratorContext {
  onInsertRig?: (payload: RigInsertPayload) => void | Promise<void>;
  onClose?: () => void;
  initialRigType?: RigType;
  initialBodyShape?: RigBodyShape;
  currentUsername?: string;
}

export type DeviceOrientation = 'portrait' | 'landscape';

export interface DevicePreset {
  id: string;
  label: string;
  category: 'Phone' | 'Tablet' | 'Display' | 'Console' | 'Window';
  width: number;
  height: number;
  dpi: number;
  rotatable: boolean;
  defaultOrientation: DeviceOrientation;
  platform: 'iOS' | 'Android' | 'Desktop' | 'Console' | 'Window';
}

export interface DeviceEmulatorState {
  presetId: string;
  presetLabel: string;
  orientation: DeviceOrientation;
  width: number;
  height: number;
  dpi: number;
  scalePercent: number;
  multiTouchEnabled: boolean;
  graphicsQuality: 'Auto' | '1' | '3' | '5' | '7' | '10';
  networkLagSec: number;
}

export interface DeviceEmulatorContext {
  initialPresetId?: string;
  initialOrientation?: DeviceOrientation;
  onChange?: (state: DeviceEmulatorState) => void;
  onClose?: () => void;
}

export interface PlayerEmulatorLocaleOption {
  code: string;
  label: string;
  cloudLabel: string;
}

export interface PlayerEmulatorRegionOption {
  code: string;
  label: string;
}

export interface PlayerEmulatorPolicyState {
  ArePaidRandomItemsRestricted: boolean;
  AreAdsAllowed: boolean;
  IsPaidItemTradingAllowed: boolean;
  IsSubjectToChinaPolicies: boolean;
  IsEligibleToPurchaseSubscription: boolean;
  SocialMediaReferencesAllowed: boolean;
  IsVideoAllowed: boolean;
}

export interface PlayerEmulatorState {
  testProfileEnabled: boolean;
  locale: string;
  customLocale: string;
  pseudolocalize: boolean;
  textElongationFactor: number;
  regionCode: string;
  customPoliciesEnabled: boolean;
  policies: PlayerEmulatorPolicyState;
}

export interface PlayerEmulatorContext {
  initialState?: Partial<PlayerEmulatorState>;
  onChange?: (state: PlayerEmulatorState) => void;
  onManage?: () => void;
}

export const RIG_PRESETS: readonly RigPresetDefinition[] = Object.freeze([
  {
    id: 'Block Avatar',
    label: 'Block Avatar',
    rbxmLabel: 'Block Avatar (2012)',
    description: 'Classic blocky rig geometry.',
    bodyProportion: 'classic',
    supportedRigTypes: ['R15', 'R6'],
  },
  {
    id: 'Mesh Avatar',
    label: 'Mesh Avatar',
    rbxmLabel: 'Mesh Avatar (2016)',
    description: 'Beveled mesh body parts.',
    bodyProportion: 'classic',
    supportedRigTypes: ['R15', 'R6'],
  },
  {
    id: 'Skinned Avatar',
    label: 'Skinned Avatar',
    rbxmLabel: 'Skinned Avatar',
    description: 'Single-mesh skinned armature.',
    bodyProportion: 'skinned',
    supportedRigTypes: ['R15'],
  },
  {
    id: 'My Avatar',
    label: 'My Avatar',
    rbxmLabel: 'My Avatar',
    description: 'Uses current Studio user avatar.',
    bodyProportion: 'user',
    supportedRigTypes: ['R15', 'R6'],
  },
  {
    id: 'Man',
    label: 'Man',
    rbxmLabel: 'Masculine',
    description: 'Broad-shoulder masculine package.',
    bodyProportion: 'masculine',
    supportedRigTypes: ['R15', 'R6'],
  },
  {
    id: 'Woman',
    label: 'Woman',
    rbxmLabel: 'Feminine',
    description: 'Tapered feminine package.',
    bodyProportion: 'feminine',
    supportedRigTypes: ['R15', 'R6'],
  },
  {
    id: 'Boy',
    label: 'Boy',
    rbxmLabel: 'Block Avatar (2025)',
    description: 'Compact classic boy bundle.',
    bodyProportion: 'youth',
    supportedRigTypes: ['R15', 'R6'],
  },
  {
    id: 'Girl',
    label: 'Girl',
    rbxmLabel: 'Mannequin',
    description: 'Compact classic girl bundle.',
    bodyProportion: 'youth',
    supportedRigTypes: ['R15', 'R6'],
  },
]);

export const DEVICE_PRESETS: readonly DevicePreset[] = Object.freeze([
  {
    id: 'iphone-14-pro',
    label: 'iPhone 14 Pro',
    category: 'Phone',
    width: 393,
    height: 852,
    dpi: 460,
    rotatable: true,
    defaultOrientation: 'portrait',
    platform: 'iOS',
  },
  {
    id: 'ipad-pro',
    label: 'iPad Pro',
    category: 'Tablet',
    width: 1024,
    height: 1366,
    dpi: 264,
    rotatable: true,
    defaultOrientation: 'landscape',
    platform: 'iOS',
  },
  {
    id: 'samsung-galaxy-s23',
    label: 'Samsung Galaxy S23',
    category: 'Phone',
    width: 360,
    height: 780,
    dpi: 425,
    rotatable: true,
    defaultOrientation: 'portrait',
    platform: 'Android',
  },
  {
    id: '1080p-hd',
    label: '1080p HD',
    category: 'Display',
    width: 1920,
    height: 1080,
    dpi: 96,
    rotatable: false,
    defaultOrientation: 'landscape',
    platform: 'Desktop',
  },
  {
    id: '720p',
    label: '720p',
    category: 'Display',
    width: 1280,
    height: 720,
    dpi: 96,
    rotatable: false,
    defaultOrientation: 'landscape',
    platform: 'Desktop',
  },
  {
    id: 'xbox',
    label: 'Xbox',
    category: 'Console',
    width: 1920,
    height: 1080,
    dpi: 96,
    rotatable: false,
    defaultOrientation: 'landscape',
    platform: 'Console',
  },
  {
    id: 'fit-to-window',
    label: 'Fit to Window',
    category: 'Window',
    width: 0,
    height: 0,
    dpi: 96,
    rotatable: false,
    defaultOrientation: 'landscape',
    platform: 'Window',
  },
]);

export const PLAYER_EMULATOR_LOCALES: readonly PlayerEmulatorLocaleOption[] = Object.freeze([
  { code: 'en-us', label: 'English (en-us)', cloudLabel: 'en-us' },
  { code: 'es-es', label: 'Spanish (es-es)', cloudLabel: 'es-es' },
  { code: 'fr-fr', label: 'French (fr-fr)', cloudLabel: 'fr-fr' },
  { code: 'de-de', label: 'German (de-de)', cloudLabel: 'de-de' },
  { code: 'pt-br', label: 'Portuguese (pt-br)', cloudLabel: 'pt-br' },
  { code: 'ja-jp', label: 'Japanese (ja-jp)', cloudLabel: 'ja-jp' },
  { code: 'ko-kr', label: 'Korean (ko-kr)', cloudLabel: 'ko-kr' },
  { code: 'zh-cn', label: 'Chinese Simplified (zh-cn)', cloudLabel: 'zh-cn' },
  { code: 'zh-tw', label: 'Chinese Traditional (zh-tw)', cloudLabel: 'zh-tw' },
  { code: 'ru-ru', label: 'Russian (ru-ru)', cloudLabel: 'ru-ru' },
  { code: 'ar-001', label: 'Arabic (ar-001)', cloudLabel: 'ar-001' },
  { code: 'custom', label: '(Custom)', cloudLabel: 'custom' },
]);

export const PLAYER_EMULATOR_REGIONS: readonly PlayerEmulatorRegionOption[] = Object.freeze([
  { code: 'US', label: 'United States (US)' },
  { code: 'CA', label: 'Canada (CA)' },
  { code: 'GB', label: 'United Kingdom (GB)' },
  { code: 'DE', label: 'Germany (DE)' },
  { code: 'FR', label: 'France (FR)' },
  { code: 'BR', label: 'Brazil (BR)' },
  { code: 'JP', label: 'Japan (JP)' },
  { code: 'KR', label: 'South Korea (KR)' },
  { code: 'CN', label: 'China (CN)' },
  { code: 'NL', label: 'Netherlands (NL)' },
  { code: 'BE', label: 'Belgium (BE)' },
  { code: 'AU', label: 'Australia (AU)' },
]);

const POLICY_METADATA: readonly {
  key: keyof PlayerEmulatorPolicyState;
  label: string;
  description: string;
}[] = Object.freeze([
  {
    key: 'ArePaidRandomItemsRestricted',
    label: 'ArePaidRandomItemsRestricted',
    description: 'Restrict paid random items for regional compliance.',
  },
  {
    key: 'AreAdsAllowed',
    label: 'AreAdsAllowed',
    description: 'Allow in-experience advertising surfaces.',
  },
  {
    key: 'IsPaidItemTradingAllowed',
    label: 'IsPaidItemTradingAllowed',
    description: 'Allow trading of paid virtual items.',
  },
  {
    key: 'IsSubjectToChinaPolicies',
    label: 'IsSubjectToChinaPolicies',
    description: 'Apply China regional content and social policies.',
  },
  {
    key: 'IsEligibleToPurchaseSubscription',
    label: 'IsEligibleToPurchaseSubscription',
    description: 'Allow subscription purchase prompts.',
  },
  {
    key: 'SocialMediaReferencesAllowed',
    label: 'SocialMediaReferencesAllowed',
    description: 'Allow external social media links (YouTube, X, Discord).',
  },
  {
    key: 'IsVideoAllowed',
    label: 'IsVideoAllowed',
    description: 'Allow VideoFrame playback in the experience.',
  },
]);

const DEFAULT_POLICIES: PlayerEmulatorPolicyState = {
  ArePaidRandomItemsRestricted: false,
  AreAdsAllowed: true,
  IsPaidItemTradingAllowed: true,
  IsSubjectToChinaPolicies: false,
  IsEligibleToPurchaseSubscription: true,
  SocialMediaReferencesAllowed: true,
  IsVideoAllowed: true,
};

function getPluginToolsCss(): string {
  return `
.st-pt-root {
  --st-pt-bg: var(--st-dock-bg, #ffffff);
  --st-pt-surface: var(--st-dock-row-alt, #f5f5f5);
  --st-pt-surface-hover: var(--st-dock-row-hover, #e8f1fc);
  --st-pt-surface-sel: var(--st-dock-row-sel, #cce2ff);
  --st-pt-border: var(--st-ribbon-border, #d4d4d4);
  --st-pt-title-bg: var(--st-dock-title-bg, #e3e3e3);
  --st-pt-fg: var(--st-fg, #1f1f1f);
  --st-pt-muted: var(--st-muted, #61656b);
  --st-pt-input-bg: var(--st-input-bg, #ffffff);
  --st-pt-input-border: var(--st-input-border, #c6c6c6);
  --st-pt-accent: var(--st-collab-bg, #00a2ff);
  --st-pt-accent-hover: #008ce0;
  --st-pt-accent-fg: #ffffff;
  --st-pt-err: #c62828;
  --st-pt-err-bg: rgba(198, 40, 40, 0.1);
  --st-pt-font: var(--st-font, 'Builder Sans', 'Source Sans Pro', 'Segoe UI', Arial, sans-serif);
  --st-pt-mono: var(--st-mono, 'Builder Mono', 'Cascadia Mono', 'Consolas', monospace);

  background: var(--st-pt-bg);
  color: var(--st-pt-fg);
  font-family: var(--st-pt-font);
  font-size: 12px;
  line-height: 1.35;
  box-sizing: border-box;
}

html[data-studio-theme="dark"] .st-pt-root {
  --st-pt-bg: var(--st-dock-bg, #2e2e2e);
  --st-pt-surface: var(--st-dock-row-alt, #252525);
  --st-pt-surface-hover: var(--st-dock-row-hover, #383838);
  --st-pt-surface-sel: var(--st-dock-row-sel, #0b5a9d);
  --st-pt-border: var(--st-ribbon-border, #404040);
  --st-pt-title-bg: var(--st-dock-title-bg, #353535);
  --st-pt-fg: var(--st-fg, #e0e0e0);
  --st-pt-muted: var(--st-muted, #a0a0a0);
  --st-pt-input-bg: var(--st-input-bg, #222222);
  --st-pt-input-border: var(--st-input-border, #4c4c4c);
  --st-pt-accent: var(--st-collab-bg, #00a2ff);
  --st-pt-accent-hover: #1ab0ff;
  --st-pt-accent-fg: #ffffff;
  --st-pt-err: #ef6c6c;
  --st-pt-err-bg: rgba(239, 108, 108, 0.14);
}

.st-pt-root *,
.st-pt-root *::before,
.st-pt-root *::after {
  box-sizing: border-box;
}

/* Panel shell */
.st-pt-panel {
  display: flex;
  flex-direction: column;
  gap: 10px;
  padding: 10px 12px;
  height: 100%;
  min-height: 0;
  overflow-y: auto;
}

.st-pt-section {
  display: flex;
  flex-direction: column;
  gap: 6px;
  padding-bottom: 10px;
  border-bottom: 1px solid var(--st-pt-border);
}

.st-pt-section:last-of-type {
  border-bottom: none;
  padding-bottom: 0;
}

.st-pt-section-title {
  font-size: 11px;
  font-weight: 700;
  color: var(--st-pt-muted);
  text-transform: uppercase;
  letter-spacing: 0.03em;
}

.st-pt-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
}

.st-pt-row-wrap {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 6px;
}

.st-pt-label {
  color: var(--st-pt-fg);
  font-size: 12px;
  font-weight: 500;
}

.st-pt-muted {
  color: var(--st-pt-muted);
  font-size: 11px;
}

.st-pt-mono {
  font-family: var(--st-pt-mono);
  font-size: 11px;
}

/* Segmented controls (Mode, Align In, Rig Type) */
.st-pt-seg {
  display: grid;
  grid-auto-flow: column;
  grid-auto-columns: 1fr;
  border: 1px solid var(--st-pt-input-border);
  border-radius: 3px;
  overflow: hidden;
  background: var(--st-pt-input-bg);
}

.st-pt-seg-btn {
  appearance: none;
  border: none;
  border-right: 1px solid var(--st-pt-input-border);
  background: transparent;
  color: var(--st-pt-fg);
  font: inherit;
  font-size: 12px;
  padding: 5px 8px;
  cursor: pointer;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  gap: 5px;
  transition: background-color 0.1s ease;
}

.st-pt-seg-btn:last-child {
  border-right: none;
}

.st-pt-seg-btn:hover:not([aria-pressed="true"]) {
  background: var(--st-pt-surface-hover);
}

.st-pt-seg-btn[aria-pressed="true"] {
  background: var(--st-pt-accent);
  color: var(--st-pt-accent-fg);
  font-weight: 600;
}

/* Checkboxes & Radios */
.st-pt-check-row {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  cursor: pointer;
  user-select: none;
  font-size: 12px;
  padding: 2px 0;
}

.st-pt-check-row input {
  margin: 0;
  accent-color: var(--st-pt-accent);
  cursor: pointer;
}

.st-pt-axes-grid {
  display: grid;
  grid-template-columns: repeat(3, minmax(0, 1fr));
  gap: 6px;
  margin-top: 2px;
}

.st-pt-axis-chip {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  gap: 5px;
  padding: 4px 6px;
  border: 1px solid var(--st-pt-input-border);
  border-radius: 3px;
  background: var(--st-pt-input-bg);
  cursor: pointer;
  user-select: none;
  font-weight: 600;
}

.st-pt-axis-chip input {
  margin: 0;
  accent-color: var(--st-pt-accent);
}

.st-pt-axis-x { color: #d93838; }
.st-pt-axis-y { color: #2e9e44; }
.st-pt-axis-z { color: #2a70d6; }

html[data-studio-theme="dark"] .st-pt-axis-x { color: #ff6b6b; }
html[data-studio-theme="dark"] .st-pt-axis-y { color: #5cd673; }
html[data-studio-theme="dark"] .st-pt-axis-z { color: #5da3ff; }

/* Inputs & Selects */
.st-pt-select,
.st-pt-input {
  width: 100%;
  background: var(--st-pt-input-bg);
  color: var(--st-pt-fg);
  border: 1px solid var(--st-pt-input-border);
  border-radius: 3px;
  padding: 4px 6px;
  font: inherit;
  font-size: 12px;
  outline: none;
}

.st-pt-select:focus,
.st-pt-input:focus {
  border-color: var(--st-pt-accent);
}

.st-pt-select:disabled,
.st-pt-input:disabled {
  opacity: 0.55;
  cursor: not-allowed;
}

/* Buttons */
.st-pt-btn {
  appearance: none;
  border: 1px solid var(--st-pt-input-border);
  background: var(--st-pt-surface);
  color: var(--st-pt-fg);
  border-radius: 3px;
  padding: 5px 10px;
  font: inherit;
  font-size: 12px;
  font-weight: 600;
  cursor: pointer;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  gap: 5px;
}

.st-pt-btn:hover:not(:disabled) {
  background: var(--st-pt-surface-hover);
}

.st-pt-btn:disabled {
  opacity: 0.5;
  cursor: not-allowed;
}

.st-pt-btn-primary {
  background: var(--st-pt-accent);
  border-color: var(--st-pt-accent);
  color: var(--st-pt-accent-fg);
}

.st-pt-btn-primary:hover:not(:disabled) {
  background: var(--st-pt-accent-hover);
  border-color: var(--st-pt-accent-hover);
}

.st-pt-btn-block {
  width: 100%;
  padding: 6px 12px;
}

/* Status banner */
.st-pt-status {
  padding: 6px 8px;
  border-radius: 3px;
  background: var(--st-pt-surface);
  border: 1px solid var(--st-pt-border);
  color: var(--st-pt-muted);
  font-size: 11px;
}

.st-pt-status[data-error="true"] {
  background: var(--st-pt-err-bg);
  border-color: var(--st-pt-err);
  color: var(--st-pt-err);
}

/* Toggle switch */
.st-pt-switch {
  position: relative;
  display: inline-flex;
  align-items: center;
  cursor: pointer;
  user-select: none;
}

.st-pt-switch input {
  position: absolute;
  opacity: 0;
  width: 0;
  height: 0;
}

.st-pt-switch-track {
  width: 32px;
  height: 18px;
  border-radius: 999px;
  background: var(--st-pt-input-border);
  position: relative;
  transition: background-color 0.15s ease;
}

.st-pt-switch-track::after {
  content: '';
  position: absolute;
  top: 2px;
  left: 2px;
  width: 14px;
  height: 14px;
  border-radius: 50%;
  background: #ffffff;
  transition: transform 0.15s ease;
}

.st-pt-switch input:checked + .st-pt-switch-track {
  background: var(--st-pt-accent);
}

.st-pt-switch input:checked + .st-pt-switch-track::after {
  transform: translateX(14px);
}

.st-pt-switch input:disabled + .st-pt-switch-track {
  opacity: 0.5;
  cursor: not-allowed;
}

/* Rig Generator cards */
.st-pt-rig-grid {
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 8px;
}

.st-pt-rig-card {
  appearance: none;
  border: 1px solid var(--st-pt-border);
  border-radius: 4px;
  background: var(--st-pt-surface);
  color: var(--st-pt-fg);
  padding: 8px 6px;
  display: flex;
  flex-direction: column;
  align-items: center;
  gap: 4px;
  text-align: center;
  cursor: pointer;
  font: inherit;
  transition: border-color 0.12s ease, background-color 0.12s ease;
}

.st-pt-rig-card:hover:not(:disabled) {
  background: var(--st-pt-surface-hover);
  border-color: var(--st-pt-accent);
}

.st-pt-rig-card[aria-pressed="true"] {
  background: var(--st-pt-surface-sel);
  border-color: var(--st-pt-accent);
}

.st-pt-rig-card:disabled {
  opacity: 0.45;
  cursor: not-allowed;
}

.st-pt-rig-card-title {
  font-size: 12px;
  font-weight: 600;
}

.st-pt-rig-card-sub {
  font-size: 10px;
  color: var(--st-pt-muted);
}

.st-pt-rig-svg {
  width: 48px;
  height: 54px;
  display: block;
}

/* Device Emulator top bar */
.st-pt-devbar {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
  padding: 4px 10px;
  background: var(--st-pt-title-bg);
  border-bottom: 1px solid var(--st-pt-border);
  min-height: 32px;
}

.st-pt-devbar-group {
  display: inline-flex;
  align-items: center;
  gap: 5px;
}

.st-pt-devbar .st-pt-select {
  width: auto;
  min-width: 150px;
  padding: 3px 6px;
}

.st-pt-devbar-readout {
  padding: 2px 7px;
  border-radius: 3px;
  background: var(--st-pt-input-bg);
  border: 1px solid var(--st-pt-input-border);
  font-family: var(--st-pt-mono);
  font-size: 11px;
  color: var(--st-pt-fg);
  white-space: nowrap;
}

.st-pt-devbar-spacer {
  flex: 1 1 auto;
}

.st-pt-devbar-lag {
  width: 58px !important;
  padding: 3px 5px !important;
}

/* Player Emulator policy list */
.st-pt-policy-list {
  display: flex;
  flex-direction: column;
  gap: 6px;
}

.st-pt-policy-item {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  padding: 5px 7px;
  border: 1px solid var(--st-pt-border);
  border-radius: 3px;
  background: var(--st-pt-surface);
}

.st-pt-policy-meta {
  display: flex;
  flex-direction: column;
  gap: 1px;
  min-width: 0;
}

.st-pt-policy-name {
  font-family: var(--st-pt-mono);
  font-size: 11px;
  font-weight: 600;
  color: var(--st-pt-fg);
  overflow: hidden;
  text-overflow: ellipsis;
}

.st-pt-policy-desc {
  font-size: 10px;
  color: var(--st-pt-muted);
}

.st-pt-footer {
  display: flex;
  align-items: center;
  gap: 6px;
  margin-top: auto;
  padding-top: 8px;
  border-top: 1px solid var(--st-pt-border);
}
`;
}

export function ensurePluginToolsStyles(): void {
  if (typeof document === 'undefined') return;
  if (document.getElementById(PLUGIN_TOOLS_STYLE_ID)) return;
  const style = document.createElement('style');
  style.id = PLUGIN_TOOLS_STYLE_ID;
  style.textContent = getPluginToolsCss();
  document.head.appendChild(style);
}

function el<K extends keyof HTMLElementTagNameMap>(
  tag: K,
  className?: string,
  text?: string,
): HTMLElementTagNameMap[K] {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text !== undefined) node.textContent = text;
  return node;
}

function renderRigSilhouetteSvg(preset: RigPresetDefinition, rigType: RigType): SVGSVGElement {
  const ns = 'http://www.w3.org/2000/svg';
  const svg = document.createElementNS(ns, 'svg');
  svg.setAttribute('viewBox', '0 0 48 54');
  svg.setAttribute('class', 'st-pt-rig-svg');
  svg.setAttribute('aria-hidden', 'true');

  const isR15 = rigType === 'R15';
  const torsoFill =
    preset.bodyProportion === 'user'
      ? '#00a2ff'
      : preset.bodyProportion === 'skinned'
        ? '#5b7cfa'
        : preset.bodyProportion === 'feminine'
          ? '#c77dff'
          : preset.bodyProportion === 'masculine'
            ? '#3b82f6'
            : preset.bodyProportion === 'youth'
              ? '#34b37e'
              : '#8d96a0';
  const skinFill = preset.bodyProportion === 'skinned' ? '#89a3ff' : '#d8dde3';
  const stroke = 'currentColor';

  const torsoW =
    preset.bodyProportion === 'masculine'
      ? 18
      : preset.bodyProportion === 'feminine'
        ? 12
        : preset.bodyProportion === 'youth'
          ? 14
          : 16;
  const torsoX = 24 - torsoW / 2;
  const headR = preset.id === 'Block Avatar' ? 5 : 6;
  const armW = preset.bodyProportion === 'masculine' ? 6 : 5;
  const legW = preset.bodyProportion === 'feminine' ? 5 : 6;
  const legGap = 2;
  const rx = preset.id === 'Block Avatar' ? '1' : '2.5';

  const addRect = (x: number, y: number, w: number, h: number, fill: string, radius: string): void => {
    const r = document.createElementNS(ns, 'rect');
    r.setAttribute('x', String(x));
    r.setAttribute('y', String(y));
    r.setAttribute('width', String(w));
    r.setAttribute('height', String(h));
    r.setAttribute('rx', radius);
    r.setAttribute('fill', fill);
    r.setAttribute('stroke', stroke);
    r.setAttribute('stroke-opacity', '0.35');
    r.setAttribute('stroke-width', '1');
    svg.appendChild(r);
  };

  if (preset.id === 'Block Avatar') {
    addRect(24 - headR, 3, headR * 2, headR * 2, skinFill, '1.5');
  } else {
    const head = document.createElementNS(ns, 'circle');
    head.setAttribute('cx', '24');
    head.setAttribute('cy', '9');
    head.setAttribute('r', String(headR));
    head.setAttribute('fill', skinFill);
    head.setAttribute('stroke', stroke);
    head.setAttribute('stroke-opacity', '0.35');
    head.setAttribute('stroke-width', '1');
    svg.appendChild(head);
  }

  // Torso (split into upper/lower for R15 visual clarity)
  if (isR15) {
    addRect(torsoX, 17, torsoW, 9, torsoFill, rx);
    addRect(torsoX + 1, 26, torsoW - 2, 6, torsoFill, rx);
  } else {
    addRect(torsoX, 17, torsoW, 15, torsoFill, rx);
  }

  // Arms
  const leftArmX = torsoX - armW - 1.5;
  const rightArmX = torsoX + torsoW + 1.5;
  if (isR15) {
    addRect(leftArmX, 17, armW, 7, skinFill, rx);
    addRect(leftArmX, 24.5, armW, 7.5, skinFill, rx);
    addRect(rightArmX, 17, armW, 7, skinFill, rx);
    addRect(rightArmX, 24.5, armW, 7.5, skinFill, rx);
  } else {
    addRect(leftArmX, 17, armW, 15, skinFill, rx);
    addRect(rightArmX, 17, armW, 15, skinFill, rx);
  }

  // Legs
  const leftLegX = 24 - legGap / 2 - legW;
  const rightLegX = 24 + legGap / 2;
  const legFill = '#4b5563';
  if (isR15) {
    addRect(leftLegX, 33, legW, 8.5, legFill, rx);
    addRect(leftLegX, 42, legW, 8.5, legFill, rx);
    addRect(rightLegX, 33, legW, 8.5, legFill, rx);
    addRect(rightLegX, 42, legW, 8.5, legFill, rx);
  } else {
    addRect(leftLegX, 33, legW, 17, legFill, rx);
    addRect(rightLegX, 33, legW, 17, legFill, rx);
  }

  return svg;
}

// ---------------------------------------------------------------------------
// 1. AlignmentTool (AlignmentTool.rbxm)
// ---------------------------------------------------------------------------

export function renderAlignmentToolView(
  container: HTMLElement,
  ctx: AlignmentToolContext = {},
): () => void {
  ensurePluginToolsStyles();

  let mode: AlignMode = ctx.initialMode ?? 'Center';
  let space: AlignSpace = ctx.initialSpace ?? 'World';
  let relativeTo: AlignReference = ctx.initialRelativeTo ?? 'Selection';
  const axes: Record<DraggerAxis, boolean> = {
    X: ctx.initialAxes?.X ?? false,
    Y: ctx.initialAxes?.Y ?? true,
    Z: ctx.initialAxes?.Z ?? false,
  };

  container.innerHTML = '';
  const root = el('div', 'st-pt-root st-pt-panel');
  root.setAttribute('data-plugin', 'AlignmentTool');

  // Mode section (Center, Min, Max)
  const modeSection = el('div', 'st-pt-section');
  modeSection.appendChild(el('div', 'st-pt-section-title', 'Mode'));
  const modeSeg = el('div', 'st-pt-seg');
  modeSeg.setAttribute('role', 'group');
  modeSeg.setAttribute('aria-label', 'Alignment Mode');
  const modes: readonly AlignMode[] = ['Min', 'Center', 'Max'];
  const modeBtns = new Map<AlignMode, HTMLButtonElement>();
  for (const m of modes) {
    const btn = el('button', 'st-pt-seg-btn', m);
    btn.type = 'button';
    btn.setAttribute('aria-pressed', String(mode === m));
    btn.addEventListener('click', () => {
      mode = m;
      for (const [key, b] of modeBtns) b.setAttribute('aria-pressed', String(key === mode));
      updatePreview();
    });
    modeBtns.set(m, btn);
    modeSeg.appendChild(btn);
  }
  modeSection.appendChild(modeSeg);
  root.appendChild(modeSection);

  // Align In section (World / Local + X/Y/Z checkboxes)
  const axesSection = el('div', 'st-pt-section');
  axesSection.appendChild(el('div', 'st-pt-section-title', 'Align In'));

  const spaceSeg = el('div', 'st-pt-seg');
  spaceSeg.setAttribute('role', 'group');
  spaceSeg.setAttribute('aria-label', 'Align In');
  const spaces: readonly AlignSpace[] = ['World', 'Local'];
  const spaceBtns = new Map<AlignSpace, HTMLButtonElement>();
  const axisLabels = new Map<DraggerAxis, HTMLSpanElement>();

  const syncAxisLabels = (): void => {
    for (const axis of ['X', 'Y', 'Z'] as const) {
      const span = axisLabels.get(axis);
      if (span) span.textContent = space === 'World' ? `World ${axis}` : axis;
    }
  };

  for (const sp of spaces) {
    const btn = el('button', 'st-pt-seg-btn', sp);
    btn.type = 'button';
    btn.setAttribute('aria-pressed', String(space === sp));
    btn.addEventListener('click', () => {
      space = sp;
      for (const [key, b] of spaceBtns) b.setAttribute('aria-pressed', String(key === space));
      syncAxisLabels();
      updatePreview();
    });
    spaceBtns.set(sp, btn);
    spaceSeg.appendChild(btn);
  }
  axesSection.appendChild(spaceSeg);

  const axesGrid = el('div', 'st-pt-axes-grid');
  for (const axis of ['X', 'Y', 'Z'] as const) {
    const chip = el('label', `st-pt-axis-chip st-pt-axis-${axis.toLowerCase()}`);
    const cb = document.createElement('input');
    cb.type = 'checkbox';
    cb.checked = axes[axis];
    cb.addEventListener('change', () => {
      axes[axis] = cb.checked;
      updatePreview();
    });
    const text = el('span', undefined, space === 'World' ? `World ${axis}` : axis);
    axisLabels.set(axis, text);
    chip.append(cb, text);
    axesGrid.appendChild(chip);
  }
  axesSection.appendChild(axesGrid);
  root.appendChild(axesSection);

  // Relative To section (Selection / Active Object)
  const relSection = el('div', 'st-pt-section');
  relSection.appendChild(el('div', 'st-pt-section-title', 'Relative To'));

  const radioName = `st-pt-align-rel-${Math.random().toString(36).slice(2, 8)}`;
  const relOptions: readonly { value: AlignReference; label: string; title: string }[] = [
    {
      value: 'Selection',
      label: 'Selection',
      title: 'Align objects relative to the combined Selection Bounds.',
    },
    {
      value: 'Active',
      label: 'Active Object',
      title:
        'Align objects relative to the most recently selected object. Click on a selected object to switch the active object.',
    },
  ];
  for (const opt of relOptions) {
    const row = el('label', 'st-pt-check-row');
    row.title = opt.title;
    const radio = document.createElement('input');
    radio.type = 'radio';
    radio.name = radioName;
    radio.value = opt.value;
    radio.checked = relativeTo === opt.value;
    radio.addEventListener('change', () => {
      if (radio.checked) {
        relativeTo = opt.value;
        updatePreview();
      }
    });
    row.append(radio, el('span', undefined, opt.label));
    relSection.appendChild(row);
  }
  root.appendChild(relSection);

  // Callout + live status
  const statusEl = el(
    'div',
    'st-pt-status',
    'Choose Min, Center or Max mode with Align In and Relative To options, then click Align button to align selected objects.',
  );
  root.appendChild(statusEl);

  // Footer with primary blue Align button
  const footer = el('div', 'st-pt-footer');
  const alignBtn = el('button', 'st-pt-btn st-pt-btn-primary st-pt-btn-block', 'Align');
  alignBtn.type = 'button';
  footer.appendChild(alignBtn);
  root.appendChild(footer);

  const getEnabledAxes = (): DraggerAxis[] =>
    (['X', 'Y', 'Z'] as const).filter((axis) => axes[axis]);

  const computeCurrent = (): {
    parts: DraggerPart[];
    enabledAxes: DraggerAxis[];
    results: AlignResult[];
    planes: AlignPreviewPlane[];
    error: string | null;
  } => {
    const parts = ctx.getSelectedParts ? ctx.getSelectedParts() : [];
    const enabledAxes = getEnabledAxes();
    if (parts.length < 2) {
      return { parts, enabledAxes, results: [], planes: [], error: null };
    }
    if (enabledAxes.length === 0) {
      return { parts, enabledAxes, results: [], planes: [], error: null };
    }
    const activePartId = ctx.getActivePartId ? ctx.getActivePartId() : null;
    if (relativeTo === 'Active' && activePartId != null) {
      const exists = parts.some((p) => p.id === activePartId);
      if (!exists) {
        return {
          parts,
          enabledAxes,
          results: [],
          planes: [],
          error: `Align to object ${activePartId} is not supported.`,
        };
      }
    }

    const opts = { reference: relativeTo, activePartId };
    const results: AlignResult[] = [];
    const planes: AlignPreviewPlane[] = [];
    for (const axis of enabledAxes) {
      results.push(AlignToolEngine.computeAlignmentDeltas(parts, axis, mode, opts));
      const plane = AlignToolEngine.buildAlignPreviewPlane(parts, axis, mode, opts);
      if (plane) planes.push(plane);
    }
    return { parts, enabledAxes, results, planes, error: null };
  };

  const updatePreview = (): void => {
    const { parts, enabledAxes, planes, error } = computeCurrent();
    if (error) {
      statusEl.setAttribute('data-error', 'true');
      statusEl.textContent = error;
      alignBtn.disabled = true;
      ctx.onPreviewChange?.([]);
      return;
    }
    statusEl.removeAttribute('data-error');
    alignBtn.disabled = enabledAxes.length === 0 || parts.length === 0;
    if (parts.length === 0) {
      statusEl.textContent =
        'Choose Min, Center or Max mode with Align In and Relative To options, then click Align button to align selected objects.';
    } else if (enabledAxes.length === 0) {
      statusEl.textContent = 'Select at least one axis (X, Y, or Z).';
    } else {
      const relLabel = relativeTo === 'Active' ? 'Active Object' : 'Selection Bounds';
      statusEl.textContent = `Ready: ${parts.length} object(s), ${mode} in ${space} (${enabledAxes.join(', ')}) relative to ${relLabel}.`;
    }
    ctx.onPreviewChange?.(planes);
  };

  alignBtn.addEventListener('click', () => {
    const { parts, enabledAxes, results, planes, error } = computeCurrent();
    if (error) {
      statusEl.setAttribute('data-error', 'true');
      statusEl.textContent = error;
      ctx.onStatus?.(error, true);
      return;
    }
    if (parts.length === 0 || enabledAxes.length === 0) {
      const msg =
        enabledAxes.length === 0
          ? 'Select at least one axis (X, Y, or Z).'
          : 'Select at least two objects to align.';
      statusEl.setAttribute('data-error', 'true');
      statusEl.textContent = msg;
      ctx.onStatus?.(msg, true);
      return;
    }
    ctx.onAlign?.(results, planes);
    const doneMsg = `Aligned ${parts.length} object(s) to ${mode} along ${enabledAxes.join(', ')} (${space}).`;
    statusEl.removeAttribute('data-error');
    statusEl.textContent = doneMsg;
    ctx.onStatus?.(doneMsg, false);
  });

  container.appendChild(root);
  updatePreview();

  return () => {
    ctx.onPreviewChange?.([]);
    container.innerHTML = '';
  };
}

// ---------------------------------------------------------------------------
// 2. RigGenerator (RigGenerator.rbxm)
// ---------------------------------------------------------------------------

export function renderRigGeneratorDialog(
  container: HTMLElement,
  ctx: RigGeneratorContext = {},
): () => void {
  ensurePluginToolsStyles();

  let rigType: RigType = ctx.initialRigType ?? 'R15';
  let bodyShape: RigBodyShape = ctx.initialBodyShape ?? 'Block Avatar';

  container.innerHTML = '';
  const root = el('div', 'st-pt-root st-pt-panel');
  root.setAttribute('data-plugin', 'RigGenerator');

  // Rig Type section (R15 / R6)
  const rigTypeSection = el('div', 'st-pt-section');
  rigTypeSection.appendChild(el('div', 'st-pt-section-title', 'Rig Type'));
  const rigSeg = el('div', 'st-pt-seg');
  rigSeg.setAttribute('role', 'group');
  rigSeg.setAttribute('aria-label', 'Rig Type');
  const rigTypeBtns = new Map<RigType, HTMLButtonElement>();
  const cardButtons = new Map<RigBodyShape, HTMLButtonElement>();
  const cardSvgs = new Map<RigBodyShape, HTMLDivElement>();

  const syncCards = (): void => {
    for (const preset of RIG_PRESETS) {
      const btn = cardButtons.get(preset.id);
      const svgSlot = cardSvgs.get(preset.id);
      if (!btn || !svgSlot) continue;
      const supported = preset.supportedRigTypes.includes(rigType);
      btn.disabled = !supported;
      if (!supported && bodyShape === preset.id) {
        bodyShape = 'Block Avatar';
      }
      btn.setAttribute('aria-pressed', String(bodyShape === preset.id));
      svgSlot.innerHTML = '';
      svgSlot.appendChild(renderRigSilhouetteSvg(preset, rigType));
    }
  };

  for (const rt of ['R15', 'R6'] as const) {
    const btn = el('button', 'st-pt-seg-btn', rt);
    btn.type = 'button';
    btn.setAttribute('aria-pressed', String(rigType === rt));
    btn.addEventListener('click', () => {
      rigType = rt;
      for (const [k, b] of rigTypeBtns) b.setAttribute('aria-pressed', String(k === rigType));
      syncCards();
    });
    rigTypeBtns.set(rt, btn);
    rigSeg.appendChild(btn);
  }
  rigTypeSection.appendChild(rigSeg);
  root.appendChild(rigTypeSection);

  // Body Shape section
  const shapeSection = el('div', 'st-pt-section');
  shapeSection.appendChild(el('div', 'st-pt-section-title', 'Body Shape'));
  const grid = el('div', 'st-pt-rig-grid');

  const insertSelected = (): void => {
    const preset = RIG_PRESETS.find((p) => p.id === bodyShape) ?? RIG_PRESETS[0];
    const safeModelName =
      preset.id === 'My Avatar' && ctx.currentUsername
        ? `${ctx.currentUsername}`
        : `Rig (${rigType} ${preset.id})`;
    void ctx.onInsertRig?.({
      rigType,
      bodyShape: preset.id,
      rbxmLabel: preset.rbxmLabel,
      modelName: safeModelName,
      humanoidRigType: rigType,
    });
  };

  for (const preset of RIG_PRESETS) {
    const card = el('button', 'st-pt-rig-card');
    card.type = 'button';
    card.title = `${preset.rbxmLabel}: ${preset.description}`;
    card.setAttribute('aria-pressed', String(bodyShape === preset.id));

    const svgSlot = el('div');
    svgSlot.appendChild(renderRigSilhouetteSvg(preset, rigType));
    cardSvgs.set(preset.id, svgSlot);

    card.append(
      svgSlot,
      el('div', 'st-pt-rig-card-title', preset.label),
      el('div', 'st-pt-rig-card-sub', preset.rbxmLabel),
    );
    card.addEventListener('click', () => {
      bodyShape = preset.id;
      for (const [k, b] of cardButtons) b.setAttribute('aria-pressed', String(k === bodyShape));
    });
    card.addEventListener('dblclick', () => {
      if (!card.disabled) {
        bodyShape = preset.id;
        insertSelected();
      }
    });
    cardButtons.set(preset.id, card);
    grid.appendChild(card);
  }
  shapeSection.appendChild(grid);
  root.appendChild(shapeSection);

  // Footer actions
  const footer = el('div', 'st-pt-footer');
  const insertBtn = el('button', 'st-pt-btn st-pt-btn-primary st-pt-btn-block', 'Generate Rig');
  insertBtn.type = 'button';
  insertBtn.addEventListener('click', insertSelected);
  footer.appendChild(insertBtn);
  if (ctx.onClose) {
    const closeBtn = el('button', 'st-pt-btn', 'Close');
    closeBtn.type = 'button';
    closeBtn.addEventListener('click', () => ctx.onClose?.());
    footer.appendChild(closeBtn);
  }
  root.appendChild(footer);

  container.appendChild(root);
  syncCards();

  return () => {
    container.innerHTML = '';
  };
}

// ---------------------------------------------------------------------------
// 3. DeviceEmulator (DeviceEmulator.rbxm)
// ---------------------------------------------------------------------------

export function renderDeviceEmulatorBar(
  container: HTMLElement,
  ctx: DeviceEmulatorContext = {},
): () => void {
  ensurePluginToolsStyles();

  let currentPreset: DevicePreset =
    DEVICE_PRESETS.find((p) => p.id === ctx.initialPresetId) ?? DEVICE_PRESETS[0];
  let orientation: DeviceOrientation = ctx.initialOrientation ?? currentPreset.defaultOrientation;
  let multiTouchEnabled = false;
  let graphicsQuality: DeviceEmulatorState['graphicsQuality'] = 'Auto';
  let networkLagSec = 0;

  container.innerHTML = '';
  const root = el('div', 'st-pt-root st-pt-devbar');
  root.setAttribute('data-plugin', 'DeviceEmulator');
  root.setAttribute('role', 'toolbar');
  root.setAttribute('aria-label', 'Device Emulator');

  // Device selector
  const deviceGroup = el('div', 'st-pt-devbar-group');
  const deviceLabel = el('span', 'st-pt-label', 'Device:');
  const deviceSelect = el('select', 'st-pt-select');
  deviceSelect.setAttribute('aria-label', 'Device Emulator preset');
  for (const preset of DEVICE_PRESETS) {
    const opt = document.createElement('option');
    opt.value = preset.id;
    opt.textContent = preset.label;
    opt.selected = preset.id === currentPreset.id;
    deviceSelect.appendChild(opt);
  }
  deviceGroup.append(deviceLabel, deviceSelect);
  root.appendChild(deviceGroup);

  // Orientation rotate toggle
  const rotateBtn = el('button', 'st-pt-btn', 'Rotate');
  rotateBtn.type = 'button';
  rotateBtn.title = 'Toggle Portrait / Landscape orientation';
  root.appendChild(rotateBtn);

  // Resolution / DPI readout
  const readout = el('span', 'st-pt-devbar-readout');
  root.appendChild(readout);

  // Multi-Touch Emulation checkbox (authentic DeviceEmulator.rbxm control)
  const mtLabel = el('label', 'st-pt-check-row');
  mtLabel.title = 'Hold to simulate multi-touch gestures (rotate/pinch) in Device Emulator';
  const mtCb = document.createElement('input');
  mtCb.type = 'checkbox';
  mtCb.checked = multiTouchEnabled;
  mtLabel.append(mtCb, el('span', undefined, 'Multi-Touch'));
  root.appendChild(mtLabel);

  // Graphics Quality select
  const gfxGroup = el('div', 'st-pt-devbar-group');
  gfxGroup.appendChild(el('span', 'st-pt-muted', 'Graphics:'));
  const gfxSelect = el('select', 'st-pt-select');
  gfxSelect.style.minWidth = '74px';
  gfxSelect.title = 'Automatic Graphics Quality';
  for (const level of ['Auto', '1', '3', '5', '7', '10'] as const) {
    const opt = document.createElement('option');
    opt.value = level;
    opt.textContent = level === 'Auto' ? 'Auto' : `Level ${level}`;
    opt.selected = level === graphicsQuality;
    gfxSelect.appendChild(opt);
  }
  gfxGroup.appendChild(gfxSelect);
  root.appendChild(gfxGroup);

  // Network Replication Lag (seconds)
  const lagGroup = el('div', 'st-pt-devbar-group');
  lagGroup.appendChild(el('span', 'st-pt-muted', 'Lag (s):'));
  const lagInput = el('input', 'st-pt-input st-pt-devbar-lag');
  lagInput.type = 'number';
  lagInput.min = '0';
  lagInput.max = '10';
  lagInput.step = '0.05';
  lagInput.placeholder = '0.5';
  lagInput.title = 'Network Replication Lag (seconds)';
  lagInput.value = String(networkLagSec);
  lagGroup.appendChild(lagInput);
  root.appendChild(lagGroup);

  root.appendChild(el('div', 'st-pt-devbar-spacer'));

  if (ctx.onClose) {
    const closeBtn = el('button', 'st-pt-btn', 'Close');
    closeBtn.type = 'button';
    closeBtn.addEventListener('click', () => ctx.onClose?.());
    root.appendChild(closeBtn);
  }

  const getEffectiveState = (): DeviceEmulatorState => {
    const swapped =
      currentPreset.rotatable && orientation !== currentPreset.defaultOrientation;
    const width = swapped ? currentPreset.height : currentPreset.width;
    const height = swapped ? currentPreset.width : currentPreset.height;
    return {
      presetId: currentPreset.id,
      presetLabel: currentPreset.label,
      orientation: currentPreset.rotatable ? orientation : currentPreset.defaultOrientation,
      width,
      height,
      dpi: currentPreset.dpi,
      scalePercent: currentPreset.id === 'fit-to-window' ? 100 : 100,
      multiTouchEnabled,
      graphicsQuality,
      networkLagSec,
    };
  };

  const syncUi = (emit: boolean): void => {
    const state = getEffectiveState();
    rotateBtn.disabled = !currentPreset.rotatable;
    rotateBtn.textContent =
      currentPreset.rotatable
        ? orientation === 'portrait'
          ? 'Portrait'
          : 'Landscape'
        : 'Fixed';
    if (currentPreset.id === 'fit-to-window') {
      readout.textContent = `Fit to Window | ${state.dpi} DPI`;
    } else {
      readout.textContent = `${state.width} x ${state.height} px | ${state.dpi} DPI`;
    }
    if (emit) ctx.onChange?.(state);
  };

  deviceSelect.addEventListener('change', () => {
    const next = DEVICE_PRESETS.find((p) => p.id === deviceSelect.value);
    if (!next) return;
    currentPreset = next;
    orientation = next.defaultOrientation;
    syncUi(true);
  });

  rotateBtn.addEventListener('click', () => {
    if (!currentPreset.rotatable) return;
    orientation = orientation === 'portrait' ? 'landscape' : 'portrait';
    syncUi(true);
  });

  mtCb.addEventListener('change', () => {
    multiTouchEnabled = mtCb.checked;
    syncUi(true);
  });

  gfxSelect.addEventListener('change', () => {
    graphicsQuality = gfxSelect.value as DeviceEmulatorState['graphicsQuality'];
    syncUi(true);
  });

  lagInput.addEventListener('change', () => {
    const parsed = Number.parseFloat(lagInput.value);
    networkLagSec = Number.isFinite(parsed) && parsed >= 0 ? parsed : 0;
    lagInput.value = String(networkLagSec);
    syncUi(true);
  });

  container.appendChild(root);
  syncUi(false);

  return () => {
    container.innerHTML = '';
  };
}

// ---------------------------------------------------------------------------
// 4. PlayerEmulator (PlayerEmulator.rbxm)
// ---------------------------------------------------------------------------

function createToggleSwitch(
  checked: boolean,
  disabled: boolean,
  ariaLabel: string,
  onToggle: (next: boolean) => void,
): { wrapper: HTMLLabelElement; input: HTMLInputElement } {
  const wrapper = el('label', 'st-pt-switch');
  const input = document.createElement('input');
  input.type = 'checkbox';
  input.checked = checked;
  input.disabled = disabled;
  input.setAttribute('aria-label', ariaLabel);
  input.addEventListener('change', () => onToggle(input.checked));
  const track = el('span', 'st-pt-switch-track');
  wrapper.append(input, track);
  return { wrapper, input };
}

export function renderPlayerEmulatorView(
  container: HTMLElement,
  ctx: PlayerEmulatorContext = {},
): () => void {
  ensurePluginToolsStyles();

  const state: PlayerEmulatorState = {
    testProfileEnabled: ctx.initialState?.testProfileEnabled ?? false,
    locale: ctx.initialState?.locale ?? 'en-us',
    customLocale: ctx.initialState?.customLocale ?? '',
    pseudolocalize: ctx.initialState?.pseudolocalize ?? false,
    textElongationFactor: ctx.initialState?.textElongationFactor ?? 0,
    regionCode: ctx.initialState?.regionCode ?? 'US',
    customPoliciesEnabled: ctx.initialState?.customPoliciesEnabled ?? false,
    policies: {
      ...DEFAULT_POLICIES,
      ...(ctx.initialState?.policies ?? {}),
    },
  };

  container.innerHTML = '';
  const root = el('div', 'st-pt-root st-pt-panel');
  root.setAttribute('data-plugin', 'PlayerEmulator');

  const emitChange = (): void => {
    ctx.onChange?.({
      ...state,
      policies: { ...state.policies },
    });
  };

  const dependentInputs: Array<HTMLInputElement | HTMLSelectElement> = [];
  const policySwitches: HTMLInputElement[] = [];

  // Main switch section
  const mainSection = el('div', 'st-pt-section');
  const mainRow = el('div', 'st-pt-row');
  mainRow.appendChild(el('span', 'st-pt-label', 'Enable Test Profile'));
  const mainToggle = createToggleSwitch(
    state.testProfileEnabled,
    false,
    'Enable Test Profile',
    (next) => {
      state.testProfileEnabled = next;
      syncEnabledState();
      emitChange();
    },
  );
  mainRow.appendChild(mainToggle.wrapper);
  mainSection.appendChild(mainRow);
  root.appendChild(mainSection);

  // Language / Locale section
  const langSection = el('div', 'st-pt-section');
  langSection.appendChild(el('div', 'st-pt-section-title', 'Locale'));

  const localeSelect = el('select', 'st-pt-select');
  localeSelect.setAttribute('aria-label', 'Locale');
  for (const loc of PLAYER_EMULATOR_LOCALES) {
    const opt = document.createElement('option');
    opt.value = loc.code;
    opt.textContent = loc.label;
    opt.selected = loc.code === state.locale;
    localeSelect.appendChild(opt);
  }
  dependentInputs.push(localeSelect);
  langSection.appendChild(localeSelect);

  const customLocaleInput = el('input', 'st-pt-input');
  customLocaleInput.type = 'text';
  customLocaleInput.placeholder = 'Custom locale (e.g. en-gb)';
  customLocaleInput.value = state.customLocale;
  customLocaleInput.style.display = state.locale === 'custom' ? '' : 'none';
  dependentInputs.push(customLocaleInput);
  langSection.appendChild(customLocaleInput);

  const localeHint = el('div', 'st-pt-muted');
  langSection.appendChild(localeHint);

  const pseudoRow = el('div', 'st-pt-row');
  pseudoRow.appendChild(el('span', 'st-pt-label', 'Pseudolocalize'));
  const pseudoToggle = createToggleSwitch(
    state.pseudolocalize,
    !state.testProfileEnabled,
    'Pseudolocalize',
    (next) => {
      state.pseudolocalize = next;
      emitChange();
    },
  );
  dependentInputs.push(pseudoToggle.input);
  pseudoRow.appendChild(pseudoToggle.wrapper);
  langSection.appendChild(pseudoRow);

  const elongRow = el('div', 'st-pt-row');
  elongRow.appendChild(el('span', 'st-pt-muted', 'Text Elongation Factor'));
  const elongVal = el('span', 'st-pt-mono', `${state.textElongationFactor}%`);
  elongRow.appendChild(elongVal);
  langSection.appendChild(elongRow);

  const elongSlider = el('input');
  elongSlider.type = 'range';
  elongSlider.min = '0';
  elongSlider.max = '100';
  elongSlider.step = '5';
  elongSlider.value = String(state.textElongationFactor);
  elongSlider.style.width = '100%';
  elongSlider.style.accentColor = 'var(--st-pt-accent)';
  elongSlider.addEventListener('input', () => {
    state.textElongationFactor = Number.parseInt(elongSlider.value, 10) || 0;
    elongVal.textContent = `${state.textElongationFactor}%`;
    emitChange();
  });
  dependentInputs.push(elongSlider);
  langSection.appendChild(elongSlider);

  root.appendChild(langSection);

  // Country/Region section
  const regionSection = el('div', 'st-pt-section');
  regionSection.appendChild(el('div', 'st-pt-section-title', 'Country/Region'));
  const regionRow = el('div', 'st-pt-row');
  regionRow.appendChild(el('span', 'st-pt-label', 'Region'));
  const regionSelect = el('select', 'st-pt-select');
  regionSelect.setAttribute('aria-label', 'Country/Region');
  for (const reg of PLAYER_EMULATOR_REGIONS) {
    const opt = document.createElement('option');
    opt.value = reg.code;
    opt.textContent = reg.label;
    opt.selected = reg.code === state.regionCode;
    regionSelect.appendChild(opt);
  }
  dependentInputs.push(regionSelect);
  regionRow.appendChild(regionSelect);
  regionSection.appendChild(regionRow);
  root.appendChild(regionSection);

  // Policy section
  const policySection = el('div', 'st-pt-section');
  const policyHeader = el('div', 'st-pt-row');
  policyHeader.appendChild(el('span', 'st-pt-label', 'Enable Custom Policies'));
  const customPolicyToggle = createToggleSwitch(
    state.customPoliciesEnabled,
    !state.testProfileEnabled,
    'Enable Custom Policies',
    (next) => {
      state.customPoliciesEnabled = next;
      syncEnabledState();
      emitChange();
    },
  );
  dependentInputs.push(customPolicyToggle.input);
  policyHeader.appendChild(customPolicyToggle.wrapper);
  policySection.appendChild(policyHeader);

  const policyList = el('div', 'st-pt-policy-list');
  for (const item of POLICY_METADATA) {
    const row = el('div', 'st-pt-policy-item');
    const meta = el('div', 'st-pt-policy-meta');
    meta.append(
      el('div', 'st-pt-policy-name', item.label),
      el('div', 'st-pt-policy-desc', item.description),
    );
    const sw = createToggleSwitch(
      state.policies[item.key],
      !state.testProfileEnabled || !state.customPoliciesEnabled,
      item.label,
      (next) => {
        state.policies[item.key] = next;
        emitChange();
      },
    );
    policySwitches.push(sw.input);
    row.append(meta, sw.wrapper);
    policyList.appendChild(row);
  }
  policySection.appendChild(policyList);
  root.appendChild(policySection);

  // Footer
  const footer = el('div', 'st-pt-footer');
  const manageBtn = el('button', 'st-pt-btn st-pt-btn-block', 'Manage');
  manageBtn.type = 'button';
  manageBtn.addEventListener('click', () => ctx.onManage?.());
  footer.appendChild(manageBtn);
  root.appendChild(footer);

  const syncLocaleHint = (): void => {
    const activeCode =
      state.locale === 'custom'
        ? state.customLocale.trim() || 'custom'
        : state.locale;
    const match = PLAYER_EMULATOR_LOCALES.find((l) => l.code === state.locale);
    const label = match ? match.label : activeCode;
    localeHint.textContent = `Cloud table will fetch translations for ${label} (${activeCode})`;
  };

  const syncEnabledState = (): void => {
    const enabled = state.testProfileEnabled;
    for (const input of dependentInputs) {
      input.disabled = !enabled;
    }
    const policyEnabled = enabled && state.customPoliciesEnabled;
    for (const sw of policySwitches) {
      sw.disabled = !policyEnabled;
    }
    syncLocaleHint();
  };

  localeSelect.addEventListener('change', () => {
    state.locale = localeSelect.value;
    customLocaleInput.style.display = state.locale === 'custom' ? '' : 'none';
    syncLocaleHint();
    emitChange();
  });

  customLocaleInput.addEventListener('input', () => {
    state.customLocale = customLocaleInput.value;
    syncLocaleHint();
    emitChange();
  });

  regionSelect.addEventListener('change', () => {
    state.regionCode = regionSelect.value;
    emitChange();
  });

  container.appendChild(root);
  syncEnabledState();

  return () => {
    container.innerHTML = '';
  };
}
