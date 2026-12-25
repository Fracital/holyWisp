/**
 * Faithful 1:1 Roblox Studio Import 3D (AssetImporter) dialog renderer.
 *
 * Sections, properties, presets, and strings are extracted from
 * BuiltInPlugins/Optimized_Embedded_Signature/AssetImporter.rbxm.
 * Delegates .obj and .glb parsing to ./studio-mesh-importer.ts and supports
 * binary/ASCII .stl files directly.
 */

import {
  type ImportedMeshData,
  parseGlbMesh,
  parseObjMesh,
} from './studio-mesh-importer.ts';

export type AssetImporterPresetId = 'Default' | 'Last Import' | 'No Rig';

export type ImportNodeKind =
  | 'RootImportData'
  | 'GroupImportData'
  | 'MeshImportData'
  | 'MaterialImportData'
  | 'AnimationImportData'
  | 'JointImportData';

export type ImportStatusLevel = 'ok' | 'warning' | 'error';

export interface ImportStatusMessage {
  level: ImportStatusLevel;
  code: string;
  message: string;
}

export interface ImportTreeNode {
  id: string;
  name: string;
  importName: string;
  kind: ImportNodeKind;
  checked: boolean;
  expanded: boolean;
  children: ImportTreeNode[];
  mesh?: ImportedMeshData;
  statuses: ImportStatusMessage[];
  props: {
    anchored: boolean;
    useImportedPivot: boolean;
    doubleSided: boolean;
    ignoreVertexColors: boolean;
    diffuseFilePath: string;
    normalFilePath: string;
    metalnessFilePath: string;
    roughnessFilePath: string;
    emissiveFilePath: string;
  };
}

export type AxisChoice =
  | 'Front'
  | 'Back'
  | 'Left'
  | 'Right'
  | 'Top'
  | 'Bottom';

export type ScaleUnitChoice = 'Studs' | 'Meters' | 'Centimeters' | 'Millimeters' | 'Inches' | 'Feet';

export type RigTypeChoice = 'NoRig' | 'R15' | 'R6' | 'Custom';

export interface AssetImporterSettings {
  importName: string;
  importAsModelAsset: boolean;
  importAsPackage: boolean;
  insertInWorkspace: boolean;
  insertWithScenePosition: boolean;
  useSceneOriginAsPivot: boolean;
  anchored: boolean;
  usesCages: boolean;
  worldForward: AxisChoice;
  worldUp: AxisChoice;
  scaleUnit: ScaleUnitChoice;
  scaleFactor: number;
  mergeMeshes: boolean;
  invertNegativeFaces: boolean;
  rigType: RigTypeChoice;
  rigScale: number;
  physicalConstraintType: 'Motor6D' | 'AnimationConstraint' | 'BallSocketConstraint';
  keepZeroInfluenceBones: boolean;
  validateUgcBody: boolean;
  restPose: 'Default' | 'CurrentPose' | 'Custom';
  animationIdForRestPose: string;
}

export interface AssetImporterResult {
  preset: AssetImporterPresetId;
  fileName: string;
  settings: AssetImporterSettings;
  meshes: ImportedMeshData[];
  selectedNodeIds: string[];
}

export interface AssetImporterCallbacks {
  onImport?: (result: AssetImporterResult) => void;
  onCancel?: () => void;
  onPresetChange?: (preset: AssetImporterPresetId) => void;
  onFileLoaded?: (fileName: string, meshes: ImportedMeshData[]) => void;
  initialFileName?: string;
  initialMeshes?: ImportedMeshData[];
  initialPreset?: AssetImporterPresetId;
  queueTotal?: number;
  queueIndex?: number;
}

export interface AssetImporterHandle {
  destroy: () => void;
  loadFile: (file: File) => Promise<void>;
  getSettings: () => AssetImporterSettings;
  getMeshes: () => ImportedMeshData[];
}

const STYLE_ELEMENT_ID = 'st-ai-styles';
const LAST_IMPORT_STORAGE_KEY = 'roblox-studio.asset-importer.last-import';

const SCALE_UNIT_TO_STUDS: Record<ScaleUnitChoice, number> = {
  Studs: 1,
  Meters: 3.5714285,
  Centimeters: 0.035714285,
  Millimeters: 0.0035714285,
  Inches: 0.090714285,
  Feet: 1.0885714,
};

const DEFAULT_SETTINGS: AssetImporterSettings = {
  importName: 'ImportedAsset',
  importAsModelAsset: false,
  importAsPackage: false,
  insertInWorkspace: true,
  insertWithScenePosition: false,
  useSceneOriginAsPivot: false,
  anchored: true,
  usesCages: false,
  worldForward: 'Front',
  worldUp: 'Top',
  scaleUnit: 'Studs',
  scaleFactor: 1,
  mergeMeshes: false,
  invertNegativeFaces: false,
  rigType: 'NoRig',
  rigScale: 1,
  physicalConstraintType: 'Motor6D',
  keepZeroInfluenceBones: false,
  validateUgcBody: false,
  restPose: 'Default',
  animationIdForRestPose: '',
};

function cloneSettings(s: AssetImporterSettings): AssetImporterSettings {
  return { ...s };
}

function loadLastImportSettings(): AssetImporterSettings {
  try {
    const raw = typeof localStorage !== 'undefined'
      ? localStorage.getItem(LAST_IMPORT_STORAGE_KEY)
      : null;
    if (!raw) return cloneSettings(DEFAULT_SETTINGS);
    const parsed = JSON.parse(raw) as Partial<AssetImporterSettings>;
    return { ...cloneSettings(DEFAULT_SETTINGS), ...parsed };
  } catch {
    return cloneSettings(DEFAULT_SETTINGS);
  }
}

function saveLastImportSettings(s: AssetImporterSettings): void {
  try {
    if (typeof localStorage !== 'undefined') {
      localStorage.setItem(LAST_IMPORT_STORAGE_KEY, JSON.stringify(s));
    }
  } catch {
    // Ignore storage quota or private-mode failures.
  }
}

function presetSettings(preset: AssetImporterPresetId): AssetImporterSettings {
  if (preset === 'Last Import') {
    return loadLastImportSettings();
  }
  if (preset === 'No Rig') {
    return {
      ...cloneSettings(DEFAULT_SETTINGS),
      rigType: 'NoRig',
      keepZeroInfluenceBones: false,
      validateUgcBody: false,
      mergeMeshes: true,
    };
  }
  return cloneSettings(DEFAULT_SETTINGS);
}

/**
 * Parses a binary or ASCII STL buffer into ImportedMeshData centered at origin.
 */
