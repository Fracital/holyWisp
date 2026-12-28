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
  createStyleRule,
  createStyleSheet,
  parseSelector,
  resolveGuiComputedStyle,
  toCssDeclarations,
  type GuiStyleNode,
  type StylePropertyValue,
  type StyleRuleNode,
  type StyleSheetNode,
} from './studio-styling';
import {
  AudioApiGraph,
  type AudioPlayerProps,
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
  background: #1b3f2b;
  border-color: #2e7d52;
  color: #8ee5b0;
}

.st-pe-badge-warn {
  background: #463718;
  border-color: #9e7724;
  color: #f6d57a;
}

.st-pe-badge-err {
  background: #4a1e21;
  border-color: #a33a42;
  color: #ff9ea5;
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
  color: #ff8e96;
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
  background: #171717;
  min-height: 0;
}

.st-pe-anim-curves svg {
  width: 100%;
  height: 100%;
  flex: 1 1 auto;
  border: 1px solid var(--st-border, #383838);
  background: #121212;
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
  border: 1px solid #444444;
  background: #2c2c2c;
  color: #f0f0f0;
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

.st-pe-table tr.is-selected td {
  background: var(--st-dock-row-sel, #1c4e80);
  color: var(--st-dock-row-sel-fg, #ffffff);
}

.st-pe-table tr:hover td {
  background: rgba(255, 255, 255, 0.05);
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
  const style = doc.createElement('style');
  style.id = STYLE_ELEMENT_ID;
  style.textContent = PLUGIN_EDITOR_CSS;
  (doc.head || doc.documentElement).appendChild(style);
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
): HTMLElementTagNameMap[K] {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text !== undefined) node.textContent = text;
  return node;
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

/**
 * Renders the AnimationClipEditor plugin view with transport bar, rig track
 * hierarchy, scrubbing ruler, diamond keyframes, IK controls, and Curve Editor.
 */
export function renderAnimationEditorView(
  container: HTMLElement,
  ctx: PluginEditorContext = {},
): () => void {
  injectPluginEditorStyles(container.ownerDocument || document);
  container.innerHTML = '';

  const root = el('div', 'st-pe-root st-pe-anim');
  container.appendChild(root);

  let fps = 30;
  let endFrame = 30;
  let currentFrame = 0;
  let playing = false;
  let looping = true;
  let ikEnabled = false;
  let ikMode: 'Full Body' | 'Body Part' = 'Full Body';
  let curveEditorOpen = false;
  let priority: 'Core' | 'Idle' | 'Movement' | 'Action' = 'Core';
  let selectedTrackId = 'HumanoidRootPart';
  let selectedKey: { trackId: string; frame: number } | null = null;
  let rafId = 0;
  let lastTickMs = 0;

  const tracks: RigTrackNode[] = DEFAULT_RIG_TRACKS.map((t) => ({ ...t }));
  const expanded = new Set<string>(['HumanoidRootPart', 'LowerTorso', 'UpperTorso']);
  const keyframes = new Map<string, Set<number>>();
  for (const t of tracks) {
    keyframes.set(t.id, new Set<number>(t.defaultKeys));
  }

  function isTrackVisible(track: RigTrackNode): boolean {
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
  const toolbar = el('div', 'st-pe-toolbar');
  toolbar.appendChild(el('span', 'st-pe-title', 'Animation Editor'));

  const clipName = el('span', 'st-pe-badge', 'Untitled Animation Clip');
  toolbar.appendChild(clipName);

  const btnFirst = el('button', 'st-pe-btn st-pe-btn-icon', '|<');
  btnFirst.title = 'Jump to start';
  const btnPrev = el('button', 'st-pe-btn st-pe-btn-icon', '<');
  btnPrev.title = 'Move the scrubber to the previous key';
  const btnPlay = el('button', 'st-pe-btn st-pe-btn-icon', 'Play');
  btnPlay.title = 'Preview the animation [Space]';
  const btnNext = el('button', 'st-pe-btn st-pe-btn-icon', '>');
  btnNext.title = 'Move the scrubber to the next key';
  const btnLast = el('button', 'st-pe-btn st-pe-btn-icon', '>|');
  btnLast.title = 'Jump to end';
  const btnLoop = el('button', 'st-pe-btn', 'Loop');
  btnLoop.title = 'Toggle looping animation';

  const timecodeEl = el('span', 'st-pe-anim-timecode', formatTimecode(currentFrame, fps));
  timecodeEl.title = 'Change scrubber time';

  const fpsSelect = el('select', 'st-pe-select');
  fpsSelect.title = 'Frame Rate';
  for (const rate of [24, 30, 60, 120]) {
    const opt = el('option', undefined, `${rate} FPS`);
    opt.value = String(rate);
    if (rate === fps) opt.selected = true;
    fpsSelect.appendChild(opt);
  }

  const prioritySelect = el('select', 'st-pe-select');
  prioritySelect.title = 'Set Animation Priority';
  for (const p of ['Core', 'Idle', 'Movement', 'Action'] as const) {
    const opt = el('option', undefined, p);
    opt.value = p;
    if (p === priority) opt.selected = true;
    prioritySelect.appendChild(opt);
  }

  const btnIk = el('button', 'st-pe-btn', 'IK');
  btnIk.title = 'Enable IK to start animating with IK constraints';

  const btnCurves = el('button', 'st-pe-btn', 'Curve Editor');
  btnCurves.title = 'Toggle Curve Editor';

  const btnAddKey = el('button', 'st-pe-btn', '+ Keyframe');
  btnAddKey.title = 'Add Keyframe At Scrubber';

  toolbar.append(
    btnFirst,
    btnPrev,
    btnPlay,
    btnNext,
    btnLast,
    btnLoop,
    timecodeEl,
    fpsSelect,
    prioritySelect,
    el('span', 'st-pe-spacer'),
    btnAddKey,
    btnIk,
    btnCurves,
  );
  root.appendChild(toolbar);

  // Body split
  const body = el('div', 'st-pe-anim-body');
  const tracksPane = el('div', 'st-pe-anim-tracks');
  const tracksHead = el('div', 'st-pe-anim-track-head');
  tracksHead.appendChild(el('span', undefined, 'Tracks'));
  const btnAddTrack = el('button', 'st-pe-btn', '+ Add Track');
  btnAddTrack.title = 'Add a new animation track';
  tracksHead.appendChild(btnAddTrack);
  tracksPane.appendChild(tracksHead);

  const trackListEl = el('div', 'st-pe-anim-track-list');
  tracksPane.appendChild(trackListEl);

  const timelinePane = el('div', 'st-pe-anim-timeline');
  const rulerEl = el('div', 'st-pe-anim-ruler');
  const lanesEl = el('div', 'st-pe-anim-lanes');
  const curvesWrap = el('div', 'st-pe-anim-curves');

  timelinePane.append(rulerEl, lanesEl);
  body.append(tracksPane, timelinePane);
  root.appendChild(body);

  function frameToPercent(frame: number): number {
    return Math.max(0, Math.min(100, (frame / Math.max(1, endFrame)) * 100));
  }

  function clientXToFrame(clientX: number, rect: DOMRect): number {
    const ratio = Math.max(0, Math.min(1, (clientX - rect.left) / Math.max(1, rect.width)));
    return Math.round(ratio * endFrame);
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
    timecodeEl.textContent = formatTimecode(currentFrame, fps);
  }

  function renderRuler(): void {
    rulerEl.innerHTML = '';
    const step = endFrame <= 30 ? 5 : 10;
    for (let f = 0; f <= endFrame; f += 1) {
      const major = f % step === 0;
      const tick = el('div', 'st-pe-anim-tick');
      tick.style.left = `${frameToPercent(f)}%`;
      tick.style.height = major ? '12px' : '5px';
      if (major) {
        const lbl = el('span', 'st-pe-anim-tick-label', formatTimecode(f, fps));
        lbl.style.left = `${frameToPercent(f)}%`;
        rulerEl.appendChild(lbl);
      }
      rulerEl.appendChild(tick);
    }
    const ph = el('div', 'st-pe-anim-playhead');
    ph.style.left = `${frameToPercent(currentFrame)}%`;
    rulerEl.appendChild(ph);
  }

  function renderCurveSvg(): void {
    curvesWrap.innerHTML = '';
    const header = el('div', 'st-pe-field-row');
    header.style.marginBottom = '4px';
    header.appendChild(el('span', 'st-pe-muted', `Curve Editor: ${selectedTrackId} (${priority})`));
    curvesWrap.appendChild(header);

    const svgNS = 'http://www.w3.org/2000/svg';
    const svg = document.createElementNS(svgNS, 'svg');
    svg.setAttribute('viewBox', '0 0 600 180');
    svg.setAttribute('preserveAspectRatio', 'none');

    // Grid lines
    for (let y = 30; y <= 150; y += 30) {
      const line = document.createElementNS(svgNS, 'line');
      line.setAttribute('x1', '0');
      line.setAttribute('y1', String(y));
      line.setAttribute('x2', '600');
      line.setAttribute('y2', String(y));
      line.setAttribute('stroke', '#2a2a2a');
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
      const d = pts.map((p, i) => `${i === 0 ? 'M' : 'L'}${p.x.toFixed(1)},${p.y.toFixed(1)}`).join(' ');
      const path = document.createElementNS(svgNS, 'path');
      path.setAttribute('d', d);
      path.setAttribute('fill', 'none');
      path.setAttribute('stroke', ch.color);
      path.setAttribute('stroke-width', '2');
      svg.appendChild(path);

      for (const p of pts) {
        const dot = document.createElementNS(svgNS, 'circle');
        dot.setAttribute('cx', p.x.toFixed(1));
        dot.setAttribute('cy', p.y.toFixed(1));
        dot.setAttribute('r', '4');
        dot.setAttribute('fill', ch.color);
        dot.setAttribute('stroke', '#111111');
        svg.appendChild(dot);
      }
    }

    const phX = (currentFrame / Math.max(1, endFrame)) * 600;
    const phLine = document.createElementNS(svgNS, 'line');
    phLine.setAttribute('x1', phX.toFixed(1));
    phLine.setAttribute('y1', '0');
    phLine.setAttribute('x2', phX.toFixed(1));
    phLine.setAttribute('y2', '180');
    phLine.setAttribute('stroke', '#3399ff');
    phLine.setAttribute('stroke-width', '1.5');
    svg.appendChild(phLine);

    curvesWrap.appendChild(svg);
  }

  function renderTracksAndLanes(): void {
    trackListEl.innerHTML = '';
    lanesEl.innerHTML = '';
    const visible = tracks.filter(isTrackVisible);

    for (const track of visible) {
      const row = el('div', 'st-pe-anim-track-row');
      if (track.id === selectedTrackId) row.classList.add('is-selected');
      row.style.paddingLeft = `${6 + track.depth * 12}px`;

      const twisty = el(
        'span',
        'st-pe-anim-twisty',
        track.hasChildren ? (expanded.has(track.id) ? 'v' : '>') : '',
      );
      if (track.hasChildren) {
        twisty.addEventListener('click', (ev) => {
          ev.stopPropagation();
          if (expanded.has(track.id)) expanded.delete(track.id);
          else expanded.add(track.id);
          renderTracksAndLanes();
        });
      }

      const label = el('span', undefined, track.label);
      row.append(twisty, label);
      row.addEventListener('click', () => {
        selectedTrackId = track.id;
        renderTracksAndLanes();
        if (curveEditorOpen) renderCurveSvg();
      });
      trackListEl.appendChild(row);

      const lane = el('div', 'st-pe-anim-lane');
      if (track.id === selectedTrackId) lane.classList.add('is-selected');
      const ks = keyframes.get(track.id);
      if (ks) {
        const sorted = Array.from(ks).sort((a, b) => a - b);
        for (const frame of sorted) {
          const kf = el('div', 'st-pe-anim-keyframe');
          kf.style.left = `${frameToPercent(frame)}%`;
          kf.title = `${track.label} @ ${formatTimecode(frame, fps)}`;
          if (selectedKey && selectedKey.trackId === track.id && selectedKey.frame === frame) {
            kf.classList.add('is-selected');
          }
          kf.addEventListener('click', (ev) => {
            ev.stopPropagation();
            selectedTrackId = track.id;
            selectedKey = { trackId: track.id, frame };
            currentFrame = frame;
            updateAll();
          });
          lane.appendChild(kf);
        }
      }
      lane.addEventListener('dblclick', (ev) => {
        const rect = lane.getBoundingClientRect();
        const frame = clientXToFrame(ev.clientX, rect);
        const set = keyframes.get(track.id) ?? new Set<number>();
        if (set.has(frame)) set.delete(frame);
        else set.add(frame);
        keyframes.set(track.id, set);
        selectedTrackId = track.id;
        currentFrame = frame;
        updateAll();
      });
      lanesEl.appendChild(lane);
    }

    const ph = el('div', 'st-pe-anim-playhead');
    ph.style.left = `${frameToPercent(currentFrame)}%`;
    lanesEl.appendChild(ph);
  }

  function updateAll(): void {
    updateTransportButtons();
    renderRuler();
    if (curveEditorOpen) {
      if (lanesEl.parentElement) timelinePane.removeChild(lanesEl);
      if (!curvesWrap.parentElement) timelinePane.appendChild(curvesWrap);
      renderCurveSvg();
    } else {
      if (curvesWrap.parentElement) timelinePane.removeChild(curvesWrap);
      if (!lanesEl.parentElement) timelinePane.appendChild(lanesEl);
      renderTracksAndLanes();
    }
  }

  function stopPlayback(): void {
    playing = false;
    if (rafId) {
      cancelAnimationFrame(rafId);
      rafId = 0;
    }
    updateTransportButtons();
  }

  function stepPlayback(nowMs: number): void {
    if (!playing) return;
    const dtSec = Math.max(0, (nowMs - lastTickMs) / 1000);
    lastTickMs = nowMs;
    const next = currentFrame + dtSec * fps;
    if (next >= endFrame) {
      if (looping) {
        currentFrame = next % endFrame;
      } else {
        currentFrame = endFrame;
        stopPlayback();
        updateAll();
        return;
      }
    } else {
      currentFrame = next;
    }
    updateAll();
    rafId = requestAnimationFrame(stepPlayback);
  }

  btnFirst.addEventListener('click', () => {
    currentFrame = 0;
    updateAll();
  });
  btnLast.addEventListener('click', () => {
    currentFrame = endFrame;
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
  btnPlay.addEventListener('click', () => {
    if (playing) {
      stopPlayback();
      return;
    }
    playing = true;
    lastTickMs = performance.now();
    updateTransportButtons();
    rafId = requestAnimationFrame(stepPlayback);
  });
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
  btnAddKey.addEventListener('click', () => {
    const set = keyframes.get(selectedTrackId) ?? new Set<number>();
    const f = Math.round(currentFrame);
    set.add(f);
    keyframes.set(selectedTrackId, set);
    selectedKey = { trackId: selectedTrackId, frame: f };
    ctx.onStatus?.(`Add Keyframe Here: ${selectedTrackId} @ ${formatTimecode(f, fps)}`);
    updateAll();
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
    updateAll();
  });
  fpsSelect.addEventListener('change', () => {
    const nextFps = Math.max(1, Math.min(120, Number(fpsSelect.value) || 30));
    endFrame = Math.max(nextFps, Math.round((endFrame / fps) * nextFps));
    currentFrame = Math.min(endFrame, (currentFrame / fps) * nextFps);
    fps = nextFps;
    updateAll();
  });
  prioritySelect.addEventListener('change', () => {
    priority = prioritySelect.value as typeof priority;
    ctx.onStatus?.(`Set Animation Priority: ${priority}`);
    if (curveEditorOpen) renderCurveSvg();
  });

  // Ruler scrubbing
  let scrubbing = false;
  const onPointerMove = (ev: PointerEvent) => {
    if (!scrubbing) return;
    currentFrame = clientXToFrame(ev.clientX, rulerEl.getBoundingClientRect());
    updateAll();
  };
  const onPointerUp = () => {
    scrubbing = false;
  };
  rulerEl.addEventListener('pointerdown', (ev) => {
    scrubbing = true;
    currentFrame = clientXToFrame(ev.clientX, rulerEl.getBoundingClientRect());
    updateAll();
  });
  window.addEventListener('pointermove', onPointerMove);
  window.addEventListener('pointerup', onPointerUp);

  updateAll();

  return () => {
    stopPlayback();
    window.removeEventListener('pointermove', onPointerMove);
    window.removeEventListener('pointerup', onPointerUp);
  };
}

/**
 * Renders the TagEditor plugin view backed by TagEditorStore from studio-viz-modes.ts.
 */
export function renderTagEditorPluginView(
  container: HTMLElement,
  ctx: PluginEditorContext = {},
): () => void {
  injectPluginEditorStyles(container.ownerDocument || document);
  container.innerHTML = '';

  const store = ctx.tagStore ?? new TagEditorStore();
  const root = el('div', 'st-pe-root st-pe-tag');
  container.appendChild(root);

  const metaMap = new Map<string, TagMeta>();
  const registeredTags = new Set<string>(store.getAllTags());
  let query = '';
  let worldViewEnabled = true;
  let activeTag: string | null = store.getAllTags()[0] ?? null;

  const DEFAULT_PALETTE = ['#3399ff', '#ff7043', '#66bb6a', '#ab47bc', '#ffca28', '#26c6da'];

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
      };
      metaMap.set(tag, meta);
    }
    return meta;
  }

  function allTags(): string[] {
    const set = new Set<string>(registeredTags);
    for (const t of store.getAllTags()) set.add(t);
    return Array.from(set).sort((a, b) => a.localeCompare(b));
  }

  // Toolbar
  const toolbar = el('div', 'st-pe-toolbar');
  toolbar.appendChild(el('span', 'st-pe-title', 'Tag Editor'));

  const searchInput = el('input', 'st-pe-input st-pe-search');
  searchInput.type = 'search';
  searchInput.placeholder = 'Search';

  const newTagInput = el('input', 'st-pe-input');
  newTagInput.type = 'text';
  newTagInput.placeholder = 'New Tag';
  newTagInput.style.width = '120px';

  const btnAddTag = el('button', 'st-pe-btn', '+ Add Tag');
  btnAddTag.title = 'Register this tag';

  const btnWorldView = el('button', 'st-pe-btn is-active', 'World View');
  btnWorldView.title = 'Toggle the tag visualizations in the world view.';
  btnWorldView.setAttribute('aria-pressed', 'true');

  toolbar.append(searchInput, newTagInput, btnAddTag, el('span', 'st-pe-spacer'), btnWorldView);
  root.appendChild(toolbar);

  const listScroll = el('div', 'st-pe-scroll');
  const listEl = el('div', 'st-pe-tag-list');
  listScroll.appendChild(listEl);

  const settingsEl = el('div', 'st-pe-tag-settings');
  root.append(listScroll, settingsEl);

  function addNewTag(): void {
    const name = newTagInput.value.trim();
    if (!name) return;
    registeredTags.add(name);
    ensureMeta(name);
    const sel = getSelectedIds(ctx);
    for (const id of sel) {
      store.addTag(id, name);
    }
    activeTag = name;
    newTagInput.value = '';
    ctx.onStatus?.(`Registered tag "${name}"`);
    ctx.onChange?.();
    render();
  }

  function renderSettings(): void {
    settingsEl.innerHTML = '';
    if (!activeTag) {
      settingsEl.appendChild(el('div', 'st-pe-muted', 'Tag Settings: select a tag to configure.'));
      return;
    }
    const tag = activeTag;
    const meta = ensureMeta(tag);
    settingsEl.appendChild(el('div', 'st-pe-title', `Settings for: ${tag}`));

    const rowColor = el('div', 'st-pe-field-row');
    rowColor.appendChild(el('span', 'st-pe-field-label', 'Color'));
    const colorInput = el('input', 'st-pe-tag-swatch');
    colorInput.type = 'color';
    colorInput.value = meta.color;
    colorInput.addEventListener('input', () => {
      meta.color = colorInput.value;
      renderList();
      ctx.onChange?.();
    });
    const colorHex = el('span', 'st-pe-mono', meta.color);
    rowColor.append(colorInput, colorHex);

    const rowViz = el('div', 'st-pe-field-row');
    rowViz.appendChild(el('span', 'st-pe-field-label', 'Visualize as'));
    const vizSel = el('select', 'st-pe-select');
    for (const mode of ['Box', 'Outline', 'Icon', 'Text'] as const) {
      const opt = el('option', undefined, mode);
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

    const rowTop = el('div', 'st-pe-field-row');
    rowTop.appendChild(el('span', 'st-pe-field-label', 'Always on top'));
    const topChk = document.createElement('input');
    topChk.type = 'checkbox';
    topChk.checked = meta.alwaysOnTop;
    topChk.title = 'If checked the visual for this tag will draw above everything else.';
    topChk.addEventListener('change', () => {
      meta.alwaysOnTop = topChk.checked;
      ctx.onChange?.();
    });
    rowTop.appendChild(topChk);

    const rowActions = el('div', 'st-pe-field-row');
    const btnSelectTagged = el('button', 'st-pe-btn', 'Select Tagged Instances');
    btnSelectTagged.title = 'Select all instances with this tag in the explorer.';
    btnSelectTagged.addEventListener('click', () => {
      const ids = store.getTagged(tag);
      ctx.onSelectInstances?.(ids);
      ctx.onStatus?.(`Selected ${ids.length} instance(s) with tag "${tag}"`);
    });
    const btnDelete = el('button', 'st-pe-btn', 'Delete');
    btnDelete.title = 'Delete the selected Tag or Group';
    btnDelete.addEventListener('click', () => {
      store.deleteTag(tag);
      registeredTags.delete(tag);
      metaMap.delete(tag);
      activeTag = allTags()[0] ?? null;
      ctx.onChange?.();
      render();
    });
    rowActions.append(btnSelectTagged, btnDelete);

    settingsEl.append(rowColor, rowViz, rowTop, rowActions);
  }

  function renderList(): void {
    listEl.innerHTML = '';
    const sel = getSelectedIds(ctx);
    const counts = store.getTagCounts();
    const filter = query.trim().toLowerCase();
    const tags = allTags().filter((t) => !filter || t.toLowerCase().includes(filter));

    if (tags.length === 0) {
      listEl.appendChild(el('div', 'st-pe-empty', 'No tags registered. Enter a name and click + Add Tag.'));
      return;
    }

    for (const tag of tags) {
      const meta = ensureMeta(tag);
      const row = el('div', 'st-pe-tag-row');
      if (tag === activeTag) row.classList.add('is-selected');

      const chk = document.createElement('input');
      chk.type = 'checkbox';
      const hasCount = sel.filter((id) => store.hasTag(id, tag)).length;
      chk.checked = sel.length > 0 && hasCount === sel.length;
      chk.indeterminate = sel.length > 0 && hasCount > 0 && hasCount < sel.length;
      chk.title = chk.checked
        ? 'Remove this tag from all selected instances'
        : 'Apply this tag to all selected Instances';
      chk.addEventListener('click', (ev) => ev.stopPropagation());
      chk.addEventListener('change', () => {
        const ids = getSelectedIds(ctx);
        if (chk.checked) {
          for (const id of ids) store.addTag(id, tag);
        } else {
          for (const id of ids) store.removeTag(id, tag);
        }
        ctx.onChange?.();
        render();
      });

      const swatch = el('input', 'st-pe-tag-swatch');
      swatch.type = 'color';
      swatch.value = meta.color;
      swatch.title = 'Change the visualization color for this tag.';
      swatch.addEventListener('click', (ev) => ev.stopPropagation());
      swatch.addEventListener('input', () => {
        meta.color = swatch.value;
        if (tag === activeTag) renderSettings();
        ctx.onChange?.();
      });

      const nameEl = el('span', 'st-pe-tag-name', tag);
      const countBadge = el('span', 'st-pe-badge', String(counts[tag] ?? 0));

      const drawSel = el('select', 'st-pe-select');
      drawSel.title = 'The type of visual to draw when toggled for this tag.';
      for (const mode of ['Box', 'Outline', 'Icon', 'Text'] as const) {
        const opt = el('option', undefined, mode);
        opt.value = mode;
        if (mode === meta.drawMode) opt.selected = true;
        drawSel.appendChild(opt);
      }
      drawSel.addEventListener('click', (ev) => ev.stopPropagation());
      drawSel.addEventListener('change', () => {
        meta.drawMode = drawSel.value as TagDrawMode;
        if (tag === activeTag) renderSettings();
        ctx.onChange?.();
      });

      const eyeBtn = el('button', 'st-pe-btn st-pe-btn-icon', meta.visible ? 'Eye' : 'Off');
      eyeBtn.title = 'Toggle Visibility';
      eyeBtn.setAttribute('aria-pressed', String(meta.visible));
      eyeBtn.classList.toggle('is-active', meta.visible && worldViewEnabled);
      eyeBtn.addEventListener('click', (ev) => {
        ev.stopPropagation();
        meta.visible = !meta.visible;
        renderList();
        ctx.onChange?.();
      });

      row.append(chk, swatch, nameEl, countBadge, drawSel, eyeBtn);
      row.addEventListener('click', () => {
        activeTag = tag;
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
  btnWorldView.addEventListener('click', () => {
    worldViewEnabled = !worldViewEnabled;
    btnWorldView.classList.toggle('is-active', worldViewEnabled);
    btnWorldView.setAttribute('aria-pressed', String(worldViewEnabled));
    ctx.onStatus?.(worldViewEnabled ? 'World View enabled' : 'World View disabled');
    renderList();
  });

  const unsubscribe = store.subscribe(() => render());
  render();

  return () => {
    unsubscribe();
  };
}

/**
 * Renders the StyleEditor plugin view (StyleSheets -> StyleRule -> Tokens tree
 * plus Selector/Property editor) backed by studio-styling.ts.
 */
export function renderStyleEditorPluginView(
  container: HTMLElement,
  ctx: PluginEditorContext = {},
): () => void {
  injectPluginEditorStyles(container.ownerDocument || document);
  container.innerHTML = '';

  const root = el('div', 'st-pe-root st-pe-style');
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
    | { kind: 'tokens'; sheetId: string };

  let selection: Selection =
    sheets[0]?.rules[0]
      ? { kind: 'rule', sheetId: sheets[0].id, ruleId: sheets[0].rules[0].id }
      : { kind: 'sheet', sheetId: sheets[0].id };
  let search = '';

  const toolbar = el('div', 'st-pe-toolbar');
  toolbar.appendChild(el('span', 'st-pe-title', 'Style Editor'));
  const searchInput = el('input', 'st-pe-input st-pe-search');
  searchInput.type = 'search';
  searchInput.placeholder = 'Search';
  const btnNewSheet = el('button', 'st-pe-btn', '+ New StyleSheet');
  const btnNewRule = el('button', 'st-pe-btn', '+ StyleRule');
  const btnLink = el('button', 'st-pe-btn', 'Insert StyleLink');
  btnLink.title = 'Add StyleLink to root instance';
  toolbar.append(searchInput, el('span', 'st-pe-spacer'), btnNewSheet, btnNewRule, btnLink);
  root.appendChild(toolbar);

  const split = el('div', 'st-pe-split');
  const leftPane = el('div', 'st-pe-pane st-pe-pane-left');
  leftPane.appendChild(el('div', 'st-pe-pane-head', 'Design StyleSheets'));
  const treeScroll = el('div', 'st-pe-scroll');
  leftPane.appendChild(treeScroll);

  const rightPane = el('div', 'st-pe-pane st-pe-pane-right');
  const rightScroll = el('div', 'st-pe-scroll');
  rightPane.appendChild(rightScroll);

  split.append(leftPane, rightPane);
  root.appendChild(split);

  function findSheet(id: string): StyleSheetNode | undefined {
    return sheets.find((s) => s.id === id);
  }

  function renderTree(): void {
    treeScroll.innerHTML = '';
    const q = search.trim().toLowerCase();

    for (const sheet of sheets) {
      const sheetRow = el('div', 'st-pe-tree-row');
      sheetRow.style.paddingLeft = '8px';
      if (selection.kind === 'sheet' && selection.sheetId === sheet.id) {
        sheetRow.classList.add('is-selected');
      }
      sheetRow.append(el('span', 'st-pe-badge', 'SS'), el('span', undefined, sheet.name));
      sheetRow.addEventListener('click', () => {
        selection = { kind: 'sheet', sheetId: sheet.id };
        render();
      });
      treeScroll.appendChild(sheetRow);

      for (const rule of sheet.rules) {
        if (q && !rule.name.toLowerCase().includes(q) && !rule.selector.toLowerCase().includes(q)) {
          continue;
        }
        const ruleRow = el('div', 'st-pe-tree-row');
        ruleRow.style.paddingLeft = '24px';
        if (
          selection.kind === 'rule' &&
          selection.sheetId === sheet.id &&
          selection.ruleId === rule.id
        ) {
          ruleRow.classList.add('is-selected');
        }
        ruleRow.append(el('span', 'st-pe-badge', 'SR'), el('span', undefined, rule.selector || rule.name));
        ruleRow.addEventListener('click', () => {
          selection = { kind: 'rule', sheetId: sheet.id, ruleId: rule.id };
          render();
        });
        treeScroll.appendChild(ruleRow);
      }

      const tokenCount = Object.keys(sheet.tokens ?? {}).length;
      const tokRow = el('div', 'st-pe-tree-row');
      tokRow.style.paddingLeft = '24px';
      if (selection.kind === 'tokens' && selection.sheetId === sheet.id) {
        tokRow.classList.add('is-selected');
      }
      tokRow.append(el('span', 'st-pe-badge', '$'), el('span', undefined, `Tokens (${tokenCount})`));
      tokRow.addEventListener('click', () => {
        selection = { kind: 'tokens', sheetId: sheet.id };
        render();
      });
      treeScroll.appendChild(tokRow);
    }
  }

  function renderPreview(sheet: StyleSheetNode, rule: StyleRuleNode): HTMLElement {
    const wrap = el('div', 'st-pe-style-section');
    wrap.appendChild(el('span', 'st-pe-field-label', 'Preview'));

    const previewNode: GuiStyleNode = {
      name: 'PreviewNode',
      className: rule.selector.match(/^[A-Za-z0-9_]+/)?.[0] ?? 'TextButton',
      tags: Array.from(rule.selector.matchAll(/\.([A-Za-z0-9_-]+)/g)).map((m) => m[1]),
    };
    const resolved = resolveGuiComputedStyle(previewNode, [sheet]);
    const cssText = toCssDeclarations(resolved.properties);

    const box = el('div', 'st-pe-style-preview');
    const sample = el('div', 'st-pe-style-sample', 'Example Text!');
    if (cssText) sample.style.cssText = cssText;
    const cssReadout = el('span', 'st-pe-mono st-pe-muted', cssText || '(no declarations)');
    box.append(sample, cssReadout);
    wrap.appendChild(box);
    return wrap;
  }

  function renderInspector(): void {
    rightScroll.innerHTML = '';
    const sheet = findSheet(selection.sheetId);
    if (!sheet) {
      rightScroll.appendChild(el('div', 'st-pe-empty', 'Select a StyleSheet, StyleRule, or Tokens node.'));
      return;
    }

    if (selection.kind === 'sheet') {
      const sec = el('div', 'st-pe-style-section');
      sec.appendChild(el('div', 'st-pe-title', sheet.name));
      sec.appendChild(
        el(
          'div',
          'st-pe-muted',
          `${sheet.rules.length} StyleRule(s), ${Object.keys(sheet.tokens ?? {}).length} token(s)`,
        ),
      );
      rightScroll.appendChild(sec);
      return;
    }

    if (selection.kind === 'tokens') {
      const sec = el('div', 'st-pe-style-section');
      sec.appendChild(el('div', 'st-pe-title', `${sheet.name} > Tokens`));
      const tokens = (sheet.tokens ??= {});
      const table = el('table', 'st-pe-table');
      const thead = el('thead');
      thead.innerHTML = '<tr><th>Token</th><th>Value</th><th></th></tr>';
      table.appendChild(thead);
      const tbody = el('tbody');

      for (const [key, val] of Object.entries(tokens)) {
        const tr = el('tr');
        const tdKey = el('td', 'st-pe-mono', `$${key}`);
        const tdVal = el('td');
        const inp = el('input', 'st-pe-input');
        inp.value = String(val ?? '');
        inp.addEventListener('change', () => {
          tokens[key] = inp.value;
          ctx.onChange?.();
        });
        tdVal.appendChild(inp);
        const tdDel = el('td');
        const delBtn = el('button', 'st-pe-btn', 'Remove');
        delBtn.addEventListener('click', () => {
          delete tokens[key];
          render();
        });
        tdDel.appendChild(delBtn);
        tr.append(tdKey, tdVal, tdDel);
        tbody.appendChild(tr);
      }
      table.appendChild(tbody);
      sec.appendChild(table);

      const addRow = el('div', 'st-pe-field-row');
      const kInp = el('input', 'st-pe-input');
      kInp.placeholder = '$TokenName';
      const vInp = el('input', 'st-pe-input');
      vInp.placeholder = 'Value';
      const addBtn = el('button', 'st-pe-btn', '+ Add Token');
      const errEl = el('div', 'st-pe-error');
      addBtn.addEventListener('click', () => {
        const raw = kInp.value.trim();
        const cleaned = raw.startsWith('$') ? raw.slice(1) : raw;
        if (!/^[A-Za-z][A-Za-z0-9_-]*$/.test(cleaned)) {
          errEl.textContent =
            'Error: invalid token syntax (name must start with $ and can only contain alphanumeric characters)';
          return;
        }
        tokens[cleaned] = vInp.value;
        ctx.onChange?.();
        render();
      });
      addRow.append(kInp, vInp, addBtn);
      sec.append(addRow, errEl);
      rightScroll.appendChild(sec);
      return;
    }

    const rule = sheet.rules.find((r) => r.id === selection.ruleId);
    if (!rule) {
      rightScroll.appendChild(el('div', 'st-pe-empty', 'StyleRule not found.'));
      return;
    }

    // Selector editor
    const selSec = el('div', 'st-pe-style-section');
    const selRow = el('div', 'st-pe-field-row');
    selRow.appendChild(el('span', 'st-pe-field-label', 'Selector'));
    const selInput = el('input', 'st-pe-input st-pe-mono');
    selInput.style.flex = '1 1 auto';
    selInput.value = rule.selector;
    const errDiv = el('div', 'st-pe-error', rule.selectorError || '');

    selInput.addEventListener('input', () => {
      rule.selector = selInput.value;
      const parsed = parseSelector(rule.selector);
      rule.selectorError = parsed.error;
      errDiv.textContent = parsed.error;
      renderTree();
      const oldPrev = rightScroll.querySelector('.st-pe-style-preview-host');
      if (oldPrev) {
        const nextPrev = renderPreview(sheet, rule);
        nextPrev.classList.add('st-pe-style-preview-host');
        oldPrev.replaceWith(nextPrev);
      }
      ctx.onChange?.();
    });
    selRow.appendChild(selInput);

    const prioRow = el('div', 'st-pe-field-row');
    prioRow.appendChild(el('span', 'st-pe-field-label', 'Priority'));
    const prioVal = el('span', 'st-pe-mono', String(rule.priority));
    const btnDec = el('button', 'st-pe-btn', '-');
    btnDec.title = 'Decrease Priority';
    const btnInc = el('button', 'st-pe-btn', '+');
    btnInc.title = 'Increase Priority';
    btnDec.addEventListener('click', () => {
      rule.priority -= 1;
      prioVal.textContent = String(rule.priority);
      ctx.onChange?.();
    });
    btnInc.addEventListener('click', () => {
      rule.priority += 1;
      prioVal.textContent = String(rule.priority);
      ctx.onChange?.();
    });
    prioRow.append(btnDec, prioVal, btnInc);

    selSec.append(selRow, prioRow, errDiv);
    rightScroll.appendChild(selSec);

    // Property table
    const propSec = el('div', 'st-pe-style-section');
    propSec.appendChild(el('div', 'st-pe-title', 'Properties'));
    const table = el('table', 'st-pe-table');
    table.innerHTML = '<thead><tr><th>Property</th><th>Value</th><th></th></tr></thead>';
    const tbody = el('tbody');

    for (const [key, val] of Object.entries(rule.properties)) {
      const tr = el('tr');
      tr.appendChild(el('td', 'st-pe-mono', key));
      const tdVal = el('td');
      const vInp = el('input', 'st-pe-input st-pe-mono');
      vInp.style.width = '100%';
      vInp.value = typeof val === 'object' && val !== null ? JSON.stringify(val) : String(val ?? '');
      vInp.addEventListener('change', () => {
        const raw = vInp.value.trim();
        let next: StylePropertyValue = raw;
        if (raw === 'true') next = true;
        else if (raw === 'false') next = false;
        else if (raw !== '' && !Number.isNaN(Number(raw))) next = Number(raw);
        rule.properties[key] = next;
        renderInspector();
        ctx.onChange?.();
      });
      tdVal.appendChild(vInp);

      const tdAct = el('td');
      const rmBtn = el('button', 'st-pe-btn', 'Remove');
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

    const addPropRow = el('div', 'st-pe-field-row');
    const pk = el('input', 'st-pe-input');
    pk.placeholder = 'Add a Property...';
    const pv = el('input', 'st-pe-input');
    pv.placeholder = 'Value';
    const addPropBtn = el('button', 'st-pe-btn', '+ Add');
    addPropBtn.addEventListener('click', () => {
      const key = pk.value.trim();
      if (!key) return;
      const raw = pv.value.trim();
      rule.properties[key] = raw !== '' && !Number.isNaN(Number(raw)) ? Number(raw) : raw;
      renderInspector();
      ctx.onChange?.();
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
  btnNewSheet.addEventListener('click', () => {
    const id = `sheet-${sheets.length + 1}`;
    const sheet = createStyleSheet({ id, name: `StyleSheet${sheets.length + 1}`, tokens: {}, rules: [] });
    sheets.push(sheet);
    selection = { kind: 'sheet', sheetId: id };
    ctx.onChange?.();
    render();
  });
  btnNewRule.addEventListener('click', () => {
    const sheet = findSheet(selection.sheetId) ?? sheets[0];
    if (!sheet) return;
    const id = `rule-${sheet.id}-${sheet.rules.length + 1}`;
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
    ctx.onStatus?.(`Insert StyleLink -> ${sheet?.name ?? 'StyleSheet'}`);
  });

  render();
  return () => {};
}

/**
 * Renders the AudioDiscovery plugin view (Name, AssetId, Status, Preview)
 * backed by AudioApiGraph from studio-audio-api.ts.
 */
export function renderAudioDiscoveryView(
  container: HTMLElement,
  ctx: PluginEditorContext = {},
): () => void {
  injectPluginEditorStyles(container.ownerDocument || document);
  container.innerHTML = '';

  const graph = ctx.audioGraph ?? new AudioApiGraph();
  const root = el('div', 'st-pe-root st-pe-audio');
  container.appendChild(root);

  let records: StudioAudioAssetRecord[] = [];
  let selectedAssetId: string | null = null;
  let playingAssetId: string | null = null;
  let filterText = '';
  let activeStopFn: (() => void) | null = null;

  function discover(): StudioAudioAssetRecord[] {
    if (ctx.audioAssets && ctx.audioAssets.length > 0) {
      return ctx.audioAssets;
    }

    const instances = getInstances(ctx);
    const snapshots: StudioAudioInstanceSnapshot[] = [];
    const byAsset = new Map<string, StudioAudioAssetRecord>();

    for (const inst of instances) {
      if (inst.className === 'AudioPlayer' || inst.className === 'Sound') {
        snapshots.push({
          id: inst.id,
          className: 'AudioPlayer',
          properties: inst.properties ?? {},
        });
      }
    }

    if (snapshots.length > 0) {
      graph.syncFromInstances(snapshots);
    }

    const players = graph.getNodesByClass('AudioPlayer');
    for (const node of players) {
      const props = node.props as AudioPlayerProps;
      const assetId = props.AssetId || props.Asset || props.AudioContent || '';
      const srcInst = instances.find((i) => i.id === node.id);
      const displayName = srcInst?.name ?? node.id;
      const path = srcInst?.path ?? `game.SoundService.${displayName}`;
      const key = assetId || node.id;

      let rec = byAsset.get(key);
      if (!rec) {
        const isRoblox = assetId.startsWith('rbxasset://') || assetId.startsWith('rbxassetid://100');
        const hasAsset = assetId.length > 0;
        rec = {
          id: node.id,
          name: displayName,
          assetId: assetId || '(missing)',
          creator: isRoblox ? 'Roblox' : hasAsset ? 'Experience Owner' : 'Unknown',
          timeLength: props.TimeLength || 0,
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

  function stopPreview(): void {
    if (activeStopFn) {
      activeStopFn();
      activeStopFn = null;
    }
    playingAssetId = null;
  }

  function togglePreview(rec: StudioAudioAssetRecord): void {
    if (playingAssetId === rec.assetId) {
      stopPreview();
      renderTable();
      return;
    }
    stopPreview();
    playingAssetId = rec.assetId;
    ctx.onStatus?.(`Previewing ${rec.name} (${rec.assetId})`);

    // Attempt real WebAudio context preview when available in the browser.
    try {
      const audioCtx = graph.ensureContext();
      if (audioCtx && typeof audioCtx.createOscillator === 'function') {
        const osc = audioCtx.createOscillator();
        const gain = audioCtx.createGain();
        osc.type = 'sine';
        osc.frequency.value = 440;
        gain.gain.value = 0.08;
        osc.connect(gain);
        gain.connect(audioCtx.destination);
        osc.start();
        const timer = window.setTimeout(() => {
          stopPreview();
          renderTable();
        }, 1200);
        activeStopFn = () => {
          window.clearTimeout(timer);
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
  const toolbar = el('div', 'st-pe-toolbar');
  toolbar.appendChild(el('span', 'st-pe-title', 'Audio Discovery'));
  const searchInput = el('input', 'st-pe-input st-pe-search');
  searchInput.type = 'search';
  searchInput.placeholder = 'Search';
  const btnRefresh = el('button', 'st-pe-btn', 'Refresh');
  const countBadge = el('span', 'st-pe-badge', '0');
  toolbar.append(searchInput, btnRefresh, el('span', 'st-pe-spacer'), countBadge);
  root.appendChild(toolbar);

  const split = el('div', 'st-pe-split');
  const leftPane = el('div', 'st-pe-pane st-pe-pane-right');
  leftPane.appendChild(el('div', 'st-pe-pane-head', 'Discovered Audio'));
  const tableScroll = el('div', 'st-pe-scroll');
  leftPane.appendChild(tableScroll);

  const rightPane = el('div', 'st-pe-pane st-pe-pane-left');
  rightPane.appendChild(el('div', 'st-pe-pane-head', 'Instances Using Selected Audio'));
  const usageScroll = el('div', 'st-pe-scroll');
  rightPane.appendChild(usageScroll);

  split.append(leftPane, rightPane);
  root.appendChild(split);

  function renderUsages(): void {
    usageScroll.innerHTML = '';
    const rec = records.find((r) => r.assetId === selectedAssetId);
    if (!rec || rec.usages.length === 0) {
      usageScroll.appendChild(
        el('div', 'st-pe-empty', 'Select a discovered audio row to inspect referencing instances.'),
      );
      return;
    }
    const table = el('table', 'st-pe-table');
    table.innerHTML = '<thead><tr><th>Instance</th><th>Path</th></tr></thead>';
    const tbody = el('tbody');
    for (const u of rec.usages) {
      const tr = el('tr');
      tr.append(el('td', undefined, u.instance), el('td', 'st-pe-mono st-pe-muted', u.path));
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

  function renderTable(): void {
    tableScroll.innerHTML = '';
    const q = filterText.trim().toLowerCase();
    const visible = records.filter(
      (r) =>
        !q ||
        r.name.toLowerCase().includes(q) ||
        r.assetId.toLowerCase().includes(q) ||
        r.creator.toLowerCase().includes(q),
    );
    countBadge.textContent = `${visible.length} audio`;

    if (visible.length === 0) {
      tableScroll.appendChild(
        el('div', 'st-pe-empty', 'No AudioPlayer or Sound assets discovered in this place.'),
      );
      return;
    }

    const table = el('table', 'st-pe-table');
    table.innerHTML =
      '<thead><tr><th>Name</th><th>AssetId</th><th>Status</th><th>Creator</th><th>Time</th><th>Preview</th></tr></thead>';
    const tbody = el('tbody');

    for (const rec of visible) {
      const tr = el('tr');
      if (rec.assetId === selectedAssetId) tr.classList.add('is-selected');
      const tdName = el('td', undefined, rec.name);
      const tdId = el('td', 'st-pe-mono', rec.assetId);
      const tdStatus = el('td');
      const badge = el('span', statusBadgeClass(rec.status), rec.status);
      badge.title = rec.statusReason;
      tdStatus.appendChild(badge);
      const tdCreator = el('td', 'st-pe-muted', rec.creator);
      const tdTime = el('td', 'st-pe-mono', formatDuration(rec.timeLength));
      const tdPrev = el('td');
      const playBtn = el(
        'button',
        'st-pe-btn',
        playingAssetId === rec.assetId ? 'Stop' : 'Play',
      );
      playBtn.classList.toggle('is-active', playingAssetId === rec.assetId);
      playBtn.addEventListener('click', (ev) => {
        ev.stopPropagation();
        togglePreview(rec);
      });
      tdPrev.appendChild(playBtn);

      tr.append(tdName, tdId, tdStatus, tdCreator, tdTime, tdPrev);
      tr.addEventListener('click', () => {
        selectedAssetId = rec.assetId;
        renderTable();
        renderUsages();
      });
      tbody.appendChild(tr);
    }

    table.appendChild(tbody);
    tableScroll.appendChild(table);
  }

  function refresh(): void {
    records = discover();
    if (!selectedAssetId || !records.some((r) => r.assetId === selectedAssetId)) {
      selectedAssetId = records[0]?.assetId ?? null;
    }
    renderTable();
    renderUsages();
  }

  searchInput.addEventListener('input', () => {
    filterText = searchInput.value;
    renderTable();
  });
  btnRefresh.addEventListener('click', () => {
    refresh();
    ctx.onStatus?.(`Discovered ${records.length} audio asset(s)`);
  });

  refresh();
  return () => {
    stopPreview();
  };
}
