/**
 * Built-in Roblox Studio plugin editors:
 * - AnimationClipEditor (renderAnimationEditorView)
 * - TagEditor (renderTagEditorPluginView)
 * - StyleEditor (renderStyleEditorPluginView)
 * - AudioDiscovery (renderAudioDiscoveryView)
 *
 * UI labels and control semantics mirror the en-us LocalizationTables
 * inside Studio's BuiltInPlugins/*.rbxm archives.
 */

import { TagEditorStore } from './studio-viz-modes';
import {
  createStyleDerive,
  createStyleQuery,
  createStyleRule,
  createStyleSheet,
  evaluateStyleQuery,
  getEffectiveStyleTokens,
  parseSelector,
  resolveGuiComputedStyle,
  toCssDeclarations,
  validateStyleRule,
  type DisplaySize,
  type GuiStyleNode,
  type PreferredInput,
  type PreferredTextSize,
  type StylePropertyValue,
  type StyleRuleNode,
  type StyleSheetNode,
} from './studio-styling';
import {
  AudioApiGraph,
  computeDistanceAttenuation,
  isAudioApiClass,
  linearToDb,
  normalizeAudioAssetId,
  normalizeDistanceAttenuationMode,
  type AudioPlayerProps,
  type DistanceAttenuationMode,
  type StudioAudioInstanceSnapshot,
} from './studio-audio-api';

export interface StudioInstanceRef {
  id: string;
  name: string;
  className: string;
  path?: string;
  properties?: Record<string, unknown>;
}

export type TagDrawMode = 'Box' | 'Outline' | 'Icon' | 'Text';

export interface TagMeta {
  color: string;
  visible: boolean;
  drawMode: TagDrawMode;
  alwaysOnTop: boolean;
  group: string;
  icon?: string;
}

export interface StudioAudioAssetRecord {
  id: string;
  name: string;
  assetId: string;
  creator: string;
  timeLength: number;
  status: 'OK' | 'Roblox' | 'Effect' | 'Error' | 'Done';
  statusReason: string;
  usages: Array<{ id: string; instance: string; path: string }>;
}

export interface PluginEditorContext {
  selectedIds?: string[];
  getSelectedIds?: () => string[];
  instances?: StudioInstanceRef[];
  getInstances?: () => StudioInstanceRef[];
  tagStore?: TagEditorStore;
  styleSheets?: StyleSheetNode[];
  audioGraph?: AudioApiGraph;
  audioAssets?: StudioAudioAssetRecord[];
  onSelectInstances?: (ids: string[]) => void;
  onStatus?: (message: string) => void;
  onChange?: () => void;
}

const STYLE_ELEMENT_ID = 'st-plugin-editors-css';

const PLUGIN_EDITOR_CSS = `
.st-pe-root {
  /* Alias legacy plugin-editor variables to the real 0.751 Light/Dark tokens in studio-ui-shell.css. */
  --st-bg: var(--st-surface-100, #1f1f1f);
  --st-panel-bg: var(--st-surface-0, #242424);
  --st-tabstrip-bg: var(--st-surface-300, #2a2a2a);
  --st-border: var(--st-divider, #383838);
  --st-btn-bg: var(--st-elevated, #333333);
  --st-btn-active-bg: var(--st-primary, #335FFF);
  --st-btn-active-border: var(--st-primary-pressed, #002DD6);
  --st-btn-active-fg: #ffffff;
  --st-fg-muted: var(--st-text-secondary, #9a9a9a);
  display: flex;
  flex-direction: column;
  width: 100%;
  height: 100%;
  min-height: 240px;
  font-family: var(--st-font, 'Builder Sans', 'Source Sans Pro', 'Segoe UI', system-ui, -apple-system, sans-serif);
  font-size: 12px;
  color: var(--st-fg, #e0e0e0);
  background: var(--st-bg, #1f1f1f);
  border: 1px solid var(--st-border, #383838);
  box-sizing: border-box;
  overflow: hidden;
}

.st-pe-root * {
  box-sizing: border-box;
}

.st-pe-toolbar {
  display: flex;
  align-items: center;
  gap: 4px;
  padding: 4px 6px;
  min-height: 30px;
  background: var(--st-tabstrip-bg, #2a2a2a);
  border-bottom: 1px solid var(--st-border, #383838);
  flex-wrap: nowrap;
  overflow-x: auto;
  scrollbar-width: none;
}

.st-pe-toolbar::-webkit-scrollbar {
  display: none;
}

.st-pe-title {
  font-weight: 600;
  font-size: 12px;
  color: var(--st-fg, #f0f0f0);
  margin-right: 6px;
  white-space: nowrap;
}

.st-pe-spacer {
  flex: 1 1 auto;
}

.st-pe-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  flex: 0 0 auto;
  gap: 4px;
  height: 22px;
  padding: 0 8px;
  border-radius: 3px;
  white-space: nowrap;
  border: 1px solid var(--st-border, #464646);
  background: var(--st-btn-bg, #333333);
  color: var(--st-fg, #e4e4e4);
  font-size: 11px;
  line-height: 1;
  cursor: pointer;
}

.st-pe-btn:hover {
  background: var(--st-btn-hover, #3f3f3f);
}

.st-pe-btn:disabled {
  opacity: 0.45;
  cursor: default;
  pointer-events: none;
}

.st-pe-btn:focus-visible,
.st-pe-root:focus-visible {
  outline: 1px solid var(--st-input-focus, #3399ff);
  outline-offset: -1px;
}

.st-pe-btn.is-active,
.st-pe-btn[aria-pressed="true"] {
  background: var(--st-btn-active-bg, #1c4e80);
  border-color: var(--st-btn-active-border, #3399ff);
  color: var(--st-btn-active-fg, #ffffff);
}

.st-pe-btn-icon {
  min-width: 24px;
  padding: 0 5px;
  font-family: ui-monospace, SFMono-Regular, Menlo, monospace;
}

.st-pe-input,
.st-pe-select {
  height: 22px;
  padding: 0 6px;
  border-radius: 3px;
  border: 1px solid var(--st-border, #464646);
  background: var(--st-input-bg, #161616);
  color: var(--st-fg, #e6e6e6);
  font-size: 11px;
  outline: none;
}

.st-pe-input:focus,
.st-pe-select:focus {
  border-color: var(--st-input-focus, #3399ff);
}

.st-pe-search {
  min-width: 140px;
  flex: 1 1 140px;
  max-width: 240px;
}

.st-pe-toolbar .st-pe-search {
  min-width: 56px;
  flex: 1 1 64px;
  max-width: 180px;
}

.st-pe-toolbar .st-pe-btn {
  padding: 0 6px;
}

.st-pe-toolbar .st-pe-title {
  margin-right: 2px;
}

.st-pe-toolbar .st-pe-input {
  min-width: 72px;
  flex: 0 1 110px;
}

.st-pe-badge {
  display: inline-flex;
  align-items: center;
  padding: 1px 6px;
  border-radius: 10px;
  font-size: 10px;
  font-weight: 600;
  background: var(--st-btn-bg, #333333);
  color: var(--st-fg-muted, #b8b8b8);
  border: 1px solid var(--st-border, #444444);
}

.st-pe-badge-ok {
  background: rgba(46, 125, 82, 0.22);
  border-color: #2e7d52;
  color: var(--st-success, #3fb950);
}

.st-pe-badge-warn {
  background: rgba(158, 119, 36, 0.22);
  border-color: #9e7724;
  color: var(--st-warning, #d29922);
}

.st-pe-badge-err {
  background: rgba(163, 58, 66, 0.22);
  border-color: #a33a42;
  color: var(--st-danger, #f85149);
}

.st-pe-split {
  display: flex;
  flex: 1 1 auto;
  min-height: 0;
  overflow: hidden;
}

.st-pe-pane {
  display: flex;
  flex-direction: column;
  min-width: 0;
  min-height: 0;
  overflow: hidden;
}

.st-pe-pane-left {
  width: 240px;
  flex: 0 0 240px;
  border-right: 1px solid var(--st-border, #383838);
  background: var(--st-panel-bg, #232323);
}

.st-pe-pane-right {
  flex: 1 1 auto;
  background: var(--st-bg, #1c1c1c);
}

.st-pe-scroll {
  flex: 1 1 auto;
  overflow: auto;
  min-height: 0;
}

.st-pe-muted {
  color: var(--st-fg-muted, #9a9a9a);
  font-size: 11px;
}

.st-pe-error {
  color: var(--st-danger, #f85149);
  font-size: 11px;
  padding: 2px 6px;
}

.st-pe-empty {
  padding: 16px;
  color: var(--st-fg-muted, #9a9a9a);
  text-align: center;
  font-size: 11px;
}

/* Animation Editor */
.st-pe-anim-timecode {
  font-family: ui-monospace, SFMono-Regular, Menlo, monospace;
  font-size: 11px;
  padding: 2px 7px;
  border-radius: 3px;
  background: var(--st-input-bg, #141414);
  border: 1px solid var(--st-border, #444444);
  color: var(--st-fg, #f2f2f2);
  min-width: 48px;
  text-align: center;
}

.st-pe-anim-body {
  display: flex;
  flex: 1 1 auto;
  min-height: 0;
  overflow: hidden;
}

.st-pe-anim-tracks {
  width: 215px;
  flex: 0 0 215px;
  display: flex;
  flex-direction: column;
  border-right: 1px solid var(--st-border, #383838);
  background: var(--st-panel-bg, #242424);
}

.st-pe-anim-track-head {
  height: 26px;
  flex: 0 0 26px;
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 0 8px;
  border-bottom: 1px solid var(--st-border, #383838);
  background: var(--st-tabstrip-bg, #2b2b2b);
  font-size: 11px;
  font-weight: 600;
}

.st-pe-anim-track-list {
  flex: 1 1 auto;
  overflow-y: auto;
}

.st-pe-anim-track-row {
  height: 24px;
  display: flex;
  align-items: center;
  gap: 4px;
  padding-right: 6px;
  border-bottom: 1px solid rgba(128, 128, 128, 0.14);
  cursor: pointer;
  user-select: none;
  font-size: 11px;
}

.st-pe-anim-track-row:hover {
  background: var(--st-btn-hover, #323232);
}

.st-pe-anim-track-row.is-selected {
  background: var(--st-dock-row-sel, #1c4e80);
  color: var(--st-dock-row-sel-fg, #ffffff);
}

.st-pe-anim-twisty {
  width: 14px;
  text-align: center;
  font-size: 9px;
  opacity: 0.85;
  flex: 0 0 14px;
}

.st-pe-anim-timeline {
  flex: 1 1 auto;
  display: flex;
  flex-direction: column;
  min-width: 0;
  overflow: hidden;
  background: var(--st-bg);
}

.st-pe-anim-ruler {
  position: relative;
  height: 26px;
  flex: 0 0 26px;
  background: var(--st-tabstrip-bg);
  border-bottom: 1px solid var(--st-border, #383838);
  cursor: ew-resize;
  user-select: none;
}

.st-pe-anim-tick {
  position: absolute;
  bottom: 0;
  width: 1px;
  background: var(--st-border);
  pointer-events: none;
}

.st-pe-anim-tick-label {
  position: absolute;
  top: 2px;
  font-family: ui-monospace, SFMono-Regular, Menlo, monospace;
  font-size: 9px;
  color: var(--st-fg-muted);
  transform: translateX(3px);
  pointer-events: none;
}

.st-pe-anim-lanes {
  position: relative;
  flex: 1 1 auto;
  overflow-y: auto;
  overflow-x: hidden;
}

.st-pe-anim-lane {
  position: relative;
  height: 24px;
  border-bottom: 1px solid rgba(128, 128, 128, 0.14);
}

.st-pe-anim-lane.is-selected {
  background: rgba(51, 153, 255, 0.08);
}

.st-pe-anim-keyframe {
  position: absolute;
  top: 50%;
  width: 9px;
  height: 9px;
  margin-left: -4.5px;
  margin-top: -4.5px;
  transform: rotate(45deg);
  background: #a8b5c2;
  border: 1px solid #181818;
  cursor: pointer;
}

.st-pe-anim-keyframe:hover {
  background: #ffffff;
}

.st-pe-anim-keyframe.is-selected {
  background: #3399ff;
  border-color: #ffffff;
}

.st-pe-anim-event {
  position: absolute;
  top: 2px;
  width: 7px;
  height: 11px;
  margin-left: -3.5px;
  background: #f5a623;
  border: 1px solid #181818;
  border-radius: 1px 1px 3px 3px;
  cursor: pointer;
  z-index: 3;
}

.st-pe-anim-event:hover {
  background: #ffd166;
}

.st-pe-anim-loop-region {
  position: absolute;
  top: 0;
  bottom: 0;
  background: rgba(51, 95, 255, 0.16);
  border-left: 1.5px solid var(--st-primary, #335fff);
  border-right: 1.5px solid var(--st-primary, #335fff);
  pointer-events: none;
  z-index: 1;
}

.st-pe-anim-loop-handle {
  position: absolute;
  top: 0;
  bottom: 0;
  width: 6px;
  margin-left: -3px;
  background: var(--st-primary, #335fff);
  opacity: 0.75;
  cursor: col-resize;
  z-index: 5;
}

.st-pe-anim-loop-handle:hover {
  opacity: 1;
}

.st-pe-palette-row {
  display: flex;
  align-items: center;
  gap: 4px;
  flex-wrap: wrap;
}

.st-pe-palette-chip {
  width: 16px;
  height: 16px;
  padding: 0;
  border-radius: 3px;
  border: 1px solid var(--st-border, #444444);
  cursor: pointer;
}

.st-pe-palette-chip.is-active {
  outline: 2px solid var(--st-fg, #ffffff);
  outline-offset: 1px;
}

.st-pe-anim-playhead {
  position: absolute;
  top: 0;
  bottom: 0;
  width: 1.5px;
  background: #3399ff;
  pointer-events: none;
  z-index: 4;
}

.st-pe-anim-playhead::before {
  content: "";
  position: absolute;
  top: 0;
  left: -4px;
  border-left: 4.5px solid transparent;
  border-right: 4.5px solid transparent;
  border-top: 7px solid #3399ff;
}

.st-pe-anim-curves {
  flex: 1 1 auto;
  display: flex;
  flex-direction: column;
  padding: 6px 8px;
  background: var(--st-bg, #171717);
  min-height: 0;
}

.st-pe-anim-curves svg {
  width: 100%;
  height: 100%;
  flex: 1 1 auto;
  border: 1px solid var(--st-border, #383838);
  background: var(--st-input-bg, #121212);
  cursor: ew-resize;
}

/* Tag Editor */
.st-pe-tag-list {
  display: flex;
  flex-direction: column;
  padding: 4px;
  gap: 2px;
}

.st-pe-tag-row {
  display: flex;
  align-items: center;
  gap: 6px;
  padding: 4px 6px;
  border-radius: 3px;
  border: 1px solid transparent;
  cursor: pointer;
}

.st-pe-tag-row:hover {
  background: var(--st-btn-hover, #303030);
}

.st-pe-tag-row.is-selected {
  background: var(--st-dock-row-sel, #1c4e80);
  color: var(--st-dock-row-sel-fg, #ffffff);
  border-color: var(--st-accent, #3399ff);
}

.st-pe-tag-swatch {
  width: 16px;
  height: 16px;
  padding: 0;
  border: 1px solid rgba(255, 255, 255, 0.35);
  border-radius: 3px;
  background: transparent;
  cursor: pointer;
  flex: 0 0 16px;
}

.st-pe-tag-name {
  flex: 1 1 auto;
  min-width: 0;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
  font-weight: 500;
}

.st-pe-tag-settings {
  padding: 8px 10px;
  display: flex;
  flex-direction: column;
  gap: 8px;
  border-top: 1px solid var(--st-border, #383838);
  background: var(--st-panel-bg, #232323);
}

.st-pe-field-row {
  display: flex;
  align-items: center;
  gap: 8px;
}

.st-pe-field-label {
  width: 110px;
  flex: 0 0 110px;
  font-size: 11px;
  color: var(--st-fg-muted, #b5b5b5);
}

/* Style Editor */
.st-pe-tree-row {
  display: flex;
  align-items: center;
  gap: 5px;
  height: 24px;
  padding-right: 8px;
  font-size: 11px;
  cursor: pointer;
  user-select: none;
  border-bottom: 1px solid rgba(128, 128, 128, 0.1);
}

.st-pe-tree-row:hover {
  background: var(--st-btn-hover, #303030);
}

.st-pe-tree-row.is-selected {
  background: var(--st-dock-row-sel, #1c4e80);
  color: var(--st-dock-row-sel-fg, #ffffff);
}

.st-pe-style-section {
  padding: 8px 10px;
  border-bottom: 1px solid var(--st-border, #383838);
  display: flex;
  flex-direction: column;
  gap: 6px;
}

.st-pe-style-preview {
  padding: 10px;
  border: 1px dashed var(--st-border, #555555);
  border-radius: 4px;
  background: var(--st-input-bg, #151515);
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 10px;
}

.st-pe-style-sample {
  padding: 6px 12px;
  border-radius: 4px;
  border: 1px solid var(--st-border, #444444);
  background: var(--st-btn-bg, #2c2c2c);
  color: var(--st-fg, #f0f0f0);
}

/* Tables (Style + Audio Discovery) */
.st-pe-table {
  width: 100%;
  border-collapse: collapse;
  font-size: 11px;
}

.st-pe-table th,
.st-pe-table td {
  padding: 4px 8px;
  border-bottom: 1px solid rgba(128, 128, 128, 0.18);
  text-align: left;
  vertical-align: middle;
}

.st-pe-table th {
  position: sticky;
  top: 0;
  background: var(--st-tabstrip-bg, #2a2a2a);
  font-weight: 600;
  color: var(--st-fg-muted, #c8c8c8);
  z-index: 2;
}

.st-pe-table th.is-sortable {
  cursor: pointer;
  user-select: none;
}

.st-pe-table th.is-sortable:hover {
  color: var(--st-fg, #f0f0f0);
}

.st-pe-table tr.is-selected td {
  background: var(--st-dock-row-sel, #1c4e80);
  color: var(--st-dock-row-sel-fg, #ffffff);
}

.st-pe-table tr:hover td {
  background: var(--st-btn-hover, rgba(128, 128, 128, 0.12));
}

.st-pe-table tr.is-selected:hover td {
  background: var(--st-dock-row-sel, #1c4e80);
  color: var(--st-dock-row-sel-fg, #ffffff);
}

.st-pe-mono {
  font-family: ui-monospace, SFMono-Regular, Menlo, monospace;
  font-size: 11px;
}

.st-pe-pane-head {
  padding: 4px 8px;
  font-size: 11px;
  font-weight: 600;
  border-bottom: 1px solid var(--st-border, #383838);
  background: var(--st-tabstrip-bg, #292929);
}
`;

export function injectPluginEditorStyles(doc: Document = document): void {
  if (!doc || typeof doc.getElementById !== 'function') return;
  if (doc.getElementById(STYLE_ELEMENT_ID)) return;
  const host = doc.head || doc.documentElement;
  if (!host) return;
  const style = doc.createElement('style');
  style.id = STYLE_ELEMENT_ID;
  style.textContent = PLUGIN_EDITOR_CSS;
  host.appendChild(style);
}

function getSelectedIds(ctx: PluginEditorContext): string[] {
  if (typeof ctx.getSelectedIds === 'function') return ctx.getSelectedIds();
  if (Array.isArray(ctx.selectedIds)) return ctx.selectedIds;
  return [];
}

function getInstances(ctx: PluginEditorContext): StudioInstanceRef[] {
  if (typeof ctx.getInstances === 'function') return ctx.getInstances();
  if (Array.isArray(ctx.instances)) return ctx.instances;
  return [];
}

function el<K extends keyof HTMLElementTagNameMap>(
  tag: K,
  className?: string,
  text?: string,
  doc: Document = document,
): HTMLElementTagNameMap[K] {
  const node = doc.createElement(tag);
  if (className) node.className = className;
  if (text !== undefined) node.textContent = text;
  return node;
}

function parseTimecodeInput(raw: string, fps: number, maxFrame: number): number | null {
  const trimmed = raw.trim();
  if (!trimmed) return null;
  if (trimmed.includes(':')) {
    const [secStr, frameStr] = trimmed.split(':');
    const sec = Number(secStr);
    const rem = Number(frameStr);
    if (!Number.isFinite(sec) || !Number.isFinite(rem) || sec < 0 || rem < 0) return null;
    return Math.max(0, Math.min(maxFrame, Math.round(sec * Math.max(1, fps) + rem)));
  }
  const num = Number(trimmed);
  if (!Number.isFinite(num) || num < 0) return null;
  return Math.max(0, Math.min(maxFrame, Math.round(num)));
}

function formatTimecode(frame: number, fps: number): string {
  const safeFps = Math.max(1, fps);
  const totalFrames = Math.max(0, Math.round(frame));
  const seconds = Math.floor(totalFrames / safeFps);
  const rem = totalFrames % safeFps;
  return `${seconds}:${String(rem).padStart(2, '0')}`;
}

function formatDuration(seconds: number): string {
  if (!Number.isFinite(seconds) || seconds <= 0) return '0:00';
  const total = Math.round(seconds);
  const mins = Math.floor(total / 60);
  const secs = total % 60;
  return `${mins}:${String(secs).padStart(2, '0')}`;
}

interface RigTrackNode {
  id: string;
  label: string;
  depth: number;
  parentId: string | null;
  hasChildren: boolean;
  defaultKeys: number[];
}