export function parseStlMesh(bytes: Uint8Array, name = 'ImportedStl'): ImportedMeshData {
  if (bytes.byteLength >= 84) {
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const triCount = view.getUint32(80, true);
    const expectedLen = 84 + triCount * 50;
    if (triCount > 0 && expectedLen === bytes.byteLength) {
      const verts = new Float32Array(triCount * 9);
      const norms = new Float32Array(triCount * 9);
      let minX = Infinity;
      let minY = Infinity;
      let minZ = Infinity;
      let maxX = -Infinity;
      let maxY = -Infinity;
      let maxZ = -Infinity;

      for (let t = 0; t < triCount; t++) {
        const off = 84 + t * 50;
        let nx = view.getFloat32(off, true);
        let ny = view.getFloat32(off + 4, true);
        let nz = view.getFloat32(off + 8, true);
        const nLen = Math.hypot(nx, ny, nz);
        if (nLen > 1e-8) {
          nx /= nLen;
          ny /= nLen;
          nz /= nLen;
        } else {
          nx = 0;
          ny = 1;
          nz = 0;
        }
        const base = t * 9;
        for (let v = 0; v < 3; v++) {
          const vOff = off + 12 + v * 12;
          const x = view.getFloat32(vOff, true);
          const y = view.getFloat32(vOff + 4, true);
          const z = view.getFloat32(vOff + 8, true);
          verts[base + v * 3] = x;
          verts[base + v * 3 + 1] = y;
          verts[base + v * 3 + 2] = z;
          norms[base + v * 3] = nx;
          norms[base + v * 3 + 1] = ny;
          norms[base + v * 3 + 2] = nz;
          if (x < minX) minX = x;
          if (y < minY) minY = y;
          if (z < minZ) minZ = z;
          if (x > maxX) maxX = x;
          if (y > maxY) maxY = y;
          if (z > maxZ) maxZ = z;
        }
      }

      const cx = (minX + maxX) * 0.5;
      const cy = (minY + maxY) * 0.5;
      const cz = (minZ + maxZ) * 0.5;
      for (let i = 0; i < verts.length; i += 3) {
        verts[i] -= cx;
        verts[i + 1] -= cy;
        verts[i + 2] -= cz;
      }

      return {
        name,
        vertices: verts,
        normals: norms,
        vertexCount: triCount * 3,
        triangleCount: triCount,
        bounds: {
          sx: Math.max(0, maxX - minX),
          sy: Math.max(0, maxY - minY),
          sz: Math.max(0, maxZ - minZ),
        },
      };
    }
  }

  // Fallback to ASCII STL.
  const text = new TextDecoder('utf-8').decode(bytes);
  const vertsArr: number[] = [];
  const normsArr: number[] = [];
  let curNx = 0;
  let curNy = 1;
  let curNz = 0;
  const lines = text.split(/\r?\n/);
  for (let i = 0; i < lines.length; i++) {
    const trimmed = lines[i].trim();
    if (trimmed.startsWith('facet normal')) {
      const p = trimmed.split(/\s+/);
      curNx = parseFloat(p[2]) || 0;
      curNy = parseFloat(p[3]) || 1;
      curNz = parseFloat(p[4]) || 0;
      const len = Math.hypot(curNx, curNy, curNz);
      if (len > 1e-8) {
        curNx /= len;
        curNy /= len;
        curNz /= len;
      }
    } else if (trimmed.startsWith('vertex')) {
      const p = trimmed.split(/\s+/);
      vertsArr.push(
        parseFloat(p[1]) || 0,
        parseFloat(p[2]) || 0,
        parseFloat(p[3]) || 0,
      );
      normsArr.push(curNx, curNy, curNz);
    }
  }

  const verts = new Float32Array(vertsArr);
  const norms = new Float32Array(normsArr);
  const vertexCount = Math.floor(verts.length / 3);
  const triangleCount = Math.floor(vertexCount / 3);
  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;
  for (let i = 0; i < verts.length; i += 3) {
    const x = verts[i];
    const y = verts[i + 1];
    const z = verts[i + 2];
    if (x < minX) minX = x;
    if (y < minY) minY = y;
    if (z < minZ) minZ = z;
    if (x > maxX) maxX = x;
    if (y > maxY) maxY = y;
    if (z > maxZ) maxZ = z;
  }
  if (vertexCount > 0) {
    const cx = (minX + maxX) * 0.5;
    const cy = (minY + maxY) * 0.5;
    const cz = (minZ + maxZ) * 0.5;
    for (let i = 0; i < verts.length; i += 3) {
      verts[i] -= cx;
      verts[i + 1] -= cy;
      verts[i + 2] -= cz;
    }
  }
  return {
    name,
    vertices: verts,
    normals: norms,
    vertexCount,
    triangleCount,
    bounds: vertexCount > 0
      ? {
          sx: Math.max(0, maxX - minX),
          sy: Math.max(0, maxY - minY),
          sz: Math.max(0, maxZ - minZ),
        }
      : { sx: 0, sy: 0, sz: 0 },
  };
}

function createSamplePreviewCube(): ImportedMeshData {
  const s = 2;
  const obj = [
    `v -${s} -${s} ${s}`,
    `v ${s} -${s} ${s}`,
    `v ${s} ${s} ${s}`,
    `v -${s} ${s} ${s}`,
    `v -${s} -${s} -${s}`,
    `v ${s} -${s} -${s}`,
    `v ${s} ${s} -${s}`,
    `v -${s} ${s} -${s}`,
    'f 1 2 3 4',
    'f 6 5 8 7',
    'f 2 6 7 3',
    'f 5 1 4 8',
    'f 4 3 7 8',
    'f 5 6 2 1',
  ].join('\n');
  return parseObjMesh(obj, 'MeshPart');
}

function injectStyles(): void {
  if (typeof document === 'undefined') return;
  if (document.getElementById(STYLE_ELEMENT_ID)) return;
  const style = document.createElement('style');
  style.id = STYLE_ELEMENT_ID;
  style.textContent = `
.st-ai-root {
  --st-ai-bg: var(--st-modal-bg, #f8f8f8);
  --st-ai-panel: var(--st-dock-bg, #ffffff);
  --st-ai-panel-alt: var(--st-dock-row-alt, #f7f7f7);
  --st-ai-border: var(--st-group-sep, #e3e3e3);
  --st-ai-fg: var(--st-fg, #1f1f1f);
  --st-ai-fg-muted: var(--st-muted, #61656b);
  --st-ai-hover: var(--st-dock-row-hover, #e8f1fc);
  --st-ai-selected: var(--st-selection-fill, #d6e6fa);
  --st-ai-selected-fg: var(--st-selection-text, #183b6b);
  --st-ai-accent: var(--st-accent, #2f6fbf);
  --st-ai-accent-hover: var(--st-accent-hover, #245ca3);
  --st-ai-accent-fg: #ffffff;
  --st-ai-input-bg: var(--st-input-bg, #ffffff);
  --st-ai-input-border: var(--st-input-border, #cfd0d4);
  --st-ai-section-bg: var(--st-dock-title-bg, #e3e3e3);
  --st-ai-viewport-bg: #d9e1ea;
  --st-ai-grid: rgba(50, 70, 95, 0.22);
  --st-ai-warn: #d48806;
  --st-ai-err: #c9372c;
  --st-ai-ok: #1f8a4c;
  display: flex;
  flex-direction: column;
  width: 100%;
  height: 100%;
  min-height: 480px;
  background: var(--st-ai-bg);
  color: var(--st-ai-fg);
  font-family: var(--st-font, 'Source Sans Pro', 'Segoe UI', Arial, sans-serif);
  font-size: 12px;
  line-height: 1.35;
  box-sizing: border-box;
  user-select: none;
  overflow: hidden;
}

html[data-studio-theme="dark"] .st-ai-root,
[data-theme="dark"] .st-ai-root {
  --st-ai-bg: var(--st-modal-bg, #323235);
  --st-ai-panel: var(--st-dock-bg, #303033);
  --st-ai-panel-alt: var(--st-dock-row-alt, #2c2c2f);
  --st-ai-border: var(--st-group-sep, #3e3e42);
  --st-ai-fg: var(--st-fg, #d2d2d6);
  --st-ai-fg-muted: var(--st-muted, #a0a0a6);
  --st-ai-hover: var(--st-dock-row-hover, #3a3a3e);
  --st-ai-selected: var(--st-selection-fill, #3a4a63);
  --st-ai-selected-fg: var(--st-selection-text, #eaf2ff);
  --st-ai-input-bg: var(--st-input-bg, #29292c);
  --st-ai-input-border: var(--st-input-border, #48484d);
  --st-ai-section-bg: var(--st-dock-title-bg, #38383b);
  --st-ai-viewport-bg: #1e2229;
  --st-ai-grid: rgba(180, 200, 225, 0.14);
  --st-ai-warn: #f0a83c;
  --st-ai-err: #f26b6b;
  --st-ai-ok: #3fb950;
}

.st-ai-root *, .st-ai-root *::before, .st-ai-root *::after {
  box-sizing: border-box;
}

.st-ai-topbar {
  display: flex;
  align-items: center;
  gap: 8px;
  height: 36px;
  padding: 0 10px;
  background: var(--st-ai-panel-alt);
  border-bottom: 1px solid var(--st-ai-border);
  flex-shrink: 0;
}

.st-ai-title {
  font-weight: 600;
  font-size: 12px;
  display: flex;
  align-items: center;
  gap: 6px;
  margin-right: 4px;
  color: var(--st-dock-title-fg, var(--st-ai-fg));
}

.st-ai-title img {
  width: 16px;
  height: 16px;
}

.st-ai-file-pill {
  display: flex;
  align-items: center;
  gap: 6px;
  flex: 1;
  min-width: 0;
  background: var(--st-ai-input-bg);
  border: 1px solid var(--st-ai-input-border);
  border-radius: 3px;
  padding: 3px 8px;
  font-size: 12px;
  color: var(--st-ai-fg);
}

.st-ai-file-name {
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
  flex: 1;
}

.st-ai-icon-btn {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  width: 26px;
  height: 26px;
  border: 1px solid var(--st-ai-input-border);
  border-radius: 3px;
  background: var(--st-ai-panel-alt);
  color: var(--st-ai-fg);
  cursor: pointer;
  padding: 0;
}

.st-ai-icon-btn:hover {
  background: var(--st-ai-hover);
}

.st-ai-icon-btn:focus-visible {
  outline: 1px solid var(--st-ai-accent);
  outline-offset: 1px;
}

.st-ai-icon-btn img {
  width: 18px;
  height: 18px;
}

.st-ai-body {
  display: flex;
  flex: 1;
  min-height: 0;
  overflow: hidden;
}

.st-ai-left {
  width: 300px;
  min-width: 220px;
  max-width: 420px;
  display: flex;
  flex-direction: column;
  background: var(--st-ai-panel);
  border-right: 1px solid var(--st-ai-border);
  min-height: 0;
}

.st-ai-pane-hdr {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 4px;
  padding: 5px 8px;
  background: var(--st-ai-panel-alt);
  border-bottom: 1px solid var(--st-ai-border);
  font-weight: 600;
  font-size: 11px;
  text-transform: uppercase;
  letter-spacing: 0.03em;
  color: var(--st-ai-fg-muted);
  flex-shrink: 0;
}

.st-ai-tree-toolbar {
  display: flex;
  align-items: center;
  gap: 4px;
  padding: 4px 6px;
  border-bottom: 1px solid var(--st-ai-border);
  background: var(--st-ai-panel);
  flex-shrink: 0;
}

.st-ai-mini-btn {
  padding: 2px 7px;
  font-size: 11px;
  border: 1px solid var(--st-ai-input-border);
  border-radius: 3px;
  background: var(--st-ai-panel-alt);
  color: var(--st-ai-fg);
  cursor: pointer;
}

.st-ai-mini-btn:hover {
  background: var(--st-ai-hover);
}

.st-ai-mini-btn:focus-visible {
  outline: 1px solid var(--st-ai-accent);
  outline-offset: 1px;
}

.st-ai-mini-btn.is-active {
  background: var(--st-ai-selected);
  color: var(--st-ai-selected-fg);
  border-color: var(--st-ai-accent);
}

.st-ai-tree {
  flex: 1;
  overflow-y: auto;
  overflow-x: hidden;
  padding: 4px 0;
}

.st-ai-tree-row {
  display: flex;
  align-items: center;
  gap: 4px;
  height: 24px;
  padding-right: 6px;
  cursor: pointer;
  white-space: nowrap;
}

.st-ai-tree-row:hover {
  background: var(--st-ai-hover);
}

.st-ai-tree-row.is-selected {
  background: var(--st-ai-selected);
  color: var(--st-ai-selected-fg);
}

.st-ai-twisty {
  width: 14px;
  height: 14px;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  flex-shrink: 0;
}

.st-ai-twisty img {
  width: 12px;
  height: 12px;
  display: block;
}

.st-ai-tree-cb {
  margin: 0;
  width: 13px;
  height: 13px;
  cursor: pointer;
  flex-shrink: 0;
}

.st-ai-tree-icon {
  width: 16px;
  height: 16px;
  flex-shrink: 0;
  display: inline-flex;
  align-items: center;
  justify-content: center;
}

.st-ai-tree-icon img {
  width: 16px;
  height: 16px;
  object-fit: contain;
}

.st-ai-tree-icon-sprite {
  width: 16px;
  height: 16px;
  background-image: url('/studio-icons/ClassImages.PNG');
  background-repeat: no-repeat;
  display: inline-block;
}

.st-ai-tree-label {
  flex: 1;
  overflow: hidden;
  text-overflow: ellipsis;
}

.st-ai-tree-kind {
  font-size: 10px;
  color: var(--st-ai-fg-muted);
  margin-right: 2px;
}

.st-ai-tree-row.is-selected .st-ai-tree-kind {
  color: inherit;
  opacity: 0.78;
}

.st-ai-status-badge {
  width: 14px;
  height: 14px;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  flex-shrink: 0;
}

.st-ai-status-badge img {
  width: 13px;
  height: 13px;
}

.st-ai-right {
  flex: 1;
  min-width: 0;
  display: flex;
  flex-direction: column;
  min-height: 0;
  overflow: hidden;
}

.st-ai-preview-wrap {
  position: relative;
  height: 250px;
  min-height: 180px;
  background: var(--st-ai-viewport-bg);
  border-bottom: 1px solid var(--st-ai-border);
  flex-shrink: 0;
  overflow: hidden;
}

.st-ai-canvas {
  width: 100%;
  height: 100%;
  display: block;
  cursor: grab;
}

.st-ai-canvas:active {
  cursor: grabbing;
}

.st-ai-preview-hud {
  position: absolute;
  top: 6px;
  left: 8px;
  right: 8px;
  display: flex;
  align-items: center;
  justify-content: space-between;
  pointer-events: none;
}

.st-ai-preview-controls {
  display: flex;
  align-items: center;
  gap: 4px;
  pointer-events: auto;
}

.st-ai-stats-pill {
  position: absolute;
  bottom: 6px;
  left: 8px;
  padding: 2px 8px;
  border-radius: 3px;
  font-size: 11px;
  background: rgba(0, 0, 0, 0.56);
  color: #f4f6f9;
  font-family: var(--st-mono, 'Cascadia Mono', 'Consolas', monospace);
  pointer-events: none;
}

.st-ai-inspector {
  flex: 1;
  min-height: 0;
  overflow-y: auto;
  background: var(--st-ai-panel);
}

.st-ai-section {
  border-bottom: 1px solid var(--st-ai-border);
}

.st-ai-section-hdr {
  display: flex;
  align-items: center;
  gap: 6px;
  width: 100%;
  padding: 5px 10px;
  border: 0;
  background: var(--st-ai-section-bg);
  color: var(--st-ai-fg);
  font-weight: 600;
  font-size: 12px;
  text-align: left;
  cursor: pointer;
}

.st-ai-section-hdr:hover {
  filter: brightness(0.97);
}

.st-ai-section-hdr:focus-visible {
  outline: 1px solid var(--st-ai-accent);
  outline-offset: -1px;
}

html[data-studio-theme="dark"] .st-ai-section-hdr:hover,
[data-theme="dark"] .st-ai-section-hdr:hover {
  filter: brightness(1.08);
}

.st-ai-section-body {
  padding: 4px 0;
}

.st-ai-section.is-collapsed .st-ai-section-body {
  display: none;
}

.st-ai-prop-row {
  display: grid;
  grid-template-columns: minmax(150px, 44%) minmax(0, 1fr);
  align-items: center;
  gap: 8px;
  padding: 3px 12px;
  min-height: 25px;
}

.st-ai-prop-row:hover {
  background: var(--st-ai-hover);
}

.st-ai-prop-label {
  color: var(--st-ai-fg);
  font-size: 12px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.st-ai-prop-val {
  display: flex;
  align-items: center;
  gap: 6px;
  min-width: 0;
}

.st-ai-input,
.st-ai-select {
  width: 100%;
  height: 22px;
  padding: 1px 6px;
  background: var(--st-ai-input-bg);
  color: var(--st-ai-fg);
  border: 1px solid var(--st-ai-input-border);
  border-radius: 2px;
  font-size: 12px;
  font-family: inherit;
  outline: none;
}

.st-ai-input:focus,
.st-ai-select:focus {
  border-color: var(--st-input-focus, var(--st-ai-accent));
}

.st-ai-readonly {
  color: var(--st-ai-fg-muted);
  font-family: var(--st-mono, 'Cascadia Mono', 'Consolas', monospace);
  font-size: 11px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.st-ai-status-strip {
  padding: 4px 10px;
  font-size: 11px;
  border-top: 1px solid var(--st-ai-border);
  background: var(--st-ai-panel-alt);
  color: var(--st-ai-fg-muted);
  display: flex;
  align-items: center;
  gap: 6px;
  flex-shrink: 0;
}

.st-ai-status-strip.is-error {
  color: var(--st-ai-err);
}

.st-ai-status-strip.is-warning {
  color: var(--st-ai-warn);
}

.st-ai-footer {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 10px;
  height: 40px;
  padding: 0 10px;
  background: var(--st-ai-panel-alt);
  border-top: 1px solid var(--st-ai-border);
  flex-shrink: 0;
}

.st-ai-footer-left,
.st-ai-footer-right {
  display: flex;
  align-items: center;
  gap: 8px;
}

.st-ai-preset-label {
  font-size: 12px;
  color: var(--st-ai-fg-muted);
  white-space: nowrap;
}

.st-ai-queue-pill {
  font-size: 11px;
  color: var(--st-ai-fg-muted);
  padding: 2px 8px;
  border: 1px solid var(--st-ai-border);
  border-radius: 10px;
  background: var(--st-ai-panel-alt);
  white-space: nowrap;
}

.st-ai-btn {
  height: 26px;
  padding: 0 14px;
  border-radius: 2px;
  border: 1px solid var(--st-ai-input-border);
  background: var(--st-ai-panel);
  color: var(--st-ai-fg);
  font-size: 12px;
  font-weight: 500;
  cursor: pointer;
}

.st-ai-btn:hover {
  background: var(--st-ai-hover);
}

.st-ai-btn:focus-visible {
  outline: 1px solid var(--st-ai-accent);
  outline-offset: 1px;
}

.st-ai-btn-primary {
  background: var(--st-ai-accent);
  border-color: var(--st-ai-accent);
  color: var(--st-ai-accent-fg);
  font-weight: 600;
}

.st-ai-btn-primary:hover {
  background: var(--st-ai-accent-hover);
}

.st-ai-btn-primary:disabled {
  opacity: 0.55;
  cursor: not-allowed;
}
`;
  document.head.appendChild(style);
}

function isDarkTheme(): boolean {
  if (typeof document === 'undefined') return false;
  return (
    document.documentElement.getAttribute('data-studio-theme') === 'dark' ||
    document.documentElement.getAttribute('data-theme') === 'dark'
  );
}