const DEFAULT_RIG_TRACKS: readonly RigTrackNode[] = [
  { id: 'HumanoidRootPart', label: 'HumanoidRootPart', depth: 0, parentId: null, hasChildren: true, defaultKeys: [0, 30] },
  { id: 'LowerTorso', label: 'LowerTorso', depth: 1, parentId: 'HumanoidRootPart', hasChildren: true, defaultKeys: [0, 15, 30] },
  { id: 'UpperTorso', label: 'UpperTorso', depth: 2, parentId: 'LowerTorso', hasChildren: true, defaultKeys: [0, 15, 30] },
  { id: 'Head', label: 'Head', depth: 3, parentId: 'UpperTorso', hasChildren: false, defaultKeys: [0, 10, 20, 30] },
  { id: 'LeftUpperArm', label: 'LeftUpperArm', depth: 3, parentId: 'UpperTorso', hasChildren: true, defaultKeys: [0, 15, 30] },
  { id: 'LeftLowerArm', label: 'LeftLowerArm', depth: 4, parentId: 'LeftUpperArm', hasChildren: false, defaultKeys: [0, 15, 30] },
  { id: 'RightUpperArm', label: 'RightUpperArm', depth: 3, parentId: 'UpperTorso', hasChildren: true, defaultKeys: [0, 15, 30] },
  { id: 'RightLowerArm', label: 'RightLowerArm', depth: 4, parentId: 'RightUpperArm', hasChildren: false, defaultKeys: [0, 15, 30] },
  { id: 'LeftUpperLeg', label: 'LeftUpperLeg', depth: 2, parentId: 'LowerTorso', hasChildren: true, defaultKeys: [0, 15, 30] },
  { id: 'LeftLowerLeg', label: 'LeftLowerLeg', depth: 3, parentId: 'LeftUpperLeg', hasChildren: false, defaultKeys: [0, 15, 30] },
  { id: 'RightUpperLeg', label: 'RightUpperLeg', depth: 2, parentId: 'LowerTorso', hasChildren: true, defaultKeys: [0, 15, 30] },
  { id: 'RightLowerLeg', label: 'RightLowerLeg', depth: 3, parentId: 'RightUpperLeg', hasChildren: false, defaultKeys: [0, 15, 30] },
];

const R6_RIG_TRACKS: readonly RigTrackNode[] = [
  { id: 'HumanoidRootPart', label: 'HumanoidRootPart', depth: 0, parentId: null, hasChildren: true, defaultKeys: [0, 30] },
  { id: 'Torso', label: 'Torso', depth: 1, parentId: 'HumanoidRootPart', hasChildren: true, defaultKeys: [0, 15, 30] },
  { id: 'Head', label: 'Head', depth: 2, parentId: 'Torso', hasChildren: false, defaultKeys: [0, 10, 20, 30] },
  { id: 'Left Arm', label: 'Left Arm', depth: 2, parentId: 'Torso', hasChildren: false, defaultKeys: [0, 15, 30] },
  { id: 'Right Arm', label: 'Right Arm', depth: 2, parentId: 'Torso', hasChildren: false, defaultKeys: [0, 15, 30] },
  { id: 'Left Leg', label: 'Left Leg', depth: 2, parentId: 'Torso', hasChildren: false, defaultKeys: [0, 15, 30] },
  { id: 'Right Leg', label: 'Right Leg', depth: 2, parentId: 'Torso', hasChildren: false, defaultKeys: [0, 15, 30] },
];

type PoseEasingStyle = 'Linear' | 'Constant' | 'Elastic' | 'Cubic' | 'Bounce' | 'CubicV2';
type PoseEasingDirection = 'In' | 'Out' | 'InOut';

interface KeyframeEasingMeta {
  style: PoseEasingStyle;
  direction: PoseEasingDirection;
}

const POSE_EASING_STYLES: readonly PoseEasingStyle[] = [
  'Linear',
  'Constant',
  'Cubic',
  'CubicV2',
  'Elastic',
  'Bounce',
];

const POSE_EASING_DIRECTIONS: readonly PoseEasingDirection[] = ['In', 'Out', 'InOut'];

/**
 * Renders the AnimationClipEditor plugin view with transport bar, rig track
 * hierarchy, scrubbing ruler, diamond keyframes, IK controls, and Curve Editor.
 */
export function renderAnimationEditorView(
  container: HTMLElement,
  ctx: PluginEditorContext = {},
): () => void {
  const doc = container.ownerDocument || document;
  const win: Window | null = doc.defaultView || (typeof window !== 'undefined' ? window : null);
  const h = <K extends keyof HTMLElementTagNameMap>(
    tag: K,
    className?: string,
    text?: string,
  ): HTMLElementTagNameMap[K] => el(tag, className, text, doc);

  injectPluginEditorStyles(doc);
  container.innerHTML = '';

  const root = h('div', 'st-pe-root st-pe-anim');
  root.tabIndex = 0;
  container.appendChild(root);

  let fps = 30;
  let playbackSpeed = 1;
  let rigType: 'R15' | 'R6' = 'R15';
  let snapMode: 'Frames' | 'Keyframes' | 'None' = 'Frames';
  let endFrame = 30;
  let loopStartFrame = 0;
  let loopEndFrame = 30;
  let currentFrame = 0;
  let playing = false;
  let looping = true;
  let ikEnabled = false;
  let ikMode: 'Full Body' | 'Body Part' = 'Full Body';
  let curveEditorOpen = false;
  let priority: 'Core' | 'Idle' | 'Movement' | 'Action' | 'Action2' | 'Action3' | 'Action4' = 'Core';
  let selectedTrackId = 'HumanoidRootPart';
  let selectedKey: { trackId: string; frame: number } | null = null;
  let rafId = 0;
  let lastTickMs = 0;
  let scrubbing = false;
  let draggingLoopEdge: 'start' | 'end' | null = null;
  let draggingKey: {
    trackId: string;
    origFrame: number;
    curFrame: number;
    laneEl: HTMLElement;
    moved: boolean;
    otherFrames: number[];
    easing: KeyframeEasingMeta | undefined;
  } | null = null;

  const tracks: RigTrackNode[] = DEFAULT_RIG_TRACKS.map((t) => ({ ...t }));
  const defaultTrackIds = new Set<string>(DEFAULT_RIG_TRACKS.map((t) => t.id));
  const expanded = new Set<string>(['HumanoidRootPart', 'LowerTorso', 'UpperTorso']);
  const keyframes = new Map<string, Set<number>>();
  const keyframeEasing = new Map<string, KeyframeEasingMeta>();
  const animEvents = new Map<number, string>();
  let copiedKeyframe: { trackId: string; easing?: KeyframeEasingMeta } | null = null;
  type AnimUndoSnapshot = {
    keyframes: Array<[string, number[]]>;
    easing: Array<[string, KeyframeEasingMeta]>;
    events: Array<[number, string]>;
  };
  const undoStack: AnimUndoSnapshot[] = [];
  const redoStack: AnimUndoSnapshot[] = [];

  function captureSnapshot(): AnimUndoSnapshot {
    return {
      keyframes: Array.from(keyframes.entries()).map(([k, s]) => [k, Array.from(s)]),
      easing: Array.from(keyframeEasing.entries()).map(([k, v]) => [k, { ...v }]),
      events: Array.from(animEvents.entries()),
    };
  }

  function applySnapshot(snap: AnimUndoSnapshot): void {
    keyframes.clear();
    for (const [k, arr] of snap.keyframes) keyframes.set(k, new Set<number>(arr));
    keyframeEasing.clear();
    for (const [k, v] of snap.easing) keyframeEasing.set(k, { ...v });
    animEvents.clear();
    for (const [f, name] of snap.events) animEvents.set(f, name);
    selectedKey = null;
  }

  function pushUndoSnapshot(snap: AnimUndoSnapshot = captureSnapshot()): void {
    undoStack.push(snap);
    if (undoStack.length > 25) undoStack.shift();
    redoStack.length = 0;
  }

  function popUndoSnapshot(): boolean {
    const snap = undoStack.pop();
    if (!snap) return false;
    redoStack.push(captureSnapshot());
    applySnapshot(snap);
    ctx.onStatus?.('Undo animation edit');
    ctx.onChange?.();
    updateAll();
    return true;
  }

  function popRedoSnapshot(): boolean {
    const snap = redoStack.pop();
    if (!snap) return false;
    undoStack.push(captureSnapshot());
    applySnapshot(snap);
    ctx.onStatus?.('Redo animation edit');
    ctx.onChange?.();
    updateAll();
    return true;
  }
  for (const t of tracks) {
    keyframes.set(t.id, new Set<number>(t.defaultKeys));
  }

  function easingKey(trackId: string, frame: number): string {
    return `${trackId}:${frame}`;
  }

  function getEasing(trackId: string, frame: number): KeyframeEasingMeta {
    return keyframeEasing.get(easingKey(trackId, frame)) ?? { style: 'Linear', direction: 'Out' };
  }

  function resolveInitialClipName(): string {
    const sel = getSelectedIds(ctx);
    const instances = getInstances(ctx);
    if (sel.length > 0) {
      const hit = instances.find((i) => i.id === sel[0]);
      if (hit && hit.name.trim()) return `${hit.name} Clip`;
    }
    return 'Untitled Animation Clip';
  }

  function isTrackVisible(track: RigTrackNode): boolean {
    const q = trackFilter.trim().toLowerCase();
    if (q) {
      return track.label.toLowerCase().includes(q);
    }
    let pid = track.parentId;
    while (pid) {
      if (!expanded.has(pid)) return false;
      const parent = tracks.find((t) => t.id === pid);
      pid = parent ? parent.parentId : null;
    }
    return true;
  }

  function allKeyFramesSorted(): number[] {
    const set = new Set<number>();
    for (const ks of keyframes.values()) {
      for (const f of ks) set.add(f);
    }
    return Array.from(set).sort((a, b) => a - b);
  }

  // Toolbar / transport bar
  const toolbar = h('div', 'st-pe-toolbar');
  toolbar.appendChild(h('span', 'st-pe-title', 'Animation Editor'));

  const clipName = h('input', 'st-pe-input');
  clipName.type = 'text';
  clipName.value = resolveInitialClipName();
  clipName.title = 'Animation Clip Name';
  clipName.style.width = '148px';
  clipName.addEventListener('change', () => {
    const next = clipName.value.trim();
    clipName.value = next || 'Untitled Animation Clip';
    ctx.onStatus?.(`Renamed Animation Clip: ${clipName.value}`);
    ctx.onChange?.();
  });
  toolbar.appendChild(clipName);

  const btnFirst = h('button', 'st-pe-btn st-pe-btn-icon', '|<');
  btnFirst.title = 'Jump to start [Home]';
  const btnPrev = h('button', 'st-pe-btn st-pe-btn-icon', '<');
  btnPrev.title = 'Move the scrubber to the previous key';
  const btnPlay = h('button', 'st-pe-btn st-pe-btn-icon', 'Play');
  btnPlay.title = 'Preview the animation [Space]';
  const btnNext = h('button', 'st-pe-btn st-pe-btn-icon', '>');
  btnNext.title = 'Move the scrubber to the next key';
  const btnLast = h('button', 'st-pe-btn st-pe-btn-icon', '>|');
  btnLast.title = 'Jump to end [End]';
  const btnLoop = h('button', 'st-pe-btn', 'Loop');
  btnLoop.title = 'Toggle looping animation';

  const timecodeEl = h('input', 'st-pe-input st-pe-anim-timecode');
  timecodeEl.type = 'text';
  timecodeEl.value = formatTimecode(currentFrame, fps);
  timecodeEl.title = 'Change scrubber time (seconds:frame or frame)';
  timecodeEl.style.width = '56px';
  timecodeEl.style.flex = '0 0 56px';
  timecodeEl.style.minWidth = '56px';

  const lengthInput = h('input', 'st-pe-input st-pe-anim-timecode');
  lengthInput.type = 'number';
  lengthInput.min = '1';
  lengthInput.max = '7200';
  lengthInput.value = String(endFrame);
  lengthInput.title = 'Animation Length (frames)';
  lengthInput.style.width = '52px';
  lengthInput.style.flex = '0 0 52px';
  lengthInput.style.minWidth = '52px';

  const fpsSelect = h('select', 'st-pe-select');
  fpsSelect.title = 'Frame Rate';
  for (const rate of [24, 30, 60, 120]) {
    const opt = h('option', undefined, `${rate} FPS`);
    opt.value = String(rate);
    if (rate === fps) opt.selected = true;
    fpsSelect.appendChild(opt);
  }

  const speedSelect = h('select', 'st-pe-select');
  speedSelect.title = 'Playback Speed';
  for (const spd of [0.25, 0.5, 1, 2]) {
    const opt = h('option', undefined, `${spd}x`);
    opt.value = String(spd);
    if (spd === playbackSpeed) opt.selected = true;
    speedSelect.appendChild(opt);
  }

  const rigSelect = h('select', 'st-pe-select');
  rigSelect.title = 'Rig Hierarchy (R15 / R6)';
  for (const r of ['R15', 'R6'] as const) {
    const opt = h('option', undefined, r);
    opt.value = r;
    if (r === rigType) opt.selected = true;
    rigSelect.appendChild(opt);
  }

  const snapSelect = h('select', 'st-pe-select');
  snapSelect.title = 'Timeline Snapping Mode';
  for (const sm of ['Frames', 'Keyframes', 'None'] as const) {
    const opt = h('option', undefined, `Snap: ${sm}`);
    opt.value = sm;
    if (sm === snapMode) opt.selected = true;
    snapSelect.appendChild(opt);
  }

  const prioritySelect = h('select', 'st-pe-select');
  prioritySelect.title = 'Set Animation Priority';
  for (const p of ['Core', 'Idle', 'Movement', 'Action', 'Action2', 'Action3', 'Action4'] as const) {
    const opt = h('option', undefined, p);
    opt.value = p;
    if (p === priority) opt.selected = true;
    prioritySelect.appendChild(opt);
  }

  const btnIk = h('button', 'st-pe-btn', 'IK');
  btnIk.title = 'Enable IK to start animating with IK constraints';

  const btnCurves = h('button', 'st-pe-btn', 'Curve Editor');
  btnCurves.title = 'Toggle Curve Editor';

  const btnExportClip = h('button', 'st-pe-btn', 'Export');
  btnExportClip.title = 'Copy KeyframeSequence JSON summary to clipboard';

  const btnResetClip = h('button', 'st-pe-btn', 'Reset');
  btnResetClip.title = 'Reset keyframes and events to default pose';

  const btnAddKey = h('button', 'st-pe-btn', '+ Keyframe');
  btnAddKey.title = 'Add Keyframe At Scrubber';

  const btnDelKey = h('button', 'st-pe-btn', '- Keyframe');
  btnDelKey.title = 'Delete Selected Keyframe [Delete]';

  const btnAddEvent = h('button', 'st-pe-btn', '+ Event');
  btnAddEvent.title = 'Add Animation Event Marker At Scrubber';

  const btnClearTrackKeys = h('button', 'st-pe-btn', 'Clear Track');
  btnClearTrackKeys.title = 'Remove all keyframes from the selected track';

  const btnUndo = h('button', 'st-pe-btn', 'Undo');
  btnUndo.title = 'Undo [Ctrl+Z]';
  const btnRedo = h('button', 'st-pe-btn', 'Redo');
  btnRedo.title = 'Redo [Ctrl+Y / Ctrl+Shift+Z]';

  const easingStyleSel = h('select', 'st-pe-select');
  easingStyleSel.title = 'Keyframe Easing Style';
  for (const s of POSE_EASING_STYLES) {
    const opt = h('option', undefined, s);
    opt.value = s;
    easingStyleSel.appendChild(opt);
  }

  const easingDirSel = h('select', 'st-pe-select');
  easingDirSel.title = 'Keyframe Easing Direction';
  for (const d of POSE_EASING_DIRECTIONS) {
    const opt = h('option', undefined, d);
    opt.value = d;
    easingDirSel.appendChild(opt);
  }

  toolbar.append(
    btnFirst,
    btnPrev,
    btnPlay,
    btnNext,
    btnLast,
    btnLoop,
    timecodeEl,
    lengthInput,
    fpsSelect,
    speedSelect,
    rigSelect,
    snapSelect,
    prioritySelect,
    h('span', 'st-pe-spacer'),
    btnAddKey,
    btnDelKey,
    btnClearTrackKeys,
    btnAddEvent,
    btnUndo,
    btnRedo,
    easingStyleSel,
    easingDirSel,
    btnIk,
    btnCurves,
    btnExportClip,
    btnResetClip,
  );
  root.appendChild(toolbar);

  // Body split
  const body = h('div', 'st-pe-anim-body');
  const tracksPane = h('div', 'st-pe-anim-tracks');
  const tracksHead = h('div', 'st-pe-anim-track-head');
  tracksHead.appendChild(h('span', undefined, 'Tracks'));
  const btnAddTrack = h('button', 'st-pe-btn', '+ Add Track');
  btnAddTrack.title = 'Add a new animation track';
  tracksHead.appendChild(btnAddTrack);
  tracksPane.appendChild(tracksHead);

  const trackListEl = h('div', 'st-pe-anim-track-list');
  trackListEl.setAttribute('role', 'tree');
  tracksPane.appendChild(trackListEl);

  const trackSearchWrap = h('div', 'st-pe-field-row');
  trackSearchWrap.style.padding = '3px 6px';
  trackSearchWrap.style.borderBottom = '1px solid var(--st-border, #383838)';
  const trackSearchInp = h('input', 'st-pe-input');
  trackSearchInp.type = 'search';
  trackSearchInp.placeholder = 'Filter tracks...';
  trackSearchInp.style.flex = '1 1 auto';
  let trackFilter = '';
  trackSearchWrap.appendChild(trackSearchInp);
  tracksPane.insertBefore(trackSearchWrap, trackListEl);

  const timelinePane = h('div', 'st-pe-anim-timeline');
  const rulerEl = h('div', 'st-pe-anim-ruler');
  const lanesEl = h('div', 'st-pe-anim-lanes');
  const curvesWrap = h('div', 'st-pe-anim-curves');

  timelinePane.append(rulerEl, lanesEl);
  body.append(tracksPane, timelinePane);
  root.appendChild(body);

  function frameToPercent(frame: number): number {
    return Math.max(0, Math.min(100, (frame / Math.max(1, endFrame)) * 100));
  }

  function clientXToFrame(clientX: number, rect: DOMRect): number {
    const ratio = Math.max(0, Math.min(1, (clientX - rect.left) / Math.max(1, rect.width)));
    const exact = ratio * endFrame;
    if (snapMode === 'None') return Math.max(0, Math.min(endFrame, Number(exact.toFixed(2))));
    const rounded = Math.round(exact);
    if (snapMode === 'Keyframes') {
      const keys = allKeyFramesSorted();
      let closest = rounded;
      let bestDist = 2.5;
      for (const k of keys) {
        const d = Math.abs(exact - k);
        if (d < bestDist) {
          bestDist = d;
          closest = k;
        }
      }
      return Math.max(0, Math.min(endFrame, closest));
    }
    return rounded;
  }

  function updateTransportButtons(): void {
    btnPlay.textContent = playing ? 'Pause' : 'Play';
    btnPlay.setAttribute('aria-pressed', String(playing));
    btnLoop.classList.toggle('is-active', looping);
    btnLoop.setAttribute('aria-pressed', String(looping));
    btnIk.classList.toggle('is-active', ikEnabled);
    btnIk.textContent = ikEnabled ? `IK: ${ikMode}` : 'IK';
    btnIk.setAttribute('aria-pressed', String(ikEnabled));
    btnCurves.classList.toggle('is-active', curveEditorOpen);
    btnCurves.setAttribute('aria-pressed', String(curveEditorOpen));
    btnDelKey.disabled = !selectedKey;
    btnClearTrackKeys.disabled = (keyframes.get(selectedTrackId)?.size ?? 0) === 0;
    btnUndo.disabled = undoStack.length === 0;
    btnRedo.disabled = redoStack.length === 0;
    easingStyleSel.disabled = !selectedKey;
    easingDirSel.disabled = !selectedKey;
    if (selectedKey) {
      const em = getEasing(selectedKey.trackId, selectedKey.frame);
      easingStyleSel.value = em.style;
      easingDirSel.value = em.direction;
    }
    if (doc.activeElement !== timecodeEl) {
      timecodeEl.value = formatTimecode(currentFrame, fps);
    }
    if (doc.activeElement !== lengthInput) {
      lengthInput.value = String(endFrame);
    }
  }

  function renderRuler(): void {
    rulerEl.innerHTML = '';
    if (looping && loopEndFrame > loopStartFrame) {
      const region = h('div', 'st-pe-anim-loop-region');
      const leftPct = frameToPercent(loopStartFrame);
      const rightPct = frameToPercent(loopEndFrame);
      region.style.left = `${leftPct}%`;
      region.style.width = `${Math.max(0, rightPct - leftPct)}%`;
      rulerEl.appendChild(region);

      const startHandle = h('div', 'st-pe-anim-loop-handle');
      startHandle.style.left = `${leftPct}%`;
      startHandle.title = `Loop Start: ${formatTimecode(loopStartFrame, fps)} (drag to adjust)`;
      startHandle.addEventListener('pointerdown', (ev) => {
        ev.stopPropagation();
        draggingLoopEdge = 'start';
      });
      const endHandle = h('div', 'st-pe-anim-loop-handle');
      endHandle.style.left = `${rightPct}%`;
      endHandle.title = `Loop End: ${formatTimecode(loopEndFrame, fps)} (drag to adjust)`;
      endHandle.addEventListener('pointerdown', (ev) => {
        ev.stopPropagation();
        draggingLoopEdge = 'end';
      });
      rulerEl.append(startHandle, endHandle);
    }
    const step = endFrame <= 30 ? 5 : endFrame <= 120 ? 10 : Math.max(10, Math.round(endFrame / 12));
    const tickStride = endFrame > 180 ? Math.max(1, Math.floor(step / 5)) : 1;
    for (let f = 0; f <= endFrame; f += tickStride) {
      const major = f % step === 0;
      const tick = h('div', 'st-pe-anim-tick');
      tick.style.left = `${frameToPercent(f)}%`;
      tick.style.height = major ? '12px' : '5px';
      if (major) {
        const lbl = h('span', 'st-pe-anim-tick-label', formatTimecode(f, fps));
        lbl.style.left = `${frameToPercent(f)}%`;
        rulerEl.appendChild(lbl);
      }
      rulerEl.appendChild(tick);
    }
    for (const [evFrame, evName] of animEvents.entries()) {
      if (evFrame > endFrame) continue;
      const marker = h('div', 'st-pe-anim-event');
      marker.style.left = `${frameToPercent(evFrame)}%`;
      marker.title = `Event: ${evName} @ ${formatTimecode(evFrame, fps)} (Shift+Click to remove)`;
      marker.addEventListener('pointerdown', (ev) => {
        ev.stopPropagation();
        if (ev.shiftKey) {
          animEvents.delete(evFrame);
          ctx.onStatus?.(`Removed Animation Event: ${evName}`);
          ctx.onChange?.();
        } else {
          currentFrame = evFrame;
        }
        updateAll();
      });
      rulerEl.appendChild(marker);
    }
    const ph = h('div', 'st-pe-anim-playhead');
    ph.style.left = `${frameToPercent(currentFrame)}%`;
    rulerEl.appendChild(ph);
  }

  function renderCurveSvg(): void {
    curvesWrap.innerHTML = '';
    const header = h('div', 'st-pe-field-row');
    header.style.marginBottom = '4px';
    header.appendChild(h('span', 'st-pe-muted', `Curve Editor: ${selectedTrackId} (${priority})`));
    const legendPos = h('span', 'st-pe-badge', 'Position Y');
    legendPos.style.borderColor = '#4fc3f7';
    legendPos.style.color = '#4fc3f7';
    const legendRot = h('span', 'st-pe-badge', 'Rotation X');
    legendRot.style.borderColor = '#ffb74d';
    legendRot.style.color = '#ffb74d';
    header.append(h('span', 'st-pe-spacer'), legendPos, legendRot);
    curvesWrap.appendChild(header);

    const svgNS = 'http://www.w3.org/2000/svg';
    const svg = doc.createElementNS(svgNS, 'svg');
    svg.setAttribute('viewBox', '0 0 600 180');
    svg.setAttribute('preserveAspectRatio', 'none');

    // Grid lines
    for (let y = 30; y <= 150; y += 30) {
      const line = doc.createElementNS(svgNS, 'line');
      line.setAttribute('x1', '0');
      line.setAttribute('y1', String(y));
      line.setAttribute('x2', '600');
      line.setAttribute('y2', String(y));
      line.setAttribute('stroke', 'var(--st-border, #2a2a2a)');
      line.setAttribute('stroke-width', '1');
      svg.appendChild(line);
    }

    const keys = Array.from(keyframes.get(selectedTrackId) ?? []).sort((a, b) => a - b);
    const activeKeys = keys.length > 0 ? keys : [0, endFrame];
    const channels = [
      { name: 'Position Y', color: '#4fc3f7', amp: 48, phase: 0 },
      { name: 'Rotation X', color: '#ffb74d', amp: 32, phase: 1.1 },
    ];

    for (const ch of channels) {
      const pts = activeKeys.map((f) => {
        const x = (f / Math.max(1, endFrame)) * 600;
        const y = 90 - Math.sin((f / Math.max(1, endFrame)) * Math.PI * 2 + ch.phase) * ch.amp;
        return { x, y, f };
      });
      const dParts: string[] = [];
      for (let i = 0; i < pts.length; i += 1) {
        const p = pts[i];
        if (i === 0) {
          dParts.push(`M${p.x.toFixed(1)},${p.y.toFixed(1)}`);
          continue;
        }
        const prev = pts[i - 1];
        const em = getEasing(selectedTrackId, prev.f);
        if (em.style === 'Constant') {
          dParts.push(`H${p.x.toFixed(1)} V${p.y.toFixed(1)}`);
        } else if (em.style === 'Cubic' || em.style === 'CubicV2') {
          const t1 = em.direction === 'In' ? 0.65 : em.direction === 'Out' ? 0.25 : 0.5;
          const t2 = em.direction === 'In' ? 0.9 : em.direction === 'Out' ? 0.45 : 0.5;
          const cx1 = (prev.x + (p.x - prev.x) * t1).toFixed(1);
          const cx2 = (prev.x + (p.x - prev.x) * t2).toFixed(1);
          dParts.push(
            `C${cx1},${prev.y.toFixed(1)} ${cx2},${p.y.toFixed(1)} ${p.x.toFixed(1)},${p.y.toFixed(1)}`,
          );
        } else if (em.style === 'Bounce' || em.style === 'Elastic') {
          const steps = 6;
          for (let s = 1; s <= steps; s += 1) {
            const u = s / steps;
            const eased =
              em.style === 'Bounce'
                ? Math.min(1, u * u + Math.abs(Math.sin(u * Math.PI * 2.5)) * (1 - u) * 0.35)
                : u + Math.sin(u * Math.PI * 3) * (1 - u) * 0.22;
            const dirEased = em.direction === 'In' ? 1 - eased : eased;
            const ix = prev.x + (p.x - prev.x) * u;
            const iy = prev.y + (p.y - prev.y) * (em.direction === 'In' ? 1 - dirEased : dirEased);
            dParts.push(`L${ix.toFixed(1)},${iy.toFixed(1)}`);
          }
        } else {
          dParts.push(`L${p.x.toFixed(1)},${p.y.toFixed(1)}`);
        }
      }
      const d = dParts.join(' ');
      const path = doc.createElementNS(svgNS, 'path');
      path.setAttribute('d', d);
      path.setAttribute('fill', 'none');
      path.setAttribute('stroke', ch.color);
      path.setAttribute('stroke-width', '2');
      svg.appendChild(path);

      for (const p of pts) {
        const isSel =
          selectedKey !== null &&
          selectedKey.trackId === selectedTrackId &&
          selectedKey.frame === p.f;
        const dot = doc.createElementNS(svgNS, 'circle');
        dot.setAttribute('cx', p.x.toFixed(1));
        dot.setAttribute('cy', p.y.toFixed(1));
        dot.setAttribute('r', isSel ? '5.5' : '4');
        dot.setAttribute('fill', isSel ? '#ffffff' : ch.color);
        dot.setAttribute('stroke', isSel ? 'var(--st-primary, #3399ff)' : 'var(--st-bg, #111111)');
        dot.setAttribute('stroke-width', isSel ? '2' : '1');
        svg.appendChild(dot);
      }
    }

    const phX = (currentFrame / Math.max(1, endFrame)) * 600;
    const phLine = doc.createElementNS(svgNS, 'line');
    phLine.setAttribute('x1', phX.toFixed(1));
    phLine.setAttribute('y1', '0');
    phLine.setAttribute('x2', phX.toFixed(1));
    phLine.setAttribute('y2', '180');
    phLine.setAttribute('stroke', 'var(--st-primary, #3399ff)');
    phLine.setAttribute('stroke-width', '1.5');
    svg.appendChild(phLine);

    svg.addEventListener('pointerdown', (ev) => {
      currentFrame = clientXToFrame(ev.clientX, svg.getBoundingClientRect());
      updateAll();
    });

    curvesWrap.appendChild(svg);
  }

  function renderTrackList(visible: RigTrackNode[]): void {
    const prevScroll = trackListEl.scrollTop;
    trackListEl.innerHTML = '';

    for (const track of visible) {
      const row = h('div', 'st-pe-anim-track-row');
      row.setAttribute('role', 'treeitem');
      row.setAttribute('aria-selected', String(track.id === selectedTrackId));
      if (track.hasChildren) {
        row.setAttribute('aria-expanded', String(expanded.has(track.id)));
      }
      if (track.id === selectedTrackId) row.classList.add('is-selected');
      row.style.paddingLeft = `${6 + track.depth * 12}px`;

      const twisty = h(
        'span',
        'st-pe-anim-twisty',
        track.hasChildren ? (expanded.has(track.id) ? 'v' : '>') : '',
      );
      if (track.hasChildren) {
        twisty.addEventListener('click', (ev) => {
          ev.stopPropagation();
          if (expanded.has(track.id)) {
            expanded.delete(track.id);
            const curTrack = tracks.find((t) => t.id === selectedTrackId);
            if (curTrack && !isTrackVisible(curTrack)) {
              selectedTrackId = track.id;
            }
          } else {
            expanded.add(track.id);
          }
          updateAll();
        });
      }

      const label = h('span', undefined, track.label);
      label.style.flex = '1 1 auto';
      label.style.overflow = 'hidden';
      label.style.textOverflow = 'ellipsis';
      label.style.whiteSpace = 'nowrap';
      row.append(twisty, label);
      if (!defaultTrackIds.has(track.id)) {
        const rmBtn = h('button', 'st-pe-btn st-pe-btn-icon', 'x');
        rmBtn.title = `Remove track ${track.label}`;
        rmBtn.style.height = '16px';
        rmBtn.style.minWidth = '18px';
        rmBtn.style.padding = '0 3px';
        rmBtn.addEventListener('click', (ev) => {
          ev.stopPropagation();
          const idx = tracks.findIndex((t) => t.id === track.id);
          if (idx >= 0) tracks.splice(idx, 1);
          keyframes.delete(track.id);
          if (selectedKey && selectedKey.trackId === track.id) selectedKey = null;
          if (selectedTrackId === track.id) {
            selectedTrackId = tracks[0]?.id ?? 'HumanoidRootPart';
          }
          ctx.onStatus?.(`Removed animation track: ${track.label}`);
          ctx.onChange?.();
          updateAll();
        });
        row.appendChild(rmBtn);
      }
      row.addEventListener('click', () => {
        selectedTrackId = track.id;
        updateAll();
      });
      trackListEl.appendChild(row);
    }
    trackListEl.scrollTop = prevScroll;
  }

  function renderLanes(visible: RigTrackNode[]): void {
    const prevScroll = lanesEl.scrollTop;
    lanesEl.innerHTML = '';

    if (looping && loopEndFrame > loopStartFrame) {
      const laneLoop = h('div', 'st-pe-anim-loop-region');
      const leftPct = frameToPercent(loopStartFrame);
      const rightPct = frameToPercent(loopEndFrame);
      laneLoop.style.left = `${leftPct}%`;
      laneLoop.style.width = `${Math.max(0, rightPct - leftPct)}%`;
      lanesEl.appendChild(laneLoop);
    }

    for (const track of visible) {
      const lane = h('div', 'st-pe-anim-lane');
      if (track.id === selectedTrackId) lane.classList.add('is-selected');
      const ks = keyframes.get(track.id);
      if (ks) {
        const sorted = Array.from(ks)
          .filter((frame) => frame <= endFrame)
          .sort((a, b) => a - b);
        for (const frame of sorted) {
          const kf = h('div', 'st-pe-anim-keyframe');
          const em = getEasing(track.id, frame);
          kf.style.left = `${frameToPercent(frame)}%`;
          kf.title = `${track.label} @ ${formatTimecode(frame, fps)} [${em.style} ${em.direction}] (drag to move)`;
          if (selectedKey && selectedKey.trackId === track.id && selectedKey.frame === frame) {
            kf.classList.add('is-selected');
          }
          kf.addEventListener('pointerdown', (ev) => {
            ev.stopPropagation();
            selectedTrackId = track.id;
            selectedKey = { trackId: track.id, frame };
            currentFrame = frame;
            const otherFrames = Array.from(keyframes.get(track.id) ?? []).filter((f) => f !== frame);
            draggingKey = {
              trackId: track.id,
              origFrame: frame,
              curFrame: frame,
              laneEl: lane,
              moved: false,
              otherFrames,
              easing: keyframeEasing.get(easingKey(track.id, frame)),
            };
            updateAll();
          });
          kf.addEventListener('click', (ev) => {
            ev.stopPropagation();
          });
          lane.appendChild(kf);
        }
      }
      lane.addEventListener('dblclick', (ev) => {
        pushUndoSnapshot();
        const rect = lane.getBoundingClientRect();
        const frame = clientXToFrame(ev.clientX, rect);
        const set = keyframes.get(track.id) ?? new Set<number>();
        if (set.has(frame)) {
          set.delete(frame);
          if (selectedKey && selectedKey.trackId === track.id && selectedKey.frame === frame) {
            selectedKey = null;
          }
        } else {
          set.add(frame);
          selectedKey = { trackId: track.id, frame };
        }
        keyframes.set(track.id, set);
        selectedTrackId = track.id;
        currentFrame = frame;
        ctx.onChange?.();
        updateAll();
      });
      lanesEl.appendChild(lane);
    }

    const ph = h('div', 'st-pe-anim-playhead');
    ph.style.left = `${frameToPercent(currentFrame)}%`;
    lanesEl.appendChild(ph);
    lanesEl.scrollTop = prevScroll;
  }

  function deleteSelectedKeyframe(): void {
    if (!selectedKey) return;
    pushUndoSnapshot();
    const set = keyframes.get(selectedKey.trackId);
    if (set) {
      set.delete(selectedKey.frame);
    }
    ctx.onStatus?.(
      `Deleted Keyframe: ${selectedKey.trackId} @ ${formatTimecode(selectedKey.frame, fps)}`,
    );
    selectedKey = null;
    ctx.onChange?.();
    updateAll();
  }

  function updateAll(): void {
    updateTransportButtons();
    renderRuler();
    const visible = tracks.filter(isTrackVisible);
    renderTrackList(visible);
    if (curveEditorOpen) {
      if (lanesEl.parentElement) timelinePane.removeChild(lanesEl);
      if (!curvesWrap.parentElement) timelinePane.appendChild(curvesWrap);
      renderCurveSvg();
    } else {
      if (curvesWrap.parentElement) timelinePane.removeChild(curvesWrap);
      if (!lanesEl.parentElement) timelinePane.appendChild(lanesEl);
      renderLanes(visible);
    }
  }

  function stopPlayback(): void {
    playing = false;
    if (rafId) {
      const cancelRaf = win?.cancelAnimationFrame?.bind(win) ?? globalThis.cancelAnimationFrame;
      if (typeof cancelRaf === 'function') cancelRaf(rafId);
      rafId = 0;
    }
    updateTransportButtons();
  }

  function togglePlayback(): void {
    if (playing) {
      stopPlayback();
      return;
    }
    if (!looping && currentFrame >= endFrame) {
      currentFrame = 0;
    }
    playing = true;
    lastTickMs = typeof performance !== 'undefined' ? performance.now() : Date.now();
    updateTransportButtons();
    const reqRaf = win?.requestAnimationFrame?.bind(win) ?? globalThis.requestAnimationFrame;
    if (typeof reqRaf === 'function') {
      rafId = reqRaf(stepPlayback);
    }
  }

  function stepPlayback(nowMs: number): void {
    if (!playing) return;
    const dtSec = Math.max(0, (nowMs - lastTickMs) / 1000);
    lastTickMs = nowMs;
    const next = currentFrame + dtSec * fps * playbackSpeed;
    const activeStart = looping ? Math.min(loopStartFrame, loopEndFrame) : 0;
    const activeEnd = looping ? Math.max(activeStart + 1, Math.min(endFrame, loopEndFrame)) : endFrame;
    if (next >= activeEnd) {
      if (looping) {
        const span = Math.max(1, activeEnd - activeStart);
        currentFrame = activeStart + ((next - activeStart) % span);
      } else {
        currentFrame = endFrame;
        stopPlayback();
        updateAll();
        return;
      }
    } else if (looping && next < activeStart) {
      currentFrame = activeStart;
    } else {
      currentFrame = next;
    }
    updateAll();
    const reqRaf = win?.requestAnimationFrame?.bind(win) ?? globalThis.requestAnimationFrame;
    if (typeof reqRaf === 'function') {
      rafId = reqRaf(stepPlayback);
    }
  }

  btnFirst.addEventListener('click', () => {
    currentFrame = looping && currentFrame > loopStartFrame ? loopStartFrame : 0;
    updateAll();
  });
  btnLast.addEventListener('click', () => {
    currentFrame = looping && currentFrame < loopEndFrame ? loopEndFrame : endFrame;
    updateAll();
  });
  btnPrev.addEventListener('click', () => {
    const keys = allKeyFramesSorted();
    const prev = [...keys].reverse().find((f) => f < Math.round(currentFrame));
    currentFrame = prev ?? 0;
    updateAll();
  });
  btnNext.addEventListener('click', () => {
    const keys = allKeyFramesSorted();
    const next = keys.find((f) => f > Math.round(currentFrame));
    currentFrame = next ?? endFrame;
    updateAll();
  });
  btnPlay.addEventListener('click', togglePlayback);
  btnLoop.addEventListener('click', () => {
    looping = !looping;
    updateTransportButtons();
  });
  btnIk.addEventListener('click', () => {
    if (!ikEnabled) {
      ikEnabled = true;
      ikMode = 'Full Body';
    } else if (ikMode === 'Full Body') {
      ikMode = 'Body Part';
    } else {
      ikEnabled = false;
    }
    ctx.onStatus?.(ikEnabled ? `IK Mode: ${ikMode}` : 'Disable IK');
    updateTransportButtons();
  });
  btnCurves.addEventListener('click', () => {
    curveEditorOpen = !curveEditorOpen;
    updateAll();
  });
  btnExportClip.addEventListener('click', () => {
    const payload = {
      className: 'KeyframeSequence',
      name: clipName.value.trim() || 'Untitled Animation Clip',
      rigType,
      fps,
      endFrame,
      loop: looping,
      priority,
      tracks: tracks.map((t) => ({
        id: t.id,
        keyframes: Array.from(keyframes.get(t.id) ?? [])
          .sort((a, b) => a - b)
          .map((frame) => ({ frame, ...getEasing(t.id, frame) })),
      })),
      events: Array.from(animEvents.entries())
        .sort((a, b) => a[0] - b[0])
        .map(([frame, name]) => ({ frame, name })),
    };
    const json = JSON.stringify(payload, null, 2);
    try {
      const nav = (win as unknown as { navigator?: Navigator } | null)?.navigator;
      nav?.clipboard?.writeText?.(json);
    } catch {
      // Clipboard may be unavailable in headless contexts.
    }
    ctx.onStatus?.(
      `Exported "${payload.name}" (${payload.tracks.length} tracks, ${payload.events.length} event(s))`,
    );
  });
  btnResetClip.addEventListener('click', () => {
    stopPlayback();
    const preset = rigType === 'R6' ? R6_RIG_TRACKS : DEFAULT_RIG_TRACKS;
    tracks.length = 0;
    defaultTrackIds.clear();
    keyframes.clear();
    keyframeEasing.clear();
    animEvents.clear();
    expanded.clear();
    for (const t of preset) {
      tracks.push({ ...t });
      defaultTrackIds.add(t.id);
      keyframes.set(t.id, new Set<number>(t.defaultKeys));
      if (t.hasChildren) expanded.add(t.id);
    }
    currentFrame = 0;
    loopStartFrame = 0;
    loopEndFrame = endFrame;
    selectedTrackId = tracks[0]?.id ?? 'HumanoidRootPart';
    selectedKey = null;
    ctx.onStatus?.(`Reset Animation Clip (${rigType})`);
    ctx.onChange?.();
    updateAll();
  });
  btnAddKey.addEventListener('click', () => {
    pushUndoSnapshot();
    const set = keyframes.get(selectedTrackId) ?? new Set<number>();
    const f = Math.round(currentFrame);
    set.add(f);
    keyframes.set(selectedTrackId, set);
    selectedKey = { trackId: selectedTrackId, frame: f };
    ctx.onStatus?.(`Add Keyframe Here: ${selectedTrackId} @ ${formatTimecode(f, fps)}`);
    ctx.onChange?.();
    updateAll();
  });
  btnDelKey.addEventListener('click', deleteSelectedKeyframe);
  btnClearTrackKeys.addEventListener('click', () => {
    const set = keyframes.get(selectedTrackId);
    if (!set || set.size === 0) return;
    pushUndoSnapshot();
    const removed = set.size;
    set.clear();
    for (const k of Array.from(keyframeEasing.keys())) {
      if (k.startsWith(`${selectedTrackId}:`)) keyframeEasing.delete(k);
    }
    if (selectedKey && selectedKey.trackId === selectedTrackId) selectedKey = null;
    ctx.onStatus?.(`Cleared ${removed} keyframe(s) on ${selectedTrackId}`);
    ctx.onChange?.();
    updateAll();
  });
  trackSearchInp.addEventListener('input', () => {
    trackFilter = trackSearchInp.value;
    updateAll();
  });
  trackSearchInp.addEventListener('keydown', (ev) => {
    if (ev.key === 'Escape' && trackSearchInp.value) {
      ev.preventDefault();
      trackSearchInp.value = '';
      trackFilter = '';
      updateAll();
    }
  });
  btnAddEvent.addEventListener('click', () => {
    pushUndoSnapshot();
    const f = Math.round(currentFrame);
    const evName = animEvents.get(f) ?? `Event_${animEvents.size + 1}`;
    animEvents.set(f, evName);
    ctx.onStatus?.(`Added Animation Event "${evName}" @ ${formatTimecode(f, fps)}`);
    ctx.onChange?.();
    updateAll();
  });
  btnUndo.addEventListener('click', () => {
    popUndoSnapshot();
  });
  btnRedo.addEventListener('click', () => {
    popRedoSnapshot();
  });
  speedSelect.addEventListener('change', () => {
    playbackSpeed = Math.max(0.1, Math.min(4, Number(speedSelect.value) || 1));
    ctx.onStatus?.(`Playback Speed: ${playbackSpeed}x`);
  });
  rigSelect.addEventListener('change', () => {
    const nextRig = rigSelect.value === 'R6' ? 'R6' : 'R15';
    if (nextRig === rigType) return;
    rigType = nextRig;
    const preset = rigType === 'R6' ? R6_RIG_TRACKS : DEFAULT_RIG_TRACKS;
    tracks.length = 0;
    defaultTrackIds.clear();
    keyframes.clear();
    keyframeEasing.clear();
    expanded.clear();
    for (const t of preset) {
      tracks.push({ ...t });
      defaultTrackIds.add(t.id);
      keyframes.set(t.id, new Set<number>(t.defaultKeys));
      if (t.hasChildren) expanded.add(t.id);
    }
    selectedTrackId = tracks[0]?.id ?? 'HumanoidRootPart';
    selectedKey = null;
    loopStartFrame = 0;
    loopEndFrame = endFrame;
    ctx.onStatus?.(`Switched Rig Hierarchy to ${rigType}`);
    ctx.onChange?.();
    updateAll();
  });
  snapSelect.addEventListener('change', () => {
    snapMode = snapSelect.value as typeof snapMode;
    ctx.onStatus?.(`Timeline Snap: ${snapMode}`);
  });
  easingStyleSel.addEventListener('change', () => {
    if (!selectedKey) return;
    const prev = getEasing(selectedKey.trackId, selectedKey.frame);
    const nextStyle = easingStyleSel.value as PoseEasingStyle;
    keyframeEasing.set(easingKey(selectedKey.trackId, selectedKey.frame), {
      style: nextStyle,
      direction: prev.direction,
    });
    ctx.onStatus?.(`Easing Style: ${nextStyle}`);
    ctx.onChange?.();
    if (curveEditorOpen) renderCurveSvg();
  });
  easingDirSel.addEventListener('change', () => {
    if (!selectedKey) return;
    const prev = getEasing(selectedKey.trackId, selectedKey.frame);
    const nextDir = easingDirSel.value as PoseEasingDirection;
    keyframeEasing.set(easingKey(selectedKey.trackId, selectedKey.frame), {
      style: prev.style,
      direction: nextDir,
    });
    ctx.onStatus?.(`Easing Direction: ${nextDir}`);
    ctx.onChange?.();
    if (curveEditorOpen) renderCurveSvg();
  });
  btnAddTrack.addEventListener('click', () => {
    const customName = `Track_${tracks.length + 1}`;
    tracks.push({
      id: customName,
      label: customName,
      depth: 1,
      parentId: 'HumanoidRootPart',
      hasChildren: false,
      defaultKeys: [0],
    });
    keyframes.set(customName, new Set<number>([Math.round(currentFrame)]));
    expanded.add('HumanoidRootPart');
    selectedTrackId = customName;
    ctx.onChange?.();
    updateAll();
  });
  timecodeEl.addEventListener('change', () => {
    const parsed = parseTimecodeInput(timecodeEl.value, fps, endFrame);
    if (parsed !== null) {
      currentFrame = parsed;
      updateAll();
    } else {
      timecodeEl.value = formatTimecode(currentFrame, fps);
    }
  });
  lengthInput.addEventListener('change', () => {
    const nextEnd = Math.max(1, Math.min(7200, Math.round(Number(lengthInput.value) || endFrame)));
    const wasAtEnd = loopEndFrame >= endFrame;
    endFrame = nextEnd;
    loopEndFrame = wasAtEnd ? endFrame : Math.min(endFrame, loopEndFrame);
    loopStartFrame = Math.min(loopStartFrame, Math.max(0, loopEndFrame - 1));
    currentFrame = Math.min(endFrame, currentFrame);
    ctx.onChange?.();
    updateAll();
  });
  fpsSelect.addEventListener('change', () => {
    const nextFps = Math.max(1, Math.min(120, Number(fpsSelect.value) || 30));
    const ratio = nextFps / fps;
    endFrame = Math.max(nextFps, Math.round(endFrame * ratio));
    loopStartFrame = Math.min(endFrame, Math.round(loopStartFrame * ratio));
    loopEndFrame = Math.min(endFrame, Math.max(loopStartFrame + 1, Math.round(loopEndFrame * ratio)));
    currentFrame = Math.min(endFrame, currentFrame * ratio);
    fps = nextFps;
    ctx.onChange?.();
    updateAll();
  });
  prioritySelect.addEventListener('change', () => {
    priority = prioritySelect.value as typeof priority;
    ctx.onStatus?.(`Set Animation Priority: ${priority}`);
    ctx.onChange?.();
    if (curveEditorOpen) renderCurveSvg();
  });

  // Synchronized vertical scroll between track hierarchy and keyframe lanes
  let syncingScroll = false;
  trackListEl.addEventListener('scroll', () => {
    if (syncingScroll) return;
    syncingScroll = true;
    lanesEl.scrollTop = trackListEl.scrollTop;
    syncingScroll = false;
  });
  lanesEl.addEventListener('scroll', () => {
    if (syncingScroll) return;
    syncingScroll = true;
    trackListEl.scrollTop = lanesEl.scrollTop;
    syncingScroll = false;
  });

  // Keyboard shortcuts scoped to Animation Editor
  root.addEventListener('keydown', (ev) => {
    if (!ev.key || ev.isComposing || ev.keyCode === 229) return;
    const target = ev.target as HTMLElement | null;
    if (target && (target.tagName === 'INPUT' || target.tagName === 'SELECT' || target.tagName === 'TEXTAREA')) {
      return;
    }
    if (ev.key === ' ') {
      ev.preventDefault();
      togglePlayback();
    } else if (ev.key === 'Delete' || ev.key === 'Backspace') {
      if (selectedKey) {
        ev.preventDefault();
        deleteSelectedKeyframe();
      }
    } else if (ev.key === 'ArrowLeft') {
      ev.preventDefault();
      currentFrame = Math.max(0, Math.round(currentFrame) - 1);
      updateAll();
    } else if (ev.key === 'ArrowRight') {
      ev.preventDefault();
      currentFrame = Math.min(endFrame, Math.round(currentFrame) + 1);
      updateAll();
    } else if ((ev.ctrlKey || ev.metaKey) && ev.shiftKey && ev.key.toLowerCase() === 'z') {
      if (popRedoSnapshot()) {
        ev.preventDefault();
      }
    } else if ((ev.ctrlKey || ev.metaKey) && ev.key.toLowerCase() === 'y') {
      if (popRedoSnapshot()) {
        ev.preventDefault();
      }
    } else if ((ev.ctrlKey || ev.metaKey) && ev.key.toLowerCase() === 'z') {
      if (popUndoSnapshot()) {
        ev.preventDefault();
      }
    } else if ((ev.ctrlKey || ev.metaKey) && ev.key.toLowerCase() === 'c') {
      const copyTarget =
        selectedKey ??
        (keyframes.get(selectedTrackId)?.has(Math.round(currentFrame))
          ? { trackId: selectedTrackId, frame: Math.round(currentFrame) }
          : null);
      if (copyTarget) {
        ev.preventDefault();
        copiedKeyframe = {
          trackId: copyTarget.trackId,
          easing: keyframeEasing.get(easingKey(copyTarget.trackId, copyTarget.frame)),
        };
        ctx.onStatus?.(`Copied Keyframe: ${copyTarget.trackId} @ ${formatTimecode(copyTarget.frame, fps)}`);
      }
    } else if ((ev.ctrlKey || ev.metaKey) && ev.key.toLowerCase() === 'v') {
      if (copiedKeyframe && keyframes.has(copiedKeyframe.trackId)) {
        ev.preventDefault();
        pushUndoSnapshot();
        const f = Math.round(currentFrame);
        keyframes.get(copiedKeyframe.trackId)!.add(f);
        if (copiedKeyframe.easing) {
          keyframeEasing.set(easingKey(copiedKeyframe.trackId, f), { ...copiedKeyframe.easing });
        }
        selectedTrackId = copiedKeyframe.trackId;
        selectedKey = { trackId: copiedKeyframe.trackId, frame: f };
        ctx.onStatus?.(`Pasted Keyframe: ${copiedKeyframe.trackId} @ ${formatTimecode(f, fps)}`);
        ctx.onChange?.();
        updateAll();
      }
    } else if (ev.key === ',') {
      ev.preventDefault();
      const keys = allKeyFramesSorted();
      const prev = [...keys].reverse().find((f) => f < Math.round(currentFrame));
      currentFrame = prev ?? 0;
      updateAll();
    } else if (ev.key === '.') {
      ev.preventDefault();
      const keys = allKeyFramesSorted();
      const next = keys.find((f) => f > Math.round(currentFrame));
      currentFrame = next ?? endFrame;
      updateAll();
    } else if (ev.key === 'Home') {
      ev.preventDefault();
      currentFrame = 0;
      updateAll();
    } else if (ev.key === 'End') {
      ev.preventDefault();
      currentFrame = endFrame;
      updateAll();
    }
  });

  // Ruler scrubbing, loop-region handles & keyframe dragging (non-destructive across intermediate frames)
  const onPointerMove = (ev: PointerEvent) => {
    if (draggingLoopEdge) {
      const f = Math.round(clientXToFrame(ev.clientX, rulerEl.getBoundingClientRect()));
      if (draggingLoopEdge === 'start') {
        loopStartFrame = Math.max(0, Math.min(f, Math.max(0, loopEndFrame - 1)));
      } else {
        loopEndFrame = Math.min(endFrame, Math.max(f, loopStartFrame + 1));
      }
      updateAll();
      return;
    }
    if (draggingKey) {
      const nextFrame = clientXToFrame(ev.clientX, draggingKey.laneEl.getBoundingClientRect());
      if (nextFrame !== draggingKey.curFrame) {
        const nextSet = new Set<number>(draggingKey.otherFrames);
        nextSet.add(nextFrame);
        keyframes.set(draggingKey.trackId, nextSet);
        draggingKey.curFrame = nextFrame;
        draggingKey.moved = true;
        selectedKey = { trackId: draggingKey.trackId, frame: nextFrame };
        currentFrame = nextFrame;
        updateAll();
      }
      return;
    }
    if (!scrubbing) return;
    currentFrame = clientXToFrame(ev.clientX, rulerEl.getBoundingClientRect());
    updateAll();
  };
  const onPointerUp = () => {
    if (draggingLoopEdge) {
      draggingLoopEdge = null;
      ctx.onStatus?.(
        `Loop Region: ${formatTimecode(loopStartFrame, fps)} - ${formatTimecode(loopEndFrame, fps)}`,
      );
      ctx.onChange?.();
    }
    if (draggingKey) {
      const finished = draggingKey;
      draggingKey = null;
      if (finished.moved) {
        pushUndoSnapshot({
          keyframes: Array.from(keyframes.entries()).map(([k, s]) =>
            k === finished.trackId
              ? [k, [...finished.otherFrames, finished.origFrame]]
              : [k, Array.from(s)],
          ),
          easing: Array.from(keyframeEasing.entries()).map(([k, v]) => [k, { ...v }]),
          events: Array.from(animEvents.entries()),
        });
        keyframeEasing.delete(easingKey(finished.trackId, finished.origFrame));
        if (finished.easing) {
          keyframeEasing.set(easingKey(finished.trackId, finished.curFrame), finished.easing);
        }
        ctx.onStatus?.(
          `Moved Keyframe: ${finished.trackId} ${formatTimecode(finished.origFrame, fps)} -> ${formatTimecode(finished.curFrame, fps)}`,
        );
        ctx.onChange?.();
      }
    }
    scrubbing = false;
  };
  const onPointerCancel = () => {
    draggingLoopEdge = null;
    if (draggingKey && draggingKey.moved) {
      const restored = new Set<number>(draggingKey.otherFrames);
      restored.add(draggingKey.origFrame);
      keyframes.set(draggingKey.trackId, restored);
      selectedKey = { trackId: draggingKey.trackId, frame: draggingKey.origFrame };
      currentFrame = draggingKey.origFrame;
      draggingKey = null;
      updateAll();
    } else {
      draggingKey = null;
    }
    scrubbing = false;
  };
  rulerEl.addEventListener('pointerdown', (ev) => {
    scrubbing = true;
    currentFrame = clientXToFrame(ev.clientX, rulerEl.getBoundingClientRect());
    updateAll();
  });
  win?.addEventListener('pointermove', onPointerMove);
  win?.addEventListener('pointerup', onPointerUp);
  win?.addEventListener('pointercancel', onPointerCancel);

  updateAll();

  return () => {
    stopPlayback();
    win?.removeEventListener('pointermove', onPointerMove);
    win?.removeEventListener('pointerup', onPointerUp);
    win?.removeEventListener('pointercancel', onPointerCancel);
  };
}