function formatBounds(m: ImportedMeshData | null, scale: number): string {
  if (!m) return '0.00 x 0.00 x 0.00';
  const sx = (m.bounds.sx * scale).toFixed(2);
  const sy = (m.bounds.sy * scale).toFixed(2);
  const sz = (m.bounds.sz * scale).toFixed(2);
  return `${sx} x ${sy} x ${sz}`;
}

function buildTreeFromMeshes(fileName: string, meshes: ImportedMeshData[]): ImportTreeNode {
  const baseName = fileName.replace(/\.(obj|glb|fbx|stl)$/i, '') || 'ImportedAsset';
  const meshNodes: ImportTreeNode[] = meshes.map((m, idx) => {
    const statuses: ImportStatusMessage[] = [];
    if (m.triangleCount > 20000) {
      statuses.push({
        level: 'warning',
        code: 'UGCMaxMeshTrianglesWarning',
        message: `Mesh has ${m.triangleCount.toLocaleString()} triangles (above 20,000 limit).`,
      });
    } else if (m.triangleCount === 0) {
      statuses.push({
        level: 'error',
        code: 'NullNodeError',
        message: 'Mesh contains zero triangles.',
      });
    }
    if (m.name.length > 50) {
      statuses.push({
        level: 'warning',
        code: 'NameExceedsCharacterLimitWarning',
        message: 'Name exceeds 50 characters and will be truncated.',
      });
    }
    return {
      id: `mesh-${idx}`,
      name: m.name || `Mesh_${idx + 1}`,
      importName: m.name || `Mesh_${idx + 1}`,
      kind: 'MeshImportData',
      checked: true,
      expanded: true,
      mesh: m,
      statuses,
      props: {
        anchored: true,
        useImportedPivot: false,
        doubleSided: false,
        ignoreVertexColors: false,
        diffuseFilePath: '',
        normalFilePath: '',
        metalnessFilePath: '',
        roughnessFilePath: '',
        emissiveFilePath: '',
      },
      children: [
        {
          id: `mat-${idx}`,
          name: `${m.name || 'Mesh'}_Material`,
          importName: `${m.name || 'Mesh'}_Material`,
          kind: 'MaterialImportData',
          checked: true,
          expanded: false,
          statuses: [],
          props: {
            anchored: true,
            useImportedPivot: false,
            doubleSided: false,
            ignoreVertexColors: false,
            diffuseFilePath: '',
            normalFilePath: '',
            metalnessFilePath: '',
            roughnessFilePath: '',
            emissiveFilePath: '',
          },
          children: [],
        },
      ],
    };
  });

  const animNode: ImportTreeNode = {
    id: 'anim-0',
    name: `${baseName}_Idle`,
    importName: `${baseName}_Idle`,
    kind: 'AnimationImportData',
    checked: false,
    expanded: false,
    statuses: [],
    props: {
      anchored: false,
      useImportedPivot: false,
      doubleSided: false,
      ignoreVertexColors: false,
      diffuseFilePath: '',
      normalFilePath: '',
      metalnessFilePath: '',
      roughnessFilePath: '',
      emissiveFilePath: '',
    },
    children: [],
  };

  return {
    id: 'root',
    name: baseName,
    importName: baseName,
    kind: 'RootImportData',
    checked: true,
    expanded: true,
    statuses: [],
    props: {
      anchored: true,
      useImportedPivot: false,
      doubleSided: false,
      ignoreVertexColors: false,
      diffuseFilePath: '',
      normalFilePath: '',
      metalnessFilePath: '',
      roughnessFilePath: '',
      emissiveFilePath: '',
    },
    children: [...meshNodes, animNode],
  };
}

function collectNodes(node: ImportTreeNode, out: ImportTreeNode[] = []): ImportTreeNode[] {
  out.push(node);
  for (const child of node.children) {
    collectNodes(child, out);
  }
  return out;
}

function findNode(root: ImportTreeNode, id: string): ImportTreeNode | null {
  if (root.id === id) return root;
  for (const child of root.children) {
    const found = findNode(child, id);
    if (found) return found;
  }
  return null;
}

function highestStatus(node: ImportTreeNode): ImportStatusMessage | null {
  let best: ImportStatusMessage | null = null;
  for (const s of node.statuses) {
    if (s.level === 'error') return s;
    if (s.level === 'warning' && (!best || best.level === 'ok')) best = s;
    if (!best) best = s;
  }
  return best;
}

function createNodeIcon(kind: ImportNodeKind): HTMLElement {
  const wrap = document.createElement('span');
  wrap.className = 'st-ai-tree-icon';
  if (kind === 'MeshImportData') {
    const img = document.createElement('img');
    img.src = '/studio-icons/shared_meshes.png';
    img.alt = '';
    wrap.appendChild(img);
  } else if (kind === 'RootImportData' || kind === 'GroupImportData') {
    const img = document.createElement('img');
    img.src = '/studio-icons/shared_models.png';
    img.alt = '';
    wrap.appendChild(img);
  } else if (kind === 'MaterialImportData') {
    const img = document.createElement('img');
    img.src = '/studio-icons/shared_images.png';
    img.alt = '';
    wrap.appendChild(img);
  } else {
    const sprite = document.createElement('span');
    sprite.className = 'st-ai-tree-icon-sprite';
    // ClassImages.PNG 16px strip offsets (Keyframe/Animation and Motor6D/Joint).
    const index = kind === 'AnimationImportData' ? 60 : 48;
    sprite.style.backgroundPosition = `-${index * 16}px 0`;
    wrap.appendChild(sprite);
  }
  return wrap;
}

function shortKindLabel(kind: ImportNodeKind): string {
  switch (kind) {
    case 'RootImportData':
      return 'ImportData';
    case 'GroupImportData':
      return 'Group';
    case 'MeshImportData':
      return 'Mesh';
    case 'MaterialImportData':
      return 'Material';
    case 'AnimationImportData':
      return 'Anim';
    case 'JointImportData':
      return 'Joint';
  }
}

interface PreviewRenderer {
  setMesh: (mesh: ImportedMeshData | null) => void;
  setWireframe: (wireframe: boolean) => void;
  resetCamera: () => void;
  destroy: () => void;
  render: () => void;
}