interface TagEditorPersistentState {
  metaMap: Map<string, TagMeta>;
  registeredTags: Set<string>;
  worldViewEnabled: boolean;
  activeTag: string | null;
}

const tagEditorStateByStore = new WeakMap<TagEditorStore, TagEditorPersistentState>();

/**
 * Renders the TagEditor plugin view backed by TagEditorStore from studio-viz-modes.ts.
 */
export function renderTagEditorPluginView(
  container: HTMLElement,
  ctx: PluginEditorContext = {},
): () => void {
  const doc = container.ownerDocument || document;
  const h = <K extends keyof HTMLElementTagNameMap>(
    tag: K,
    className?: string,
    text?: string,
  ): HTMLElementTagNameMap[K] => el(tag, className, text, doc);

  injectPluginEditorStyles(doc);
  container.innerHTML = '';

  const store = ctx.tagStore ?? new TagEditorStore();
  let state = tagEditorStateByStore.get(store);
  if (!state) {
    state = {
      metaMap: new Map<string, TagMeta>(),
      registeredTags: new Set<string>(store.getAllTags()),
      worldViewEnabled: true,
      activeTag: store.getAllTags()[0] ?? null,
    };
    tagEditorStateByStore.set(store, state);
  }
  const { metaMap, registeredTags } = state;

  const root = h('div', 'st-pe-root st-pe-tag');
  root.tabIndex = 0;
  container.appendChild(root);

  let query = '';
  let countFilter: 'all' | 'used' | 'unused' = 'all';
  let groupFilter = 'All';
  let batching = false;

  const DEFAULT_PALETTE = [
    '#3399ff',
    '#ff7043',
    '#66bb6a',
    '#ab47bc',
    '#ffca28',
    '#26c6da',
    '#ef5350',
    '#ec407a',
    '#8d6e63',
    '#78909c',
  ];
  const TAG_ICON_PRESETS: ReadonlyArray<{ id: string; glyph: string; label: string }> = [
    { id: 'tag', glyph: '#', label: 'Tag' },
    { id: 'star', glyph: '*', label: 'Star' },
    { id: 'bolt', glyph: '!', label: 'Trigger' },
    { id: 'flag', glyph: 'F', label: 'Flag' },
    { id: 'shield', glyph: 'S', label: 'Shield' },
    { id: 'heart', glyph: '+', label: 'Health' },
    { id: 'eye', glyph: 'O', label: 'Vision' },
    { id: 'pin', glyph: 'P', label: 'Waypoint' },
  ];

  function ensureMeta(tag: string): TagMeta {
    let meta = metaMap.get(tag);
    if (!meta) {
      const idx = metaMap.size % DEFAULT_PALETTE.length;
      meta = {
        color: DEFAULT_PALETTE[idx],
        visible: true,
        drawMode: 'Outline',
        alwaysOnTop: false,
        group: 'None',
        icon: 'tag',
      };
      metaMap.set(tag, meta);
    }
    return meta;
  }

  function syncTagsFromInstances(): void {
    const instances = getInstances(ctx);
    if (instances.length === 0) return;
    batching = true;
    try {
      for (const inst of instances) {
        const rawTags = inst.properties?.Tags ?? inst.properties?.tags;
        if (rawTags === undefined || rawTags === null) continue;
        const list = Array.isArray(rawTags)
          ? rawTags.map((t) => String(t).trim()).filter(Boolean)
          : typeof rawTags === 'string'
            ? rawTags
                .split(',')
                .map((t) => t.trim())
                .filter(Boolean)
            : [];
        for (const t of list) {
          registeredTags.add(t);
          ensureMeta(t);
          store.addTag(inst.id, t);
        }
      }
    } finally {
      batching = false;
    }
  }

  function allTags(): string[] {
    const set = new Set<string>(registeredTags);
    for (const t of store.getAllTags()) set.add(t);
    return Array.from(set).sort((a, b) => a.localeCompare(b));
  }

  // Toolbar
  const toolbar = h('div', 'st-pe-toolbar');
  toolbar.appendChild(h('span', 'st-pe-title', 'Tag Editor'));

  const searchInput = h('input', 'st-pe-input st-pe-search');
  searchInput.type = 'search';
  searchInput.placeholder = 'Search';

  const countFilterSel = h('select', 'st-pe-select');
  countFilterSel.title = 'Filter tags by instance count';
  for (const optDef of [
    { value: 'all', label: 'All Tags' },
    { value: 'used', label: 'Used (>0)' },
    { value: 'unused', label: 'Unused (0)' },
  ] as const) {
    const opt = h('option', undefined, optDef.label);
    opt.value = optDef.value;
    countFilterSel.appendChild(opt);
  }

  const groupFilterSel = h('select', 'st-pe-select');
  groupFilterSel.title = 'Filter tags by group';

  function syncGroupFilterOptions(): void {
    const groups = new Set<string>();
    for (const m of metaMap.values()) {
      if (m.group && m.group !== 'None') groups.add(m.group);
    }
    const sortedGroups = Array.from(groups).sort((a, b) => a.localeCompare(b));
    if (groupFilter !== 'All' && !groups.has(groupFilter)) {
      groupFilter = 'All';
    }
    groupFilterSel.innerHTML = '';
    const allOpt = h('option', undefined, 'All Groups');
    allOpt.value = 'All';
    if (groupFilter === 'All') allOpt.selected = true;
    groupFilterSel.appendChild(allOpt);
    for (const g of sortedGroups) {
      const opt = h('option', undefined, g);
      opt.value = g;
      if (groupFilter === g) opt.selected = true;
      groupFilterSel.appendChild(opt);
    }
  }

  const newTagInput = h('input', 'st-pe-input');
  newTagInput.type = 'text';
  newTagInput.placeholder = 'New Tag';
  newTagInput.style.width = '120px';

  const btnAddTag = h('button', 'st-pe-btn', '+ Add Tag');
  btnAddTag.title = 'Register this tag';

  const btnWorldView = h('button', 'st-pe-btn', 'World View');
  btnWorldView.title = 'Toggle the tag visualizations in the world view.';
  btnWorldView.classList.toggle('is-active', state.worldViewEnabled);
  btnWorldView.setAttribute('aria-pressed', String(state.worldViewEnabled));

  const btnShowAllTags = h('button', 'st-pe-btn', 'Show All');
  btnShowAllTags.title = 'Make all registered tags visible in World View';
  const btnHideAllTags = h('button', 'st-pe-btn', 'Hide All');
  btnHideAllTags.title = 'Hide all registered tags in World View';
  const btnExportTags = h('button', 'st-pe-btn', 'Export');
  btnExportTags.title = 'Copy registered tags and metadata JSON to clipboard';

  toolbar.append(
    searchInput,
    countFilterSel,
    groupFilterSel,
    newTagInput,
    btnAddTag,
    h('span', 'st-pe-spacer'),
    btnShowAllTags,
    btnHideAllTags,
    btnExportTags,
    btnWorldView,
  );
  root.appendChild(toolbar);

  const listScroll = h('div', 'st-pe-scroll');
  const listEl = h('div', 'st-pe-tag-list');
  listEl.setAttribute('role', 'listbox');
  listEl.setAttribute('aria-label', 'Registered Tags');
  listScroll.appendChild(listEl);

  const settingsEl = h('div', 'st-pe-tag-settings');
  root.append(listScroll, settingsEl);

  function addNewTag(): void {
    const name = newTagInput.value.replace(/[\0\r\n]/g, '').trim();
    if (!name) return;
    const existed = registeredTags.has(name) || store.getAllTags().includes(name);
    registeredTags.add(name);
    ensureMeta(name);
    state!.activeTag = name;
    newTagInput.value = '';
    const sel = getSelectedIds(ctx);
    batching = true;
    try {
      for (const id of sel) {
        store.addTag(id, name);
      }
    } finally {
      batching = false;
    }
    ctx.onStatus?.(
      sel.length > 0
        ? `${existed ? 'Applied existing' : 'Registered'} tag "${name}" to ${sel.length} selected instance(s)`
        : existed
          ? `Selected existing tag "${name}"`
          : `Registered tag "${name}"`,
    );
    ctx.onChange?.();
    render();
  }

  function renameActiveTag(oldTag: string, rawNext: string): void {
    const next = rawNext.trim();
    if (!next || next === oldTag) return;
    const oldMeta = metaMap.get(oldTag);
    if (oldMeta) {
      metaMap.delete(oldTag);
      if (!metaMap.has(next)) metaMap.set(next, { ...oldMeta });
    }
    registeredTags.delete(oldTag);
    registeredTags.add(next);
    state!.activeTag = next;
    batching = true;
    let moved = 0;
    try {
      moved = store.renameTag(oldTag, next);
    } finally {
      batching = false;
    }
    ctx.onStatus?.(`Renamed tag "${oldTag}" -> "${next}" (${moved} instance(s) updated)`);
    ctx.onChange?.();
    render();
  }

  function renderSettings(): void {
    settingsEl.innerHTML = '';
    const tags = allTags();
    if (state!.activeTag && !tags.includes(state!.activeTag)) {
      state!.activeTag = tags[0] ?? null;
    }
    if (!state!.activeTag) {
      settingsEl.appendChild(h('div', 'st-pe-muted', 'Tag Settings: select a tag to configure.'));
      return;
    }
    const tag = state!.activeTag;
    const meta = ensureMeta(tag);
    settingsEl.appendChild(h('div', 'st-pe-title', `Settings for: ${tag}`));

    const rowRename = h('div', 'st-pe-field-row');
    rowRename.appendChild(h('span', 'st-pe-field-label', 'Name'));
    const renameInp = h('input', 'st-pe-input');
    renameInp.type = 'text';
    renameInp.value = tag;
    renameInp.style.flex = '1 1 auto';
    const btnRename = h('button', 'st-pe-btn', 'Rename');
    btnRename.title = 'Rename this tag across all tagged instances';
    const commitRename = () => renameActiveTag(tag, renameInp.value);
    btnRename.addEventListener('click', commitRename);
    renameInp.addEventListener('keydown', (ev) => {
      if (ev.key === 'Enter') commitRename();
    });
    rowRename.append(renameInp, btnRename);

    const rowGroup = h('div', 'st-pe-field-row');
    rowGroup.appendChild(h('span', 'st-pe-field-label', 'Group'));
    const groupInp = h('input', 'st-pe-input');
    groupInp.type = 'text';
    groupInp.value = meta.group === 'None' ? '' : meta.group;
    groupInp.placeholder = 'None';
    groupInp.style.flex = '1 1 auto';
    groupInp.addEventListener('change', () => {
      meta.group = groupInp.value.trim() || 'None';
      renderList();
      ctx.onChange?.();
    });
    rowGroup.appendChild(groupInp);

    const rowColor = h('div', 'st-pe-field-row');
    rowColor.appendChild(h('span', 'st-pe-field-label', 'Color'));
    const colorInput = h('input', 'st-pe-tag-swatch');
    colorInput.type = 'color';
    colorInput.value = meta.color;
    const colorHex = h('span', 'st-pe-mono', meta.color);
    colorInput.addEventListener('input', () => {
      meta.color = colorInput.value;
      colorHex.textContent = meta.color;
      renderList();
      ctx.onChange?.();
    });
    const paletteRow = h('div', 'st-pe-palette-row');
    for (const hex of DEFAULT_PALETTE) {
      const chip = h('button', 'st-pe-palette-chip');
      chip.type = 'button';
      chip.style.background = hex;
      chip.title = hex;
      chip.classList.toggle('is-active', meta.color.toLowerCase() === hex.toLowerCase());
      chip.addEventListener('click', () => {
        meta.color = hex;
        colorInput.value = hex;
        colorHex.textContent = hex;
        render();
        ctx.onChange?.();
      });
      paletteRow.appendChild(chip);
    }
    rowColor.append(colorInput, colorHex, paletteRow);

    const rowIcon = h('div', 'st-pe-field-row');
    rowIcon.appendChild(h('span', 'st-pe-field-label', 'Icon'));
    const iconSel = h('select', 'st-pe-select');
    iconSel.title = 'Select tag icon';
    for (const ic of TAG_ICON_PRESETS) {
      const opt = h('option', undefined, `[${ic.glyph}] ${ic.label}`);
      opt.value = ic.id;
      if ((meta.icon ?? 'tag') === ic.id) opt.selected = true;
      iconSel.appendChild(opt);
    }
    iconSel.addEventListener('change', () => {
      meta.icon = iconSel.value;
      renderList();
      ctx.onChange?.();
    });
    rowIcon.appendChild(iconSel);

    const rowViz = h('div', 'st-pe-field-row');
    rowViz.appendChild(h('span', 'st-pe-field-label', 'Visualize as'));
    const vizSel = h('select', 'st-pe-select');
    for (const mode of ['Box', 'Outline', 'Icon', 'Text'] as const) {
      const opt = h('option', undefined, mode);
      opt.value = mode;
      if (mode === meta.drawMode) opt.selected = true;
      vizSel.appendChild(opt);
    }
    vizSel.addEventListener('change', () => {
      meta.drawMode = vizSel.value as TagDrawMode;
      renderList();
      ctx.onChange?.();
    });
    rowViz.appendChild(vizSel);

    const rowTop = h('div', 'st-pe-field-row');
    rowTop.appendChild(h('span', 'st-pe-field-label', 'Always on top'));
    const topChk = doc.createElement('input');
    topChk.type = 'checkbox';
    topChk.checked = meta.alwaysOnTop;
    topChk.title = 'If checked the visual for this tag will draw above everything else.';
    topChk.addEventListener('change', () => {
      meta.alwaysOnTop = topChk.checked;
      ctx.onChange?.();
    });
    rowTop.appendChild(topChk);

    const rowActions = h('div', 'st-pe-field-row');
    const btnSelectTagged = h('button', 'st-pe-btn', 'Select Tagged Instances');
    btnSelectTagged.title = 'Select all instances with this tag in the explorer.';
    btnSelectTagged.addEventListener('click', () => {
      const ids = store.getTagged(tag);
      ctx.onSelectInstances?.(ids);
      ctx.onStatus?.(`Selected ${ids.length} instance(s) with tag "${tag}"`);
    });
    const btnClearTagged = h('button', 'st-pe-btn', 'Untag All');
    btnClearTagged.title = 'Remove this tag from all instances without deleting the tag';
    btnClearTagged.disabled = store.getTagged(tag).length === 0;
    btnClearTagged.addEventListener('click', () => {
      batching = true;
      let removed = 0;
      try {
        removed = store.deleteTag(tag);
      } finally {
        batching = false;
      }
      registeredTags.add(tag);
      ctx.onStatus?.(`Removed tag "${tag}" from ${removed} instance(s)`);
      ctx.onChange?.();
      render();
    });
    const btnDelete = h('button', 'st-pe-btn', 'Delete');
    btnDelete.title = 'Delete the selected Tag or Group';
    btnDelete.addEventListener('click', () => {
      registeredTags.delete(tag);
      metaMap.delete(tag);
      batching = true;
      try {
        store.deleteTag(tag);
      } finally {
        batching = false;
      }
      state!.activeTag = allTags()[0] ?? null;
      ctx.onStatus?.(`Deleted tag "${tag}"`);
      ctx.onChange?.();
      render();
    });
    rowActions.append(btnSelectTagged, btnClearTagged, btnDelete);

    settingsEl.append(rowRename, rowGroup, rowColor, rowIcon, rowViz, rowTop, rowActions);
  }

  function renderList(): void {
    syncGroupFilterOptions();
    listEl.innerHTML = '';
    const sel = getSelectedIds(ctx);
    const counts = store.getTagCounts();
    const filter = query.trim().toLowerCase();
    const all = allTags();
    const tags = all.filter((t) => {
      const cnt = counts[t] ?? 0;
      if (countFilter === 'used' && cnt <= 0) return false;
      if (countFilter === 'unused' && cnt > 0) return false;
      const meta = metaMap.get(t);
      if (groupFilter !== 'All' && (meta?.group ?? 'None') !== groupFilter) return false;
      if (!filter) return true;
      return (
        t.toLowerCase().includes(filter) ||
        Boolean(meta && meta.group !== 'None' && meta.group.toLowerCase().includes(filter))
      );
    });

    if (tags.length === 0) {
      listEl.appendChild(
        h(
          'div',
          'st-pe-empty',
          filter || countFilter !== 'all' || groupFilter !== 'All'
            ? `No tags match the current filter.`
            : 'No tags registered. Enter a name and click + Add Tag.',
        ),
      );
      return;
    }

    for (const tag of tags) {
      const meta = ensureMeta(tag);
      const row = h('div', 'st-pe-tag-row');
      row.setAttribute('role', 'option');
      row.setAttribute('aria-selected', String(tag === state!.activeTag));
      if (tag === state!.activeTag) row.classList.add('is-selected');

      const chk = doc.createElement('input');
      chk.type = 'checkbox';
      const hasCount = sel.filter((id) => store.hasTag(id, tag)).length;
      chk.disabled = sel.length === 0;
      chk.checked = sel.length > 0 && hasCount === sel.length;
      chk.indeterminate = sel.length > 0 && hasCount > 0 && hasCount < sel.length;
      chk.title =
        sel.length === 0
          ? 'Select one or more instances to apply this tag'
          : chk.checked
            ? 'Remove this tag from all selected instances'
            : 'Apply this tag to all selected Instances';
      chk.addEventListener('click', (ev) => ev.stopPropagation());
      chk.addEventListener('change', () => {
        const ids = getSelectedIds(ctx);
        if (ids.length === 0) return;
        batching = true;
        try {
          if (chk.checked) {
            for (const id of ids) store.addTag(id, tag);
          } else {
            for (const id of ids) store.removeTag(id, tag);
          }
        } finally {
          batching = false;
        }
        ctx.onChange?.();
        render();
      });

      const swatch = h('input', 'st-pe-tag-swatch');
      swatch.type = 'color';
      swatch.value = meta.color;
      swatch.title = 'Change the visualization color for this tag.';
      swatch.addEventListener('click', (ev) => ev.stopPropagation());
      swatch.addEventListener('input', () => {
        meta.color = swatch.value;
        if (tag === state!.activeTag) renderSettings();
        ctx.onChange?.();
      });

      const iconPreset = TAG_ICON_PRESETS.find((ic) => ic.id === (meta.icon ?? 'tag')) ?? TAG_ICON_PRESETS[0];
      const iconBadge = h('span', 'st-pe-badge st-pe-mono', iconPreset.glyph);
      iconBadge.title = `Icon: ${iconPreset.label}`;
      iconBadge.style.borderColor = meta.color;

      const nameEl = h('span', 'st-pe-tag-name', tag);
      const countBadge = h('span', 'st-pe-badge', String(counts[tag] ?? 0));

      const drawSel = h('select', 'st-pe-select');
      drawSel.title = 'The type of visual to draw when toggled for this tag.';
      for (const mode of ['Box', 'Outline', 'Icon', 'Text'] as const) {
        const opt = h('option', undefined, mode);
        opt.value = mode;
        if (mode === meta.drawMode) opt.selected = true;
        drawSel.appendChild(opt);
      }
      drawSel.addEventListener('click', (ev) => ev.stopPropagation());
      drawSel.addEventListener('change', () => {
        meta.drawMode = drawSel.value as TagDrawMode;
        if (tag === state!.activeTag) renderSettings();
        ctx.onChange?.();
      });

      const eyeBtn = h('button', 'st-pe-btn st-pe-btn-icon', meta.visible ? 'Eye' : 'Off');
      eyeBtn.title = 'Toggle Visibility';
      eyeBtn.setAttribute('aria-pressed', String(meta.visible));
      eyeBtn.classList.toggle('is-active', meta.visible && state!.worldViewEnabled);
      eyeBtn.addEventListener('click', (ev) => {
        ev.stopPropagation();
        meta.visible = !meta.visible;
        renderList();
        ctx.onChange?.();
      });

      row.append(chk, swatch, iconBadge, nameEl);
      if (meta.group && meta.group !== 'None') {
        row.appendChild(h('span', 'st-pe-badge', meta.group));
      }
      row.append(countBadge, drawSel, eyeBtn);
      row.addEventListener('click', () => {
        state!.activeTag = tag;
        render();
      });
      listEl.appendChild(row);
    }
  }

  function render(): void {
    renderList();
    renderSettings();
  }

  btnAddTag.addEventListener('click', addNewTag);
  newTagInput.addEventListener('keydown', (ev) => {
    if (ev.key === 'Enter') addNewTag();
  });
  searchInput.addEventListener('input', () => {
    query = searchInput.value;
    renderList();
  });
  countFilterSel.addEventListener('change', () => {
    countFilter = countFilterSel.value as typeof countFilter;
    renderList();
  });
  groupFilterSel.addEventListener('change', () => {
    groupFilter = groupFilterSel.value || 'All';
    renderList();
  });
  searchInput.addEventListener('keydown', (ev) => {
    if (ev.key === 'Escape' && searchInput.value) {
      ev.preventDefault();
      searchInput.value = '';
      query = '';
      renderList();
    }
  });
  root.addEventListener('keydown', (ev) => {
    if (!ev.key || ev.isComposing || ev.keyCode === 229) return;
    if ((ev.ctrlKey || ev.metaKey) && ev.key.toLowerCase() === 'f') {
      ev.preventDefault();
      searchInput.focus();
      return;
    }
    const target = ev.target as HTMLElement | null;
    if (target && (target.tagName === 'INPUT' || target.tagName === 'SELECT' || target.tagName === 'TEXTAREA')) {
      return;
    }
    const filter = query.trim().toLowerCase();
    const visible = allTags().filter((t) => {
      if (!filter) return true;
      const meta = metaMap.get(t);
      return (
        t.toLowerCase().includes(filter) ||
        Boolean(meta && meta.group !== 'None' && meta.group.toLowerCase().includes(filter))
      );
    });
    if (visible.length === 0) return;
    const curIdx = state!.activeTag ? visible.indexOf(state!.activeTag) : -1;
    if (ev.key === 'ArrowDown') {
      ev.preventDefault();
      state!.activeTag = visible[(curIdx + 1) % visible.length];
      render();
    } else if (ev.key === 'ArrowUp') {
      ev.preventDefault();
      state!.activeTag = visible[(curIdx - 1 + visible.length) % visible.length];
      render();
    } else if ((ev.key === 'Delete' || ev.key === 'Backspace') && state!.activeTag) {
      ev.preventDefault();
      const targetTag = state!.activeTag;
      registeredTags.delete(targetTag);
      metaMap.delete(targetTag);
      batching = true;
      try {
        store.deleteTag(targetTag);
      } finally {
        batching = false;
      }
      state!.activeTag = allTags()[0] ?? null;
      ctx.onStatus?.(`Deleted tag "${targetTag}"`);
      ctx.onChange?.();
      render();
    }
  });
  btnWorldView.addEventListener('click', () => {
    state!.worldViewEnabled = !state!.worldViewEnabled;
    btnWorldView.classList.toggle('is-active', state!.worldViewEnabled);
    btnWorldView.setAttribute('aria-pressed', String(state!.worldViewEnabled));
    ctx.onStatus?.(state!.worldViewEnabled ? 'World View enabled' : 'World View disabled');
    ctx.onChange?.();
    renderList();
  });
  btnShowAllTags.addEventListener('click', () => {
    for (const t of allTags()) ensureMeta(t).visible = true;
    ctx.onStatus?.('All tags shown');
    ctx.onChange?.();
    renderList();
  });
  btnHideAllTags.addEventListener('click', () => {
    for (const t of allTags()) ensureMeta(t).visible = false;
    ctx.onStatus?.('All tags hidden');
    ctx.onChange?.();
    renderList();
  });
  btnExportTags.addEventListener('click', () => {
    const win: Window | null = doc.defaultView || (typeof window !== 'undefined' ? window : null);
    const payload = allTags().map((t) => ({
      tag: t,
      ...ensureMeta(t),
      instances: store.getTagged(t),
    }));
    try {
      (win as unknown as { navigator?: Navigator } | null)?.navigator?.clipboard?.writeText?.(
        JSON.stringify(payload, null, 2),
      );
    } catch {
      // Clipboard may be unavailable in headless contexts.
    }
    ctx.onStatus?.(`Exported ${payload.length} tag(s)`);
  });

  const unsubscribe = store.subscribe(() => {
    if (!batching) render();
  });
  syncTagsFromInstances();
  render();

  return () => {
    unsubscribe();
  };
}

function parseStylePropertyInput(rawValue: string): StylePropertyValue {
  const raw = rawValue.trim();
  if (raw === 'true') return true;
  if (raw === 'false') return false;
  if (raw !== '' && !Number.isNaN(Number(raw))) return Number(raw);
  if (raw.startsWith('{') && raw.endsWith('}')) {
    try {
      const parsed = JSON.parse(raw);
      if (parsed && typeof parsed === 'object') return parsed as StylePropertyValue;
    } catch {
      // Keep raw string if not valid JSON.
    }
  }
  return raw;
}

function buildPreviewGuiNodeForSelector(selector: string): {
  node: GuiStyleNode;
  activeStates: string[];
  pseudoInstance: string | null;
} {
  const parsed = parseSelector(selector);
  const first = parsed.selectors[0];
  if (!first || first.segments.length === 0) {
    return {
      node: {
        name: 'PreviewNode',
        className: selector.match(/^[A-Za-z0-9_]+/)?.[0] ?? 'TextButton',
        tags: Array.from(selector.matchAll(/\.([A-Za-z0-9_-]+)/g)).map((m) => m[1]),
      },
      activeStates: [],
      pseudoInstance: null,
    };
  }
  let parent: GuiStyleNode | null = null;
  let current: GuiStyleNode | null = null;
  let activeStates: string[] = [];
  let pseudoInstance: string | null = null;
  for (let i = 0; i < first.segments.length; i += 1) {
    const seg = first.segments[i].compound as typeof first.segments[number]['compound'] & {
      attributes?: Array<{ name: string; operator?: string; value?: unknown }>;
    };
    const isTarget = i === first.segments.length - 1;
    const attrs: Record<string, unknown> = {};
    if (Array.isArray(seg.attributes)) {
      for (const a of seg.attributes) {
        if (!a?.name) continue;
        if (a.operator === '!=') {
          attrs[a.name] = a.value === true ? false : '__other__';
        } else {
          attrs[a.name] = a.value !== undefined ? a.value : true;
        }
      }
    }
    const node: GuiStyleNode = {
      name: seg.id ?? (isTarget ? 'PreviewNode' : `Ancestor${i + 1}`),
      className: seg.className ?? (isTarget ? 'TextButton' : 'Frame'),
      tags: [...seg.tags],
      ...(Object.keys(attrs).length > 0 ? { attributes: attrs } : {}),
      parent,
    };
    if (isTarget) {
      activeStates = [...seg.pseudoStates];
      pseudoInstance = seg.pseudoInstance ?? null;
    }
    parent = node;
    current = node;
  }
  return { node: current!, activeStates, pseudoInstance };
}

/**
 * Renders the StyleEditor plugin view (StyleSheets -> StyleRule -> Tokens tree
 * plus Selector/Property editor) backed by studio-styling.ts.
 */