function createPreviewRenderer(canvas: HTMLCanvasElement): PreviewRenderer {
  let mesh: ImportedMeshData | null = null;
  let wireframe = false;
  let yaw = 0.65;
  let pitch = 0.42;
  let zoom = 1.0;
  let dragging = false;
  let lastX = 0;
  let lastY = 0;
  let rafId = 0;

  const scheduleRender = () => {
    if (rafId) return;
    rafId = requestAnimationFrame(() => {
      rafId = 0;
      render();
    });
  };

  const render = () => {
    const rect = canvas.getBoundingClientRect();
    const w = Math.max(1, Math.floor(rect.width || canvas.width || 480));
    const h = Math.max(1, Math.floor(rect.height || canvas.height || 240));
    const dpr = Math.min(2, window.devicePixelRatio || 1);
    if (canvas.width !== Math.floor(w * dpr) || canvas.height !== Math.floor(h * dpr)) {
      canvas.width = Math.floor(w * dpr);
      canvas.height = Math.floor(h * dpr);
    }
    const ctx = canvas.getContext('2d');
    if (!ctx) return;

    ctx.save();
    ctx.scale(dpr, dpr);

    const dark = isDarkTheme();
    const grad = ctx.createLinearGradient(0, 0, 0, h);
    if (dark) {
      grad.addColorStop(0, '#1e2430');
      grad.addColorStop(1, '#161a22');
    } else {
      grad.addColorStop(0, '#d8e3f0');
      grad.addColorStop(1, '#eef3f8');
    }
    ctx.fillStyle = grad;
    ctx.fillRect(0, 0, w, h);

    const cosY = Math.cos(yaw);
    const sinY = Math.sin(yaw);
    const cosP = Math.cos(pitch);
    const sinP = Math.sin(pitch);

    const maxExtent = mesh
      ? Math.max(mesh.bounds.sx, mesh.bounds.sy, mesh.bounds.sz, 0.5)
      : 4;
    const dist = maxExtent * 2.15 / Math.max(0.25, zoom);
    const fov = Math.min(w, h) * 0.95;

    const project = (x: number, y: number, z: number): [number, number, number] => {
      const rx = x * cosY + z * sinY;
      const rz = -x * sinY + z * cosY;
      const ry = y * cosP - rz * sinP;
      const fz = y * sinP + rz * cosP + dist;
      const inv = fz > 0.05 ? fov / fz : fov / 0.05;
      return [w * 0.5 + rx * inv, h * 0.5 - ry * inv, fz];
    };

    // Draw reference ground grid.
    const gridHalf = Math.ceil(maxExtent * 0.9);
    const gridStep = Math.max(0.5, Math.pow(2, Math.floor(Math.log2(gridHalf / 3))));
    const floorY = mesh ? -mesh.bounds.sy * 0.5 : -2;
    ctx.strokeStyle = dark ? 'rgba(190, 210, 235, 0.14)' : 'rgba(40, 65, 95, 0.18)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    for (let g = -gridHalf; g <= gridHalf; g += gridStep) {
      const [ax, ay] = project(g, floorY, -gridHalf);
      const [bx, by] = project(g, floorY, gridHalf);
      ctx.moveTo(ax, ay);
      ctx.lineTo(bx, by);
      const [cx, cy] = project(-gridHalf, floorY, g);
      const [dx, dy] = project(gridHalf, floorY, g);
      ctx.moveTo(cx, cy);
      ctx.lineTo(dx, dy);
    }
    ctx.stroke();

    if (mesh && mesh.triangleCount > 0) {
      const v = mesh.vertices;
      const n = mesh.normals;
      const triCount = mesh.triangleCount;
      // Cap software-rasterized triangles so massive files stay responsive.
      const stride = triCount > 6000 ? Math.ceil(triCount / 6000) : 1;
      const drawTris: Array<{
        ax: number; ay: number;
        bx: number; by: number;
        cx: number; cy: number;
        depth: number;
        shade: number;
      }> = [];

      const lx = 0.45;
      const ly = 0.78;
      const lz = 0.43;

      for (let t = 0; t < triCount; t += stride) {
        const b = t * 9;
        const [ax, ay, az] = project(v[b], v[b + 1], v[b + 2]);
        const [bx, by, bz] = project(v[b + 3], v[b + 4], v[b + 5]);
        const [cx, cy, cz] = project(v[b + 6], v[b + 7], v[b + 8]);
        const nx = n[b];
        const ny = n[b + 1];
        const nz = n[b + 2];
        const ndl = Math.max(0.18, Math.min(1, nx * lx + ny * ly + nz * lz));
        drawTris.push({
          ax, ay, bx, by, cx, cy,
          depth: (az + bz + cz) / 3,
          shade: ndl,
        });
      }

      drawTris.sort((a, b) => b.depth - a.depth);

      for (let i = 0; i < drawTris.length; i++) {
        const tr = drawTris[i];
        ctx.beginPath();
        ctx.moveTo(tr.ax, tr.ay);
        ctx.lineTo(tr.bx, tr.by);
        ctx.lineTo(tr.cx, tr.cy);
        ctx.closePath();

        if (!wireframe) {
          const base = dark ? 112 : 122;
          const cR = Math.round(base + tr.shade * 96);
          const cG = Math.round(base + 8 + tr.shade * 96);
          const cB = Math.round(base + 22 + tr.shade * 98);
          ctx.fillStyle = `rgb(${cR},${cG},${cB})`;
          ctx.fill();
          ctx.strokeStyle = dark ? 'rgba(20,25,35,0.28)' : 'rgba(30,45,65,0.18)';
          ctx.lineWidth = 0.6;
          ctx.stroke();
        } else {
          ctx.strokeStyle = dark ? '#6ab0ff' : '#005fb8';
          ctx.lineWidth = 0.9;
          ctx.stroke();
        }
      }
    } else {
      ctx.fillStyle = dark ? '#a0a8b8' : '#4a5568';
      ctx.font = '12px sans-serif';
      ctx.textAlign = 'center';
      ctx.fillText('No mesh geometry loaded', w * 0.5, h * 0.5);
    }

    // Small axis triad in bottom-right corner.
    const ox = w - 34;
    const oy = h - 30;
    const axisLen = 20;
    const drawAxis = (dx: number, dy: number, dz: number, color: string, label: string) => {
      const rx = dx * cosY + dz * sinY;
      const rz = -dx * sinY + dz * cosY;
      const ry = dy * cosP - rz * sinP;
      const ex = ox + rx * axisLen;
      const ey = oy - ry * axisLen;
      ctx.strokeStyle = color;
      ctx.lineWidth = 2;
      ctx.beginPath();
      ctx.moveTo(ox, oy);
      ctx.lineTo(ex, ey);
      ctx.stroke();
      ctx.fillStyle = color;
      ctx.font = 'bold 9px sans-serif';
      ctx.textAlign = 'center';
      ctx.fillText(label, ex + rx * 7, ey - ry * 7 + 3);
    };
    drawAxis(1, 0, 0, '#e5534b', 'X');
    drawAxis(0, 1, 0, '#3fb950', 'Y');
    drawAxis(0, 0, 1, '#58a6ff', 'Z');

    ctx.restore();
  };

  const onPointerDown = (ev: PointerEvent) => {
    dragging = true;
    lastX = ev.clientX;
    lastY = ev.clientY;
    canvas.setPointerCapture?.(ev.pointerId);
  };
  const onPointerMove = (ev: PointerEvent) => {
    if (!dragging) return;
    const dx = ev.clientX - lastX;
    const dy = ev.clientY - lastY;
    lastX = ev.clientX;
    lastY = ev.clientY;
    yaw += dx * 0.01;
    pitch = Math.max(-1.45, Math.min(1.45, pitch + dy * 0.01));
    scheduleRender();
  };
  const onPointerUp = (ev: PointerEvent) => {
    dragging = false;
    canvas.releasePointerCapture?.(ev.pointerId);
  };
  const onWheel = (ev: WheelEvent) => {
    ev.preventDefault();
    const factor = ev.deltaY > 0 ? 0.9 : 1.1;
    zoom = Math.max(0.3, Math.min(4.0, zoom * factor));
    scheduleRender();
  };

  canvas.addEventListener('pointerdown', onPointerDown);
  canvas.addEventListener('pointermove', onPointerMove);
  canvas.addEventListener('pointerup', onPointerUp);
  canvas.addEventListener('pointercancel', onPointerUp);
  canvas.addEventListener('wheel', onWheel, { passive: false });

  const ro = typeof ResizeObserver !== 'undefined'
    ? new ResizeObserver(() => scheduleRender())
    : null;
  ro?.observe(canvas);

  return {
    setMesh(next: ImportedMeshData | null) {
      mesh = next;
      scheduleRender();
    },
    setWireframe(next: boolean) {
      wireframe = next;
      scheduleRender();
    },
    resetCamera() {
      yaw = 0.65;
      pitch = 0.42;
      zoom = 1.0;
      scheduleRender();
    },
    render,
    destroy() {
      if (rafId) cancelAnimationFrame(rafId);
      ro?.disconnect();
      canvas.removeEventListener('pointerdown', onPointerDown);
      canvas.removeEventListener('pointermove', onPointerMove);
      canvas.removeEventListener('pointerup', onPointerUp);
      canvas.removeEventListener('pointercancel', onPointerUp);
      canvas.removeEventListener('wheel', onWheel);
    },
  };
}

export function renderAssetImporterDialog(
  container: HTMLElement,
  callbacks: AssetImporterCallbacks = {},
): AssetImporterHandle {
  injectStyles();

  let currentPreset: AssetImporterPresetId = callbacks.initialPreset ?? 'Default';
  let settings: AssetImporterSettings = presetSettings(currentPreset);
  let fileName = callbacks.initialFileName ?? 'MeshPart.obj';
  let meshes: ImportedMeshData[] =
    callbacks.initialMeshes && callbacks.initialMeshes.length > 0
      ? [...callbacks.initialMeshes]
      : [createSamplePreviewCube()];
  settings.importName = fileName.replace(/\.(obj|glb|fbx|stl)$/i, '') || 'ImportedAsset';

  let rootNode: ImportTreeNode = buildTreeFromMeshes(fileName, meshes);
  let selectedId = rootNode.children[0]?.id ?? rootNode.id;
  let wireframe = false;
  let statusText = 'Ready to import.';
  let statusLevel: ImportStatusLevel = 'ok';
  const collapsedSections = new Set<string>(['AvatarGeneral']);
  const queueIndex = callbacks.queueIndex ?? 1;
  const queueTotal = callbacks.queueTotal ?? 1;

  container.innerHTML = '';
  const root = document.createElement('div');
  root.className = 'st-ai-root';
  root.addEventListener('contextmenu', (ev) => {
    const t = ev.target as HTMLElement | null;
    if (
      t &&
      (t.isContentEditable ||
        t.tagName === 'TEXTAREA' ||
        (t.tagName === 'INPUT' &&
          /^(text|search|number|url|email|password|tel)$/i.test(
            (t as HTMLInputElement).type || 'text',
          )))
    ) {
      return;
    }
    ev.preventDefault();
  });
  container.appendChild(root);

  // Hidden real file input for .obj / .glb / .stl selection.
  const fileInput = document.createElement('input');
  fileInput.type = 'file';
  fileInput.accept = '.obj,.glb,.stl';
  fileInput.style.display = 'none';
  root.appendChild(fileInput);

  // Top bar.
  const topbar = document.createElement('div');
  topbar.className = 'st-ai-topbar';

  const title = document.createElement('div');
  title.className = 'st-ai-title';
  const titleIcon = document.createElement('img');
  titleIcon.src = '/studio-icons/asset-importer/Import.png';
  titleIcon.alt = '';
  title.appendChild(titleIcon);
  title.appendChild(document.createTextNode('Import Preview'));

  const filePill = document.createElement('div');
  filePill.className = 'st-ai-file-pill';
  const fileNameEl = document.createElement('span');
  fileNameEl.className = 'st-ai-file-name';
  fileNameEl.textContent = fileName;
  filePill.appendChild(fileNameEl);

  const browseBtn = document.createElement('button');
  browseBtn.type = 'button';
  browseBtn.className = 'st-ai-icon-btn';
  browseBtn.title = 'Browse .obj, .glb, or .stl file...';
  const browseIcon = document.createElement('img');
  browseIcon.src = isDarkTheme()
    ? '/studio-icons/asset-importer/btn_dark_filepicker_28x28.png'
    : '/studio-icons/asset-importer/btn_light_filepicker_28x28.png';
  browseIcon.alt = 'Browse';
  browseBtn.appendChild(browseIcon);

  topbar.appendChild(title);
  topbar.appendChild(filePill);
  topbar.appendChild(browseBtn);
  root.appendChild(topbar);

  // Main split body.
  const body = document.createElement('div');
  body.className = 'st-ai-body';

  // Left pane: Asset Hierarchy tree.
  const left = document.createElement('div');
  left.className = 'st-ai-left';

  const leftHdr = document.createElement('div');
  leftHdr.className = 'st-ai-pane-hdr';
  leftHdr.textContent = 'Asset Hierarchy';

  const treeToolbar = document.createElement('div');
  treeToolbar.className = 'st-ai-tree-toolbar';
  const checkAllBtn = document.createElement('button');
  checkAllBtn.type = 'button';
  checkAllBtn.className = 'st-ai-mini-btn';
  checkAllBtn.textContent = 'Check All';
  const uncheckAllBtn = document.createElement('button');
  uncheckAllBtn.type = 'button';
  uncheckAllBtn.className = 'st-ai-mini-btn';
  uncheckAllBtn.textContent = 'Uncheck All';
  const expandToggleBtn = document.createElement('button');
  expandToggleBtn.type = 'button';
  expandToggleBtn.className = 'st-ai-mini-btn';
  expandToggleBtn.textContent = 'Collapse';
  expandToggleBtn.style.marginLeft = 'auto';
  treeToolbar.appendChild(checkAllBtn);
  treeToolbar.appendChild(uncheckAllBtn);
  treeToolbar.appendChild(expandToggleBtn);

  const treeEl = document.createElement('div');
  treeEl.className = 'st-ai-tree';

  left.appendChild(leftHdr);
  left.appendChild(treeToolbar);
  left.appendChild(treeEl);

  // Right pane: 3D preview canvas + collapsible Inspector sections.
  const right = document.createElement('div');
  right.className = 'st-ai-right';

  const previewWrap = document.createElement('div');
  previewWrap.className = 'st-ai-preview-wrap';
  const canvas = document.createElement('canvas');
  canvas.className = 'st-ai-canvas';
  previewWrap.appendChild(canvas);

  const hud = document.createElement('div');
  hud.className = 'st-ai-preview-hud';
  const hudLeft = document.createElement('div');
  hudLeft.className = 'st-ai-preview-controls';
  const shadedBtn = document.createElement('button');
  shadedBtn.type = 'button';
  shadedBtn.className = 'st-ai-mini-btn is-active';
  shadedBtn.textContent = 'Shaded';
  const wireBtn = document.createElement('button');
  wireBtn.type = 'button';
  wireBtn.className = 'st-ai-mini-btn';
  wireBtn.textContent = 'Wireframe';
  hudLeft.appendChild(shadedBtn);
  hudLeft.appendChild(wireBtn);

  const hudRight = document.createElement('div');
  hudRight.className = 'st-ai-preview-controls';
  const resetCamBtn = document.createElement('button');
  resetCamBtn.type = 'button';
  resetCamBtn.className = 'st-ai-icon-btn';
  resetCamBtn.title = 'Reset camera';
  const resetIcon = document.createElement('img');
  resetIcon.src = isDarkTheme()
    ? '/studio-icons/asset-importer/btn_dark_resetcam_28x28.png'
    : '/studio-icons/asset-importer/btn_light_resetcam_28x28.png';
  resetIcon.alt = 'Reset camera';
  resetCamBtn.appendChild(resetIcon);
  hudRight.appendChild(resetCamBtn);

  hud.appendChild(hudLeft);
  hud.appendChild(hudRight);
  previewWrap.appendChild(hud);

  const statsPill = document.createElement('div');
  statsPill.className = 'st-ai-stats-pill';
  previewWrap.appendChild(statsPill);

  const inspectorEl = document.createElement('div');
  inspectorEl.className = 'st-ai-inspector';

  right.appendChild(previewWrap);
  right.appendChild(inspectorEl);

  body.appendChild(left);
  body.appendChild(right);
  root.appendChild(body);

  // Status strip.
  const statusStrip = document.createElement('div');
  statusStrip.className = 'st-ai-status-strip';
  root.appendChild(statusStrip);

  // Footer bar.
  const footer = document.createElement('div');
  footer.className = 'st-ai-footer';

  const footerLeft = document.createElement('div');
  footerLeft.className = 'st-ai-footer-left';
  const presetLabel = document.createElement('span');
  presetLabel.className = 'st-ai-preset-label';
  presetLabel.textContent = 'Apply Preset';
  const presetSelect = document.createElement('select');
  presetSelect.className = 'st-ai-select';
  presetSelect.style.width = '140px';
  (['Default', 'Last Import', 'No Rig'] as AssetImporterPresetId[]).forEach((p) => {
    const opt = document.createElement('option');
    opt.value = p;
    opt.textContent = p;
    if (p === currentPreset) opt.selected = true;
    presetSelect.appendChild(opt);
  });
  const queuePill = document.createElement('span');
  queuePill.className = 'st-ai-queue-pill';
  queuePill.textContent = `Queue ${queueIndex} of ${queueTotal}`;

  footerLeft.appendChild(presetLabel);
  footerLeft.appendChild(presetSelect);
  footerLeft.appendChild(queuePill);

  const footerRight = document.createElement('div');
  footerRight.className = 'st-ai-footer-right';
  const cancelBtn = document.createElement('button');
  cancelBtn.type = 'button';
  cancelBtn.className = 'st-ai-btn';
  cancelBtn.textContent = 'Cancel';
  const importBtn = document.createElement('button');
  importBtn.type = 'button';
  importBtn.className = 'st-ai-btn st-ai-btn-primary';
  importBtn.textContent = 'Import';

  footerRight.appendChild(cancelBtn);
  footerRight.appendChild(importBtn);

  footer.appendChild(footerLeft);
  footer.appendChild(footerRight);
  root.appendChild(footer);

  const preview = createPreviewRenderer(canvas);

  const getActiveMesh = (): ImportedMeshData | null => {
    const sel = findNode(rootNode, selectedId);
    if (sel?.mesh) return sel.mesh;
    return meshes[0] ?? null;
  };

  const getTotalScale = (): number => {
    return (SCALE_UNIT_TO_STUDS[settings.scaleUnit] ?? 1) * (Number(settings.scaleFactor) || 1);
  };

  const updateStatus = (text: string, level: ImportStatusLevel = 'ok') => {
    statusText = text;
    statusLevel = level;
    statusStrip.className = `st-ai-status-strip${level === 'error' ? ' is-error' : level === 'warning' ? ' is-warning' : ''}`;
    statusStrip.innerHTML = '';
    const icon = document.createElement('img');
    icon.style.width = '13px';
    icon.style.height = '13px';
    icon.alt = '';
    icon.src = level === 'error'
      ? '/studio-icons/shared_alert_error.png'
      : level === 'warning'
        ? '/studio-icons/shared_statusWarning.png'
        : '/studio-icons/shared_statusSuccess.png';
    statusStrip.appendChild(icon);
    statusStrip.appendChild(document.createTextNode(statusText));
  };

  const updateStats = () => {
    const m = getActiveMesh();
    if (!m) {
      statsPill.textContent = '0 verts | 0 tris | 0.00 x 0.00 x 0.00 studs';
      return;
    }
    const scale = getTotalScale();
    statsPill.textContent =
      `${m.vertexCount.toLocaleString()} verts | ${m.triangleCount.toLocaleString()} tris | ${formatBounds(m, scale)} studs`;
  };

  const renderTree = () => {
    treeEl.innerHTML = '';
    const anyExpanded = collectNodes(rootNode).some((n) => n.children.length > 0 && n.expanded);
    expandToggleBtn.textContent = anyExpanded ? 'Collapse' : 'Expand';

    const visit = (node: ImportTreeNode, depth: number) => {
      const row = document.createElement('div');
      row.className = `st-ai-tree-row${node.id === selectedId ? ' is-selected' : ''}`;
      row.style.paddingLeft = `${6 + depth * 14}px`;

      const twisty = document.createElement('span');
      twisty.className = 'st-ai-twisty';
      if (node.children.length > 0) {
        const ti = document.createElement('img');
        const dark = isDarkTheme();
        ti.src = node.expanded
          ? (dark ? '/studio-icons/explorer_expanded_dark.png' : '/studio-icons/explorer_expanded_light.png')
          : (dark ? '/studio-icons/explorer_collapsed_dark.png' : '/studio-icons/explorer_collapsed_light.png');
        ti.alt = '';
        ti.width = 12;
        ti.height = 12;
        twisty.appendChild(ti);
        twisty.addEventListener('click', (ev) => {
          ev.stopPropagation();
          node.expanded = !node.expanded;
          renderTree();
        });
      }
      row.appendChild(twisty);

      const cb = document.createElement('input');
      cb.type = 'checkbox';
      cb.className = 'st-ai-tree-cb';
      cb.checked = node.checked;
      cb.addEventListener('click', (ev) => ev.stopPropagation());
      cb.addEventListener('change', () => {
        node.checked = cb.checked;
        if (node.kind === 'RootImportData') {
          collectNodes(node).forEach((n) => { n.checked = cb.checked; });
        }
        renderTree();
      });
      row.appendChild(cb);

      row.appendChild(createNodeIcon(node.kind));

      const label = document.createElement('span');
      label.className = 'st-ai-tree-label';
      label.textContent = node.importName;
      row.appendChild(label);

      const kindEl = document.createElement('span');
      kindEl.className = 'st-ai-tree-kind';
      kindEl.textContent = shortKindLabel(node.kind);
      row.appendChild(kindEl);

      const st = highestStatus(node);
      if (st && st.level !== 'ok') {
        const badge = document.createElement('span');
        badge.className = 'st-ai-status-badge';
        badge.title = `${st.code}: ${st.message}`;
        const bi = document.createElement('img');
        bi.src = st.level === 'error'
          ? '/studio-icons/shared_alert_error.png'
          : '/studio-icons/shared_statusWarning.png';
        bi.alt = st.level;
        badge.appendChild(bi);
        row.appendChild(badge);
      }

      row.addEventListener('click', () => {
        selectedId = node.id;
        preview.setMesh(getActiveMesh());
        updateStats();
        renderTree();
        renderInspector();
      });

      treeEl.appendChild(row);
      if (node.expanded) {
        node.children.forEach((c) => visit(c, depth + 1));
      }
    };

    visit(rootNode, 0);
  };

  const makePropRow = (label: string, control: HTMLElement): HTMLElement => {
    const row = document.createElement('div');
    row.className = 'st-ai-prop-row';
    const lbl = document.createElement('div');
    lbl.className = 'st-ai-prop-label';
    lbl.textContent = label;
    lbl.title = label;
    const val = document.createElement('div');
    val.className = 'st-ai-prop-val';
    val.appendChild(control);
    row.appendChild(lbl);
    row.appendChild(val);
    return row;
  };

  const makeTextInput = (value: string, onChange: (v: string) => void, placeholder = ''): HTMLInputElement => {
    const inp = document.createElement('input');
    inp.type = 'text';
    inp.className = 'st-ai-input';
    inp.value = value;
    if (placeholder) inp.placeholder = placeholder;
    inp.addEventListener('input', () => onChange(inp.value));
    return inp;
  };

  const makeNumberInput = (value: number, step: number, onChange: (v: number) => void): HTMLInputElement => {
    const inp = document.createElement('input');
    inp.type = 'number';
    inp.className = 'st-ai-input';
    inp.step = String(step);
    inp.value = String(value);
    inp.addEventListener('change', () => {
      const n = parseFloat(inp.value);
      if (Number.isFinite(n) && n > 0) onChange(n);
    });
    return inp;
  };

  const makeCheckbox = (checked: boolean, onChange: (v: boolean) => void): HTMLInputElement => {
    const inp = document.createElement('input');
    inp.type = 'checkbox';
    inp.checked = checked;
    inp.style.margin = '0';
    inp.style.cursor = 'pointer';
    inp.addEventListener('change', () => onChange(inp.checked));
    return inp;
  };

  const makeSelect = <T extends string>(
    options: readonly T[],
    value: T,
    onChange: (v: T) => void,
  ): HTMLSelectElement => {
    const sel = document.createElement('select');
    sel.className = 'st-ai-select';
    for (const optVal of options) {
      const opt = document.createElement('option');
      opt.value = optVal;
      opt.textContent = optVal;
      if (optVal === value) opt.selected = true;
      sel.appendChild(opt);
    }
    sel.addEventListener('change', () => onChange(sel.value as T));
    return sel;
  };

  const makeReadonly = (text: string): HTMLElement => {
    const span = document.createElement('span');
    span.className = 'st-ai-readonly';
    span.textContent = text;
    span.title = text;
    return span;
  };

  const makeSection = (id: string, label: string, rows: HTMLElement[]): HTMLElement => {
    const sec = document.createElement('div');
    sec.className = `st-ai-section${collapsedSections.has(id) ? ' is-collapsed' : ''}`;
    const hdr = document.createElement('button');
    hdr.type = 'button';
    hdr.className = 'st-ai-section-hdr';
    const arrow = document.createElement('img');
    arrow.width = 12;
    arrow.height = 12;
    arrow.alt = '';
    const updateArrow = () => {
      const dark = isDarkTheme();
      arrow.src = collapsedSections.has(id)
        ? (dark ? '/studio-icons/explorer_collapsed_dark.png' : '/studio-icons/explorer_collapsed_light.png')
        : (dark ? '/studio-icons/explorer_expanded_dark.png' : '/studio-icons/explorer_expanded_light.png');
    };
    updateArrow();
    hdr.appendChild(arrow);
    hdr.appendChild(document.createTextNode(label));
    hdr.addEventListener('click', () => {
      if (collapsedSections.has(id)) {
        collapsedSections.delete(id);
      } else {
        collapsedSections.add(id);
      }
      sec.classList.toggle('is-collapsed');
      updateArrow();
    });
    const secBody = document.createElement('div');
    secBody.className = 'st-ai-section-body';
    rows.forEach((r) => secBody.appendChild(r));
    sec.appendChild(hdr);
    sec.appendChild(secBody);
    return sec;
  };

  const renderInspector = () => {
    inspectorEl.innerHTML = '';
    const sel = findNode(rootNode, selectedId) ?? rootNode;
    const activeMesh = getActiveMesh();
    const totalScale = getTotalScale();
    const totalTris = meshes.reduce((acc, m) => acc + m.triangleCount, 0);

    // FileGeneral
    inspectorEl.appendChild(
      makeSection('FileGeneral', 'File General', [
        makePropRow('ImportName', makeTextInput(settings.importName, (v) => {
          settings.importName = v;
          rootNode.importName = v || 'ImportedAsset';
          renderTree();
        })),
        makePropRow('ImportAsModelAsset', makeCheckbox(settings.importAsModelAsset, (v) => {
          settings.importAsModelAsset = v;
        })),
        makePropRow('ImportAsPackage', makeCheckbox(settings.importAsPackage, (v) => {
          settings.importAsPackage = v;
        })),
        makePropRow('InsertInWorkspace', makeCheckbox(settings.insertInWorkspace, (v) => {
          settings.insertInWorkspace = v;
        })),
        makePropRow('InsertWithScenePosition', makeCheckbox(settings.insertWithScenePosition, (v) => {
          settings.insertWithScenePosition = v;
        })),
        makePropRow('Anchored', makeCheckbox(settings.anchored, (v) => {
          settings.anchored = v;
        })),
        makePropRow('UsesCages', makeCheckbox(settings.usesCages, (v) => {
          settings.usesCages = v;
        })),
      ]),
    );

    // FileGeometry (+ WorldForward/WorldUp from FileTransform)
    inspectorEl.appendChild(
      makeSection('FileGeometry', 'File Geometry', [
        makePropRow('WorldForward', makeSelect(
          ['Front', 'Back', 'Left', 'Right', 'Top', 'Bottom'] as const,
          settings.worldForward,
          (v) => { settings.worldForward = v; },
        )),
        makePropRow('WorldUp', makeSelect(
          ['Top', 'Bottom', 'Front', 'Back', 'Left', 'Right'] as const,
          settings.worldUp,
          (v) => { settings.worldUp = v; },
        )),
        makePropRow('ScaleUnit', makeSelect(
          ['Studs', 'Meters', 'Centimeters', 'Millimeters', 'Inches', 'Feet'] as const,
          settings.scaleUnit,
          (v) => {
            settings.scaleUnit = v;
            updateStats();
            renderInspector();
            if (v !== 'Studs') {
              updateStatus(`ScaleUnit is ${v}. Non-stud units may alter imported size.`, 'warning');
            } else {
              updateStatus('ScaleUnit set to Studs.', 'ok');
            }
          },
        )),
        makePropRow('ScaleFactor', makeNumberInput(settings.scaleFactor, 0.1, (v) => {
          settings.scaleFactor = v;
          updateStats();
          renderInspector();
        })),
        makePropRow('FileDimensions', makeReadonly(`${formatBounds(activeMesh, totalScale)} studs`)),
        makePropRow('PolygonCount', makeReadonly(totalTris.toLocaleString())),
        makePropRow('MergeMeshes', makeCheckbox(settings.mergeMeshes, (v) => {
          settings.mergeMeshes = v;
        })),
        makePropRow('InvertNegativeFaces', makeCheckbox(settings.invertNegativeFaces, (v) => {
          settings.invertNegativeFaces = v;
        })),
      ]),
    );

    // ObjectGeneral
    const objGeneralRows: HTMLElement[] = [
      makePropRow('ImportName', makeTextInput(sel.importName, (v) => {
        sel.importName = v;
        renderTree();
      })),
      makePropRow('Anchored', makeCheckbox(sel.props.anchored, (v) => {
        sel.props.anchored = v;
      })),
      makePropRow('UseImportedPivot', makeCheckbox(sel.props.useImportedPivot, (v) => {
        sel.props.useImportedPivot = v;
      })),
    ];
    if (sel.kind === 'MaterialImportData') {
      objGeneralRows.push(
        makePropRow('DiffuseFilePath', makeTextInput(sel.props.diffuseFilePath, (v) => {
          sel.props.diffuseFilePath = v;
        }, 'Color texture path')),
        makePropRow('NormalFilePath', makeTextInput(sel.props.normalFilePath, (v) => {
          sel.props.normalFilePath = v;
        }, 'Normal map path')),
        makePropRow('MetalnessFilePath', makeTextInput(sel.props.metalnessFilePath, (v) => {
          sel.props.metalnessFilePath = v;
        }, 'Metalness map path')),
        makePropRow('RoughnessFilePath', makeTextInput(sel.props.roughnessFilePath, (v) => {
          sel.props.roughnessFilePath = v;
        }, 'Roughness map path')),
        makePropRow('EmissiveFilePath', makeTextInput(sel.props.emissiveFilePath, (v) => {
          sel.props.emissiveFilePath = v;
        }, 'Emissive map path')),
      );
    }
    inspectorEl.appendChild(makeSection('ObjectGeneral', 'Object General', objGeneralRows));

    // ObjectGeometry
    inspectorEl.appendChild(
      makeSection('ObjectGeometry', 'Object Geometry', [
        makePropRow('Dimensions', makeReadonly(`${formatBounds(sel.mesh ?? activeMesh, totalScale)} studs`)),
        makePropRow('PolygonCount', makeReadonly((sel.mesh ?? activeMesh)?.triangleCount.toLocaleString() ?? '0')),
        makePropRow('DoubleSided', makeCheckbox(sel.props.doubleSided, (v) => {
          sel.props.doubleSided = v;
        })),
        makePropRow('IgnoreVertexColors', makeCheckbox(sel.props.ignoreVertexColors, (v) => {
          sel.props.ignoreVertexColors = v;
        })),
      ]),
    );

    // RigGeneral
    inspectorEl.appendChild(
      makeSection('RigGeneral', 'Rig General', [
        makePropRow('RigType', makeSelect(
          ['NoRig', 'R15', 'R6', 'Custom'] as const,
          settings.rigType,
          (v) => { settings.rigType = v; },
        )),
        makePropRow('RigScale', makeNumberInput(settings.rigScale, 0.05, (v) => {
          settings.rigScale = v;
        })),
        makePropRow('PhysicalConstraintType', makeSelect(
          ['Motor6D', 'AnimationConstraint', 'BallSocketConstraint'] as const,
          settings.physicalConstraintType,
          (v) => { settings.physicalConstraintType = v; },
        )),
        makePropRow('KeepZeroInfluenceBones', makeCheckbox(settings.keepZeroInfluenceBones, (v) => {
          settings.keepZeroInfluenceBones = v;
        })),
      ]),
    );

    // AvatarGeneral
    inspectorEl.appendChild(
      makeSection('AvatarGeneral', 'Avatar General', [
        makePropRow('ValidateUgcBody', makeCheckbox(settings.validateUgcBody, (v) => {
          settings.validateUgcBody = v;
        })),
        makePropRow('RestPose', makeSelect(
          ['Default', 'CurrentPose', 'Custom'] as const,
          settings.restPose,
          (v) => { settings.restPose = v; },
        )),
        makePropRow('AnimationIdForRestPose', makeTextInput(settings.animationIdForRestPose, (v) => {
          settings.animationIdForRestPose = v;
        }, 'rbxassetid://...')),
      ]),
    );
  };

  const loadFile = async (file: File): Promise<void> => {
    const lower = file.name.toLowerCase();
    const baseName = file.name.replace(/\.(obj|glb|stl)$/i, '') || 'ImportedMesh';
    try {
      let parsed: ImportedMeshData;
      if (lower.endsWith('.glb')) {
        const buf = await file.arrayBuffer();
        parsed = parseGlbMesh(new Uint8Array(buf), baseName);
      } else if (lower.endsWith('.stl')) {
        const buf = await file.arrayBuffer();
        parsed = parseStlMesh(new Uint8Array(buf), baseName);
      } else if (lower.endsWith('.obj')) {
        const text = await file.text();
        parsed = parseObjMesh(text, baseName);
      } else {
        updateStatus(`Unsupported file extension: ${file.name}. Use .obj, .glb, or .stl.`, 'error');
        return;
      }

      fileName = file.name;
      fileNameEl.textContent = fileName;
      meshes = [parsed];
      settings.importName = parsed.name || baseName;
      rootNode = buildTreeFromMeshes(fileName, meshes);
      selectedId = rootNode.children[0]?.id ?? rootNode.id;
      preview.setMesh(parsed);
      preview.resetCamera();
      updateStats();
      renderTree();
      renderInspector();
      updateStatus(`Loaded ${file.name} (${parsed.triangleCount.toLocaleString()} tris).`, 'ok');
      callbacks.onFileLoaded?.(fileName, meshes);
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      updateStatus(`Failed to parse ${file.name}: ${msg}`, 'error');
    }
  };

  // Wire up controls.
  browseBtn.addEventListener('click', () => {
    fileInput.value = '';
    fileInput.click();
  });

  fileInput.addEventListener('change', () => {
    const f = fileInput.files?.[0];
    if (f) void loadFile(f);
  });

  checkAllBtn.addEventListener('click', () => {
    collectNodes(rootNode).forEach((n) => { n.checked = true; });
    renderTree();
  });

  uncheckAllBtn.addEventListener('click', () => {
    collectNodes(rootNode).forEach((n) => { n.checked = false; });
    renderTree();
  });

  expandToggleBtn.addEventListener('click', () => {
    const nodes = collectNodes(rootNode).filter((n) => n.children.length > 0);
    const shouldExpand = !nodes.some((n) => n.expanded);
    nodes.forEach((n) => { n.expanded = shouldExpand; });
    renderTree();
  });

  shadedBtn.addEventListener('click', () => {
    wireframe = false;
    shadedBtn.classList.add('is-active');
    wireBtn.classList.remove('is-active');
    preview.setWireframe(false);
  });

  wireBtn.addEventListener('click', () => {
    wireframe = true;
    wireBtn.classList.add('is-active');
    shadedBtn.classList.remove('is-active');
    preview.setWireframe(true);
  });

  resetCamBtn.addEventListener('click', () => {
    preview.resetCamera();
  });

  presetSelect.addEventListener('change', () => {
    currentPreset = presetSelect.value as AssetImporterPresetId;
    const prevName = settings.importName;
    settings = presetSettings(currentPreset);
    settings.importName = prevName;
    renderInspector();
    updateStats();
    updateStatus(`Applied preset: ${currentPreset}.`, 'ok');
    callbacks.onPresetChange?.(currentPreset);
  });

  cancelBtn.addEventListener('click', () => {
    callbacks.onCancel?.();
  });

  importBtn.addEventListener('click', () => {
    const selectedNodes = collectNodes(rootNode).filter((n) => n.checked);
    const chosenMeshes = selectedNodes
      .filter((n) => n.kind === 'MeshImportData' && n.mesh)
      .map((n) => n.mesh as ImportedMeshData);

    saveLastImportSettings(settings);
    const result: AssetImporterResult = {
      preset: currentPreset,
      fileName,
      settings: cloneSettings(settings),
      meshes: chosenMeshes.length > 0 ? chosenMeshes : [...meshes],
      selectedNodeIds: selectedNodes.map((n) => n.id),
    };
    updateStatus(`Imported ${result.meshes.length} mesh(es) from ${fileName}.`, 'ok');
    callbacks.onImport?.(result);
  });

  // Initial render.
  preview.setMesh(getActiveMesh());
  updateStats();
  renderTree();
  renderInspector();
  updateStatus(statusText, statusLevel);

  return {
    destroy() {
      preview.destroy();
      root.remove();
    },
    loadFile,
    getSettings: () => cloneSettings(settings),
    getMeshes: () => [...meshes],
  };
}