export function renderStyleEditorPluginView(
  container: HTMLElement,
  ctx: PluginEditorContext = {},
): () => void {
  const doc = container.ownerDocument || document;
  const h = <K extends keyof HTMLElementTagNameMap>(
    tag: K,
    className?: string,
    text?: string,
  ): HTMLElementTagNameMap[K] => el(tag, className, text, doc);

  injectPluginEditorStyles(doc);
  container.innerHTML = '';

  const root = h('div', 'st-pe-root st-pe-style');
  root.tabIndex = 0;
  container.appendChild(root);

  const sheets: StyleSheetNode[] =
    ctx.styleSheets && ctx.styleSheets.length > 0
      ? ctx.styleSheets
      : [
          createStyleSheet({
            id: 'sheet-base',
            name: 'BaseStyleSheet',
            tokens: {
              AccentColor: '#3399ff',
              SurfaceColor: '#252525',
              CornerRadius: 6,
            },
            rules: [
              createStyleRule({
                id: 'rule-btn',
                name: 'TextButton.Primary',
                selector: 'TextButton.Primary',
                priority: 1,
                index: 0,
                properties: {
                  BackgroundColor3: '$AccentColor',
                  TextColor3: '#ffffff',
                  TextSize: 14,
                  CornerRadius: 4,
                },
              }),
              createStyleRule({
                id: 'rule-frame',
                name: 'Frame.Card',
                selector: 'Frame.Card',
                priority: 0,
                index: 1,
                properties: {
                  BackgroundColor3: '$SurfaceColor',
                  BorderSizePixel: 1,
                  CornerRadius: 6,
                },
              }),
            ],
          }),
        ];

  type Selection =
    | { kind: 'sheet'; sheetId: string }
    | { kind: 'rule'; sheetId: string; ruleId: string }
    | { kind: 'query'; sheetId: string; queryId: string }
    | { kind: 'tokens'; sheetId: string };

  let selection: Selection =
    sheets[0]?.rules[0]
      ? { kind: 'rule', sheetId: sheets[0].id, ruleId: sheets[0].rules[0].id }
      : { kind: 'sheet', sheetId: sheets[0].id };
  let search = '';
  let nextSeq = sheets.length + 1;
  const previewPseudoStates = new Set<string>();
  let previewViewportSize: DisplaySize = 'Medium';

  const toolbar = h('div', 'st-pe-toolbar');
  toolbar.appendChild(h('span', 'st-pe-title', 'Style Editor'));
  const searchInput = h('input', 'st-pe-input st-pe-search');
  searchInput.type = 'search';
  searchInput.placeholder = 'Search';
  const btnNewSheet = h('button', 'st-pe-btn', '+ New StyleSheet');
  const btnNewRule = h('button', 'st-pe-btn', '+ StyleRule');
  const btnLink = h('button', 'st-pe-btn', 'Insert StyleLink');
  btnLink.title = 'Add StyleLink to root instance';
  toolbar.append(searchInput, h('span', 'st-pe-spacer'), btnNewSheet, btnNewRule, btnLink);
  root.appendChild(toolbar);

  const split = h('div', 'st-pe-split');
  const leftPane = h('div', 'st-pe-pane st-pe-pane-left');
  leftPane.appendChild(h('div', 'st-pe-pane-head', 'Design StyleSheets'));
  const treeScroll = h('div', 'st-pe-scroll');
  treeScroll.setAttribute('role', 'tree');
  treeScroll.setAttribute('aria-label', 'Design StyleSheets');
  leftPane.appendChild(treeScroll);

  const rightPane = h('div', 'st-pe-pane st-pe-pane-right');
  const rightScroll = h('div', 'st-pe-scroll');
  rightPane.appendChild(rightScroll);

  split.append(leftPane, rightPane);
  root.appendChild(split);

  function findSheet(id: string): StyleSheetNode | undefined {
    return sheets.find((s) => s.id === id);
  }

  function buildSheetMap(): Map<string, StyleSheetNode> {
    const map = new Map<string, StyleSheetNode>();
    for (const s of sheets) map.set(s.id, s);
    return map;
  }

  function collectAvailableTokens(sheet: StyleSheetNode): Set<string> {
    const effective = getEffectiveStyleTokens([sheet], buildSheetMap());
    return new Set<string>(Object.keys(effective));
  }

  function renderTree(): void {
    treeScroll.innerHTML = '';
    const q = search.trim().toLowerCase();

    for (const sheet of sheets) {
      const sheetMatches = !q || sheet.name.toLowerCase().includes(q);
      const matchingRules = sheet.rules.filter(
        (rule) =>
          sheetMatches ||
          rule.name.toLowerCase().includes(q) ||
          rule.selector.toLowerCase().includes(q),
      );
      const tokenKeys = Object.keys(sheet.tokens ?? {});
      const tokensMatch =
        sheetMatches ||
        'tokens'.includes(q) ||
        tokenKeys.some((k) => k.toLowerCase().includes(q));

      if (q && !sheetMatches && matchingRules.length === 0 && !tokensMatch) {
        continue;
      }

      const sheetRow = h('div', 'st-pe-tree-row');
      sheetRow.setAttribute('role', 'treeitem');
      sheetRow.setAttribute('aria-selected', String(selection.kind === 'sheet' && selection.sheetId === sheet.id));
      sheetRow.style.paddingLeft = '8px';
      if (selection.kind === 'sheet' && selection.sheetId === sheet.id) {
        sheetRow.classList.add('is-selected');
      }
      sheetRow.append(h('span', 'st-pe-badge', 'SS'), h('span', undefined, sheet.name));
      sheetRow.addEventListener('click', () => {
        selection = { kind: 'sheet', sheetId: sheet.id };
        render();
      });
      treeScroll.appendChild(sheetRow);

      for (const rule of matchingRules) {
        const ruleRow = h('div', 'st-pe-tree-row');
        const isRuleSel =
          selection.kind === 'rule' &&
          selection.sheetId === sheet.id &&
          selection.ruleId === rule.id;
        ruleRow.setAttribute('role', 'treeitem');
        ruleRow.setAttribute('aria-selected', String(isRuleSel));
        ruleRow.style.paddingLeft = '24px';
        if (isRuleSel) {
          ruleRow.classList.add('is-selected');
        }
        ruleRow.append(h('span', 'st-pe-badge', 'SR'), h('span', undefined, rule.selector || rule.name));
        if (rule.selectorError) {
          const errBadge = h('span', 'st-pe-badge st-pe-badge-err', '!');
          errBadge.title = rule.selectorError;
          ruleRow.appendChild(errBadge);
        }
        ruleRow.addEventListener('click', () => {
          selection = { kind: 'rule', sheetId: sheet.id, ruleId: rule.id };
          render();
        });
        treeScroll.appendChild(ruleRow);
      }

      for (const derive of sheet.derives ?? []) {
        const targetSheet = derive.styleSheetId ? findSheet(derive.styleSheetId) : derive.styleSheet;
        const deriveLabel = targetSheet ? targetSheet.name : derive.styleSheetId || derive.name;
        if (q && !sheetMatches && !deriveLabel.toLowerCase().includes(q)) continue;
        const dRow = h('div', 'st-pe-tree-row');
        dRow.style.paddingLeft = '24px';
        dRow.append(h('span', 'st-pe-badge', 'SD'), h('span', 'st-pe-muted', `Derive: ${deriveLabel}`));
        dRow.addEventListener('click', () => {
          selection = { kind: 'sheet', sheetId: sheet.id };
          render();
        });
        treeScroll.appendChild(dRow);
      }

      for (const styleQuery of sheet.queries ?? []) {
        if (q && !sheetMatches && !styleQuery.name.toLowerCase().includes(q)) continue;
        const qRow = h('div', 'st-pe-tree-row');
        qRow.style.paddingLeft = '24px';
        if (
          selection.kind === 'query' &&
          selection.sheetId === sheet.id &&
          selection.queryId === styleQuery.id
        ) {
          qRow.classList.add('is-selected');
        }
        qRow.append(
          h('span', 'st-pe-badge', 'SQ'),
          h('span', undefined, `${styleQuery.name} (${styleQuery.viewportDisplaySize})`),
        );
        qRow.addEventListener('click', () => {
          selection = { kind: 'query', sheetId: sheet.id, queryId: styleQuery.id };
          render();
        });
        treeScroll.appendChild(qRow);
      }

      if (tokensMatch) {
        const tokRow = h('div', 'st-pe-tree-row');
        tokRow.style.paddingLeft = '24px';
        if (selection.kind === 'tokens' && selection.sheetId === sheet.id) {
          tokRow.classList.add('is-selected');
        }
        tokRow.append(h('span', 'st-pe-badge', '$'), h('span', undefined, `Tokens (${tokenKeys.length})`));
        tokRow.addEventListener('click', () => {
          selection = { kind: 'tokens', sheetId: sheet.id };
          render();
        });
        treeScroll.appendChild(tokRow);
      }
    }

    if (treeScroll.childElementCount === 0) {
      treeScroll.appendChild(h('div', 'st-pe-empty', `No StyleSheets or rules match "${search.trim()}".`));
    }
  }

  function renderPreview(sheet: StyleSheetNode, rule: StyleRuleNode): HTMLElement {
    const wrap = h('div', 'st-pe-style-section');
    const headRow = h('div', 'st-pe-field-row');
    headRow.appendChild(h('span', 'st-pe-field-label', 'Preview'));

    for (const stDef of [
      { label: ':hover', keys: ['hover'] },
      { label: ':pressed', keys: ['pressed', 'press'] },
      { label: ':selected', keys: ['selected'] },
      { label: ':noninteractive', keys: ['noninteractive', 'disabled'] },
    ] as const) {
      const btn = h('button', 'st-pe-btn', stDef.label);
      const active = stDef.keys.some((k) => previewPseudoStates.has(k));
      btn.classList.toggle('is-active', active);
      btn.setAttribute('aria-pressed', String(active));
      btn.title = `Toggle ${stDef.label} pseudo-class preview`;
      btn.addEventListener('click', () => {
        if (active) {
          for (const k of stDef.keys) previewPseudoStates.delete(k);
        } else {
          for (const k of stDef.keys) previewPseudoStates.add(k);
        }
        refreshPreviewHost(sheet, rule);
      });
      headRow.appendChild(btn);
    }

    const mediaSel = h('select', 'st-pe-select');
    mediaSel.title = 'Preview @media / StyleQuery ViewportDisplaySize';
    for (const sz of ['Small', 'Medium', 'Large'] as const) {
      const opt = h('option', undefined, `@media ${sz}`);
      opt.value = sz;
      if (sz === previewViewportSize) opt.selected = true;
      mediaSel.appendChild(opt);
    }
    mediaSel.addEventListener('change', () => {
      previewViewportSize = mediaSel.value as DisplaySize;
      refreshPreviewHost(sheet, rule);
    });
    headRow.append(h('span', 'st-pe-spacer'), mediaSel);
    wrap.appendChild(headRow);

    if (rule.selectorError) {
      wrap.appendChild(h('div', 'st-pe-error', `Selector error: ${rule.selectorError}`));
      return wrap;
    }

    const { node: previewNode, activeStates, pseudoInstance } = buildPreviewGuiNodeForSelector(
      rule.selector,
    );
    const mergedStates = new Set<string>([...activeStates, ...previewPseudoStates]);
    const previewViewportVec =
      previewViewportSize === 'Small'
        ? { x: 480, y: 800 }
        : previewViewportSize === 'Large'
          ? { x: 1920, y: 1080 }
          : { x: 1024, y: 768 };
    const resolved = resolveGuiComputedStyle(previewNode, [sheet], mergedStates, {
      sheetMap: buildSheetMap(),
      queryContext: {
        viewportDisplaySize: previewViewportSize,
        viewportSize: previewViewportVec,
      },
    });
    const effectiveProps: Record<string, StylePropertyValue> = pseudoInstance
      ? {
          ...resolved.properties,
          ...(resolved.pseudoInstances[pseudoInstance] ?? {}),
        }
      : resolved.properties;
    const cssText = toCssDeclarations(effectiveProps);

    const box = h('div', 'st-pe-style-preview');
    const sample = h(
      'div',
      'st-pe-style-sample',
      pseudoInstance ? `Example (${pseudoInstance})` : 'Example Text!',
    );
    if (cssText) sample.style.cssText = cssText;
    const cssReadout = h('span', 'st-pe-mono st-pe-muted', cssText || '(no declarations)');
    box.append(sample, cssReadout);
    wrap.appendChild(box);
    wrap.appendChild(
      h(
        'div',
        'st-pe-muted',
        `Matched ${resolved.matchedRules.length} rule(s) across ${resolved.visitedSheets.length} sheet(s)`,
      ),
    );
    if (resolved.cyclesDetected.length > 0) {
      wrap.appendChild(
        h('div', 'st-pe-error', `StyleDerive cycle detected: ${resolved.cyclesDetected.join(' -> ')}`),
      );
    }
    return wrap;
  }

  function refreshPreviewHost(sheet: StyleSheetNode, rule: StyleRuleNode): void {
    const oldPrev = rightScroll.querySelector('.st-pe-style-preview-host');
    if (oldPrev) {
      const nextPrev = renderPreview(sheet, rule);
      nextPrev.classList.add('st-pe-style-preview-host');
      oldPrev.replaceWith(nextPrev);
    }
  }

  function renderInspector(): void {
    rightScroll.innerHTML = '';
    const sheet = findSheet(selection.sheetId);
    if (!sheet) {
      rightScroll.appendChild(h('div', 'st-pe-empty', 'Select a StyleSheet, StyleRule, or Tokens node.'));
      return;
    }

    if (selection.kind === 'sheet') {
      const sec = h('div', 'st-pe-style-section');
      sec.appendChild(h('div', 'st-pe-title', sheet.name));

      const nameRow = h('div', 'st-pe-field-row');
      nameRow.appendChild(h('span', 'st-pe-field-label', 'Name'));
      const nameInp = h('input', 'st-pe-input');
      nameInp.value = sheet.name;
      nameInp.style.flex = '1 1 auto';
      nameInp.addEventListener('change', () => {
        const next = nameInp.value.trim();
        if (!next) {
          nameInp.value = sheet.name;
          return;
        }
        sheet.name = next;
        ctx.onChange?.();
        render();
      });
      nameRow.appendChild(nameInp);

      sec.append(
        nameRow,
        h(
          'div',
          'st-pe-muted',
          `${sheet.rules.length} StyleRule(s), ${(sheet.derives ?? []).length} StyleDerive(s), ${Object.keys(sheet.tokens ?? {}).length} token(s)`,
        ),
      );

      // StyleDerive management
      const otherSheets = sheets.filter((s) => s.id !== sheet.id);
      const deriveSec = h('div', 'st-pe-style-section');
      deriveSec.appendChild(h('div', 'st-pe-title', 'StyleDerives'));
      const derives = (sheet.derives ??= []);
      if (derives.length === 0) {
        deriveSec.appendChild(h('div', 'st-pe-muted', 'No derived StyleSheets.'));
      } else {
        for (let dIdx = 0; dIdx < derives.length; dIdx += 1) {
          const d = derives[dIdx];
          const target = d.styleSheetId ? findSheet(d.styleSheetId) : d.styleSheet;
          const dRow = h('div', 'st-pe-field-row');
          dRow.appendChild(h('span', 'st-pe-mono', target?.name ?? d.styleSheetId ?? d.name));
          const prioBadge = h('span', 'st-pe-badge st-pe-mono', `P:${d.priority}`);
          const btnPDec = h('button', 'st-pe-btn', '-');
          btnPDec.title = 'Decrease StyleDerive priority';
          btnPDec.addEventListener('click', () => {
            d.priority -= 1;
            ctx.onChange?.();
            render();
          });
          const btnPInc = h('button', 'st-pe-btn', '+');
          btnPInc.title = 'Increase StyleDerive priority';
          btnPInc.addEventListener('click', () => {
            d.priority += 1;
            ctx.onChange?.();
            render();
          });
          const btnDUp = h('button', 'st-pe-btn', 'Up');
          btnDUp.disabled = dIdx <= 0;
          btnDUp.addEventListener('click', () => {
            if (dIdx <= 0) return;
            const [moved] = derives.splice(dIdx, 1);
            derives.splice(dIdx - 1, 0, moved);
            derives.forEach((x, i) => {
              x.index = i;
            });
            ctx.onChange?.();
            render();
          });
          const btnDDown = h('button', 'st-pe-btn', 'Down');
          btnDDown.disabled = dIdx >= derives.length - 1;
          btnDDown.addEventListener('click', () => {
            if (dIdx >= derives.length - 1) return;
            const [moved] = derives.splice(dIdx, 1);
            derives.splice(dIdx + 1, 0, moved);
            derives.forEach((x, i) => {
              x.index = i;
            });
            ctx.onChange?.();
            render();
          });
          const rmDerive = h('button', 'st-pe-btn', 'Remove');
          rmDerive.addEventListener('click', () => {
            const idx = derives.findIndex((x) => x.id === d.id);
            if (idx >= 0) derives.splice(idx, 1);
            derives.forEach((x, i) => {
              x.index = i;
            });
            ctx.onChange?.();
            render();
          });
          dRow.append(h('span', 'st-pe-spacer'), btnPDec, prioBadge, btnPInc, btnDUp, btnDDown, rmDerive);
          deriveSec.appendChild(dRow);
        }
      }
      if (otherSheets.length > 0) {
        const addDeriveRow = h('div', 'st-pe-field-row');
        const deriveSel = h('select', 'st-pe-select');
        for (const candidate of otherSheets) {
          const opt = h('option', undefined, candidate.name);
          opt.value = candidate.id;
          deriveSel.appendChild(opt);
        }
        deriveSel.value = otherSheets[0].id;
        const addDeriveBtn = h('button', 'st-pe-btn', '+ StyleDerive');
        addDeriveBtn.addEventListener('click', () => {
          const targetId = deriveSel.value || otherSheets[0]?.id;
          if (!targetId || derives.some((d) => d.styleSheetId === targetId)) return;
          const targetSheet = findSheet(targetId);
          derives.push(
            createStyleDerive({
              id: `derive-${sheet.id}-${nextSeq++}`,
              name: targetSheet ? `Derive_${targetSheet.name}` : 'StyleDerive',
              styleSheetId: targetId,
              index: derives.length,
            }),
          );
          ctx.onChange?.();
          render();
        });
        addDeriveRow.append(deriveSel, addDeriveBtn);
        deriveSec.appendChild(addDeriveRow);
      }

      const actRow = h('div', 'st-pe-field-row');
      const addQueryBtn = h('button', 'st-pe-btn', '+ StyleQuery');
      addQueryBtn.title = 'Add a responsive StyleQuery to this StyleSheet';
      addQueryBtn.addEventListener('click', () => {
        const queries = (sheet.queries ??= []);
        const seq = nextSeq++;
        const id = `query-${sheet.id}-${seq}`;
        queries.push(
          createStyleQuery({
            id,
            name: `StyleQuery${queries.length + 1}`,
            viewportDisplaySize: 'Medium',
          }),
        );
        selection = { kind: 'query', sheetId: sheet.id, queryId: id };
        ctx.onChange?.();
        render();
      });
      const copyCssBtn = h('button', 'st-pe-btn', 'Copy CSS');
      copyCssBtn.title = 'Copy compiled CSS rules for this StyleSheet';
      copyCssBtn.addEventListener('click', () => {
        const blocks: string[] = [];
        const sMap = buildSheetMap();
        for (const r of sheet.rules) {
          if (r.selectorError || !r.selector.trim()) continue;
          const { node, activeStates, pseudoInstance } = buildPreviewGuiNodeForSelector(r.selector);
          const resolved = resolveGuiComputedStyle(node, [sheet], activeStates, { sheetMap: sMap });
          const props = pseudoInstance
            ? { ...resolved.properties, ...(resolved.pseudoInstances[pseudoInstance] ?? {}) }
            : resolved.properties;
          const decls = toCssDeclarations(props);
          if (decls) blocks.push(`${r.selector} {\n  ${decls.split('; ').join(';\n  ')}\n}`);
        }
        const cssOut = blocks.join('\n\n');
        try {
          const win: Window | null = doc.defaultView || (typeof window !== 'undefined' ? window : null);
          (win as unknown as { navigator?: Navigator } | null)?.navigator?.clipboard?.writeText?.(cssOut);
        } catch {
          // Clipboard may be unavailable in headless contexts.
        }
        ctx.onStatus?.(`Copied CSS for ${blocks.length} rule(s) from "${sheet.name}"`);
      });
      actRow.append(addQueryBtn, copyCssBtn);

      if (sheets.length > 1) {
        const delSheetBtn = h('button', 'st-pe-btn', 'Delete StyleSheet');
        delSheetBtn.addEventListener('click', () => {
          const idx = sheets.findIndex((s) => s.id === sheet.id);
          if (idx >= 0) sheets.splice(idx, 1);
          for (const other of sheets) {
            if (other.derives) {
              other.derives = other.derives.filter((d) => d.styleSheetId !== sheet.id);
            }
          }
          const fallback = sheets[0];
          selection = fallback
            ? { kind: 'sheet', sheetId: fallback.id }
            : { kind: 'sheet', sheetId: '' };
          ctx.onStatus?.(`Deleted StyleSheet "${sheet.name}"`);
          ctx.onChange?.();
          render();
        });
        actRow.appendChild(delSheetBtn);
      }
      sec.appendChild(actRow);

      rightScroll.append(sec, deriveSec);
      return;
    }

    if (selection.kind === 'query') {
      const queries = sheet.queries ?? [];
      const queryNode = queries.find((q) => q.id === selection.queryId);
      if (!queryNode) {
        rightScroll.appendChild(h('div', 'st-pe-empty', 'StyleQuery not found.'));
        return;
      }
      const sec = h('div', 'st-pe-style-section');
      sec.appendChild(h('div', 'st-pe-title', `${sheet.name} > ${queryNode.name}`));

      const nameRow = h('div', 'st-pe-field-row');
      nameRow.appendChild(h('span', 'st-pe-field-label', 'Name'));
      const nameInp = h('input', 'st-pe-input');
      nameInp.value = queryNode.name;
      nameInp.style.flex = '1 1 auto';
      nameInp.addEventListener('change', () => {
        const next = nameInp.value.trim();
        if (next) {
          queryNode.name = next;
          ctx.onChange?.();
          render();
        } else {
          nameInp.value = queryNode.name;
        }
      });
      nameRow.appendChild(nameInp);

      const condRow = h('div', 'st-pe-field-row');
      condRow.appendChild(h('span', 'st-pe-field-label', 'Condition'));
      const condInp = h('input', 'st-pe-input st-pe-mono');
      const queryRec = queryNode as unknown as Record<string, unknown>;
      condInp.value = typeof queryRec.condition === 'string' ? queryRec.condition : '';
      condInp.placeholder = 'e.g. MaxWidth: 640 and PreferredInput: Touch';
      condInp.style.flex = '1 1 auto';
      const queryMatchBadge = h('span', 'st-pe-badge', '');
      const updateQueryMatchBadge = () => {
        const previewViewportVec =
          previewViewportSize === 'Small'
            ? { x: 480, y: 800 }
            : previewViewportSize === 'Large'
              ? { x: 1920, y: 1080 }
              : { x: 1024, y: 768 };
        const matched = evaluateStyleQuery(queryNode, {
          viewportDisplaySize: previewViewportSize,
          viewportSize: previewViewportVec,
          preferredInput: queryNode.preferredInput,
          preferredTextSize: queryNode.preferredTextSize,
          reducedMotionEnabled: queryNode.reducedMotionEnabled,
        });
        queryMatchBadge.textContent = matched ? `Active (${previewViewportSize})` : `Inactive (${previewViewportSize})`;
        queryMatchBadge.className = matched
          ? 'st-pe-badge st-pe-badge-ok'
          : 'st-pe-badge st-pe-badge-warn';
      };
      updateQueryMatchBadge();
      condInp.addEventListener('change', () => {
        queryRec.condition = condInp.value.trim();
        updateQueryMatchBadge();
        ctx.onChange?.();
      });
      condRow.append(condInp, queryMatchBadge);

      const dispRow = h('div', 'st-pe-field-row');
      dispRow.appendChild(h('span', 'st-pe-field-label', 'ViewportDisplaySize'));
      const dispSel = h('select', 'st-pe-select');
      for (const sz of ['Small', 'Medium', 'Large'] as const) {
        const opt = h('option', undefined, sz);
        opt.value = sz;
        if (sz === queryNode.viewportDisplaySize) opt.selected = true;
        dispSel.appendChild(opt);
      }
      dispSel.addEventListener('change', () => {
        queryNode.viewportDisplaySize = dispSel.value as DisplaySize;
        ctx.onChange?.();
        renderTree();
      });
      dispRow.appendChild(dispSel);

      const inputRow = h('div', 'st-pe-field-row');
      inputRow.appendChild(h('span', 'st-pe-field-label', 'PreferredInput'));
      const inputSel = h('select', 'st-pe-select');
      for (const pi of ['KeyboardAndMouse', 'Gamepad', 'Touch', 'MicroGamepad'] as const) {
        const opt = h('option', undefined, pi);
        opt.value = pi;
        if (pi === queryNode.preferredInput) opt.selected = true;
        inputSel.appendChild(opt);
      }
      inputSel.addEventListener('change', () => {
        queryNode.preferredInput = inputSel.value as PreferredInput;
        ctx.onChange?.();
      });
      inputRow.appendChild(inputSel);

      const textRow = h('div', 'st-pe-field-row');
      textRow.appendChild(h('span', 'st-pe-field-label', 'PreferredTextSize'));
      const textSel = h('select', 'st-pe-select');
      for (const ts of ['Medium', 'Large', 'Larger', 'Largest'] as const) {
        const opt = h('option', undefined, ts);
        opt.value = ts;
        if (ts === queryNode.preferredTextSize) opt.selected = true;
        textSel.appendChild(opt);
      }
      textSel.addEventListener('change', () => {
        queryNode.preferredTextSize = textSel.value as PreferredTextSize;
        ctx.onChange?.();
      });
      textRow.appendChild(textSel);

      const motionRow = h('div', 'st-pe-field-row');
      motionRow.appendChild(h('span', 'st-pe-field-label', 'ReducedMotion'));
      const motionChk = doc.createElement('input');
      motionChk.type = 'checkbox';
      motionChk.checked = queryNode.reducedMotionEnabled;
      motionChk.addEventListener('change', () => {
        queryNode.reducedMotionEnabled = motionChk.checked;
        ctx.onChange?.();
      });
      motionRow.appendChild(motionChk);

      const minSizeRow = h('div', 'st-pe-field-row');
      minSizeRow.appendChild(h('span', 'st-pe-field-label', 'MinSize (W, H)'));
      const minW = h('input', 'st-pe-input st-pe-mono');
      minW.type = 'number';
      minW.min = '0';
      minW.style.width = '72px';
      minW.value = String(Number.isFinite(queryNode.minSize?.x) ? queryNode.minSize.x : 0);
      const minH = h('input', 'st-pe-input st-pe-mono');
      minH.type = 'number';
      minH.min = '0';
      minH.style.width = '72px';
      minH.value = String(Number.isFinite(queryNode.minSize?.y) ? queryNode.minSize.y : 0);
      const syncMinSize = () => {
        queryNode.minSize = {
          x: Math.max(0, Number(minW.value) || 0),
          y: Math.max(0, Number(minH.value) || 0),
        };
        updateQueryMatchBadge();
        ctx.onChange?.();
      };
      minW.addEventListener('change', syncMinSize);
      minH.addEventListener('change', syncMinSize);
      minSizeRow.append(minW, minH);

      const maxSizeRow = h('div', 'st-pe-field-row');
      maxSizeRow.appendChild(h('span', 'st-pe-field-label', 'MaxSize (W, H)'));
      const maxW = h('input', 'st-pe-input st-pe-mono');
      maxW.type = 'number';
      maxW.min = '0';
      maxW.placeholder = 'Inf';
      maxW.style.width = '72px';
      maxW.value = Number.isFinite(queryNode.maxSize?.x) ? String(queryNode.maxSize.x) : '';
      const maxH = h('input', 'st-pe-input st-pe-mono');
      maxH.type = 'number';
      maxH.min = '0';
      maxH.placeholder = 'Inf';
      maxH.style.width = '72px';
      maxH.value = Number.isFinite(queryNode.maxSize?.y) ? String(queryNode.maxSize.y) : '';
      const syncMaxSize = () => {
        const wNum = maxW.value.trim() === '' ? Number.POSITIVE_INFINITY : Math.max(0, Number(maxW.value) || 0);
        const hNum = maxH.value.trim() === '' ? Number.POSITIVE_INFINITY : Math.max(0, Number(maxH.value) || 0);
        queryNode.maxSize = { x: wNum, y: hNum };
        updateQueryMatchBadge();
        ctx.onChange?.();
      };
      maxW.addEventListener('change', syncMaxSize);
      maxH.addEventListener('change', syncMaxSize);
      maxSizeRow.append(maxW, maxH);

      const delRow = h('div', 'st-pe-field-row');
      const delQueryBtn = h('button', 'st-pe-btn', 'Delete StyleQuery');
      delQueryBtn.addEventListener('click', () => {
        const idx = queries.findIndex((q) => q.id === queryNode.id);
        if (idx >= 0) queries.splice(idx, 1);
        selection = { kind: 'sheet', sheetId: sheet.id };
        ctx.onChange?.();
        render();
      });
      delRow.appendChild(delQueryBtn);

      sec.append(nameRow, condRow, dispRow, inputRow, textRow, minSizeRow, maxSizeRow, motionRow, delRow);
      rightScroll.appendChild(sec);
      return;
    }

    if (selection.kind === 'tokens') {
      const sec = h('div', 'st-pe-style-section');
      sec.appendChild(h('div', 'st-pe-title', `${sheet.name} > Tokens`));
      const tokens = (sheet.tokens ??= {});
      const table = h('table', 'st-pe-table');
      const thead = h('thead');
      thead.innerHTML = '<tr><th>Token</th><th>Value</th><th>Uses</th><th></th></tr>';
      table.appendChild(thead);
      const tbody = h('tbody');

      for (const [key, val] of Object.entries(tokens)) {
        const tr = h('tr');
        const tdKey = h('td', 'st-pe-mono', `$${key}`);
        const tdVal = h('td');
        const valWrap = h('div', 'st-pe-field-row');
        const strVal = typeof val === 'object' && val !== null ? JSON.stringify(val) : String(val ?? '');
        const inp = h('input', 'st-pe-input st-pe-mono');
        inp.value = strVal;
        inp.style.flex = '1 1 auto';
        if (/^#[0-9a-fA-F]{6}$/.test(strVal)) {
          const swatch = h('input', 'st-pe-tag-swatch');
          swatch.type = 'color';
          swatch.value = strVal;
          swatch.title = `Pick color for $${key}`;
          swatch.addEventListener('input', () => {
            inp.value = swatch.value;
            tokens[key] = swatch.value;
            ctx.onChange?.();
          });
          valWrap.appendChild(swatch);
        }
        inp.addEventListener('change', () => {
          tokens[key] = parseStylePropertyInput(inp.value);
          ctx.onChange?.();
          renderInspector();
        });
        valWrap.appendChild(inp);
        tdVal.appendChild(valWrap);

        const useCount = sheet.rules.reduce((acc, r) => {
          return acc + Object.values(r.properties).filter((v) => v === `$${key}`).length;
        }, 0);
        const tdUse = h('td');
        tdUse.appendChild(h('span', 'st-pe-badge', String(useCount)));

        const tdDel = h('td');
        const delBtn = h('button', 'st-pe-btn', 'Remove');
        delBtn.addEventListener('click', () => {
          delete tokens[key];
          ctx.onChange?.();
          render();
        });
        tdDel.appendChild(delBtn);
        tr.append(tdKey, tdVal, tdUse, tdDel);
        tbody.appendChild(tr);
      }
      table.appendChild(tbody);
      sec.appendChild(table);

      const addRow = h('div', 'st-pe-field-row');
      const kInp = h('input', 'st-pe-input');
      kInp.placeholder = '$TokenName';
      const vInp = h('input', 'st-pe-input');
      vInp.placeholder = 'Value';
      const addBtn = h('button', 'st-pe-btn', '+ Add Token');
      const errEl = h('div', 'st-pe-error');
      const commitAddToken = () => {
        const raw = kInp.value.trim();
        const cleaned = raw.startsWith('$') ? raw.slice(1) : raw;
        if (!/^[A-Za-z][A-Za-z0-9_-]*$/.test(cleaned)) {
          errEl.textContent =
            'Error: invalid token syntax (name must start with $ and can only contain alphanumeric characters)';
          return;
        }
        tokens[cleaned] = parseStylePropertyInput(vInp.value);
        ctx.onChange?.();
        render();
      };
      addBtn.addEventListener('click', commitAddToken);
      kInp.addEventListener('keydown', (ev) => {
        if (ev.key === 'Enter') commitAddToken();
      });
      vInp.addEventListener('keydown', (ev) => {
        if (ev.key === 'Enter') commitAddToken();
      });
      addRow.append(kInp, vInp, addBtn);
      sec.append(addRow, errEl);
      rightScroll.appendChild(sec);
      return;
    }

    const rule = sheet.rules.find((r) => r.id === selection.ruleId);
    if (!rule) {
      rightScroll.appendChild(h('div', 'st-pe-empty', 'StyleRule not found.'));
      return;
    }

    // Selector editor
    const selSec = h('div', 'st-pe-style-section');
    const selRow = h('div', 'st-pe-field-row');
    selRow.appendChild(h('span', 'st-pe-field-label', 'Selector'));
    const selInput = h('input', 'st-pe-input st-pe-mono');
    selInput.style.flex = '1 1 auto';
    selInput.value = rule.selector;
    const specBadge = h('span', 'st-pe-badge st-pe-mono', '');
    const updateSpecificityBadge = () => {
      const validation = validateStyleRule(rule);
      const parsed = parseSelector(rule.selector);
      const sp = parsed.selectors[0]?.specificity;
      if (!validation.valid || parsed.error || !sp) {
        specBadge.textContent = 'Invalid';
        specBadge.title = validation.error || parsed.error || 'Invalid selector';
        specBadge.className = 'st-pe-badge st-pe-badge-err st-pe-mono';
      } else {
        specBadge.textContent = `(${sp.ids},${sp.classesAndStates},${sp.typesAndPseudos})`;
        specBadge.title = `Selector specificity score: ${sp.score}`;
        specBadge.className = 'st-pe-badge st-pe-mono';
      }
    };
    updateSpecificityBadge();
    const errDiv = h('div', 'st-pe-error', rule.selectorError || '');

    selInput.addEventListener('input', () => {
      rule.selector = selInput.value;
      const parsed = parseSelector(rule.selector);
      rule.selectorError = parsed.error;
      errDiv.textContent = parsed.error;
      updateSpecificityBadge();
      renderTree();
      refreshPreviewHost(sheet, rule);
      ctx.onChange?.();
    });
    selRow.append(selInput, specBadge);

    const prioRow = h('div', 'st-pe-field-row');
    prioRow.appendChild(h('span', 'st-pe-field-label', 'Priority'));
    const prioVal = h('span', 'st-pe-mono', String(rule.priority));
    const btnDec = h('button', 'st-pe-btn', '-');
    btnDec.title = 'Decrease Priority';
    const btnInc = h('button', 'st-pe-btn', '+');
    btnInc.title = 'Increase Priority';
    const ruleIdx = sheet.rules.findIndex((r) => r.id === rule.id);
    const btnMoveUp = h('button', 'st-pe-btn', 'Up');
    btnMoveUp.title = 'Move StyleRule earlier in cascade order';
    btnMoveUp.disabled = ruleIdx <= 0;
    const btnMoveDown = h('button', 'st-pe-btn', 'Down');
    btnMoveDown.title = 'Move StyleRule later in cascade order';
    btnMoveDown.disabled = ruleIdx < 0 || ruleIdx >= sheet.rules.length - 1;
    btnMoveUp.addEventListener('click', () => {
      if (ruleIdx <= 0) return;
      const [moved] = sheet.rules.splice(ruleIdx, 1);
      sheet.rules.splice(ruleIdx - 1, 0, moved);
      sheet.rules.forEach((r, i) => {
        r.index = i;
      });
      ctx.onChange?.();
      render();
    });
    btnMoveDown.addEventListener('click', () => {
      if (ruleIdx < 0 || ruleIdx >= sheet.rules.length - 1) return;
      const [moved] = sheet.rules.splice(ruleIdx, 1);
      sheet.rules.splice(ruleIdx + 1, 0, moved);
      sheet.rules.forEach((r, i) => {
        r.index = i;
      });
      ctx.onChange?.();
      render();
    });
    const btnDupRule = h('button', 'st-pe-btn', 'Duplicate');
    btnDupRule.title = 'Duplicate this StyleRule';
    const btnDelRule = h('button', 'st-pe-btn', 'Delete Rule');
    btnDelRule.title = 'Delete this StyleRule';
    btnDec.addEventListener('click', () => {
      rule.priority -= 1;
      prioVal.textContent = String(rule.priority);
      refreshPreviewHost(sheet, rule);
      ctx.onChange?.();
    });
    btnInc.addEventListener('click', () => {
      rule.priority += 1;
      prioVal.textContent = String(rule.priority);
      refreshPreviewHost(sheet, rule);
      ctx.onChange?.();
    });
    btnDupRule.addEventListener('click', () => {
      const seq = nextSeq++;
      const copyId = `rule-${sheet.id}-${seq}`;
      const copy = createStyleRule({
        id: copyId,
        name: `${rule.name} Copy`,
        selector: rule.selector,
        priority: rule.priority,
        index: sheet.rules.length,
        properties: { ...rule.properties },
      });
      sheet.rules.push(copy);
      selection = { kind: 'rule', sheetId: sheet.id, ruleId: copyId };
      ctx.onStatus?.(`Duplicated StyleRule "${rule.selector || rule.name}"`);
      ctx.onChange?.();
      render();
    });
    btnDelRule.addEventListener('click', () => {
      const idx = sheet.rules.findIndex((r) => r.id === rule.id);
      if (idx >= 0) sheet.rules.splice(idx, 1);
      sheet.rules.forEach((r, i) => {
        r.index = i;
      });
      selection = sheet.rules[0]
        ? { kind: 'rule', sheetId: sheet.id, ruleId: sheet.rules[0].id }
        : { kind: 'sheet', sheetId: sheet.id };
      ctx.onStatus?.(`Deleted StyleRule "${rule.selector || rule.name}"`);
      ctx.onChange?.();
      render();
    });
    prioRow.append(
      btnDec,
      prioVal,
      btnInc,
      btnMoveUp,
      btnMoveDown,
      h('span', 'st-pe-spacer'),
      btnDupRule,
      btnDelRule,
    );

    selSec.append(selRow, prioRow, errDiv);
    rightScroll.appendChild(selSec);

    // Property table
    const propSec = h('div', 'st-pe-style-section');
    const btnClearProps = h('button', 'st-pe-btn', 'Clear All');
    btnClearProps.title = 'Remove all properties from this StyleRule';
    btnClearProps.disabled = Object.keys(rule.properties).length === 0;
    btnClearProps.addEventListener('click', () => {
      rule.properties = {};
      ctx.onStatus?.(`Cleared properties on "${rule.selector || rule.name}"`);
      ctx.onChange?.();
      renderInspector();
    });
    const propHead = h('div', 'st-pe-field-row');
    propHead.append(h('div', 'st-pe-title', 'Properties'), h('span', 'st-pe-spacer'), btnClearProps);
    propSec.appendChild(propHead);
    const table = h('table', 'st-pe-table');
    table.innerHTML = '<thead><tr><th>Property</th><th>Value</th><th></th></tr></thead>';
    const tbody = h('tbody');

    const knownTokens = collectAvailableTokens(sheet);
    for (const [key, val] of Object.entries(rule.properties)) {
      const tr = h('tr');
      tr.appendChild(h('td', 'st-pe-mono', key));
      const tdVal = h('td');
      const vInp = h('input', 'st-pe-input st-pe-mono');
      vInp.style.width = '100%';
      vInp.value = typeof val === 'object' && val !== null ? JSON.stringify(val) : String(val ?? '');
      vInp.addEventListener('change', () => {
        rule.properties[key] = parseStylePropertyInput(vInp.value);
        renderInspector();
        ctx.onChange?.();
      });
      tdVal.appendChild(vInp);
      if (typeof val === 'string' && val.startsWith('$')) {
        const tokName = val.slice(1);
        if (tokName && !knownTokens.has(tokName)) {
          const warn = h('div', 'st-pe-error', `Unresolved token: ${val}`);
          tdVal.appendChild(warn);
        }
      }

      const tdAct = h('td');
      const rmBtn = h('button', 'st-pe-btn', 'Remove');
      rmBtn.addEventListener('click', () => {
        delete rule.properties[key];
        renderInspector();
        ctx.onChange?.();
      });
      tdAct.appendChild(rmBtn);
      tr.append(tdVal, tdAct);
      tbody.appendChild(tr);
    }
    table.appendChild(tbody);
    propSec.appendChild(table);

    const addPropRow = h('div', 'st-pe-field-row');
    const propDatalistId = 'st-pe-style-prop-list';
    if (!doc.getElementById(propDatalistId)) {
      const dl = h('datalist');
      dl.id = propDatalistId;
      for (const propName of [
        'BackgroundColor3',
        'BackgroundTransparency',
        'BorderColor3',
        'BorderSizePixel',
        'CornerRadius',
        'Font',
        'FontFace',
        'ImageColor3',
        'ImageTransparency',
        'PaddingBottom',
        'PaddingLeft',
        'PaddingRight',
        'PaddingTop',
        'Position',
        'Rotation',
        'Size',
        'TextColor3',
        'TextSize',
        'TextStrokeColor3',
        'TextStrokeTransparency',
        'TextTransparency',
        'TextWrapped',
        'TextXAlignment',
        'TextYAlignment',
        'Thickness',
        'Visible',
        'ZIndex',
      ]) {
        const opt = h('option');
        opt.value = propName;
        dl.appendChild(opt);
      }
      root.appendChild(dl);
    }
    const pk = h('input', 'st-pe-input');
    pk.placeholder = 'Add a Property...';
    pk.setAttribute('list', propDatalistId);
    const pv = h('input', 'st-pe-input');
    pv.placeholder = 'Value';
    const addPropBtn = h('button', 'st-pe-btn', '+ Add');
    const commitAddProp = () => {
      const key = pk.value.trim();
      if (!key) return;
      rule.properties[key] = parseStylePropertyInput(pv.value);
      renderInspector();
      ctx.onChange?.();
    };
    addPropBtn.addEventListener('click', commitAddProp);
    pk.addEventListener('keydown', (ev) => {
      if (ev.key === 'Enter') commitAddProp();
    });
    pv.addEventListener('keydown', (ev) => {
      if (ev.key === 'Enter') commitAddProp();
    });
    addPropRow.append(pk, pv, addPropBtn);
    propSec.appendChild(addPropRow);
    rightScroll.appendChild(propSec);

    const prev = renderPreview(sheet, rule);
    prev.classList.add('st-pe-style-preview-host');
    rightScroll.appendChild(prev);
  }

  function render(): void {
    renderTree();
    renderInspector();
  }

  searchInput.addEventListener('input', () => {
    search = searchInput.value;
    renderTree();
  });
  searchInput.addEventListener('keydown', (ev) => {
    if (ev.key === 'Escape' && searchInput.value) {
      ev.preventDefault();
      searchInput.value = '';
      search = '';
      renderTree();
    }
  });
  root.addEventListener('keydown', (ev) => {
    if (!ev.key || ev.isComposing || ev.keyCode === 229) return;
    if ((ev.ctrlKey || ev.metaKey) && ev.key.toLowerCase() === 'f') {
      ev.preventDefault();
      searchInput.focus();
    }
  });
  btnNewSheet.addEventListener('click', () => {
    const seq = nextSeq++;
    const id = `sheet-${seq}`;
    const sheet = createStyleSheet({ id, name: `StyleSheet${seq}`, tokens: {}, rules: [] });
    sheets.push(sheet);
    selection = { kind: 'sheet', sheetId: id };
    ctx.onChange?.();
    render();
  });
  btnNewRule.addEventListener('click', () => {
    const sheet = findSheet(selection.sheetId) ?? sheets[0];
    if (!sheet) return;
    const seq = nextSeq++;
    const id = `rule-${sheet.id}-${seq}`;
    const rule = createStyleRule({
      id,
      name: `StyleRule${sheet.rules.length + 1}`,
      selector: 'Frame',
      index: sheet.rules.length,
    });
    sheet.rules.push(rule);
    selection = { kind: 'rule', sheetId: sheet.id, ruleId: id };
    ctx.onChange?.();
    render();
  });
  btnLink.addEventListener('click', () => {
    const sheet = findSheet(selection.sheetId) ?? sheets[0];
    const selCount = getSelectedIds(ctx).length;
    ctx.onStatus?.(
      selCount > 0
        ? `Insert StyleLink -> ${sheet?.name ?? 'StyleSheet'} (${selCount} selected)`
        : `Insert StyleLink -> ${sheet?.name ?? 'StyleSheet'}`,
    );
  });

  render();
  return () => {};
}

function normalizeAudioUri(raw: string): string {
  return normalizeAudioAssetId(raw);
}

function extractAudioAssetId(props: Record<string, unknown> | undefined): string {
  if (!props) return '';
  for (const key of ['AssetId', 'SoundId', 'Asset', 'AudioContent', 'assetId', 'soundId']) {
    const val = props[key];
    if (typeof val === 'string' && val.trim().length > 0) {
      return normalizeAudioUri(val);
    }
    if (typeof val === 'number' && Number.isFinite(val) && val > 0) {
      return `rbxassetid://${Math.trunc(val)}`;
    }
    if (val && typeof val === 'object' && 'uri' in val) {
      const uri = (val as { uri?: unknown }).uri;
      if (typeof uri === 'string' && uri.trim().length > 0) {
        return normalizeAudioUri(uri);
      }
    }
  }
  return '';
}

function extractAudioTimeLength(props: Record<string, unknown> | undefined): number {
  if (!props) return 0;
  for (const key of ['TimeLength', 'timeLength']) {
    const val = Number(props[key]);
    if (Number.isFinite(val) && val > 0) return val;
  }
  return 0;
}

/**
 * Renders the AudioDiscovery plugin view (Name, AssetId, Status, Preview)
 * backed by AudioApiGraph from studio-audio-api.ts.
 */
export function renderAudioDiscoveryView(
  container: HTMLElement,
  ctx: PluginEditorContext = {},
): () => void {
  const doc = container.ownerDocument || document;
  const win: Window | null = doc.defaultView || (typeof window !== 'undefined' ? window : null);
  const h = <K extends keyof HTMLElementTagNameMap>(
    tag: K,
    className?: string,
    text?: string,
  ): HTMLElementTagNameMap[K] => el(tag, className, text, doc);

  injectPluginEditorStyles(doc);
  container.innerHTML = '';

  const graph = ctx.audioGraph ?? new AudioApiGraph();
  const root = h('div', 'st-pe-root st-pe-audio');
  root.tabIndex = 0;
  container.appendChild(root);

  let records: StudioAudioAssetRecord[] = [];
  let selectedRecordId: string | null = null;
  let playingRecordId: string | null = null;
  let filterText = '';
  let statusFilter: 'All' | StudioAudioAssetRecord['status'] = 'All';
  let sortCol: 'name' | 'assetId' | 'status' | 'creator' | 'timeLength' = 'name';
  let sortAsc = true;
  let rolloffMode: DistanceAttenuationMode = 'InverseTapered';
  let rolloffMinDist = 5;
  let rolloffMaxDist = 100;
  let previewDistance = 10;
  let activeGainNode: GainNode | null = null;
  const doneOverrides = new Set<string>();
  let activeStopFn: (() => void) | null = null;

  let lastGraphSummary = { nodeCount: 0, wireCount: 0, breakdown: '' };

  function discover(): StudioAudioAssetRecord[] {
    if (ctx.audioAssets && ctx.audioAssets.length > 0) {
      return ctx.audioAssets;
    }

    const hasInstanceSource =
      typeof ctx.getInstances === 'function' || Array.isArray(ctx.instances);
    const instances = getInstances(ctx);
    const snapshots: StudioAudioInstanceSnapshot[] = [];
    const byAsset = new Map<string, StudioAudioAssetRecord>();
    const classCounts = new Map<string, number>();

    let extraAudioNodeCount = 0;
    const EXTRA_AUDIO_CLASSES = new Set([
      'AudioDeviceInput',
      'AudioChorus',
      'AudioDistortion',
      'AudioEcho',
      'AudioFlanger',
      'AudioPitchShifter',
      'AudioAnalyzer',
    ]);

    for (const inst of instances) {
      if (inst.className === 'AudioPlayer' || inst.className === 'Sound') {
        classCounts.set(inst.className, (classCounts.get(inst.className) ?? 0) + 1);
        const rawProps = inst.properties ?? {};
        const normalizedAssetId = extractAudioAssetId(rawProps);
        const normalizedTimeLength = extractAudioTimeLength(rawProps);
        snapshots.push({
          id: inst.id,
          className: 'AudioPlayer',
          properties: {
            ...rawProps,
            ...(normalizedAssetId ? { AssetId: normalizedAssetId } : {}),
            ...(normalizedTimeLength > 0 ? { TimeLength: normalizedTimeLength } : {}),
          },
        });
      } else if (isAudioApiClass(inst.className)) {
        classCounts.set(inst.className, (classCounts.get(inst.className) ?? 0) + 1);
        snapshots.push({
          id: inst.id,
          className: inst.className,
          properties: inst.properties ?? {},
        });
      } else if (EXTRA_AUDIO_CLASSES.has(inst.className)) {
        classCounts.set(inst.className, (classCounts.get(inst.className) ?? 0) + 1);
        extraAudioNodeCount += 1;
      }
    }

    if (hasInstanceSource) {
      const summary = graph.syncFromInstances(snapshots);
      const breakdown = Array.from(classCounts.entries())
        .sort((a, b) => a[0].localeCompare(b[0]))
        .map(([cls, cnt]) => `${cls}: ${cnt}`)
        .join(', ');
      lastGraphSummary = {
        nodeCount: summary.nodeCount + extraAudioNodeCount,
        wireCount: summary.wireCount,
        breakdown,
      };
    }

    const players = graph.getNodesByClass('AudioPlayer');
    for (const node of players) {
      const props = node.props as AudioPlayerProps;
      const srcInst = instances.find((i) => i.id === node.id);
      const assetId =
        props.AssetId ||
        props.Asset ||
        props.AudioContent ||
        extractAudioAssetId(srcInst?.properties);
      const displayName = srcInst?.name ?? node.id;
      const path = srcInst?.path ?? `game.SoundService.${displayName}`;
      const key = assetId || `missing:${node.id}`;

      let rec = byAsset.get(key);
      if (!rec) {
        const isRoblox =
          assetId.startsWith('rbxasset://') || assetId.startsWith('rbxassetid://100');
        const hasAsset = assetId.length > 0;
        rec = {
          id: node.id,
          name: displayName,
          assetId: assetId || '(missing)',
          creator: isRoblox ? 'Roblox' : hasAsset ? 'Experience Owner' : 'Unknown',
          timeLength: props.TimeLength || extractAudioTimeLength(srcInst?.properties),
          status: !hasAsset ? 'Error' : isRoblox ? 'Roblox' : 'OK',
          statusReason: !hasAsset
            ? 'This asset needs to be replaced as it has no valid AssetId.'
            : isRoblox
              ? 'Provided by Roblox'
              : 'Owned by the creator of this experience',
          usages: [],
        };
        byAsset.set(key, rec);
      }
      rec.usages.push({ id: node.id, instance: displayName, path });
    }

    return Array.from(byAsset.values());
  }

  function syncRolloffBoundsFromSelection(): void {
    const rec = records.find((r) => r.id === selectedRecordId);
    if (!rec) {
      rolloffMinDist = 5;
      rolloffMaxDist = 100;
      return;
    }
    const inst = getInstances(ctx).find((i) => i.id === rec.id);
    const props = inst?.properties;
    const rawMin = Number(props?.RollOffMinDistance ?? props?.EmitterSize);
    const rawMax = Number(props?.RollOffMaxDistance ?? props?.MaxDistance);
    const rawMode = props?.DistanceAttenuationMode ?? props?.RollOffMode;
    if (rawMode !== undefined) {
      rolloffMode = normalizeDistanceAttenuationMode(rawMode, rolloffMode);
    }
    rolloffMinDist = Number.isFinite(rawMin) && rawMin >= 0 ? rawMin : 5;
    rolloffMaxDist =
      Number.isFinite(rawMax) && rawMax > rolloffMinDist ? Math.min(10000, rawMax) : Math.max(100, rolloffMinDist + 10);
    if (previewDistance > rolloffMaxDist) previewDistance = rolloffMaxDist;
  }

  function currentRolloffGain(dist: number = previewDistance): number {
    return computeDistanceAttenuation(null, dist, {
      mode: rolloffMode,
      minDistance: rolloffMinDist,
      maxDistance: rolloffMaxDist,
    });
  }

  function stopPreview(): void {
    if (activeStopFn) {
      activeStopFn();
      activeStopFn = null;
    }
    activeGainNode = null;
    playingRecordId = null;
  }

  function togglePreview(rec: StudioAudioAssetRecord): void {
    if (playingRecordId === rec.id) {
      stopPreview();
      renderTable();
      return;
    }
    stopPreview();
    playingRecordId = rec.id;
    ctx.onStatus?.(`Previewing ${rec.name} (${rec.assetId})`);

    // Attempt real WebAudio context preview when available in the browser.
    try {
      const audioCtx = graph.ensureContext();
      if (audioCtx && typeof audioCtx.createOscillator === 'function') {
        const osc = audioCtx.createOscillator();
        const gain = audioCtx.createGain();
        osc.type = 'sine';
        osc.frequency.value = 440;
        gain.gain.value = Math.max(0.0001, 0.08 * currentRolloffGain());
        activeGainNode = gain;
        osc.connect(gain);
        gain.connect(audioCtx.destination);
        osc.start();
        const setTimer = win?.setTimeout?.bind(win) ?? globalThis.setTimeout;
        const clearTimer = win?.clearTimeout?.bind(win) ?? globalThis.clearTimeout;
        const timer = setTimer(() => {
          stopPreview();
          renderTable();
        }, 1200);
        activeStopFn = () => {
          clearTimer(timer);
          try {
            osc.stop();
            osc.disconnect();
            gain.disconnect();
          } catch {
            // Oscillator may already be stopped.
          }
        };
      }
    } catch {
      // Headless environment without AudioContext: keep UI toggle functional.
    }
    renderTable();
  }

  // Toolbar
  const toolbar = h('div', 'st-pe-toolbar');
  toolbar.appendChild(h('span', 'st-pe-title', 'Audio Discovery'));
  const searchInput = h('input', 'st-pe-input st-pe-search');
  searchInput.type = 'search';
  searchInput.placeholder = 'Search';
  const statusSelect = h('select', 'st-pe-select');
  statusSelect.title = 'Filter by audio status';
  for (const st of ['All', 'Error', 'OK', 'Roblox', 'Effect', 'Done'] as const) {
    const opt = h('option', undefined, st === 'All' ? 'All Statuses' : st);
    opt.value = st;
    statusSelect.appendChild(opt);
  }
  const btnRefresh = h('button', 'st-pe-btn', 'Refresh');
  const btnCopyReport = h('button', 'st-pe-btn', 'Copy Report');
  btnCopyReport.title = 'Copy discovered audio report (TSV) to clipboard';
  const graphBadge = h('span', 'st-pe-badge', '');
  graphBadge.style.display = 'none';
  const countBadge = h('span', 'st-pe-badge', '0');
  countBadge.setAttribute('aria-live', 'polite');
  toolbar.append(
    searchInput,
    statusSelect,
    btnRefresh,
    btnCopyReport,
    h('span', 'st-pe-spacer'),
    graphBadge,
    countBadge,
  );
  root.appendChild(toolbar);

  const split = h('div', 'st-pe-split');
  const leftPane = h('div', 'st-pe-pane st-pe-pane-right');
  leftPane.appendChild(h('div', 'st-pe-pane-head', 'Discovered Audio'));
  const tableScroll = h('div', 'st-pe-scroll');
  leftPane.appendChild(tableScroll);

  const rightPane = h('div', 'st-pe-pane st-pe-pane-left');
  const usageHead = h('div', 'st-pe-pane-head');
  usageHead.style.display = 'flex';
  usageHead.style.alignItems = 'center';
  usageHead.style.justifyContent = 'space-between';
  usageHead.appendChild(h('span', undefined, 'Instances Using Selected Audio'));
  const btnSelectAllUsages = h('button', 'st-pe-btn', 'Select All');
  btnSelectAllUsages.title = 'Select all instances referencing this audio asset';
  usageHead.appendChild(btnSelectAllUsages);
  rightPane.appendChild(usageHead);
  const usageScroll = h('div', 'st-pe-scroll');
  const rolloffSection = h('div', 'st-pe-tag-settings');
  rightPane.append(usageScroll, rolloffSection);

  function renderRolloffPreview(): void {
    rolloffSection.innerHTML = '';
    const headRow = h('div', 'st-pe-field-row');
    headRow.appendChild(h('span', 'st-pe-title', '3D Rolloff Preview'));
    const modeSel = h('select', 'st-pe-select');
    modeSel.title = 'DistanceAttenuationMode';
    for (const m of ['InverseTapered', 'Inverse', 'Linear', 'LinearSquared'] as const) {
      const opt = h('option', undefined, m);
      opt.value = m;
      if (m === rolloffMode) opt.selected = true;
      modeSel.appendChild(opt);
    }
    modeSel.addEventListener('change', () => {
      rolloffMode = modeSel.value as DistanceAttenuationMode;
      if (activeGainNode) {
        activeGainNode.gain.value = Math.max(0.0001, 0.08 * currentRolloffGain());
      }
      renderRolloffPreview();
    });
    headRow.append(h('span', 'st-pe-spacer'), modeSel);

    const distRow = h('div', 'st-pe-field-row');
    const gainVal = currentRolloffGain();
    const dbVal = linearToDb(gainVal);
    const distLbl = h(
      'span',
      'st-pe-mono st-pe-muted',
      `${previewDistance} studs · ${Math.round(gainVal * 100)}% (${dbVal <= -119 ? '-∞' : dbVal.toFixed(1)} dB)`,
    );
    const distSlider = h('input', 'st-pe-input');
    distSlider.type = 'range';
    distSlider.min = '0';
    distSlider.max = String(Math.round(rolloffMaxDist));
    distSlider.value = String(Math.round(previewDistance));
    distSlider.style.flex = '1 1 auto';
    distSlider.title = `Listener distance in studs (Min: ${rolloffMinDist}, Max: ${rolloffMaxDist})`;
    distSlider.addEventListener('input', () => {
      previewDistance = Math.max(0, Math.min(rolloffMaxDist, Number(distSlider.value) || 0));
      if (activeGainNode) {
        activeGainNode.gain.value = Math.max(0.0001, 0.08 * currentRolloffGain());
      }
      renderRolloffPreview();
    });
    distRow.append(distSlider, distLbl);

    const svgNS = 'http://www.w3.org/2000/svg';
    const svg = doc.createElementNS(svgNS, 'svg');
    svg.setAttribute('viewBox', '0 0 200 44');
    svg.style.width = '100%';
    svg.style.height = '44px';
    svg.style.background = 'var(--st-input-bg, #141414)';
    svg.style.border = '1px solid var(--st-border, #383838)';
    svg.style.borderRadius = '3px';

    const pts: string[] = [];
    for (let x = 0; x <= 200; x += 5) {
      const d = (x / 200) * rolloffMaxDist;
      const g = currentRolloffGain(d);
      const y = 40 - g * 34;
      pts.push(`${x === 0 ? 'M' : 'L'}${x},${y.toFixed(1)}`);
    }
    const curvePath = doc.createElementNS(svgNS, 'path');
    curvePath.setAttribute('d', pts.join(' '));
    curvePath.setAttribute('fill', 'none');
    curvePath.setAttribute('stroke', 'var(--st-primary, #335fff)');
    curvePath.setAttribute('stroke-width', '1.8');
    svg.appendChild(curvePath);

    const curX = (previewDistance / Math.max(1, rolloffMaxDist)) * 200;
    const curY = 40 - gainVal * 34;
    const dot = doc.createElementNS(svgNS, 'circle');
    dot.setAttribute('cx', curX.toFixed(1));
    dot.setAttribute('cy', curY.toFixed(1));
    dot.setAttribute('r', '3.5');
    dot.setAttribute('fill', '#ffffff');
    dot.setAttribute('stroke', 'var(--st-primary, #335fff)');
    dot.setAttribute('stroke-width', '1.5');
    svg.appendChild(dot);

    rolloffSection.append(headRow, distRow, svg);
  }

  split.append(leftPane, rightPane);
  root.appendChild(split);

  function renderUsages(): void {
    usageScroll.innerHTML = '';
    const rec = records.find((r) => r.id === selectedRecordId);
    btnSelectAllUsages.disabled = !rec || rec.usages.length === 0;
    if (!rec || rec.usages.length === 0) {
      usageScroll.appendChild(
        h('div', 'st-pe-empty', 'Select a discovered audio row to inspect referencing instances.'),
      );
      return;
    }
    const reasonBanner = h('div', 'st-pe-style-section');
    const st = effectiveStatus(rec);
    reasonBanner.appendChild(
      h(
        'div',
        'st-pe-muted',
        `${rec.name} (${rec.usages.length} usage${rec.usages.length === 1 ? '' : 's'}) - ${
          st === 'Done' ? 'Marked as resolved in Audio Discovery' : rec.statusReason
        }`,
      ),
    );
    usageScroll.appendChild(reasonBanner);
    const table = h('table', 'st-pe-table');
    table.innerHTML = '<thead><tr><th>Instance</th><th>Path</th></tr></thead>';
    const tbody = h('tbody');
    for (const u of rec.usages) {
      const tr = h('tr');
      tr.append(h('td', undefined, u.instance), h('td', 'st-pe-mono st-pe-muted', u.path));
      tr.addEventListener('click', () => {
        ctx.onSelectInstances?.([u.id]);
      });
      tbody.appendChild(tr);
    }
    table.appendChild(tbody);
    usageScroll.appendChild(table);
  }

  function statusBadgeClass(status: StudioAudioAssetRecord['status']): string {
    if (status === 'OK' || status === 'Roblox' || status === 'Effect') return 'st-pe-badge st-pe-badge-ok';
    if (status === 'Done') return 'st-pe-badge st-pe-badge-warn';
    return 'st-pe-badge st-pe-badge-err';
  }

  function effectiveStatus(rec: StudioAudioAssetRecord): StudioAudioAssetRecord['status'] {
    if (doneOverrides.has(rec.id)) return 'Done';
    return rec.status;
  }

  function getVisibleRecords(): StudioAudioAssetRecord[] {
    const q = filterText.trim().toLowerCase();
    return records
      .filter((r) => {
        const st = effectiveStatus(r);
        if (statusFilter !== 'All' && st !== statusFilter) return false;
        if (!q) return true;
        return (
          r.name.toLowerCase().includes(q) ||
          r.assetId.toLowerCase().includes(q) ||
          r.creator.toLowerCase().includes(q) ||
          st.toLowerCase().includes(q)
        );
      })
      .sort((a, b) => {
        let cmp = 0;
        if (sortCol === 'timeLength') {
          cmp = a.timeLength - b.timeLength;
        } else if (sortCol === 'status') {
          cmp = effectiveStatus(a).localeCompare(effectiveStatus(b));
        } else {
          cmp = a[sortCol].localeCompare(b[sortCol]);
        }
        return sortAsc ? cmp : -cmp;
      });
  }

  function renderTable(): void {
    tableScroll.innerHTML = '';
    const visible = getVisibleRecords();
    const errorCount = visible.filter((r) => effectiveStatus(r) === 'Error').length;
    countBadge.textContent =
      errorCount > 0 ? `${visible.length} audio · ${errorCount} error` : `${visible.length} audio`;
    if (lastGraphSummary.wireCount > 0 || lastGraphSummary.nodeCount > records.length) {
      graphBadge.style.display = '';
      graphBadge.textContent = `${lastGraphSummary.nodeCount} nodes · ${lastGraphSummary.wireCount} wires`;
      graphBadge.title = lastGraphSummary.breakdown || 'Audio API Graph summary';
    } else {
      graphBadge.style.display = 'none';
    }

    if (visible.length === 0) {
      const emptyMsg =
        records.length > 0
          ? 'No discovered audio matches the current filter.'
          : 'No AudioPlayer or Sound assets discovered in this place.';
      tableScroll.appendChild(h('div', 'st-pe-empty', emptyMsg));
      return;
    }

    const table = h('table', 'st-pe-table');
    const thead = h('thead');
    const headRow = h('tr');
    const columns: Array<{ key: typeof sortCol | null; label: string }> = [
      { key: 'name', label: 'Name' },
      { key: 'assetId', label: 'AssetId' },
      { key: 'status', label: 'Status' },
      { key: 'creator', label: 'Creator' },
      { key: 'timeLength', label: 'Time' },
      { key: null, label: 'Preview' },
    ];
    for (const col of columns) {
      const arrow = col.key && sortCol === col.key ? (sortAsc ? ' ▲' : ' ▼') : '';
      const th = h('th', col.key ? 'is-sortable' : undefined, `${col.label}${arrow}`);
      if (col.key) {
        const colKey = col.key;
        th.addEventListener('click', () => {
          if (sortCol === colKey) sortAsc = !sortAsc;
          else {
            sortCol = colKey;
            sortAsc = true;
          }
          renderTable();
        });
      }
      headRow.appendChild(th);
    }
    thead.appendChild(headRow);
    table.appendChild(thead);
    const tbody = h('tbody');

    for (const rec of visible) {
      const tr = h('tr');
      if (rec.id === selectedRecordId) tr.classList.add('is-selected');
      const tdName = h('td', undefined, rec.name);
      const tdId = h('td', 'st-pe-mono', rec.assetId);
      if (rec.assetId !== '(missing)') {
        tdId.title = 'Click to copy AssetId';
        tdId.style.cursor = 'pointer';
        tdId.addEventListener('click', (ev) => {
          ev.stopPropagation();
          try {
            const nav = (win as unknown as { navigator?: Navigator } | null)?.navigator;
            nav?.clipboard?.writeText?.(rec.assetId);
          } catch {
            // Clipboard may be unavailable in headless contexts.
          }
          ctx.onStatus?.(`Copied AssetId: ${rec.assetId}`);
        });
      }
      const tdStatus = h('td');
      const st = effectiveStatus(rec);
      const badge = h('span', statusBadgeClass(st), st);
      badge.title = st === 'Done' ? 'Marked as resolved in Audio Discovery' : rec.statusReason;
      tdStatus.appendChild(badge);
      if (rec.status === 'Error' || doneOverrides.has(rec.id)) {
        const triageBtn = h('button', 'st-pe-btn', doneOverrides.has(rec.id) ? 'Reopen' : 'Done');
        triageBtn.style.marginLeft = '4px';
        triageBtn.title = doneOverrides.has(rec.id)
          ? 'Reopen audio issue'
          : 'Mark this audio issue as Done';
        triageBtn.addEventListener('click', (ev) => {
          ev.stopPropagation();
          if (doneOverrides.has(rec.id)) doneOverrides.delete(rec.id);
          else doneOverrides.add(rec.id);
          ctx.onChange?.();
          renderTable();
        });
        tdStatus.appendChild(triageBtn);
      }
      const tdCreator = h('td', 'st-pe-muted', rec.creator);
      const tdTime = h('td', 'st-pe-mono', formatDuration(rec.timeLength));
      const tdPrev = h('td');
      const isMissing = rec.assetId === '(missing)';
      const playBtn = h(
        'button',
        'st-pe-btn',
        playingRecordId === rec.id ? 'Stop' : 'Play',
      );
      playBtn.disabled = isMissing;
      playBtn.title = isMissing ? 'Cannot preview missing AssetId' : `Preview ${rec.name}`;
      playBtn.classList.toggle('is-active', playingRecordId === rec.id);
      playBtn.addEventListener('click', (ev) => {
        ev.stopPropagation();
        if (!isMissing) togglePreview(rec);
      });
      tdPrev.appendChild(playBtn);

      tr.append(tdName, tdId, tdStatus, tdCreator, tdTime, tdPrev);
      tr.addEventListener('click', () => {
        selectedRecordId = rec.id;
        syncRolloffBoundsFromSelection();
        renderTable();
        renderUsages();
        renderRolloffPreview();
      });
      tbody.appendChild(tr);
    }

    table.appendChild(tbody);
    tableScroll.appendChild(table);
  }

  function refresh(): void {
    records = discover();
    if (playingRecordId && !records.some((r) => r.id === playingRecordId)) {
      stopPreview();
    }
    if (!selectedRecordId || !records.some((r) => r.id === selectedRecordId)) {
      selectedRecordId = records[0]?.id ?? null;
    }
    syncRolloffBoundsFromSelection();
    renderTable();
    renderUsages();
    renderRolloffPreview();
  }

  searchInput.addEventListener('input', () => {
    filterText = searchInput.value;
    renderTable();
  });
  searchInput.addEventListener('keydown', (ev) => {
    if (ev.key === 'Escape' && searchInput.value) {
      ev.preventDefault();
      searchInput.value = '';
      filterText = '';
      renderTable();
    }
  });
  statusSelect.addEventListener('change', () => {
    statusFilter = statusSelect.value as typeof statusFilter;
    renderTable();
  });
  btnSelectAllUsages.addEventListener('click', () => {
    const rec = records.find((r) => r.id === selectedRecordId);
    if (!rec || rec.usages.length === 0) return;
    const ids = rec.usages.map((u) => u.id);
    ctx.onSelectInstances?.(ids);
    ctx.onStatus?.(`Selected ${ids.length} instance(s) using ${rec.name}`);
  });
  btnRefresh.addEventListener('click', () => {
    refresh();
    ctx.onStatus?.(`Discovered ${records.length} audio asset(s)`);
  });
  btnCopyReport.addEventListener('click', () => {
    const lines = ['Name\tAssetId\tStatus\tCreator\tUsages'];
    for (const r of getVisibleRecords()) {
      lines.push(`${r.name}\t${r.assetId}\t${effectiveStatus(r)}\t${r.creator}\t${r.usages.length}`);
    }
    try {
      const nav = (win as unknown as { navigator?: Navigator } | null)?.navigator;
      nav?.clipboard?.writeText?.(lines.join('\n'));
    } catch {
      // Clipboard may be unavailable in headless contexts.
    }
    ctx.onStatus?.(`Copied audio report (${lines.length - 1} row(s))`);
  });
  root.addEventListener('keydown', (ev) => {
    if (!ev.key || ev.isComposing || ev.keyCode === 229) return;
    if ((ev.ctrlKey || ev.metaKey) && ev.key.toLowerCase() === 'f') {
      ev.preventDefault();
      searchInput.focus();
      return;
    }
    const target = ev.target as HTMLElement | null;
    if (target && (target.tagName === 'INPUT' || target.tagName === 'SELECT' || target.tagName === 'TEXTAREA')) {
      return;
    }
    const visible = getVisibleRecords();
    if (visible.length === 0) return;
    const curIdx = selectedRecordId ? visible.findIndex((r) => r.id === selectedRecordId) : -1;
    if (ev.key === 'ArrowDown') {
      ev.preventDefault();
      selectedRecordId = visible[(curIdx + 1) % visible.length].id;
      syncRolloffBoundsFromSelection();
      renderTable();
      renderUsages();
      renderRolloffPreview();
    } else if (ev.key === 'ArrowUp') {
      ev.preventDefault();
      selectedRecordId = visible[(curIdx - 1 + visible.length) % visible.length].id;
      syncRolloffBoundsFromSelection();
      renderTable();
      renderUsages();
      renderRolloffPreview();
    } else if (ev.key === ' ' && curIdx >= 0) {
      const rec = visible[curIdx];
      if (rec.assetId !== '(missing)') {
        ev.preventDefault();
        togglePreview(rec);
      }
    }
  });

  refresh();
  return () => {
    stopPreview();
  };
}
