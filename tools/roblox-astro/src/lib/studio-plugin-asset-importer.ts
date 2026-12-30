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
  computeUvBoundsAndTiling,
  parseFbxMesh,
  parseGlbMesh,
  parseGltfMesh,
  parseObjMesh,
  parseRobloxMesh,
} from './studio-mesh-importer.ts';

export type AssetImporterPresetId =
  | 'Default'
  | 'Last Import'
  | 'No Rig'
  | 'R15 Avatar'
  | 'Layered Clothing'
  | 'Animation Only';

export const BUILT_IN_PRESETS: readonly AssetImporterPresetId[] = [
  'Default',
  'Last Import',
  'No Rig',
  'R15 Avatar',
  'Layered Clothing',
  'Animation Only',
];

export type ImportNodeKind =
  | 'RootImportData'
  | 'GroupImportData'
  | 'MeshImportData'
  | 'MaterialImportData'
  | 'AnimationImportData'
  | 'JointImportData'
  | 'FacsImportData'
  | 'AttachmentImportData';

export type ImportStatusLevel = 'ok' | 'warning' | 'error';

export interface ImportStatusMessage {
  level: ImportStatusLevel;
  code: string;
  message: string;
}

export type MaterialAlphaMode = 'Opaque' | 'Overlay' | 'Transparency';

export type AnimationPriorityChoice =
  | 'Core'
  | 'Idle'
  | 'Movement'
  | 'Action'
  | 'Action2'
  | 'Action3'
  | 'Action4';

export type CollisionFidelityChoice =
  | 'Default'
  | 'Hull'
  | 'Box'
  | 'PreciseConvexDecomposition';

export type RenderFidelityChoice = 'Automatic' | 'Precise' | 'Performance';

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
    collisionFidelity?: CollisionFidelityChoice;
    renderFidelity?: RenderFidelityChoice;
    diffuseFilePath: string;
    normalFilePath: string;
    metalnessFilePath: string;
    roughnessFilePath: string;
    emissiveFilePath: string;
    alphaMode?: MaterialAlphaMode;
    startFrame?: number;
    endFrame?: number;
    animationPriority?: AnimationPriorityChoice;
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
  summary?: ImportSummary;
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
  getTree: () => ImportTreeNode;
  validate: () => { errors: number; warnings: number };
}

const STYLE_ELEMENT_ID = 'st-ai-styles';
const LAST_IMPORT_STORAGE_KEY = 'roblox-studio.asset-importer.last-import';
const CUSTOM_PRESETS_STORAGE_KEY = 'roblox-studio.asset-importer.custom-presets';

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

function getStorage(win?: Window | null): Storage | null {
  try {
    if (win && win.localStorage) return win.localStorage;
  } catch {
    // Ignore cross-origin or private-mode access errors.
  }
  try {
    if (typeof localStorage !== 'undefined') return localStorage;
  } catch {
    // Ignore storage access errors.
  }
  return null;
}

const VALID_AXES = new Set<AxisChoice>(['Front', 'Back', 'Left', 'Right', 'Top', 'Bottom']);
const VALID_RIG_TYPES = new Set<RigTypeChoice>(['NoRig', 'R15', 'R6', 'Custom']);
const VALID_CONSTRAINTS = new Set<AssetImporterSettings['physicalConstraintType']>([
  'Motor6D',
  'AnimationConstraint',
  'BallSocketConstraint',
]);
const VALID_REST_POSES = new Set<AssetImporterSettings['restPose']>([
  'Default',
  'CurrentPose',
  'Custom',
]);

export function sanitizeImporterSettings(raw: Partial<AssetImporterSettings> | null | undefined): AssetImporterSettings {
  const base = cloneSettings(DEFAULT_SETTINGS);
  if (!raw || typeof raw !== 'object') return base;
  if (typeof raw.importName === 'string') base.importName = raw.importName;
  if (typeof raw.importAsModelAsset === 'boolean') base.importAsModelAsset = raw.importAsModelAsset;
  if (typeof raw.importAsPackage === 'boolean') base.importAsPackage = raw.importAsPackage;
  if (base.importAsPackage) base.importAsModelAsset = true;
  if (typeof raw.insertInWorkspace === 'boolean') base.insertInWorkspace = raw.insertInWorkspace;
  if (typeof raw.insertWithScenePosition === 'boolean') base.insertWithScenePosition = raw.insertWithScenePosition;
  if (typeof raw.useSceneOriginAsPivot === 'boolean') base.useSceneOriginAsPivot = raw.useSceneOriginAsPivot;
  if (typeof raw.anchored === 'boolean') base.anchored = raw.anchored;
  if (typeof raw.usesCages === 'boolean') base.usesCages = raw.usesCages;
  if (raw.worldForward && VALID_AXES.has(raw.worldForward)) base.worldForward = raw.worldForward;
  if (raw.worldUp && VALID_AXES.has(raw.worldUp)) base.worldUp = raw.worldUp;
  if (raw.scaleUnit && raw.scaleUnit in SCALE_UNIT_TO_STUDS) base.scaleUnit = raw.scaleUnit;
  if (typeof raw.scaleFactor === 'number' && Number.isFinite(raw.scaleFactor) && raw.scaleFactor > 0) {
    base.scaleFactor = raw.scaleFactor;
  }
  if (typeof raw.mergeMeshes === 'boolean') base.mergeMeshes = raw.mergeMeshes;
  if (typeof raw.invertNegativeFaces === 'boolean') base.invertNegativeFaces = raw.invertNegativeFaces;
  if (raw.rigType && VALID_RIG_TYPES.has(raw.rigType)) base.rigType = raw.rigType;
  if (typeof raw.rigScale === 'number' && Number.isFinite(raw.rigScale) && raw.rigScale > 0) {
    base.rigScale = raw.rigScale;
  }
  if (raw.physicalConstraintType && VALID_CONSTRAINTS.has(raw.physicalConstraintType)) {
    base.physicalConstraintType = raw.physicalConstraintType;
  }
  if (typeof raw.keepZeroInfluenceBones === 'boolean') base.keepZeroInfluenceBones = raw.keepZeroInfluenceBones;
  if (typeof raw.validateUgcBody === 'boolean') base.validateUgcBody = raw.validateUgcBody;
  if (raw.restPose && VALID_REST_POSES.has(raw.restPose)) base.restPose = raw.restPose;
  if (typeof raw.animationIdForRestPose === 'string') base.animationIdForRestPose = raw.animationIdForRestPose;
  return base;
}

function loadLastImportSettings(win?: Window | null): AssetImporterSettings {
  try {
    const storage = getStorage(win);
    const raw = storage ? storage.getItem(LAST_IMPORT_STORAGE_KEY) : null;
    if (!raw) return cloneSettings(DEFAULT_SETTINGS);
    const parsed = JSON.parse(raw) as Partial<AssetImporterSettings>;
    return sanitizeImporterSettings(parsed);
  } catch {
    return cloneSettings(DEFAULT_SETTINGS);
  }
}

function saveLastImportSettings(s: AssetImporterSettings, win?: Window | null): void {
  try {
    const storage = getStorage(win);
    if (storage) {
      storage.setItem(LAST_IMPORT_STORAGE_KEY, JSON.stringify(s));
    }
  } catch {
    // Ignore storage quota or private-mode failures.
  }
}

export function loadCustomPresets(win?: Window | null): Record<string, AssetImporterSettings> {
  const out: Record<string, AssetImporterSettings> = {};
  try {
    const storage = getStorage(win);
    const raw = storage ? storage.getItem(CUSTOM_PRESETS_STORAGE_KEY) : null;
    if (!raw) return out;
    const parsed = JSON.parse(raw) as Record<string, Partial<AssetImporterSettings>>;
    if (!parsed || typeof parsed !== 'object') return out;
    for (const [name, cfg] of Object.entries(parsed)) {
      const cleanName = name.trim();
      if (!cleanName || BUILT_IN_PRESETS.includes(cleanName as AssetImporterPresetId)) continue;
      out[cleanName] = sanitizeImporterSettings(cfg);
    }
  } catch {
    // Ignore corrupt or inaccessible storage.
  }
  return out;
}

export function saveCustomPreset(
  name: string,
  settings: AssetImporterSettings,
  win?: Window | null,
): boolean {
  const cleanName = name.trim().slice(0, 48);
  if (!cleanName || BUILT_IN_PRESETS.includes(cleanName as AssetImporterPresetId)) return false;
  try {
    const storage = getStorage(win);
    if (!storage) return false;
    const existing = loadCustomPresets(win);
    existing[cleanName] = sanitizeImporterSettings(settings);
    storage.setItem(CUSTOM_PRESETS_STORAGE_KEY, JSON.stringify(existing));
    return true;
  } catch {
    return false;
  }
}

export function deleteCustomPreset(name: string, win?: Window | null): boolean {
  const cleanName = name.trim();
  if (!cleanName) return false;
  try {
    const storage = getStorage(win);
    if (!storage) return false;
    const existing = loadCustomPresets(win);
    if (!(cleanName in existing)) return false;
    delete existing[cleanName];
    storage.setItem(CUSTOM_PRESETS_STORAGE_KEY, JSON.stringify(existing));
    return true;
  } catch {
    return false;
  }
}

function presetSettings(preset: AssetImporterPresetId, win?: Window | null): AssetImporterSettings {
  if (preset === 'Last Import') {
    return loadLastImportSettings(win);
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
  if (preset === 'R15 Avatar') {
    return {
      ...cloneSettings(DEFAULT_SETTINGS),
      anchored: false,
      usesCages: true,
      mergeMeshes: false,
      rigType: 'R15',
      rigScale: 1,
      physicalConstraintType: 'Motor6D',
      keepZeroInfluenceBones: false,
      validateUgcBody: true,
    };
  }
  if (preset === 'Layered Clothing') {
    return {
      ...cloneSettings(DEFAULT_SETTINGS),
      anchored: false,
      usesCages: true,
      mergeMeshes: false,
      rigType: 'R15',
      rigScale: 1,
      physicalConstraintType: 'Motor6D',
      keepZeroInfluenceBones: false,
      validateUgcBody: false,
    };
  }
  if (preset === 'Animation Only') {
    return {
      ...cloneSettings(DEFAULT_SETTINGS),
      importAsModelAsset: false,
      importAsPackage: false,
      insertInWorkspace: false,
      anchored: false,
      mergeMeshes: false,
      rigType: 'R15',
    };
  }
  return cloneSettings(DEFAULT_SETTINGS);
}

export interface MeshGeometryAnalysis {
  degenerateTriangles: number;
  nonManifoldEdges: number;
  hasInvalidCoords: boolean;
  skippedTopologyCheck: boolean;
}

const MAX_TOPOLOGY_CHECK_TRIS = 25000;

export function analyzeMeshGeometry(mesh: ImportedMeshData): MeshGeometryAnalysis {
  const verts = mesh.vertices;
  const triCount = Math.min(
    Math.max(0, Math.floor(mesh.triangleCount)),
    Math.floor(verts.length / 9),
  );
  let degenerateTriangles = 0;
  let nonManifoldEdges = 0;
  let hasInvalidCoords = false;
  const checkTopology = triCount <= MAX_TOPOLOGY_CHECK_TRIS;
  const edgeCounts = checkTopology ? new Map<string, number>() : null;

  const quantKey = (x: number, y: number, z: number): string =>
    `${Math.round(x * 1e4)},${Math.round(y * 1e4)},${Math.round(z * 1e4)}`;

  for (let t = 0; t < triCount; t++) {
    const b = t * 9;
    const ax = verts[b];
    const ay = verts[b + 1];
    const az = verts[b + 2];
    const bx = verts[b + 3];
    const by = verts[b + 4];
    const bz = verts[b + 5];
    const cx = verts[b + 6];
    const cy = verts[b + 7];
    const cz = verts[b + 8];

    if (
      !Number.isFinite(ax) || !Number.isFinite(ay) || !Number.isFinite(az) ||
      !Number.isFinite(bx) || !Number.isFinite(by) || !Number.isFinite(bz) ||
      !Number.isFinite(cx) || !Number.isFinite(cy) || !Number.isFinite(cz)
    ) {
      hasInvalidCoords = true;
      continue;
    }

    const e1x = bx - ax;
    const e1y = by - ay;
    const e1z = bz - az;
    const e2x = cx - ax;
    const e2y = cy - ay;
    const e2z = cz - az;
    const nx = e1y * e2z - e1z * e2y;
    const ny = e1z * e2x - e1x * e2z;
    const nz = e1x * e2y - e1y * e2x;
    if (nx * nx + ny * ny + nz * nz < 1e-20) {
      degenerateTriangles++;
      continue;
    }

    if (edgeCounts) {
      const ka = quantKey(ax, ay, az);
      const kb = quantKey(bx, by, bz);
      const kc = quantKey(cx, cy, cz);
      const pairs: [string, string][] = [
        [ka, kb],
        [kb, kc],
        [kc, ka],
      ];
      for (const [u, v] of pairs) {
        const ek = u < v ? `${u}|${v}` : `${v}|${u}`;
        edgeCounts.set(ek, (edgeCounts.get(ek) ?? 0) + 1);
      }
    }
  }

  if (edgeCounts) {
    for (const count of edgeCounts.values()) {
      if (count > 2) nonManifoldEdges++;
    }
  }

  return {
    degenerateTriangles,
    nonManifoldEdges,
    hasInvalidCoords,
    skippedTopologyCheck: !checkTopology,
  };
}

export function areAxesParallel(a: AxisChoice, b: AxisChoice): boolean {
  const group = (axis: AxisChoice): 'X' | 'Y' | 'Z' => {
    if (axis === 'Left' || axis === 'Right') return 'X';
    if (axis === 'Top' || axis === 'Bottom') return 'Y';
    return 'Z';
  };
  return group(a) === group(b);
}

const VALID_TEXTURE_PATH_RE = /\.(png|jpe?g|tga|bmp|dds)$/i;
const VALID_RBX_ASSET_ID_RE = /^(rbxassetid:\/\/)?\d+$/i;

export function isValidTexturePath(path: string): boolean {
  const trimmed = path.trim();
  if (!trimmed) return true;
  if (VALID_RBX_ASSET_ID_RE.test(trimmed)) return true;
  if (/^embedded:\/\/.+/i.test(trimmed)) return true;
  return VALID_TEXTURE_PATH_RE.test(trimmed);
}

export function validateImportTree(
  root: ImportTreeNode,
  settings: AssetImporterSettings,
): { errors: number; warnings: number } {
  const allNodes = collectNodes(root);
  const totalScale = (SCALE_UNIT_TO_STUDS[settings.scaleUnit] ?? 1) * (Number(settings.scaleFactor) || 1);
  const jointNames = allNodes
    .filter((n) => n.kind === 'JointImportData')
    .map((n) => n.importName);
  const hasJoints = jointNames.length > 0;
  const detectedRig = hasJoints ? detectRigTypeFromJoints(jointNames) : 'NoRig';
  const hasCageMesh = allNodes.some(
    (n) =>
      n.kind === 'MeshImportData' &&
      (/_(outer|inner)cage$/i.test(n.importName.trim()) ||
        Boolean(n.mesh?.cage?.hasOuterCage || n.mesh?.cage?.hasInnerCage)),
  );

  for (const node of allNodes) {
    const statuses: ImportStatusMessage[] = [];
    const trimmedName = node.importName.trim();
    if (!trimmedName) {
      statuses.push({
        level: 'error',
        code: 'EmptyNameError',
        message: 'ImportName cannot be empty.',
      });
    } else if (trimmedName.length > 50) {
      statuses.push({
        level: 'warning',
        code: 'NameExceedsCharacterLimitWarning',
        message: 'Name exceeds 50 characters and will be truncated.',
      });
    }

    if (node.kind === 'RootImportData') {
      if (!Number.isFinite(settings.scaleFactor) || settings.scaleFactor <= 0) {
        statuses.push({
          level: 'error',
          code: 'InvalidScaleFactorError',
          message: 'ScaleFactor must be a finite number greater than 0.',
        });
      }
      if (settings.rigType !== 'NoRig' && (!Number.isFinite(settings.rigScale) || settings.rigScale <= 0)) {
        statuses.push({
          level: 'error',
          code: 'InvalidRigScaleError',
          message: 'RigScale must be a finite number greater than 0.',
        });
      }
      if (areAxesParallel(settings.worldForward, settings.worldUp)) {
        statuses.push({
          level: 'error',
          code: 'ParallelWorldAxesError',
          message: `WorldForward (${settings.worldForward}) and WorldUp (${settings.worldUp}) cannot be parallel.`,
        });
      }
      if (settings.scaleUnit !== 'Studs') {
        statuses.push({
          level: 'warning',
          code: 'NonStudScaleUnitWarning',
          message: `ScaleUnit is ${settings.scaleUnit}; imported dimensions will be converted to studs.`,
        });
      }
      if (settings.rigType !== 'NoRig' && !hasJoints) {
        statuses.push({
          level: 'warning',
          code: 'MissingRigJointsWarning',
          message: `RigType is ${settings.rigType} but no skeleton joints were detected in this file.`,
        });
      } else if (
        hasJoints &&
        (settings.rigType === 'R15' || settings.rigType === 'R6') &&
        detectedRig !== 'NoRig' &&
        detectedRig !== settings.rigType
      ) {
        statuses.push({
          level: 'warning',
          code: 'RigTypeMismatchWarning',
          message: `Detected ${detectedRig} skeleton joints, but RigType is set to ${settings.rigType}.`,
        });
      }
      if (settings.usesCages && !hasCageMesh) {
        statuses.push({
          level: 'warning',
          code: 'MissingCageMeshWarning',
          message: 'UsesCages is enabled, but no _OuterCage or _InnerCage mesh was found.',
        });
      }
      if (settings.validateUgcBody && settings.rigType !== 'R15') {
        statuses.push({
          level: 'warning',
          code: 'UgcValidationRequiresR15Warning',
          message: 'ValidateUgcBody requires RigType to be R15.',
        });
      }
      if (
        settings.restPose === 'Custom' &&
        !VALID_RBX_ASSET_ID_RE.test(settings.animationIdForRestPose.trim())
      ) {
        statuses.push({
          level: 'warning',
          code: 'InvalidRestPoseAnimationIdWarning',
          message: 'Custom RestPose requires a valid rbxassetid:// animation ID.',
        });
      }
      if (settings.mergeMeshes) {
        const checkedMeshes = allNodes.filter((n) => n.checked && n.kind === 'MeshImportData' && n.mesh);
        if (checkedMeshes.length > 1) {
          const mergedTris = checkedMeshes.reduce((acc, n) => acc + (n.mesh?.triangleCount ?? 0), 0);
          if (mergedTris > 20000) {
            statuses.push({
              level: 'warning',
              code: 'MergedMeshExceedsTriangleLimitWarning',
              message: `MergeMeshes combines ${checkedMeshes.length} meshes (${mergedTris.toLocaleString()} tris), exceeding Roblox's 20,000-triangle MeshPart limit.`,
            });
          }
        }
      }
    } else if (node.kind === 'MeshImportData' && node.mesh) {
      const m = node.mesh;
      if (m.triangleCount === 0) {
        statuses.push({
          level: 'error',
          code: 'NullNodeError',
          message: 'Mesh contains zero triangles.',
        });
      } else {
        const analysis = analyzeMeshGeometry(m);
        if (analysis.hasInvalidCoords) {
          statuses.push({
            level: 'error',
            code: 'InvalidGeometryError',
            message: 'Mesh contains NaN or Infinity vertex coordinates.',
          });
        }
        if (m.triangleCount > 20000) {
          statuses.push({
            level: 'warning',
            code: 'UGCMaxMeshTrianglesWarning',
            message: `Mesh has ${m.triangleCount.toLocaleString()} triangles (above 20,000 limit).`,
          });
        } else if (settings.validateUgcBody && m.triangleCount > 4000) {
          statuses.push({
            level: 'warning',
            code: 'UgcBodyTriangleBudgetWarning',
            message: `Mesh has ${m.triangleCount.toLocaleString()} triangles (exceeds 4,000 UGC body part budget).`,
          });
        }
        if (analysis.degenerateTriangles > 0) {
          statuses.push({
            level: 'warning',
            code: 'DegenerateTrianglesWarning',
            message: `Mesh contains ${analysis.degenerateTriangles.toLocaleString()} zero-area degenerate triangle(s).`,
          });
        }
        if (analysis.nonManifoldEdges > 0) {
          statuses.push({
            level: 'warning',
            code: 'NonManifoldGeometryWarning',
            message: `Mesh has ${analysis.nonManifoldEdges.toLocaleString()} non-manifold edge(s) shared by >2 faces.`,
          });
        }
        const maxScaledDim = Math.max(m.bounds.sx, m.bounds.sy, m.bounds.sz) * totalScale;
        if (maxScaledDim > 2048) {
          statuses.push({
            level: 'warning',
            code: 'MeshExceedsMaxSizeWarning',
            message: `Scaled size (${maxScaledDim.toFixed(1)} studs) exceeds Roblox's 2048-stud BasePart limit.`,
          });
        } else if (maxScaledDim > 0 && maxScaledDim < 0.001) {
          statuses.push({
            level: 'warning',
            code: 'MeshTooSmallWarning',
            message: 'Scaled dimensions are below 0.001 studs and may be clamped by Studio.',
          });
        }
        const uvBounds = computeUvBoundsAndTiling(m);
        if (uvBounds && uvBounds.outOfRangeCount > 0) {
          statuses.push({
            level: 'warning',
            code: 'UvOutOfRangeWarning',
            message: `${uvBounds.outOfRangeCount.toLocaleString()} UV coordinate(s) fall outside [0, 1]; texture tiling may occur.`,
          });
        }
        if (
          m.rig?.missingBones &&
          m.rig.missingBones.length > 0 &&
          (settings.rigType === 'R15' || settings.rigType === 'R6')
        ) {
          const previewBones = m.rig.missingBones.slice(0, 6).join(', ');
          const suffix = m.rig.missingBones.length > 6 ? `, +${m.rig.missingBones.length - 6} more` : '';
          statuses.push({
            level: 'warning',
            code: 'MissingRequiredRigBonesWarning',
            message: `Missing ${m.rig.missingBones.length} required ${settings.rigType} bone(s): ${previewBones}${suffix}.`,
          });
        }
        if (Array.isArray(m.errors)) {
          for (const diag of m.errors) {
            if (!diag?.message) continue;
            statuses.push({
              level: 'error',
              code: diag.code || 'MeshParserError',
              message: diag.message,
            });
          }
        }
        if (Array.isArray(m.warnings)) {
          for (const diag of m.warnings) {
            if (!diag?.message) continue;
            statuses.push({
              level: diag.severity === 'error' ? 'error' : 'warning',
              code: diag.code || 'MeshParserWarning',
              message: diag.message,
            });
          }
        }
      }
    } else if (node.kind === 'MaterialImportData') {
      const texFields: Array<[string, string]> = [
        ['DiffuseFilePath', node.props.diffuseFilePath],
        ['NormalFilePath', node.props.normalFilePath],
        ['MetalnessFilePath', node.props.metalnessFilePath],
        ['RoughnessFilePath', node.props.roughnessFilePath],
        ['EmissiveFilePath', node.props.emissiveFilePath],
      ];
      for (const [fieldName, val] of texFields) {
        if (!isValidTexturePath(val)) {
          statuses.push({
            level: 'warning',
            code: 'UnsupportedTextureFormatWarning',
            message: `${fieldName} must be an rbxassetid:// or .png/.jpg/.tga/.bmp/.dds texture.`,
          });
        }
      }
    } else if (node.kind === 'AnimationImportData') {
      const start = node.props.startFrame ?? 0;
      const end = node.props.endFrame ?? 60;
      if (!Number.isFinite(start) || !Number.isFinite(end) || start < 0 || end < start) {
        statuses.push({
          level: 'warning',
          code: 'InvalidAnimationFrameRangeWarning',
          message: `Animation frame range (${start}..${end}) is invalid; EndFrame must be >= StartFrame >= 0.`,
        });
      }
      if (node.checked && settings.rigType === 'NoRig') {
        statuses.push({
          level: 'warning',
          code: 'AnimationWithoutRigWarning',
          message: 'Animation is selected for import while RigType is NoRig.',
        });
      }
    } else if (node.kind === 'FacsImportData') {
      if (settings.rigType === 'NoRig') {
        statuses.push({
          level: 'warning',
          code: 'FacsRequiresRigWarning',
          message: 'FaceControls (FACS) requires RigType to be R15 or Custom.',
        });
      }
    }

    node.statuses = statuses;
  }

  // Detect duplicate sibling ImportNames under the same parent.
  const checkDuplicateSiblings = (parent: ImportTreeNode) => {
    const seen = new Map<string, ImportTreeNode[]>();
    for (const child of parent.children) {
      const key = child.importName.trim();
      if (key) {
        const list = seen.get(key) ?? [];
        list.push(child);
        seen.set(key, list);
      }
      checkDuplicateSiblings(child);
    }
    for (const [dupName, nodes] of seen.entries()) {
      if (nodes.length > 1) {
        for (const n of nodes) {
          n.statuses.push({
            level: 'warning',
            code: 'DuplicateImportNameWarning',
            message: `Sibling nodes share ImportName "${dupName}"; Studio will disambiguate names on import.`,
          });
        }
      }
    }
  };
  checkDuplicateSiblings(root);

  let errors = 0;
  let warnings = 0;
  for (const node of allNodes) {
    if (!node.checked) continue;
    for (const s of node.statuses) {
      if (s.level === 'error') errors++;
      else if (s.level === 'warning') warnings++;
    }
  }
  return { errors, warnings };
}

export interface ImportSummary {
  totalMeshes: number;
  checkedMeshes: number;
  checkedAnimations: number;
  checkedJoints: number;
  totalTriangles: number;
  errors: number;
  warnings: number;
  canImport: boolean;
}

export function getImportSummary(
  root: ImportTreeNode,
  settings: AssetImporterSettings,
): ImportSummary {
  const { errors, warnings } = validateImportTree(root, settings);
  const allNodes = collectNodes(root);
  let totalMeshes = 0;
  let checkedMeshes = 0;
  let checkedAnimations = 0;
  let checkedJoints = 0;
  let totalTriangles = 0;
  for (const n of allNodes) {
    if (n.kind === 'MeshImportData' && n.mesh) {
      totalMeshes++;
      if (n.checked) {
        checkedMeshes++;
        totalTriangles += n.mesh.triangleCount;
      }
    } else if (n.kind === 'AnimationImportData' && n.checked) {
      checkedAnimations++;
    } else if (n.kind === 'JointImportData' && n.checked) {
      checkedJoints++;
    }
  }
  return {
    totalMeshes,
    checkedMeshes,
    checkedAnimations,
    checkedJoints,
    totalTriangles,
    errors,
    warnings,
    canImport: errors === 0 && (checkedMeshes > 0 || checkedAnimations > 0),
  };
}

function asElement(target: EventTarget | null): HTMLElement | null {
  if (!target || typeof target !== 'object') return null;
  const node = target as { nodeType?: number; parentElement?: HTMLElement | null };
  if (node.nodeType === 1) return target as HTMLElement;
  if (node.nodeType === 3) return node.parentElement ?? null;
  return null;
}

function isImeComposing(ev: KeyboardEvent): boolean {
  return Boolean(
    ev.isComposing ||
      ev.keyCode === 229 ||
      ev.key === 'Process' ||
      ev.key === 'Dead',
  );
}

function computeTriangleNormal(
  verts: Float32Array,
  base: number,
): [number, number, number] {
  const e1x = verts[base + 3] - verts[base];
  const e1y = verts[base + 4] - verts[base + 1];
  const e1z = verts[base + 5] - verts[base + 2];
  const e2x = verts[base + 6] - verts[base];
  const e2y = verts[base + 7] - verts[base + 1];
  const e2z = verts[base + 8] - verts[base + 2];
  const nx = e1y * e2z - e1z * e2y;
  const ny = e1z * e2x - e1x * e2z;
  const nz = e1x * e2y - e1y * e2x;
  const len = Math.hypot(nx, ny, nz);
  if (len > 1e-8) {
    return [nx / len, ny / len, nz / len];
  }
  return [0, 1, 0];
}

function axisVector(axis: AxisChoice): [number, number, number] {
  switch (axis) {
    case 'Right': return [1, 0, 0];
    case 'Left': return [-1, 0, 0];
    case 'Top': return [0, 1, 0];
    case 'Bottom': return [0, -1, 0];
    case 'Back': return [0, 0, 1];
    case 'Front': return [0, 0, -1];
  }
}

export function transformImportedMesh(
  mesh: ImportedMeshData,
  settings: AssetImporterSettings,
): ImportedMeshData {
  const triCount = Math.min(
    Math.max(0, Math.floor(mesh.triangleCount)),
    Math.floor(mesh.vertices.length / 9),
  );
  const vertLen = triCount * 9;
  const outVerts = new Float32Array(vertLen);
  const outNorms = new Float32Array(vertLen);
  const rawScaleFactor = Number(settings.scaleFactor);
  const safeScaleFactor = Number.isFinite(rawScaleFactor) && rawScaleFactor > 0 ? rawScaleFactor : 1;
  const scale = (SCALE_UNIT_TO_STUDS[settings.scaleUnit] ?? 1) * safeScaleFactor;

  let rx = 1, ry = 0, rz = 0;
  let ux = 0, uy = 1, uz = 0;
  let fx = 0, fy = 0, fz = -1;
  if (!areAxesParallel(settings.worldForward, settings.worldUp)) {
    [fx, fy, fz] = axisVector(settings.worldForward);
    [ux, uy, uz] = axisVector(settings.worldUp);
    rx = fy * uz - fz * uy;
    ry = fz * ux - fx * uz;
    rz = fx * uy - fy * ux;
  }

  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;

  const invert = Boolean(settings.invertNegativeFaces);
  const normSign = invert ? -1 : 1;

  const srcUvs = mesh.uvs && mesh.uvs.length >= triCount * 6 ? mesh.uvs : null;
  const outUvs = srcUvs ? new Float32Array(triCount * 6) : undefined;
  const srcColors = mesh.colors && mesh.colors.length >= triCount * 9 ? mesh.colors : null;
  const outColors = srcColors ? new Float32Array(triCount * 9) : undefined;

  for (let t = 0; t < triCount; t++) {
    const base = t * 9;
    const uvBase = t * 6;
    const srcOrder = invert ? [0, 2, 1] : [0, 1, 2];
    for (let v = 0; v < 3; v++) {
      const sOff = base + srcOrder[v] * 3;
      const dOff = base + v * 3;
      if (srcUvs && outUvs) {
        const sUv = uvBase + srcOrder[v] * 2;
        const dUv = uvBase + v * 2;
        outUvs[dUv] = srcUvs[sUv];
        outUvs[dUv + 1] = srcUvs[sUv + 1];
      }
      if (srcColors && outColors) {
        outColors[dOff] = srcColors[sOff];
        outColors[dOff + 1] = srcColors[sOff + 1];
        outColors[dOff + 2] = srcColors[sOff + 2];
      }
      const px = mesh.vertices[sOff];
      const py = mesh.vertices[sOff + 1];
      const pz = mesh.vertices[sOff + 2];
      const tx = (px * rx + py * ry + pz * rz) * scale || 0;
      const ty = (px * ux + py * uy + pz * uz) * scale || 0;
      const tz = -(px * fx + py * fy + pz * fz) * scale || 0;
      outVerts[dOff] = tx;
      outVerts[dOff + 1] = ty;
      outVerts[dOff + 2] = tz;

      if (tx < minX) minX = tx;
      if (ty < minY) minY = ty;
      if (tz < minZ) minZ = tz;
      if (tx > maxX) maxX = tx;
      if (ty > maxY) maxY = ty;
      if (tz > maxZ) maxZ = tz;

      const nx = mesh.normals[sOff] ?? 0;
      const ny = mesh.normals[sOff + 1] ?? 1;
      const nz = mesh.normals[sOff + 2] ?? 0;
      let tnx = (nx * rx + ny * ry + nz * rz) * normSign;
      let tny = (nx * ux + ny * uy + nz * uz) * normSign;
      let tnz = -(nx * fx + ny * fy + nz * fz) * normSign;
      const nLen = Math.hypot(tnx, tny, tnz);
      if (Number.isFinite(nLen) && nLen > 1e-8) {
        tnx /= nLen;
        tny /= nLen;
        tnz /= nLen;
      } else {
        tnx = 0;
        tny = 1;
        tnz = 0;
      }
      outNorms[dOff] = tnx;
      outNorms[dOff + 1] = tny;
      outNorms[dOff + 2] = tnz;
    }
  }

  const hasFiniteBounds =
    triCount > 0 &&
    Number.isFinite(minX) && Number.isFinite(maxX) &&
    Number.isFinite(minY) && Number.isFinite(maxY) &&
    Number.isFinite(minZ) && Number.isFinite(maxZ);

  const transformedOrigin = mesh.origin
    ? {
        x: (mesh.origin.x * rx + mesh.origin.y * ry + mesh.origin.z * rz) * scale || 0,
        y: (mesh.origin.x * ux + mesh.origin.y * uy + mesh.origin.z * uz) * scale || 0,
        z: -(mesh.origin.x * fx + mesh.origin.y * fy + mesh.origin.z * fz) * scale || 0,
      }
    : undefined;

  return {
    ...mesh,
    name: mesh.name,
    vertices: outVerts,
    normals: outNorms,
    ...(outUvs ? { uvs: outUvs } : {}),
    ...(outColors ? { colors: outColors } : {}),
    vertexCount: triCount * 3,
    triangleCount: triCount,
    bounds: hasFiniteBounds
      ? {
          sx: Math.max(0, maxX - minX),
          sy: Math.max(0, maxY - minY),
          sz: Math.max(0, maxZ - minZ),
        }
      : { sx: 0, sy: 0, sz: 0 },
    ...(hasFiniteBounds
      ? {
          min: { x: minX, y: minY, z: minZ },
          max: { x: maxX, y: maxY, z: maxZ },
        }
      : {}),
    ...(settings.useSceneOriginAsPivot
      ? { origin: { x: 0, y: 0, z: 0 } }
      : transformedOrigin
        ? { origin: transformedOrigin }
        : hasFiniteBounds
          ? {
              origin: {
                x: (minX + maxX) * 0.5,
                y: (minY + maxY) * 0.5,
                z: (minZ + maxZ) * 0.5,
              },
            }
          : {}),
  };
}

export function mergeImportedMeshes(
  list: ImportedMeshData[],
  name = 'MergedMesh',
): ImportedMeshData {
  if (list.length === 0) {
    return {
      name,
      vertices: new Float32Array(0),
      normals: new Float32Array(0),
      vertexCount: 0,
      triangleCount: 0,
      bounds: { sx: 0, sy: 0, sz: 0 },
    };
  }
  if (list.length === 1) {
    return { ...list[0], name: name || list[0].name };
  }
  const meshLengths = list.map((m) =>
    Math.min(
      Math.max(0, Math.floor(m.triangleCount)) * 9,
      Math.floor(m.vertices.length / 9) * 9,
    ),
  );
  let totalVertFloats = 0;
  for (const len of meshLengths) {
    totalVertFloats += len;
  }
  const hasAnyUvs = list.some((m, mi) => meshLengths[mi] > 0 && Boolean(m.uvs));
  const hasAnyColors = list.some((m, mi) => meshLengths[mi] > 0 && Boolean(m.colors));
  const verts = new Float32Array(totalVertFloats);
  const norms = new Float32Array(totalVertFloats);
  const uvs = hasAnyUvs ? new Float32Array(Math.floor(totalVertFloats / 3) * 2) : undefined;
  const colors = hasAnyColors ? new Float32Array(totalVertFloats) : undefined;
  if (colors) colors.fill(1);
  let offset = 0;
  let uvOffset = 0;
  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;

  for (let mi = 0; mi < list.length; mi++) {
    const m = list[mi];
    const len = meshLengths[mi];
    if (len === 0) continue;
    verts.set(m.vertices.subarray(0, len), offset);
    const normLen = Math.min(len, m.normals.length);
    if (normLen > 0) {
      norms.set(m.normals.subarray(0, normLen), offset);
    }
    const uvFloats = Math.floor(len / 3) * 2;
    if (uvs && m.uvs && m.uvs.length > 0) {
      const uvCopy = Math.min(uvFloats, m.uvs.length);
      uvs.set(m.uvs.subarray(0, uvCopy), uvOffset);
    }
    if (colors && m.colors && m.colors.length > 0) {
      const colCopy = Math.min(len, m.colors.length);
      colors.set(m.colors.subarray(0, colCopy), offset);
    }
    for (let i = 0; i < len; i += 3) {
      const x = m.vertices[i];
      const y = m.vertices[i + 1];
      const z = m.vertices[i + 2];
      if (x < minX) minX = x;
      if (y < minY) minY = y;
      if (z < minZ) minZ = z;
      if (x > maxX) maxX = x;
      if (y > maxY) maxY = y;
      if (z > maxZ) maxZ = z;
    }
    offset += len;
    uvOffset += uvFloats;
  }

  const triangleCount = Math.floor(totalVertFloats / 9);
  const hasFiniteBounds =
    triangleCount > 0 &&
    Number.isFinite(minX) && Number.isFinite(maxX) &&
    Number.isFinite(minY) && Number.isFinite(maxY) &&
    Number.isFinite(minZ) && Number.isFinite(maxZ);

  return {
    name,
    vertices: verts,
    normals: norms,
    ...(uvs ? { uvs } : {}),
    ...(colors ? { colors } : {}),
    vertexCount: triangleCount * 3,
    triangleCount,
    bounds: hasFiniteBounds
      ? {
          sx: Math.max(0, maxX - minX),
          sy: Math.max(0, maxY - minY),
          sz: Math.max(0, maxZ - minZ),
        }
      : { sx: 0, sy: 0, sz: 0 },
    ...(hasFiniteBounds
      ? {
          min: { x: minX || 0, y: minY || 0, z: minZ || 0 },
          max: { x: maxX || 0, y: maxY || 0, z: maxZ || 0 },
          origin: {
            x: (minX + maxX) * 0.5 || 0,
            y: (minY + maxY) * 0.5 || 0,
            z: (minZ + maxZ) * 0.5 || 0,
          },
        }
      : {}),
  };
}

/**
 * Parses a binary or ASCII STL buffer into ImportedMeshData centered at origin.
 */
export function parseStlMesh(bytes: Uint8Array, name = 'ImportedStl'): ImportedMeshData {
  if (bytes.byteLength >= 84) {
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const triCount = view.getUint32(80, true);
    const expectedLen = 84 + triCount * 50;
    if (triCount === 0 && bytes.byteLength === 84) {
      return {
        name,
        vertices: new Float32Array(0),
        normals: new Float32Array(0),
        vertexCount: 0,
        triangleCount: 0,
        bounds: { sx: 0, sy: 0, sz: 0 },
      };
    }
    if (triCount > 0 && expectedLen === bytes.byteLength) {
      const verts = new Float32Array(triCount * 9);
      const norms = new Float32Array(triCount * 9);
      let minX = Infinity;
      let minY = Infinity;
      let minZ = Infinity;
      let maxX = -Infinity;
      let maxY = -Infinity;
      let maxZ = -Infinity;
      let hasInvalid = false;

      for (let t = 0; t < triCount; t++) {
        const off = 84 + t * 50;
        let nx = view.getFloat32(off, true);
        let ny = view.getFloat32(off + 4, true);
        let nz = view.getFloat32(off + 8, true);
        const nLen = Math.hypot(nx, ny, nz);
        const hasValidNormal = Number.isFinite(nLen) && nLen > 1e-8;
        if (hasValidNormal) {
          nx /= nLen;
          ny /= nLen;
          nz /= nLen;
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
          if (!Number.isFinite(x) || !Number.isFinite(y) || !Number.isFinite(z)) {
            hasInvalid = true;
          } else {
            if (x < minX) minX = x;
            if (y < minY) minY = y;
            if (z < minZ) minZ = z;
            if (x > maxX) maxX = x;
            if (y > maxY) maxY = y;
            if (z > maxZ) maxZ = z;
          }
        }
        if (!hasValidNormal) {
          [nx, ny, nz] = computeTriangleNormal(verts, base);
        }
        for (let v = 0; v < 3; v++) {
          norms[base + v * 3] = nx;
          norms[base + v * 3 + 1] = ny;
          norms[base + v * 3 + 2] = nz;
        }
      }

      const hasFiniteBounds =
        !hasInvalid &&
        Number.isFinite(minX) && Number.isFinite(maxX) &&
        Number.isFinite(minY) && Number.isFinite(maxY) &&
        Number.isFinite(minZ) && Number.isFinite(maxZ);
      if (hasFiniteBounds) {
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
        vertexCount: triCount * 3,
        triangleCount: triCount,
        bounds: hasFiniteBounds
          ? {
              sx: Math.max(0, maxX - minX),
              sy: Math.max(0, maxY - minY),
              sz: Math.max(0, maxZ - minZ),
            }
          : { sx: 0, sy: 0, sz: 0 },
      };
    }
  }

  // Fallback to ASCII STL.
  const text = new TextDecoder('utf-8').decode(bytes);
  const vertsArr: number[] = [];
  const normsArr: number[] = [];
  let curNx = 0;
  let curNy = 0;
  let curNz = 0;
  const lines = text.split(/\r?\n/);
  for (let i = 0; i < lines.length; i++) {
    const trimmed = lines[i].trim();
    if (trimmed.startsWith('facet normal')) {
      const p = trimmed.split(/\s+/);
      curNx = parseFloat(p[2]) || 0;
      curNy = parseFloat(p[3]) || 0;
      curNz = parseFloat(p[4]) || 0;
      const len = Math.hypot(curNx, curNy, curNz);
      if (Number.isFinite(len) && len > 1e-8) {
        curNx /= len;
        curNy /= len;
        curNz /= len;
      } else {
        curNx = 0;
        curNy = 0;
        curNz = 0;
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

  const triangleCount = Math.floor(vertsArr.length / 9);
  const usableFloats = triangleCount * 9;
  const verts = new Float32Array(usableFloats);
  const norms = new Float32Array(usableFloats);
  for (let i = 0; i < usableFloats; i++) {
    verts[i] = vertsArr[i];
    norms[i] = normsArr[i];
  }
  for (let t = 0; t < triangleCount; t++) {
    const base = t * 9;
    const nLen = Math.hypot(norms[base], norms[base + 1], norms[base + 2]);
    if (!Number.isFinite(nLen) || nLen <= 1e-8) {
      const [nx, ny, nz] = computeTriangleNormal(verts, base);
      for (let v = 0; v < 3; v++) {
        norms[base + v * 3] = nx;
        norms[base + v * 3 + 1] = ny;
        norms[base + v * 3 + 2] = nz;
      }
    }
  }

  const vertexCount = triangleCount * 3;
  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;
  let hasInvalid = false;
  for (let i = 0; i < verts.length; i += 3) {
    const x = verts[i];
    const y = verts[i + 1];
    const z = verts[i + 2];
    if (!Number.isFinite(x) || !Number.isFinite(y) || !Number.isFinite(z)) {
      hasInvalid = true;
    } else {
      if (x < minX) minX = x;
      if (y < minY) minY = y;
      if (z < minZ) minZ = z;
      if (x > maxX) maxX = x;
      if (y > maxY) maxY = y;
      if (z > maxZ) maxZ = z;
    }
  }
  const hasFiniteBounds =
    !hasInvalid &&
    vertexCount > 0 &&
    Number.isFinite(minX) && Number.isFinite(maxX) &&
    Number.isFinite(minY) && Number.isFinite(maxY) &&
    Number.isFinite(minZ) && Number.isFinite(maxZ);
  if (hasFiniteBounds) {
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
    bounds: hasFiniteBounds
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

function injectStyles(doc: Document | null = typeof document !== 'undefined' ? document : null): void {
  if (!doc) return;
  if (doc.getElementById(STYLE_ELEMENT_ID)) return;
  const style = doc.createElement('style');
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
  font-family: var(--st-font, 'Builder Sans', 'Source Sans Pro', 'Segoe UI', Arial, sans-serif);
  font-size: 12px;
  line-height: 1.35;
  box-sizing: border-box;
  user-select: none;
  overflow: hidden;
}

html[data-studio-theme="dark"] .st-ai-root {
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

.st-ai-tree-search-row {
  display: flex;
  align-items: center;
  gap: 4px;
  padding: 4px 6px;
  border-bottom: 1px solid var(--st-ai-border);
  background: var(--st-ai-panel-alt);
  flex-shrink: 0;
}

.st-ai-tree-search-row .st-ai-input {
  flex: 1;
  min-width: 0;
}

.st-ai-prop-row.is-disabled {
  opacity: 0.55;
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

.st-ai-tree-empty {
  padding: 16px 12px;
  text-align: center;
  color: var(--st-ai-fg-muted);
  font-size: 11px;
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

.st-ai-tree-row:focus-visible {
  outline: 1px solid var(--st-ai-accent);
  outline-offset: -1px;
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

.st-ai-preview-wrap.is-dragover {
  outline: 2px dashed var(--st-ai-accent);
  outline-offset: -4px;
}

.st-ai-canvas {
  width: 100%;
  height: 100%;
  display: block;
  cursor: grab;
  touch-action: none;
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

html[data-studio-theme="dark"] .st-ai-section-hdr:hover {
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

.st-ai-msg-list {
  display: flex;
  flex-direction: column;
  gap: 3px;
  padding: 4px 10px;
}

.st-ai-msg-item {
  display: flex;
  align-items: flex-start;
  gap: 6px;
  font-size: 11px;
  line-height: 1.35;
  padding: 3px 6px;
  border-radius: 2px;
  background: var(--st-ai-panel-alt);
  color: var(--st-ai-fg);
}

.st-ai-msg-item.is-error {
  color: var(--st-ai-err);
}

.st-ai-msg-item.is-warning {
  color: var(--st-ai-warn);
}

.st-ai-msg-item img {
  width: 13px;
  height: 13px;
  flex-shrink: 0;
  margin-top: 1px;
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

.st-ai-preset-save-bar {
  display: inline-flex;
  align-items: center;
  gap: 4px;
}

.st-ai-preset-save-bar[hidden] {
  display: none;
}

.st-ai-preset-save-bar .st-ai-input {
  width: 130px;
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
  (doc.head ?? doc.documentElement)?.appendChild(style);
}

function isDarkTheme(doc: Document | null = typeof document !== 'undefined' ? document : null): boolean {
  const rootEl = doc?.documentElement;
  if (!rootEl) return false;
  return (
    rootEl.getAttribute('data-studio-theme') === 'dark' ||
    rootEl.getAttribute('data-theme') === 'dark'
  );
}

function formatBounds(m: ImportedMeshData | null, scale: number): string {
  if (!m) return '0.00 x 0.00 x 0.00';
  const safeScale = Number.isFinite(scale) && scale > 0 ? scale : 1;
  const fmt = (v: number): string => {
    const scaled = v * safeScale;
    return Number.isFinite(scaled) && scaled >= 0 ? scaled.toFixed(2) : '0.00';
  };
  return `${fmt(m.bounds.sx)} x ${fmt(m.bounds.sy)} x ${fmt(m.bounds.sz)}`;
}

export interface GlbMaterialTextures {
  diffuseFilePath: string;
  normalFilePath: string;
  metalnessFilePath: string;
  roughnessFilePath: string;
  emissiveFilePath: string;
  alphaMode?: MaterialAlphaMode;
}

export interface GlbMetadata {
  jointNames: string[];
  animationNames: string[];
  materialNames: string[];
  materialTextures?: GlbMaterialTextures[];
  attachmentNames?: string[];
  hasMorphTargets: boolean;
  morphTargetCount: number;
}

const R15_CORE_JOINTS = new Set([
  'upper_torso', 'uppertorso',
  'lower_torso', 'lowertorso',
  'leftupperarm', 'rightupperarm',
  'leftupperleg', 'rightupperleg',
]);

const R6_CORE_JOINTS = new Set([
  'torso',
  'left arm', 'leftarm',
  'right arm', 'rightarm',
  'left leg', 'leftleg',
  'right leg', 'rightleg',
]);

export function detectRigTypeFromJoints(jointNames: readonly string[]): RigTypeChoice {
  if (jointNames.length === 0) return 'NoRig';
  const normalized = new Set(jointNames.map((n) => n.trim().toLowerCase()));
  let r15Hits = 0;
  for (const j of R15_CORE_JOINTS) {
    if (normalized.has(j)) r15Hits++;
  }
  if (r15Hits >= 2) return 'R15';
  let r6Hits = 0;
  for (const j of R6_CORE_JOINTS) {
    if (normalized.has(j)) r6Hits++;
  }
  if (r6Hits >= 2) return 'R6';
  return 'Custom';
}

export function inspectObjMetadata(text: string): GlbMetadata {
  const materialSet = new Set<string>();
  const attachmentSet = new Set<string>();
  const lines = text.split(/\r?\n/);
  for (let i = 0; i < lines.length; i++) {
    const trimmed = lines[i].trim();
    if (trimmed.startsWith('usemtl ')) {
      const name = trimmed.slice(7).trim();
      if (name) materialSet.add(name);
    } else if (trimmed.startsWith('o ') || trimmed.startsWith('g ')) {
      const name = trimmed.slice(2).trim();
      if (name && /_att$/i.test(name)) {
        attachmentSet.add(name.replace(/_att$/i, ''));
      }
    }
  }
  return {
    jointNames: [],
    animationNames: [],
    materialNames: Array.from(materialSet),
    attachmentNames: Array.from(attachmentSet),
    hasMorphTargets: false,
    morphTargetCount: 0,
  };
}

export function inspectGltfJsonMetadata(jsonText: string): GlbMetadata {
  const empty: GlbMetadata = {
    jointNames: [],
    animationNames: [],
    materialNames: [],
    attachmentNames: [],
    hasMorphTargets: false,
    morphTargetCount: 0,
  };
  try {
    const gltf = JSON.parse(jsonText) as {
      nodes?: Array<{ name?: string }>;
      skins?: Array<{ joints?: number[] }>;
      animations?: Array<{ name?: string }>;
      textures?: Array<{ source?: number }>;
      images?: Array<{ name?: string; uri?: string; mimeType?: string }>;
      materials?: Array<{
        name?: string;
        alphaMode?: string;
        pbrMetallicRoughness?: {
          baseColorTexture?: { index?: number };
          metallicRoughnessTexture?: { index?: number };
        };
        normalTexture?: { index?: number };
        emissiveTexture?: { index?: number };
      }>;
      meshes?: Array<{ primitives?: Array<{ targets?: unknown[] }> }>;
    };
    const nodes = Array.isArray(gltf.nodes) ? gltf.nodes : [];
    const textures = Array.isArray(gltf.textures) ? gltf.textures : [];
    const images = Array.isArray(gltf.images) ? gltf.images : [];

    const resolveTexPath = (texRef?: { index?: number }): string => {
      if (!texRef || typeof texRef.index !== 'number') return '';
      const srcIdx = textures[texRef.index]?.source;
      if (typeof srcIdx !== 'number') return '';
      const img = images[srcIdx];
      if (!img) return '';
      if (typeof img.uri === 'string' && img.uri && !img.uri.startsWith('data:')) {
        return img.uri;
      }
      const ext = img.mimeType === 'image/jpeg' ? '.jpg' : '.png';
      const label = img.name?.trim() || `image_${srcIdx}${ext}`;
      return `embedded://${label}`;
    };

    const seenJoints = new Set<number>();
    const jointNames: string[] = [];
    if (Array.isArray(gltf.skins)) {
      for (const skin of gltf.skins) {
        if (!Array.isArray(skin?.joints)) continue;
        for (const jIdx of skin.joints) {
          if (typeof jIdx !== 'number' || seenJoints.has(jIdx)) continue;
          seenJoints.add(jIdx);
          const rawName = nodes[jIdx]?.name?.trim();
          jointNames.push(rawName || `Joint_${jIdx}`);
        }
      }
    }

    const animationNames: string[] = [];
    if (Array.isArray(gltf.animations)) {
      gltf.animations.forEach((anim, idx) => {
        const rawName = anim?.name?.trim();
        animationNames.push(rawName || `Animation_${idx + 1}`);
      });
    }

    const materialNames: string[] = [];
    const materialTextures: GlbMaterialTextures[] = [];
    if (Array.isArray(gltf.materials)) {
      gltf.materials.forEach((mat, idx) => {
        const rawName = mat?.name?.trim();
        materialNames.push(rawName || `Material_${idx + 1}`);
        const mrPath = resolveTexPath(mat?.pbrMetallicRoughness?.metallicRoughnessTexture);
        const alphaMode: MaterialAlphaMode =
          mat?.alphaMode === 'BLEND'
            ? 'Transparency'
            : mat?.alphaMode === 'MASK'
              ? 'Overlay'
              : 'Opaque';
        materialTextures.push({
          diffuseFilePath: resolveTexPath(mat?.pbrMetallicRoughness?.baseColorTexture),
          normalFilePath: resolveTexPath(mat?.normalTexture),
          metalnessFilePath: mrPath,
          roughnessFilePath: mrPath,
          emissiveFilePath: resolveTexPath(mat?.emissiveTexture),
          alphaMode,
        });
      });
    }

    let morphTargetCount = 0;
    if (Array.isArray(gltf.meshes)) {
      for (const mesh of gltf.meshes) {
        if (!Array.isArray(mesh?.primitives)) continue;
        for (const prim of mesh.primitives) {
          if (Array.isArray(prim?.targets) && prim.targets.length > morphTargetCount) {
            morphTargetCount = prim.targets.length;
          }
        }
      }
    }

    const attachmentNames: string[] = [];
    const seenAtt = new Set<string>();
    for (const node of nodes) {
      const rawName = node?.name?.trim();
      if (rawName && /_att$/i.test(rawName)) {
        const clean = rawName.replace(/_att$/i, '');
        if (clean && !seenAtt.has(clean)) {
          seenAtt.add(clean);
          attachmentNames.push(clean);
        }
      }
    }

    return {
      jointNames,
      animationNames,
      materialNames,
      materialTextures,
      attachmentNames,
      hasMorphTargets: morphTargetCount > 0,
      morphTargetCount,
    };
  } catch {
    return empty;
  }
}

/**
 * Inspects the JSON chunk of a binary GLB buffer to extract real skeleton joints,
 * animation clip names, material names, _Att attachments, and morph-target (FACS) counts.
 */
export function inspectGlbMetadata(bytes: Uint8Array): GlbMetadata {
  const empty: GlbMetadata = {
    jointNames: [],
    animationNames: [],
    materialNames: [],
    attachmentNames: [],
    hasMorphTargets: false,
    morphTargetCount: 0,
  };
  if (bytes.byteLength < 20) return empty;
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const magic = view.getUint32(0, true);
  if (magic !== 0x46546c67) return empty; // 'glTF'
  const chunkLen = view.getUint32(12, true);
  const chunkType = view.getUint32(16, true);
  if (chunkType !== 0x4e4f534a || 20 + chunkLen > bytes.byteLength) return empty; // 'JSON'

  const jsonText = new TextDecoder('utf-8').decode(bytes.subarray(20, 20 + chunkLen));
  return inspectGltfJsonMetadata(jsonText);
}

export function buildTreeFromMeshes(
  fileName: string,
  meshes: ImportedMeshData[],
  meta?: GlbMetadata,
): ImportTreeNode {
  const baseName = fileName.replace(/\.(obj|glb|gltf|fbx|stl|mesh)$/i, '') || 'ImportedAsset';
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
    const matName = meta?.materialNames[idx] || `${m.name || 'Mesh'}_Material`;
    const matTex = meta?.materialTextures?.[idx];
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
        doubleSided: Boolean(m.materials?.[idx]?.doubleSided ?? m.materials?.[0]?.doubleSided),
        ignoreVertexColors: false,
        collisionFidelity: 'Default',
        renderFidelity: 'Automatic',
        diffuseFilePath: '',
        normalFilePath: '',
        metalnessFilePath: '',
        roughnessFilePath: '',
        emissiveFilePath: '',
      },
      children: [
        {
          id: `mat-${idx}`,
          name: matName,
          importName: matName,
          kind: 'MaterialImportData',
          checked: true,
          expanded: false,
          statuses: [],
          props: {
            anchored: true,
            useImportedPivot: false,
            doubleSided: false,
            ignoreVertexColors: false,
            diffuseFilePath: matTex?.diffuseFilePath ?? '',
            normalFilePath: matTex?.normalFilePath ?? '',
            metalnessFilePath: matTex?.metalnessFilePath ?? '',
            roughnessFilePath: matTex?.roughnessFilePath ?? '',
            emissiveFilePath: matTex?.emissiveFilePath ?? '',
            alphaMode: matTex?.alphaMode ?? 'Opaque',
          },
          children: [],
        },
      ],
    };
  });

  const extraChildren: ImportTreeNode[] = [];

  if (meta && meta.jointNames.length > 0) {
    const jointNodes: ImportTreeNode[] = meta.jointNames.map((jName, idx) => ({
      id: `joint-${idx}`,
      name: jName,
      importName: jName,
      kind: 'JointImportData',
      checked: true,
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
    }));
    extraChildren.push({
      id: 'skeleton-0',
      name: 'Skeleton',
      importName: 'Skeleton',
      kind: 'GroupImportData',
      checked: true,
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
      children: jointNodes,
    });
  }

  if (meta?.attachmentNames && meta.attachmentNames.length > 0) {
    meta.attachmentNames.forEach((attName, idx) => {
      extraChildren.push({
        id: `att-${idx}`,
        name: attName,
        importName: attName,
        kind: 'AttachmentImportData',
        checked: true,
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
      });
    });
  }

  if (meta?.hasMorphTargets) {
    extraChildren.push({
      id: 'facs-0',
      name: 'FaceControls',
      importName: 'FaceControls',
      kind: 'FacsImportData',
      checked: true,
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
    });
  }

  const animNames =
    meta && meta.animationNames.length > 0
      ? meta.animationNames
      : meta
        ? []
        : [`${baseName}_Idle`];

  animNames.forEach((aName, idx) => {
    extraChildren.push({
      id: `anim-${idx}`,
      name: aName,
      importName: aName,
      kind: 'AnimationImportData',
      checked: Boolean(meta && meta.animationNames.length > 0),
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
        startFrame: 0,
        endFrame: 60,
        animationPriority: 'Action',
      },
      children: [],
    });
  });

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
    children: [...meshNodes, ...extraChildren],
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

function findParentNode(root: ImportTreeNode, childId: string): ImportTreeNode | null {
  for (const child of root.children) {
    if (child.id === childId) return root;
    const found = findParentNode(child, childId);
    if (found) return found;
  }
  return null;
}

function setNodeCheckedCascade(root: ImportTreeNode, target: ImportTreeNode, checked: boolean): void {
  const applyDown = (n: ImportTreeNode) => {
    n.checked = checked;
    for (const c of n.children) applyDown(c);
  };
  applyDown(target);

  // Sync ancestor checked state bottom-up: a parent is checked if any descendant is checked.
  const syncUp = (n: ImportTreeNode): { all: boolean; any: boolean } => {
    if (n.children.length === 0) {
      return { all: n.checked, any: n.checked };
    }
    let all = true;
    let any = false;
    for (const c of n.children) {
      const res = syncUp(c);
      if (!res.all) all = false;
      if (res.any) any = true;
    }
    n.checked = any;
    return { all, any };
  };
  if (target !== root) {
    syncUp(root);
  }
}

function isNodeIndeterminate(node: ImportTreeNode): boolean {
  if (node.children.length === 0) return false;
  let seenChecked = false;
  let seenUnchecked = false;
  const walk = (n: ImportTreeNode): boolean => {
    for (const c of n.children) {
      if (c.checked) seenChecked = true;
      else seenUnchecked = true;
      if (seenChecked && seenUnchecked) return true;
      if (c.children.length > 0 && walk(c)) return true;
    }
    return false;
  };
  return walk(node);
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

function createNodeIcon(kind: ImportNodeKind, doc: Document): HTMLElement {
  const wrap = doc.createElement('span');
  wrap.className = 'st-ai-tree-icon';
  if (kind === 'MeshImportData') {
    const img = doc.createElement('img');
    img.src = '/studio-icons/shared_meshes.png';
    img.alt = '';
    wrap.appendChild(img);
  } else if (kind === 'RootImportData' || kind === 'GroupImportData') {
    const img = doc.createElement('img');
    img.src = '/studio-icons/shared_models.png';
    img.alt = '';
    wrap.appendChild(img);
  } else if (kind === 'MaterialImportData') {
    const img = doc.createElement('img');
    img.src = '/studio-icons/shared_images.png';
    img.alt = '';
    wrap.appendChild(img);
  } else {
    const sprite = doc.createElement('span');
    sprite.className = 'st-ai-tree-icon-sprite';
    // ClassImages.PNG 16px strip offsets (Animation=60, Attachment=81, Joint/FACS=48).
    const index =
      kind === 'AnimationImportData' ? 60 : kind === 'AttachmentImportData' ? 81 : 48;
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
    case 'FacsImportData':
      return 'FACS';
    case 'AttachmentImportData':
      return 'Attach';
  }
}

interface PreviewRenderer {
  setMesh: (mesh: ImportedMeshData | null) => void;
  setWireframe: (wireframe: boolean) => void;
  setDoubleSided: (doubleSided: boolean) => void;
  resetCamera: () => void;
  destroy: () => void;
  render: () => void;
}

function createPreviewRenderer(canvas: HTMLCanvasElement): PreviewRenderer {
  const doc = canvas.ownerDocument;
  const win = doc?.defaultView ?? (typeof window !== 'undefined' ? window : null);
  let mesh: ImportedMeshData | null = null;
  let wireframe = false;
  let doubleSided = false;
  let yaw = 0.65;
  let pitch = 0.42;
  let zoom = 1.0;
  let dragging = false;
  let lastX = 0;
  let lastY = 0;
  let rafId = 0;
  let destroyed = false;

  const raf = (cb: FrameRequestCallback): number => {
    if (win && typeof win.requestAnimationFrame === 'function') {
      return win.requestAnimationFrame(cb);
    }
    if (typeof requestAnimationFrame === 'function') {
      return requestAnimationFrame(cb);
    }
    return 0;
  };

  const caf = (id: number): void => {
    if (!id) return;
    if (win && typeof win.cancelAnimationFrame === 'function') {
      win.cancelAnimationFrame(id);
    } else if (typeof cancelAnimationFrame === 'function') {
      cancelAnimationFrame(id);
    }
  };

  const scheduleRender = () => {
    if (destroyed || rafId) return;
    rafId = raf(() => {
      rafId = 0;
      if (!destroyed) render();
    });
  };

  const render = () => {
    if (destroyed) return;
    const rect = canvas.getBoundingClientRect();
    const w = Math.max(1, Math.floor(rect.width || canvas.width || 480));
    const h = Math.max(1, Math.floor(rect.height || canvas.height || 240));
    const dpr = Math.min(2, (win?.devicePixelRatio ?? 1) || 1);
    if (canvas.width !== Math.floor(w * dpr) || canvas.height !== Math.floor(h * dpr)) {
      canvas.width = Math.floor(w * dpr);
      canvas.height = Math.floor(h * dpr);
    }
    const ctx = canvas.getContext('2d');
    if (!ctx) return;

    ctx.save();
    ctx.scale(dpr, dpr);

    const dark = isDarkTheme(doc);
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

    const rawExtent = mesh ? Math.max(mesh.bounds.sx, mesh.bounds.sy, mesh.bounds.sz) : 4;
    const maxExtent = Number.isFinite(rawExtent) && rawExtent > 0 ? Math.max(rawExtent, 0.5) : 4;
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
    const floorY = mesh && Number.isFinite(mesh.bounds.sy) ? -mesh.bounds.sy * 0.5 : -2;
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
      const cols = mesh.colors && mesh.colors.length >= mesh.triangleCount * 9 ? mesh.colors : null;
      const triCount = mesh.triangleCount;
      // Cap software-rasterized triangles so massive files stay responsive.
      const stride = triCount > 6000 ? Math.ceil(triCount / 6000) : 1;
      const drawTris: Array<{
        ax: number; ay: number;
        bx: number; by: number;
        cx: number; cy: number;
        depth: number;
        shade: number;
        r?: number;
        g?: number;
        b?: number;
      }> = [];

      const lx = 0.45;
      const ly = 0.78;
      const lz = 0.43;

      for (let t = 0; t < triCount; t += stride) {
        const b = t * 9;
        const [ax, ay, az] = project(v[b], v[b + 1], v[b + 2]);
        const [bx, by, bz] = project(v[b + 3], v[b + 4], v[b + 5]);
        const [cx, cy, cz] = project(v[b + 6], v[b + 7], v[b + 8]);
        if (
          !Number.isFinite(ax) || !Number.isFinite(ay) || !Number.isFinite(az) ||
          !Number.isFinite(bx) || !Number.isFinite(by) || !Number.isFinite(bz) ||
          !Number.isFinite(cx) || !Number.isFinite(cy) || !Number.isFinite(cz)
        ) {
          continue;
        }
        const nx = n[b];
        const ny = n[b + 1];
        const nz = n[b + 2];
        const rawNdl = nx * lx + ny * ly + nz * lz;
        const lit = doubleSided ? Math.abs(rawNdl) : rawNdl;
        const ndl = Number.isFinite(lit) ? Math.max(0.18, Math.min(1, lit)) : 0.5;
        if (cols) {
          const rRaw = (cols[b] + cols[b + 3] + cols[b + 6]) / 3;
          const gRaw = (cols[b + 1] + cols[b + 4] + cols[b + 7]) / 3;
          const bRaw = (cols[b + 2] + cols[b + 5] + cols[b + 8]) / 3;
          const avgR = Number.isFinite(rRaw) ? Math.max(0, Math.min(1, rRaw)) : 0.7;
          const avgG = Number.isFinite(gRaw) ? Math.max(0, Math.min(1, gRaw)) : 0.7;
          const avgB = Number.isFinite(bRaw) ? Math.max(0, Math.min(1, bRaw)) : 0.7;
          drawTris.push({
            ax, ay, bx, by, cx, cy,
            depth: (az + bz + cz) / 3,
            shade: ndl,
            r: avgR,
            g: avgG,
            b: avgB,
          });
        } else {
          drawTris.push({
            ax, ay, bx, by, cx, cy,
            depth: (az + bz + cz) / 3,
            shade: ndl,
          });
        }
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
          if (tr.r !== undefined && tr.g !== undefined && tr.b !== undefined) {
            const cR = Math.round(tr.r * (0.28 + tr.shade * 0.72) * 255);
            const cG = Math.round(tr.g * (0.28 + tr.shade * 0.72) * 255);
            const cB = Math.round(tr.b * (0.28 + tr.shade * 0.72) * 255);
            ctx.fillStyle = `rgb(${cR},${cG},${cB})`;
          } else {
            const base = dark ? 112 : 122;
            const cR = Math.round(base + tr.shade * 96);
            const cG = Math.round(base + 8 + tr.shade * 96);
            const cB = Math.round(base + 22 + tr.shade * 98);
            ctx.fillStyle = `rgb(${cR},${cG},${cB})`;
          }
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
    try {
      canvas.setPointerCapture?.(ev.pointerId);
    } catch {
      // Ignore synthetic PointerEvents without active pointerId.
    }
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
    try {
      if (canvas.hasPointerCapture?.(ev.pointerId)) {
        canvas.releasePointerCapture?.(ev.pointerId);
      }
    } catch {
      // Ignore release errors when pointer capture was already lost.
    }
  };
  const onWheel = (ev: WheelEvent) => {
    ev.preventDefault();
    const factor = ev.deltaY > 0 ? 0.9 : 1.1;
    zoom = Math.max(0.3, Math.min(4.0, zoom * factor));
    scheduleRender();
  };
  const onKeyDown = (ev: KeyboardEvent) => {
    if (isImeComposing(ev)) return;
    if (ev.key === 'ArrowLeft') {
      ev.preventDefault();
      yaw -= 0.15;
      scheduleRender();
    } else if (ev.key === 'ArrowRight') {
      ev.preventDefault();
      yaw += 0.15;
      scheduleRender();
    } else if (ev.key === 'ArrowUp') {
      ev.preventDefault();
      pitch = Math.max(-1.45, Math.min(1.45, pitch - 0.12));
      scheduleRender();
    } else if (ev.key === 'ArrowDown') {
      ev.preventDefault();
      pitch = Math.max(-1.45, Math.min(1.45, pitch + 0.12));
      scheduleRender();
    } else if (ev.key === '+' || ev.key === '=') {
      ev.preventDefault();
      zoom = Math.min(4.0, zoom * 1.15);
      scheduleRender();
    } else if (ev.key === '-' || ev.key === '_') {
      ev.preventDefault();
      zoom = Math.max(0.3, zoom * 0.87);
      scheduleRender();
    } else if (ev.key === '0' || ev.key === 'Home') {
      ev.preventDefault();
      yaw = 0.65;
      pitch = 0.42;
      zoom = 1.0;
      scheduleRender();
    }
  };

  const onDoubleClick = () => {
    yaw = 0.65;
    pitch = 0.42;
    zoom = 1.0;
    scheduleRender();
  };

  canvas.addEventListener('pointerdown', onPointerDown);
  canvas.addEventListener('pointermove', onPointerMove);
  canvas.addEventListener('pointerup', onPointerUp);
  canvas.addEventListener('pointercancel', onPointerUp);
  canvas.addEventListener('wheel', onWheel, { passive: false });
  canvas.addEventListener('keydown', onKeyDown);
  canvas.addEventListener('dblclick', onDoubleClick);

  const ResizeObsCtor = win?.ResizeObserver ?? (typeof ResizeObserver !== 'undefined' ? ResizeObserver : null);
  const ro = ResizeObsCtor ? new ResizeObsCtor(() => scheduleRender()) : null;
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
    setDoubleSided(next: boolean) {
      doubleSided = next;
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
      if (destroyed) return;
      destroyed = true;
      if (rafId) {
        caf(rafId);
        rafId = 0;
      }
      ro?.disconnect();
      canvas.removeEventListener('pointerdown', onPointerDown);
      canvas.removeEventListener('pointermove', onPointerMove);
      canvas.removeEventListener('pointerup', onPointerUp);
      canvas.removeEventListener('pointercancel', onPointerUp);
      canvas.removeEventListener('wheel', onWheel);
      canvas.removeEventListener('keydown', onKeyDown);
      canvas.removeEventListener('dblclick', onDoubleClick);
    },
  };
}

export function renderAssetImporterDialog(
  container: HTMLElement,
  callbacks: AssetImporterCallbacks = {},
): AssetImporterHandle {
  const doc = container.ownerDocument ?? document;
  const win = doc.defaultView ?? (typeof window !== 'undefined' ? window : null);
  injectStyles(doc);

  let currentPreset: AssetImporterPresetId = callbacks.initialPreset ?? 'Default';
  let settings: AssetImporterSettings = presetSettings(currentPreset, win);
  let fileName = callbacks.initialFileName ?? 'MeshPart.obj';
  let meshes: ImportedMeshData[] =
    callbacks.initialMeshes && callbacks.initialMeshes.length > 0
      ? [...callbacks.initialMeshes]
      : [createSamplePreviewCube()];
  settings.importName = fileName.replace(/\.(obj|glb|fbx|stl)$/i, '') || 'ImportedAsset';

  let rootNode: ImportTreeNode = buildTreeFromMeshes(fileName, meshes);
  let selectedId = rootNode.children[0]?.id ?? rootNode.id;
  let destroyed = false;
  let treeSearchQuery = '';
  let issuesOnlyFilter = false;
  const collapsedSections = new Set<string>(['AvatarGeneral']);
  let queueIndex = callbacks.queueIndex ?? 1;
  let queueTotal = callbacks.queueTotal ?? 1;
  let pendingFileQueue: File[] = [];
  let loadSeq = 0;

  container.innerHTML = '';
  const root = doc.createElement('div');
  root.className = 'st-ai-root';
  root.setAttribute('role', 'dialog');
  root.setAttribute('aria-label', 'Import 3D');
  root.addEventListener('contextmenu', (ev) => {
    const t = asElement(ev.target);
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
  root.addEventListener('keydown', (ev) => {
    if (isImeComposing(ev)) return;
    if ((ev.ctrlKey || ev.metaKey) && ev.key === 'Enter') {
      if (!importBtn.disabled) {
        ev.preventDefault();
        importBtn.click();
      }
      return;
    }
    if (ev.key === 'Escape') {
      const t = asElement(ev.target);
      if (t === presetSaveInput && !presetSaveBar.hidden) {
        ev.preventDefault();
        ev.stopPropagation();
        closePresetSaveBar(true);
        return;
      }
      if (t === treeSearchInput && treeSearchQuery) {
        ev.preventDefault();
        ev.stopPropagation();
        treeSearchQuery = '';
        treeSearchInput.value = '';
        renderTree();
        return;
      }
      if (t && (t.tagName === 'SELECT' || t.tagName === 'INPUT' || t.tagName === 'TEXTAREA')) {
        ev.stopPropagation();
        t.blur();
        return;
      }
      ev.preventDefault();
      ev.stopPropagation();
      callbacks.onCancel?.();
    }
  });
  container.appendChild(root);

  // Hidden real file input for .obj / .glb / .gltf / .fbx / .stl / .mesh selection.
  const fileInput = doc.createElement('input');
  fileInput.type = 'file';
  fileInput.accept = '.obj,.glb,.gltf,.fbx,.stl,.mesh';
  fileInput.multiple = true;
  fileInput.style.display = 'none';
  root.appendChild(fileInput);

  // Top bar.
  const topbar = doc.createElement('div');
  topbar.className = 'st-ai-topbar';

  const title = doc.createElement('div');
  title.className = 'st-ai-title';
  const titleIcon = doc.createElement('img');
  titleIcon.src = '/studio-icons/asset-importer/Import.png';
  titleIcon.alt = '';
  title.appendChild(titleIcon);
  title.appendChild(doc.createTextNode('Import Preview'));

  const filePill = doc.createElement('div');
  filePill.className = 'st-ai-file-pill';
  const fileNameEl = doc.createElement('span');
  fileNameEl.className = 'st-ai-file-name';
  fileNameEl.textContent = fileName;
  filePill.appendChild(fileNameEl);

  const browseBtn = doc.createElement('button');
  browseBtn.type = 'button';
  browseBtn.className = 'st-ai-icon-btn';
  browseBtn.title = 'Browse .obj, .glb, .gltf, .fbx, .stl, or .mesh file...';
  browseBtn.setAttribute('aria-label', 'Browse 3D file');
  const browseIcon = doc.createElement('img');
  browseIcon.src = isDarkTheme(doc)
    ? '/studio-icons/asset-importer/btn_dark_filepicker_28x28.png'
    : '/studio-icons/asset-importer/btn_light_filepicker_28x28.png';
  browseIcon.alt = 'Browse';
  browseBtn.appendChild(browseIcon);

  topbar.appendChild(title);
  topbar.appendChild(filePill);
  topbar.appendChild(browseBtn);
  root.appendChild(topbar);

  // Main split body.
  const body = doc.createElement('div');
  body.className = 'st-ai-body';

  // Left pane: Asset Hierarchy tree.
  const left = doc.createElement('div');
  left.className = 'st-ai-left';

  const leftHdr = doc.createElement('div');
  leftHdr.className = 'st-ai-pane-hdr';
  leftHdr.textContent = 'Asset Hierarchy';

  const treeToolbar = doc.createElement('div');
  treeToolbar.className = 'st-ai-tree-toolbar';
  const checkAllBtn = doc.createElement('button');
  checkAllBtn.type = 'button';
  checkAllBtn.className = 'st-ai-mini-btn';
  checkAllBtn.textContent = 'Check All';
  const uncheckAllBtn = doc.createElement('button');
  uncheckAllBtn.type = 'button';
  uncheckAllBtn.className = 'st-ai-mini-btn';
  uncheckAllBtn.textContent = 'Uncheck All';
  const expandToggleBtn = doc.createElement('button');
  expandToggleBtn.type = 'button';
  expandToggleBtn.className = 'st-ai-mini-btn';
  expandToggleBtn.textContent = 'Collapse';
  expandToggleBtn.style.marginLeft = 'auto';
  treeToolbar.appendChild(checkAllBtn);
  treeToolbar.appendChild(uncheckAllBtn);
  treeToolbar.appendChild(expandToggleBtn);

  const treeSearchRow = doc.createElement('div');
  treeSearchRow.className = 'st-ai-tree-search-row';
  const treeSearchInput = doc.createElement('input');
  treeSearchInput.type = 'search';
  treeSearchInput.className = 'st-ai-input';
  treeSearchInput.placeholder = 'Filter hierarchy...';
  treeSearchInput.setAttribute('aria-label', 'Filter Asset Hierarchy');
  const issuesFilterBtn = doc.createElement('button');
  issuesFilterBtn.type = 'button';
  issuesFilterBtn.className = 'st-ai-mini-btn';
  issuesFilterBtn.textContent = 'Issues';
  issuesFilterBtn.title = 'Show only nodes with warnings or errors';
  issuesFilterBtn.setAttribute('aria-pressed', 'false');
  treeSearchRow.appendChild(treeSearchInput);
  treeSearchRow.appendChild(issuesFilterBtn);

  const treeEl = doc.createElement('div');
  treeEl.className = 'st-ai-tree';
  treeEl.setAttribute('role', 'tree');
  treeEl.setAttribute('aria-label', 'Asset Hierarchy');

  left.appendChild(leftHdr);
  left.appendChild(treeToolbar);
  left.appendChild(treeSearchRow);
  left.appendChild(treeEl);

  // Right pane: 3D preview canvas + collapsible Inspector sections.
  const right = doc.createElement('div');
  right.className = 'st-ai-right';

  const previewWrap = doc.createElement('div');
  previewWrap.className = 'st-ai-preview-wrap';
  const canvas = doc.createElement('canvas');
  canvas.className = 'st-ai-canvas';
  canvas.tabIndex = 0;
  canvas.setAttribute('aria-label', '3D Mesh Preview (use arrow keys to orbit, +/- to zoom, 0 to reset)');
  previewWrap.appendChild(canvas);

  const hud = doc.createElement('div');
  hud.className = 'st-ai-preview-hud';
  const hudLeft = doc.createElement('div');
  hudLeft.className = 'st-ai-preview-controls';
  const shadedBtn = doc.createElement('button');
  shadedBtn.type = 'button';
  shadedBtn.className = 'st-ai-mini-btn is-active';
  shadedBtn.textContent = 'Shaded';
  shadedBtn.setAttribute('aria-pressed', 'true');
  const wireBtn = doc.createElement('button');
  wireBtn.type = 'button';
  wireBtn.className = 'st-ai-mini-btn';
  wireBtn.textContent = 'Wireframe';
  wireBtn.setAttribute('aria-pressed', 'false');
  hudLeft.appendChild(shadedBtn);
  hudLeft.appendChild(wireBtn);

  const hudRight = doc.createElement('div');
  hudRight.className = 'st-ai-preview-controls';
  const resetCamBtn = doc.createElement('button');
  resetCamBtn.type = 'button';
  resetCamBtn.className = 'st-ai-icon-btn';
  resetCamBtn.title = 'Reset camera';
  resetCamBtn.setAttribute('aria-label', 'Reset camera');
  const resetIcon = doc.createElement('img');
  resetIcon.src = isDarkTheme(doc)
    ? '/studio-icons/asset-importer/btn_dark_resetcam_28x28.png'
    : '/studio-icons/asset-importer/btn_light_resetcam_28x28.png';
  resetIcon.alt = 'Reset camera';
  resetCamBtn.appendChild(resetIcon);
  hudRight.appendChild(resetCamBtn);

  hud.appendChild(hudLeft);
  hud.appendChild(hudRight);
  previewWrap.appendChild(hud);

  const statsPill = doc.createElement('div');
  statsPill.className = 'st-ai-stats-pill';
  previewWrap.appendChild(statsPill);

  const inspectorEl = doc.createElement('div');
  inspectorEl.className = 'st-ai-inspector';

  right.appendChild(previewWrap);
  right.appendChild(inspectorEl);

  body.appendChild(left);
  body.appendChild(right);
  root.appendChild(body);

  // Status strip.
  const statusStrip = doc.createElement('div');
  statusStrip.className = 'st-ai-status-strip';
  statusStrip.setAttribute('role', 'status');
  statusStrip.setAttribute('aria-live', 'polite');
  root.appendChild(statusStrip);

  // Footer bar.
  const footer = doc.createElement('div');
  footer.className = 'st-ai-footer';

  const footerLeft = doc.createElement('div');
  footerLeft.className = 'st-ai-footer-left';
  const presetLabel = doc.createElement('span');
  presetLabel.className = 'st-ai-preset-label';
  presetLabel.textContent = 'Apply Preset';
  const presetSelect = doc.createElement('select');
  presetSelect.className = 'st-ai-select';
  presetSelect.style.width = '148px';
  presetSelect.setAttribute('aria-label', 'Apply Preset');

  let activeCustomPresetName: string | null = null;

  const rebuildPresetSelect = () => {
    presetSelect.innerHTML = '';
    const builtInGroup = doc.createElement('optgroup');
    builtInGroup.label = 'Built-in';
    BUILT_IN_PRESETS.forEach((p) => {
      const opt = doc.createElement('option');
      opt.value = p;
      opt.textContent = p;
      if (!activeCustomPresetName && p === currentPreset) opt.selected = true;
      builtInGroup.appendChild(opt);
    });
    presetSelect.appendChild(builtInGroup);

    const customs = loadCustomPresets(win);
    const customNames = Object.keys(customs).sort((a, b) => a.localeCompare(b));
    if (customNames.length > 0) {
      const customGroup = doc.createElement('optgroup');
      customGroup.label = 'Custom';
      for (const cname of customNames) {
        const opt = doc.createElement('option');
        opt.value = `custom:${cname}`;
        opt.textContent = cname;
        if (activeCustomPresetName === cname) opt.selected = true;
        customGroup.appendChild(opt);
      }
      presetSelect.appendChild(customGroup);
    }
  };
  rebuildPresetSelect();

  const savePresetBtn = doc.createElement('button');
  savePresetBtn.type = 'button';
  savePresetBtn.className = 'st-ai-mini-btn';
  savePresetBtn.textContent = 'Save';
  savePresetBtn.title = 'Save current settings as a custom preset';

  const presetSaveBar = doc.createElement('span');
  presetSaveBar.className = 'st-ai-preset-save-bar';
  presetSaveBar.hidden = true;
  const presetSaveInput = doc.createElement('input');
  presetSaveInput.type = 'text';
  presetSaveInput.className = 'st-ai-input';
  presetSaveInput.maxLength = 48;
  presetSaveInput.placeholder = 'Preset name...';
  presetSaveInput.setAttribute('aria-label', 'Custom preset name');
  const presetSaveConfirmBtn = doc.createElement('button');
  presetSaveConfirmBtn.type = 'button';
  presetSaveConfirmBtn.className = 'st-ai-mini-btn is-active';
  presetSaveConfirmBtn.textContent = 'OK';
  const presetSaveCancelBtn = doc.createElement('button');
  presetSaveCancelBtn.type = 'button';
  presetSaveCancelBtn.className = 'st-ai-mini-btn';
  presetSaveCancelBtn.textContent = 'Cancel';
  presetSaveBar.appendChild(presetSaveInput);
  presetSaveBar.appendChild(presetSaveConfirmBtn);
  presetSaveBar.appendChild(presetSaveCancelBtn);

  const closePresetSaveBar = (refocusBtn = false) => {
    presetSaveBar.hidden = true;
    savePresetBtn.hidden = false;
    if (refocusBtn) savePresetBtn.focus();
  };

  const commitCustomPresetSave = () => {
    const clean = presetSaveInput.value.trim().slice(0, 48);
    if (!clean) {
      updateStatus('Enter a preset name before saving.', 'warning');
      presetSaveInput.focus();
      return;
    }
    if (BUILT_IN_PRESETS.includes(clean as AssetImporterPresetId)) {
      updateStatus(`Cannot overwrite built-in preset "${clean}".`, 'warning');
      presetSaveInput.focus();
      return;
    }
    if (saveCustomPreset(clean, settings, win)) {
      activeCustomPresetName = clean;
      deletePresetBtn.disabled = false;
      rebuildPresetSelect();
      closePresetSaveBar(true);
      updateStatus(`Saved custom preset: ${clean}.`, 'ok');
    } else {
      updateStatus('Could not save custom preset (storage unavailable).', 'warning');
    }
  };

  const deletePresetBtn = doc.createElement('button');
  deletePresetBtn.type = 'button';
  deletePresetBtn.className = 'st-ai-mini-btn';
  deletePresetBtn.textContent = 'Delete';
  deletePresetBtn.title = 'Delete selected custom preset';
  deletePresetBtn.disabled = true;

  const resetPresetBtn = doc.createElement('button');
  resetPresetBtn.type = 'button';
  resetPresetBtn.className = 'st-ai-mini-btn';
  resetPresetBtn.textContent = 'Reset';
  resetPresetBtn.title = 'Reset settings to current preset defaults';

  const queuePill = doc.createElement('span');
  queuePill.className = 'st-ai-queue-pill';
  queuePill.textContent = `Queue ${queueIndex} of ${queueTotal}`;

  footerLeft.appendChild(presetLabel);
  footerLeft.appendChild(presetSelect);
  footerLeft.appendChild(savePresetBtn);
  footerLeft.appendChild(presetSaveBar);
  footerLeft.appendChild(deletePresetBtn);
  footerLeft.appendChild(resetPresetBtn);
  footerLeft.appendChild(queuePill);

  const footerRight = doc.createElement('div');
  footerRight.className = 'st-ai-footer-right';
  const skipBtn = doc.createElement('button');
  skipBtn.type = 'button';
  skipBtn.className = 'st-ai-btn';
  skipBtn.textContent = 'Skip';
  skipBtn.title = 'Skip current file and advance to next queued file';
  skipBtn.hidden = true;
  const cancelBtn = doc.createElement('button');
  cancelBtn.type = 'button';
  cancelBtn.className = 'st-ai-btn';
  cancelBtn.textContent = 'Cancel';
  const importBtn = doc.createElement('button');
  importBtn.type = 'button';
  importBtn.className = 'st-ai-btn st-ai-btn-primary';
  importBtn.textContent = 'Import';

  footerRight.appendChild(skipBtn);
  footerRight.appendChild(cancelBtn);
  footerRight.appendChild(importBtn);

  footer.appendChild(footerLeft);
  footer.appendChild(footerRight);
  root.appendChild(footer);

  const preview = createPreviewRenderer(canvas);

  const getActiveMesh = (): ImportedMeshData | null => {
    const sel = findNode(rootNode, selectedId);
    if (sel?.mesh) return sel.mesh;
    if (sel && (sel.kind === 'RootImportData' || sel.kind === 'GroupImportData')) {
      const checkedSubMeshes = collectNodes(sel)
        .filter((n) => n.checked && n.kind === 'MeshImportData' && n.mesh)
        .map((n) => n.mesh as ImportedMeshData);
      if (checkedSubMeshes.length === 1) return checkedSubMeshes[0];
      if (checkedSubMeshes.length > 1) return mergeImportedMeshes(checkedSubMeshes, sel.importName);
    }
    return meshes[0] ?? null;
  };

  const getPreviewMesh = (): ImportedMeshData | null => {
    const raw = getActiveMesh();
    if (!raw) return null;
    const sel = findNode(rootNode, selectedId);
    const xf = transformImportedMesh(raw, {
      ...settings,
      scaleUnit: 'Studs',
      scaleFactor: 1,
    });
    if (sel?.props.ignoreVertexColors && xf.colors) {
      delete xf.colors;
    }
    return xf;
  };

  const syncPreviewMesh = () => {
    const sel = findNode(rootNode, selectedId);
    let ds = Boolean(sel?.props.doubleSided);
    if (sel && (sel.kind === 'RootImportData' || sel.kind === 'GroupImportData')) {
      const checkedMeshes = collectNodes(sel).filter(
        (n) => n.checked && n.kind === 'MeshImportData' && n.mesh,
      );
      if (checkedMeshes.length === 1) {
        ds = Boolean(checkedMeshes[0].props.doubleSided);
      }
    }
    preview.setDoubleSided(ds);
    preview.setMesh(getPreviewMesh());
  };

  const getTotalScale = (): number => {
    return (SCALE_UNIT_TO_STUDS[settings.scaleUnit] ?? 1) * (Number(settings.scaleFactor) || 1);
  };

  const updateStatus = (text: string, level: ImportStatusLevel = 'ok') => {
    statusStrip.className = `st-ai-status-strip${level === 'error' ? ' is-error' : level === 'warning' ? ' is-warning' : ''}`;
    statusStrip.innerHTML = '';
    const icon = doc.createElement('img');
    icon.style.width = '13px';
    icon.style.height = '13px';
    icon.alt = '';
    icon.src = level === 'error'
      ? '/studio-icons/shared_alert_error.png'
      : level === 'warning'
        ? '/studio-icons/shared_statusWarning.png'
        : '/studio-icons/shared_statusSuccess.png';
    statusStrip.appendChild(icon);
    statusStrip.appendChild(doc.createTextNode(text));
  };

  const updateImportButtonState = () => {
    const allNodes = collectNodes(rootNode);
    const checkedMeshes = allNodes.filter((n) => n.checked && n.kind === 'MeshImportData' && n.mesh);
    const checkedAnims = allNodes.filter((n) => n.checked && n.kind === 'AnimationImportData');
    const blockingError = allNodes
      .filter((n) => n.checked)
      .map((n) => highestStatus(n))
      .find((s) => s?.level === 'error');
    if (checkedMeshes.length === 0 && checkedAnims.length === 0) {
      importBtn.disabled = true;
      importBtn.title = 'Select at least one mesh or animation to import';
    } else if (blockingError) {
      importBtn.disabled = true;
      importBtn.title = `${blockingError.code}: ${blockingError.message}`;
    } else {
      importBtn.disabled = false;
      const parts: string[] = [];
      if (checkedMeshes.length > 0) parts.push(`${checkedMeshes.length} mesh(es)`);
      if (checkedAnims.length > 0) parts.push(`${checkedAnims.length} animation(s)`);
      importBtn.title = `Import ${parts.join(' and ')}`;
    }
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

  const nodeSelfMatchesFilter = (n: ImportTreeNode): boolean => {
    const q = treeSearchQuery.trim().toLowerCase();
    const matchesQuery =
      !q ||
      n.importName.toLowerCase().includes(q) ||
      shortKindLabel(n.kind).toLowerCase().includes(q);
    if (!matchesQuery) return false;
    if (issuesOnlyFilter) {
      const st = highestStatus(n);
      return Boolean(st && st.level !== 'ok');
    }
    return true;
  };

  const nodeOrDescendantMatchesFilter = (n: ImportTreeNode): boolean => {
    if (nodeSelfMatchesFilter(n)) return true;
    for (const c of n.children) {
      if (nodeOrDescendantMatchesFilter(c)) return true;
    }
    return false;
  };

  const getVisibleTreeNodes = (): ImportTreeNode[] => {
    const visible: ImportTreeNode[] = [];
    const filtering = Boolean(treeSearchQuery.trim()) || issuesOnlyFilter;
    const walk = (n: ImportTreeNode) => {
      if (filtering && !nodeOrDescendantMatchesFilter(n)) return;
      visible.push(n);
      if (n.expanded || filtering) {
        for (const c of n.children) walk(c);
      }
    };
    walk(rootNode);
    return visible;
  };

  const focusSelectedTreeRow = () => {
    const rows = treeEl.querySelectorAll<HTMLElement>('.st-ai-tree-row');
    for (let i = 0; i < rows.length; i++) {
      if (rows[i].dataset.nodeId === selectedId) {
        rows[i].focus();
        return;
      }
    }
  };

  const selectTreeNode = (nodeId: string, focusRow = false) => {
    selectedId = nodeId;
    syncPreviewMesh();
    updateStats();
    renderTree();
    renderInspector();
    if (focusRow) focusSelectedTreeRow();
  };

  const renderTree = () => {
    treeEl.innerHTML = '';
    const allTreeNodes = collectNodes(rootNode);
    const anyExpanded = allTreeNodes.some((n) => n.children.length > 0 && n.expanded);
    expandToggleBtn.textContent = anyExpanded ? 'Collapse' : 'Expand';
    const issueNodeCount = allTreeNodes.filter((n) => {
      const st = highestStatus(n);
      return Boolean(st && st.level !== 'ok');
    }).length;
    issuesFilterBtn.textContent = issueNodeCount > 0 ? `Issues (${issueNodeCount})` : 'Issues';
    const filtering = Boolean(treeSearchQuery.trim()) || issuesOnlyFilter;

    const visit = (node: ImportTreeNode, depth: number, posInSet: number, setSize: number) => {
      if (filtering && !nodeOrDescendantMatchesFilter(node)) return;
      const row = doc.createElement('div');
      const isSelected = node.id === selectedId;
      const indeterminate = isNodeIndeterminate(node);
      row.className = `st-ai-tree-row${isSelected ? ' is-selected' : ''}`;
      row.style.paddingLeft = `${6 + depth * 14}px`;
      row.dataset.nodeId = node.id;
      row.setAttribute('role', 'treeitem');
      row.setAttribute('aria-selected', isSelected ? 'true' : 'false');
      row.setAttribute('aria-checked', indeterminate ? 'mixed' : node.checked ? 'true' : 'false');
      row.setAttribute('aria-level', String(depth + 1));
      row.setAttribute('aria-posinset', String(posInSet));
      row.setAttribute('aria-setsize', String(setSize));
      if (node.children.length > 0) {
        row.setAttribute('aria-expanded', node.expanded ? 'true' : 'false');
      }
      row.tabIndex = isSelected ? 0 : -1;

      const twisty = doc.createElement('span');
      twisty.className = 'st-ai-twisty';
      if (node.children.length > 0) {
        const ti = doc.createElement('img');
        const dark = isDarkTheme(doc);
        ti.src = node.expanded
          ? `/studio-icons/nextgen/explorer/${dark ? 'dark' : 'light'}/expanded.png`
          : `/studio-icons/nextgen/explorer/${dark ? 'dark' : 'light'}/collapsed.png`;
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

      const cb = doc.createElement('input');
      cb.type = 'checkbox';
      cb.className = 'st-ai-tree-cb';
      cb.checked = node.checked;
      cb.indeterminate = isNodeIndeterminate(node);
      cb.setAttribute('aria-label', `Include ${node.importName}`);
      cb.addEventListener('click', (ev) => ev.stopPropagation());
      cb.addEventListener('change', () => {
        setNodeCheckedCascade(rootNode, node, cb.checked);
        refreshValidation(true);
        syncPreviewMesh();
        updateStats();
        renderTree();
        renderInspector();
      });
      row.appendChild(cb);

      row.appendChild(createNodeIcon(node.kind, doc));

      const label = doc.createElement('span');
      label.className = 'st-ai-tree-label';
      label.textContent = node.importName;
      row.appendChild(label);

      const kindEl = doc.createElement('span');
      kindEl.className = 'st-ai-tree-kind';
      kindEl.textContent = shortKindLabel(node.kind);
      row.appendChild(kindEl);

      const st = highestStatus(node);
      if (st && st.level !== 'ok') {
        const badge = doc.createElement('span');
        badge.className = 'st-ai-status-badge';
        badge.title = `${st.code}: ${st.message}`;
        const bi = doc.createElement('img');
        bi.src = st.level === 'error'
          ? '/studio-icons/shared_alert_error.png'
          : '/studio-icons/shared_statusWarning.png';
        bi.alt = st.level;
        badge.appendChild(bi);
        row.appendChild(badge);
      }

      row.addEventListener('click', () => {
        selectTreeNode(node.id, false);
      });

      row.addEventListener('dblclick', () => {
        if (node.children.length > 0) {
          node.expanded = !node.expanded;
          renderTree();
        }
      });

      treeEl.appendChild(row);
      if (node.expanded || filtering) {
        const visibleChildren = filtering
          ? node.children.filter((c) => nodeOrDescendantMatchesFilter(c))
          : node.children;
        visibleChildren.forEach((c, idx) => visit(c, depth + 1, idx + 1, visibleChildren.length));
      }
    };

    visit(rootNode, 0, 1, 1);
    if (treeEl.childElementCount === 0) {
      const empty = doc.createElement('div');
      empty.className = 'st-ai-tree-empty';
      empty.textContent = issuesOnlyFilter
        ? 'No warnings or errors in hierarchy.'
        : 'No matching hierarchy nodes.';
      treeEl.appendChild(empty);
    }
    updateImportButtonState();
  };

  treeEl.addEventListener('keydown', (ev) => {
    if (isImeComposing(ev)) return;
    const t = asElement(ev.target);
    if (t && t.tagName === 'INPUT') return;

    const visible = getVisibleTreeNodes();
    if (visible.length === 0) return;
    const curIdx = Math.max(0, visible.findIndex((n) => n.id === selectedId));
    const cur = visible[curIdx];

    if (ev.key === 'ArrowDown') {
      ev.preventDefault();
      const next = visible[Math.min(visible.length - 1, curIdx + 1)];
      if (next) selectTreeNode(next.id, true);
    } else if (ev.key === 'ArrowUp') {
      ev.preventDefault();
      const prev = visible[Math.max(0, curIdx - 1)];
      if (prev) selectTreeNode(prev.id, true);
    } else if (ev.key === 'PageDown') {
      ev.preventDefault();
      const next = visible[Math.min(visible.length - 1, curIdx + 5)];
      if (next) selectTreeNode(next.id, true);
    } else if (ev.key === 'PageUp') {
      ev.preventDefault();
      const prev = visible[Math.max(0, curIdx - 5)];
      if (prev) selectTreeNode(prev.id, true);
    } else if (ev.key === 'Home') {
      ev.preventDefault();
      selectTreeNode(visible[0].id, true);
    } else if (ev.key === 'End') {
      ev.preventDefault();
      selectTreeNode(visible[visible.length - 1].id, true);
    } else if (ev.key === 'ArrowRight') {
      ev.preventDefault();
      if (cur.children.length > 0) {
        if (!cur.expanded) {
          cur.expanded = true;
          renderTree();
          focusSelectedTreeRow();
        } else {
          selectTreeNode(cur.children[0].id, true);
        }
      }
    } else if (ev.key === 'ArrowLeft') {
      ev.preventDefault();
      if (cur.children.length > 0 && cur.expanded) {
        cur.expanded = false;
        renderTree();
        focusSelectedTreeRow();
      } else {
        const parent = findParentNode(rootNode, cur.id);
        if (parent) selectTreeNode(parent.id, true);
      }
    } else if (ev.key === ' ') {
      ev.preventDefault();
      setNodeCheckedCascade(rootNode, cur, !cur.checked);
      refreshValidation(true);
      syncPreviewMesh();
      updateStats();
      renderTree();
      renderInspector();
      focusSelectedTreeRow();
    } else if (ev.key === 'Enter') {
      if (cur.children.length > 0) {
        ev.preventDefault();
        cur.expanded = !cur.expanded;
        renderTree();
        focusSelectedTreeRow();
      }
    }
  });

  const makePropRow = (label: string, control: HTMLElement, disabled = false): HTMLElement => {
    const row = doc.createElement('div');
    row.className = `st-ai-prop-row${disabled ? ' is-disabled' : ''}`;
    if (disabled && 'disabled' in control) {
      (control as HTMLInputElement | HTMLSelectElement).disabled = true;
    }
    const lbl = doc.createElement('div');
    lbl.className = 'st-ai-prop-label';
    lbl.textContent = label;
    lbl.title = label;
    const val = doc.createElement('div');
    val.className = 'st-ai-prop-val';
    val.appendChild(control);
    row.appendChild(lbl);
    row.appendChild(val);
    return row;
  };

  const makeTextInput = (
    value: string,
    onChange: (v: string) => void,
    placeholder = '',
    onCommit?: () => void,
  ): HTMLInputElement => {
    const inp = doc.createElement('input');
    inp.type = 'text';
    inp.className = 'st-ai-input';
    inp.value = value;
    if (placeholder) inp.placeholder = placeholder;
    inp.addEventListener('input', () => onChange(inp.value));
    if (onCommit) {
      inp.addEventListener('change', () => onCommit());
    }
    return inp;
  };

  const makeNumberInput = (
    value: number,
    step: number,
    onChange: (v: number) => void,
    min = 0.001,
  ): HTMLInputElement => {
    const inp = doc.createElement('input');
    inp.type = 'number';
    inp.className = 'st-ai-input';
    inp.step = String(step);
    inp.min = String(min);
    inp.value = String(value);
    let lastValid = value;
    inp.addEventListener('change', () => {
      const n = parseFloat(inp.value);
      if (Number.isFinite(n) && n >= min) {
        lastValid = n;
        onChange(n);
      } else {
        inp.value = String(lastValid);
      }
    });
    return inp;
  };

  const makeCheckbox = (checked: boolean, onChange: (v: boolean) => void): HTMLInputElement => {
    const inp = doc.createElement('input');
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
    const sel = doc.createElement('select');
    sel.className = 'st-ai-select';
    for (const optVal of options) {
      const opt = doc.createElement('option');
      opt.value = optVal;
      opt.textContent = optVal;
      if (optVal === value) opt.selected = true;
      sel.appendChild(opt);
    }
    sel.addEventListener('change', () => onChange(sel.value as T));
    return sel;
  };

  const makeReadonly = (text: string): HTMLElement => {
    const span = doc.createElement('span');
    span.className = 'st-ai-readonly';
    span.textContent = text;
    span.title = text;
    return span;
  };

  const makeSection = (id: string, label: string, rows: HTMLElement[]): HTMLElement => {
    const sec = doc.createElement('div');
    const isCollapsed = collapsedSections.has(id);
    sec.className = `st-ai-section${isCollapsed ? ' is-collapsed' : ''}`;
    const hdr = doc.createElement('button');
    hdr.type = 'button';
    hdr.className = 'st-ai-section-hdr';
    const bodyId = `st-ai-sec-${id}`;
    hdr.setAttribute('aria-expanded', isCollapsed ? 'false' : 'true');
    hdr.setAttribute('aria-controls', bodyId);
    const arrow = doc.createElement('img');
    arrow.width = 12;
    arrow.height = 12;
    arrow.alt = '';
    const updateArrow = () => {
      const dark = isDarkTheme(doc);
      const collapsedNow = collapsedSections.has(id);
      hdr.setAttribute('aria-expanded', collapsedNow ? 'false' : 'true');
      arrow.src = collapsedNow
        ? `/studio-icons/nextgen/explorer/${dark ? 'dark' : 'light'}/collapsed.png`
        : `/studio-icons/nextgen/explorer/${dark ? 'dark' : 'light'}/expanded.png`;
    };
    updateArrow();
    hdr.appendChild(arrow);
    hdr.appendChild(doc.createTextNode(label));
    hdr.addEventListener('click', () => {
      if (collapsedSections.has(id)) {
        collapsedSections.delete(id);
      } else {
        collapsedSections.add(id);
      }
      sec.classList.toggle('is-collapsed');
      updateArrow();
    });
    const secBody = doc.createElement('div');
    secBody.id = bodyId;
    secBody.className = 'st-ai-section-body';
    rows.forEach((r) => secBody.appendChild(r));
    sec.appendChild(hdr);
    sec.appendChild(secBody);
    return sec;
  };

  const refreshValidation = (updateSummary = true): { errors: number; warnings: number } => {
    const counts = validateImportTree(rootNode, settings);
    if (updateSummary) {
      if (counts.errors > 0) {
        updateStatus(
          `${counts.errors} error(s)${counts.warnings > 0 ? `, ${counts.warnings} warning(s)` : ''} — resolve errors before importing.`,
          'error',
        );
      } else if (counts.warnings > 0) {
        updateStatus(
          `Ready to import with ${counts.warnings} warning(s).`,
          'warning',
        );
      } else {
        updateStatus('Ready to import.', 'ok');
      }
    }
    return counts;
  };

  const getFilePreviewMesh = (): ImportedMeshData | null => {
    const checkedMeshes = collectNodes(rootNode)
      .filter((n) => n.checked && n.kind === 'MeshImportData' && n.mesh)
      .map((n) => n.mesh as ImportedMeshData);
    const source = checkedMeshes.length > 0 ? checkedMeshes : meshes;
    if (source.length === 0) return null;
    if (source.length === 1) return source[0];
    return mergeImportedMeshes(source, rootNode.importName);
  };

  const renderInspector = () => {
    inspectorEl.innerHTML = '';
    const sel = findNode(rootNode, selectedId) ?? rootNode;
    const activeMesh = getActiveMesh();
    const fileMesh = getFilePreviewMesh();
    const totalScale = getTotalScale();
    const checkedMeshes = collectNodes(rootNode)
      .filter((n) => n.checked && n.kind === 'MeshImportData' && n.mesh)
      .map((n) => n.mesh as ImportedMeshData);
    const totalTris = (checkedMeshes.length > 0 ? checkedMeshes : meshes).reduce(
      (acc, m) => acc + m.triangleCount,
      0,
    );

    // Messages (Warnings / Errors for selected node)
    if (sel.statuses.length > 0) {
      const msgList = doc.createElement('div');
      msgList.className = 'st-ai-msg-list';
      for (const st of sel.statuses) {
        const item = doc.createElement('div');
        item.className = `st-ai-msg-item${st.level === 'error' ? ' is-error' : st.level === 'warning' ? ' is-warning' : ''}`;
        const icon = doc.createElement('img');
        icon.alt = st.level;
        icon.src = st.level === 'error'
          ? '/studio-icons/shared_alert_error.png'
          : st.level === 'warning'
            ? '/studio-icons/shared_statusWarning.png'
            : '/studio-icons/shared_statusSuccess.png';
        const txt = doc.createElement('span');
        txt.textContent = `${st.code}: ${st.message}`;
        item.appendChild(icon);
        item.appendChild(txt);
        msgList.appendChild(item);
      }
      inspectorEl.appendChild(
        makeSection('StatusMessages', `Messages (${sel.statuses.length})`, [msgList]),
      );
    }

    // FileGeneral
    inspectorEl.appendChild(
      makeSection('FileGeneral', 'File General', [
        makePropRow('ImportName', makeTextInput(settings.importName, (v) => {
          settings.importName = v;
          rootNode.importName = v;
          refreshValidation();
          renderTree();
        }, '', () => renderInspector())),
        makePropRow('ImportAsModelAsset', makeCheckbox(settings.importAsModelAsset, (v) => {
          settings.importAsModelAsset = v;
          if (!v && settings.importAsPackage) {
            settings.importAsPackage = false;
            renderInspector();
          }
        })),
        makePropRow('ImportAsPackage', makeCheckbox(settings.importAsPackage, (v) => {
          settings.importAsPackage = v;
          if (v && !settings.importAsModelAsset) {
            settings.importAsModelAsset = true;
            renderInspector();
          }
        })),
        makePropRow('InsertInWorkspace', makeCheckbox(settings.insertInWorkspace, (v) => {
          settings.insertInWorkspace = v;
          renderInspector();
        })),
        makePropRow(
          'InsertWithScenePosition',
          makeCheckbox(settings.insertWithScenePosition, (v) => {
            settings.insertWithScenePosition = v;
          }),
          !settings.insertInWorkspace,
        ),
        makePropRow('UseSceneOriginAsPivot', makeCheckbox(settings.useSceneOriginAsPivot, (v) => {
          settings.useSceneOriginAsPivot = v;
        })),
        makePropRow('Anchored', makeCheckbox(settings.anchored, (v) => {
          settings.anchored = v;
          collectNodes(rootNode)
            .filter((n) => n.kind === 'MeshImportData' || n.kind === 'RootImportData')
            .forEach((n) => { n.props.anchored = v; });
          renderInspector();
        })),
        makePropRow('UsesCages', makeCheckbox(settings.usesCages, (v) => {
          settings.usesCages = v;
          refreshValidation();
          renderTree();
          renderInspector();
        })),
      ]),
    );

    // FileGeometry (+ WorldForward/WorldUp from FileTransform)
    inspectorEl.appendChild(
      makeSection('FileGeometry', 'File Geometry', [
        makePropRow('WorldForward', makeSelect(
          ['Front', 'Back', 'Left', 'Right', 'Top', 'Bottom'] as const,
          settings.worldForward,
          (v) => {
            settings.worldForward = v;
            syncPreviewMesh();
            refreshValidation();
            renderTree();
            renderInspector();
          },
        )),
        makePropRow('WorldUp', makeSelect(
          ['Top', 'Bottom', 'Front', 'Back', 'Left', 'Right'] as const,
          settings.worldUp,
          (v) => {
            settings.worldUp = v;
            syncPreviewMesh();
            refreshValidation();
            renderTree();
            renderInspector();
          },
        )),
        makePropRow('ScaleUnit', makeSelect(
          ['Studs', 'Meters', 'Centimeters', 'Millimeters', 'Inches', 'Feet'] as const,
          settings.scaleUnit,
          (v) => {
            settings.scaleUnit = v;
            updateStats();
            refreshValidation();
            renderTree();
            renderInspector();
          },
        )),
        makePropRow('ScaleFactor', makeNumberInput(settings.scaleFactor, 0.1, (v) => {
          settings.scaleFactor = v;
          updateStats();
          refreshValidation();
          renderTree();
          renderInspector();
        })),
        makePropRow('FileDimensions', makeReadonly(`${formatBounds(fileMesh, totalScale)} studs`)),
        makePropRow('PolygonCount', makeReadonly(totalTris.toLocaleString())),
        makePropRow('MergeMeshes', makeCheckbox(settings.mergeMeshes, (v) => {
          settings.mergeMeshes = v;
          refreshValidation();
          renderTree();
          renderInspector();
        })),
        makePropRow('InvertNegativeFaces', makeCheckbox(settings.invertNegativeFaces, (v) => {
          settings.invertNegativeFaces = v;
          syncPreviewMesh();
        })),
      ]),
    );

    // ObjectGeneral (child nodes only — RootImportData is configured in File General)
    if (sel.kind !== 'RootImportData') {
      const objGeneralRows: HTMLElement[] = [
        makePropRow('ImportName', makeTextInput(sel.importName, (v) => {
          sel.importName = v;
          refreshValidation();
          renderTree();
        }, '', () => renderInspector())),
      ];
      if (sel.kind === 'MaterialImportData') {
        objGeneralRows.push(
          makePropRow('AlphaMode', makeSelect(
            ['Opaque', 'Overlay', 'Transparency'] as const,
            sel.props.alphaMode ?? 'Opaque',
            (v) => { sel.props.alphaMode = v; },
          )),
          makePropRow('DiffuseFilePath', makeTextInput(sel.props.diffuseFilePath, (v) => {
            sel.props.diffuseFilePath = v;
            refreshValidation();
            renderTree();
          }, 'Color texture path (.png, .jpg, rbxassetid://)', () => renderInspector())),
          makePropRow('NormalFilePath', makeTextInput(sel.props.normalFilePath, (v) => {
            sel.props.normalFilePath = v;
            refreshValidation();
            renderTree();
          }, 'Normal map path', () => renderInspector())),
          makePropRow('MetalnessFilePath', makeTextInput(sel.props.metalnessFilePath, (v) => {
            sel.props.metalnessFilePath = v;
            refreshValidation();
            renderTree();
          }, 'Metalness map path', () => renderInspector())),
          makePropRow('RoughnessFilePath', makeTextInput(sel.props.roughnessFilePath, (v) => {
            sel.props.roughnessFilePath = v;
            refreshValidation();
            renderTree();
          }, 'Roughness map path', () => renderInspector())),
          makePropRow('EmissiveFilePath', makeTextInput(sel.props.emissiveFilePath, (v) => {
            sel.props.emissiveFilePath = v;
            refreshValidation();
            renderTree();
          }, 'Emissive map path', () => renderInspector())),
        );
      } else if (sel.kind === 'AnimationImportData') {
        objGeneralRows.push(
          makePropRow('StartFrame', makeNumberInput(sel.props.startFrame ?? 0, 1, (v) => {
            sel.props.startFrame = Math.floor(v);
            refreshValidation();
            renderTree();
            renderInspector();
          }, 0)),
          makePropRow('EndFrame', makeNumberInput(sel.props.endFrame ?? 60, 1, (v) => {
            sel.props.endFrame = Math.floor(v);
            refreshValidation();
            renderTree();
            renderInspector();
          }, 0)),
          makePropRow('Priority', makeSelect(
            ['Core', 'Idle', 'Movement', 'Action', 'Action2', 'Action3', 'Action4'] as const,
            sel.props.animationPriority ?? 'Action',
            (v) => { sel.props.animationPriority = v; },
          )),
        );
      } else if (sel.kind === 'JointImportData') {
        objGeneralRows.push(
          makePropRow('JointType', makeReadonly(settings.physicalConstraintType)),
        );
      } else if (sel.kind === 'FacsImportData') {
        objGeneralRows.push(
          makePropRow('RigType', makeReadonly(settings.rigType)),
        );
      } else if (sel.kind === 'AttachmentImportData') {
        objGeneralRows.push(
          makePropRow('UseImportedPivot', makeCheckbox(sel.props.useImportedPivot, (v) => {
            sel.props.useImportedPivot = v;
          })),
        );
      } else {
        objGeneralRows.push(
          makePropRow('Anchored', makeCheckbox(sel.props.anchored, (v) => {
            sel.props.anchored = v;
          })),
          makePropRow('UseImportedPivot', makeCheckbox(sel.props.useImportedPivot, (v) => {
            sel.props.useImportedPivot = v;
          })),
        );
      }
      inspectorEl.appendChild(makeSection('ObjectGeneral', 'Object General', objGeneralRows));
    }

    // ObjectGeometry (spatial mesh/group nodes only)
    if (sel.kind === 'MeshImportData' || sel.kind === 'GroupImportData') {
      inspectorEl.appendChild(
        makeSection('ObjectGeometry', 'Object Geometry', [
          makePropRow('Dimensions', makeReadonly(`${formatBounds(sel.mesh ?? activeMesh, totalScale)} studs`)),
          makePropRow('PolygonCount', makeReadonly((sel.mesh ?? activeMesh)?.triangleCount.toLocaleString() ?? '0')),
          makePropRow('DoubleSided', makeCheckbox(sel.props.doubleSided, (v) => {
            sel.props.doubleSided = v;
            preview.setDoubleSided(v);
          })),
          makePropRow('IgnoreVertexColors', makeCheckbox(sel.props.ignoreVertexColors, (v) => {
            sel.props.ignoreVertexColors = v;
            syncPreviewMesh();
          })),
          makePropRow('CollisionFidelity', makeSelect(
            ['Default', 'Hull', 'Box', 'PreciseConvexDecomposition'] as const,
            sel.props.collisionFidelity ?? 'Default',
            (v) => { sel.props.collisionFidelity = v; },
          )),
          makePropRow('RenderFidelity', makeSelect(
            ['Automatic', 'Precise', 'Performance'] as const,
            sel.props.renderFidelity ?? 'Automatic',
            (v) => { sel.props.renderFidelity = v; },
          )),
        ]),
      );
    }

    // RigGeneral
    const rigDisabled = settings.rigType === 'NoRig';
    inspectorEl.appendChild(
      makeSection('RigGeneral', 'Rig General', [
        makePropRow('RigType', makeSelect(
          ['NoRig', 'R15', 'R6', 'Custom'] as const,
          settings.rigType,
          (v) => {
            settings.rigType = v;
            refreshValidation();
            renderTree();
            renderInspector();
          },
        )),
        makePropRow('RigScale', makeNumberInput(settings.rigScale, 0.05, (v) => {
          settings.rigScale = v;
        }), rigDisabled),
        makePropRow('PhysicalConstraintType', makeSelect(
          ['Motor6D', 'AnimationConstraint', 'BallSocketConstraint'] as const,
          settings.physicalConstraintType,
          (v) => { settings.physicalConstraintType = v; },
        ), rigDisabled),
        makePropRow('KeepZeroInfluenceBones', makeCheckbox(settings.keepZeroInfluenceBones, (v) => {
          settings.keepZeroInfluenceBones = v;
        }), rigDisabled),
      ]),
    );

    // AvatarGeneral
    inspectorEl.appendChild(
      makeSection('AvatarGeneral', 'Avatar General', [
        makePropRow('ValidateUgcBody', makeCheckbox(settings.validateUgcBody, (v) => {
          settings.validateUgcBody = v;
          refreshValidation();
          renderTree();
          renderInspector();
        })),
        makePropRow('RestPose', makeSelect(
          ['Default', 'CurrentPose', 'Custom'] as const,
          settings.restPose,
          (v) => {
            settings.restPose = v;
            refreshValidation();
            renderTree();
            renderInspector();
          },
        )),
        makePropRow('AnimationIdForRestPose', makeTextInput(settings.animationIdForRestPose, (v) => {
          settings.animationIdForRestPose = v;
          refreshValidation();
          renderTree();
        }, 'rbxassetid://...', () => renderInspector()), settings.restPose !== 'Custom'),
      ]),
    );
  };

  const loadFile = async (file: File): Promise<void> => {
    if (destroyed) return;
    const seq = ++loadSeq;
    const lower = file.name.toLowerCase();
    const baseName = file.name.replace(/\.(obj|glb|gltf|stl|fbx|mesh)$/i, '') || 'ImportedMesh';
    try {
      let parsed: ImportedMeshData;
      let fileMeta: GlbMetadata | undefined;
      if (lower.endsWith('.glb')) {
        const buf = await file.arrayBuffer();
        if (destroyed || seq !== loadSeq) return;
        const u8 = new Uint8Array(buf);
        parsed = parseGlbMesh(u8, baseName);
        fileMeta = inspectGlbMetadata(u8);
      } else if (lower.endsWith('.gltf')) {
        const text = await file.text();
        if (destroyed || seq !== loadSeq) return;
        parsed = parseGltfMesh(text, baseName);
        fileMeta = inspectGltfJsonMetadata(text);
      } else if (lower.endsWith('.fbx')) {
        const buf = await file.arrayBuffer();
        if (destroyed || seq !== loadSeq) return;
        parsed = parseFbxMesh(new Uint8Array(buf), baseName);
      } else if (lower.endsWith('.mesh')) {
        const buf = await file.arrayBuffer();
        if (destroyed || seq !== loadSeq) return;
        parsed = parseRobloxMesh(new Uint8Array(buf), baseName);
      } else if (lower.endsWith('.stl')) {
        const buf = await file.arrayBuffer();
        if (destroyed || seq !== loadSeq) return;
        parsed = parseStlMesh(new Uint8Array(buf), baseName);
      } else if (lower.endsWith('.obj')) {
        const text = await file.text();
        if (destroyed || seq !== loadSeq) return;
        parsed = parseObjMesh(text, baseName);
        fileMeta = inspectObjMetadata(text);
      } else {
        updateStatus(
          `Unsupported file extension: ${file.name}. Use .obj, .glb, .gltf, .fbx, .stl, or .mesh.`,
          'error',
        );
        return;
      }

      if (destroyed || seq !== loadSeq) return;
      if (!fileMeta && (parsed.rig || parsed.materials?.length || parsed.facs)) {
        fileMeta = {
          jointNames: parsed.rig?.boneNames ? [...parsed.rig.boneNames] : [],
          animationNames: [],
          materialNames: parsed.materials
            ? parsed.materials.map((mat, i) => mat.name || `Material_${i + 1}`)
            : [],
          materialTextures: parsed.materials
            ? parsed.materials.map((mat) => ({
                diffuseFilePath: mat.diffuseTexture ?? '',
                normalFilePath: mat.normalTexture ?? '',
                metalnessFilePath: mat.metallicRoughnessTexture ?? '',
                roughnessFilePath: mat.metallicRoughnessTexture ?? '',
                emissiveFilePath: '',
                alphaMode: 'Opaque',
              }))
            : [],
          attachmentNames: [],
          hasMorphTargets: Boolean(parsed.facs?.hasFacs || (parsed.facs?.targetNames?.length ?? 0) > 0),
          morphTargetCount: parsed.facs?.targetNames?.length ?? 0,
        };
      }
      fileName = file.name;
      fileNameEl.textContent = fileName;
      treeSearchQuery = '';
      treeSearchInput.value = '';
      meshes = [parsed];
      settings.importName = parsed.name || baseName;
      if (fileMeta && fileMeta.jointNames.length > 0 && settings.rigType === 'NoRig') {
        settings.rigType = detectRigTypeFromJoints(fileMeta.jointNames);
      }
      rootNode = buildTreeFromMeshes(fileName, meshes, fileMeta);
      applyPresetTreeSelection(currentPreset);
      selectedId = rootNode.children[0]?.id ?? rootNode.id;
      syncPreviewMesh();
      preview.resetCamera();
      updateStats();
      const counts = refreshValidation(false);
      renderTree();
      renderInspector();
      if (counts.errors > 0) {
        updateStatus(
          `Loaded ${file.name} (${parsed.triangleCount.toLocaleString()} tris) with ${counts.errors} error(s).`,
          'error',
        );
      } else if (counts.warnings > 0) {
        updateStatus(
          `Loaded ${file.name} (${parsed.triangleCount.toLocaleString()} tris) with ${counts.warnings} warning(s).`,
          'warning',
        );
      } else {
        updateStatus(`Loaded ${file.name} (${parsed.triangleCount.toLocaleString()} tris).`, 'ok');
      }
      callbacks.onFileLoaded?.(fileName, meshes);
    } catch (err) {
      if (destroyed || seq !== loadSeq) return;
      const msg = err instanceof Error ? err.message : String(err);
      updateStatus(`Failed to parse ${file.name}: ${msg}`, 'error');
    }
  };

  const updateQueuePill = () => {
    queuePill.textContent = `Queue ${queueIndex} of ${queueTotal}`;
    skipBtn.hidden = pendingFileQueue.length === 0;
  };

  const advanceQueue = () => {
    if (pendingFileQueue.length === 0 || destroyed) {
      updateQueuePill();
      return;
    }
    const nextFile = pendingFileQueue.shift();
    if (nextFile) {
      queueIndex = Math.min(queueTotal, queueIndex + 1);
      updateQueuePill();
      void loadFile(nextFile);
    }
  };

  const enqueueFiles = (files: FileList | File[]) => {
    const list = Array.from(files);
    if (list.length === 0) return;
    const [first, ...rest] = list;
    pendingFileQueue = rest;
    queueIndex = 1;
    queueTotal = list.length;
    updateQueuePill();
    void loadFile(first);
  };

  // Wire up controls.
  browseBtn.addEventListener('click', () => {
    fileInput.value = '';
    fileInput.click();
  });

  fileInput.addEventListener('change', () => {
    if (fileInput.files && fileInput.files.length > 0) {
      enqueueFiles(fileInput.files);
    }
  });

  checkAllBtn.addEventListener('click', () => {
    collectNodes(rootNode).forEach((n) => { n.checked = true; });
    refreshValidation(true);
    syncPreviewMesh();
    updateStats();
    renderTree();
    renderInspector();
  });

  uncheckAllBtn.addEventListener('click', () => {
    collectNodes(rootNode).forEach((n) => { n.checked = false; });
    refreshValidation(true);
    syncPreviewMesh();
    updateStats();
    renderTree();
    renderInspector();
  });

  root.addEventListener('dragover', (ev) => {
    ev.preventDefault();
    if (ev.dataTransfer) ev.dataTransfer.dropEffect = 'copy';
    previewWrap.classList.add('is-dragover');
  });

  root.addEventListener('dragleave', (ev) => {
    if (ev.target === root || !root.contains(ev.relatedTarget as Node | null)) {
      previewWrap.classList.remove('is-dragover');
    }
  });

  root.addEventListener('drop', (ev) => {
    ev.preventDefault();
    previewWrap.classList.remove('is-dragover');
    if (ev.dataTransfer?.files && ev.dataTransfer.files.length > 0) {
      enqueueFiles(ev.dataTransfer.files);
    }
  });

  expandToggleBtn.addEventListener('click', () => {
    const nodes = collectNodes(rootNode).filter((n) => n.children.length > 0);
    const shouldExpand = !nodes.some((n) => n.expanded);
    nodes.forEach((n) => { n.expanded = shouldExpand; });
    renderTree();
  });

  treeSearchInput.addEventListener('input', () => {
    treeSearchQuery = treeSearchInput.value;
    renderTree();
  });

  issuesFilterBtn.addEventListener('click', () => {
    issuesOnlyFilter = !issuesOnlyFilter;
    issuesFilterBtn.classList.toggle('is-active', issuesOnlyFilter);
    issuesFilterBtn.setAttribute('aria-pressed', issuesOnlyFilter ? 'true' : 'false');
    renderTree();
  });

  savePresetBtn.addEventListener('click', () => {
    const suggested = activeCustomPresetName ?? `${settings.importName || 'Custom'} Preset`;
    presetSaveInput.value = suggested;
    savePresetBtn.hidden = true;
    presetSaveBar.hidden = false;
    presetSaveInput.focus();
    presetSaveInput.select();
  });

  presetSaveConfirmBtn.addEventListener('click', () => {
    commitCustomPresetSave();
  });

  presetSaveCancelBtn.addEventListener('click', () => {
    closePresetSaveBar(true);
  });

  presetSaveInput.addEventListener('keydown', (ev) => {
    if (isImeComposing(ev)) return;
    if (ev.key === 'Enter') {
      ev.preventDefault();
      ev.stopPropagation();
      commitCustomPresetSave();
    }
  });

  deletePresetBtn.addEventListener('click', () => {
    if (!activeCustomPresetName) return;
    const target = activeCustomPresetName;
    if (deleteCustomPreset(target, win)) {
      activeCustomPresetName = null;
      deletePresetBtn.disabled = true;
      currentPreset = 'Default';
      rebuildPresetSelect();
      updateStatus(`Deleted custom preset: ${target}.`, 'ok');
    }
  });

  resetPresetBtn.addEventListener('click', () => {
    const prevName = settings.importName;
    if (activeCustomPresetName) {
      const customs = loadCustomPresets(win);
      settings = customs[activeCustomPresetName]
        ? cloneSettings(customs[activeCustomPresetName])
        : presetSettings(currentPreset, win);
    } else {
      settings = presetSettings(currentPreset, win);
    }
    settings.importName = prevName;
    applyPresetTreeSelection(currentPreset);
    syncPreviewMesh();
    const counts = refreshValidation(false);
    renderTree();
    renderInspector();
    updateStats();
    const label = activeCustomPresetName ?? currentPreset;
    updateStatus(
      counts.errors > 0
        ? `Reset to ${label} (${counts.errors} error(s)).`
        : counts.warnings > 0
          ? `Reset to ${label} (${counts.warnings} warning(s)).`
          : `Reset settings to ${label}.`,
      counts.errors > 0 ? 'error' : counts.warnings > 0 ? 'warning' : 'ok',
    );
  });

  shadedBtn.addEventListener('click', () => {
    shadedBtn.classList.add('is-active');
    shadedBtn.setAttribute('aria-pressed', 'true');
    wireBtn.classList.remove('is-active');
    wireBtn.setAttribute('aria-pressed', 'false');
    preview.setWireframe(false);
  });

  wireBtn.addEventListener('click', () => {
    wireBtn.classList.add('is-active');
    wireBtn.setAttribute('aria-pressed', 'true');
    shadedBtn.classList.remove('is-active');
    shadedBtn.setAttribute('aria-pressed', 'false');
    preview.setWireframe(true);
  });

  resetCamBtn.addEventListener('click', () => {
    preview.resetCamera();
  });

  const applyPresetTreeSelection = (preset: AssetImporterPresetId) => {
    if (preset === 'Animation Only') {
      const all = collectNodes(rootNode);
      for (const n of all) {
        if (n.kind === 'AnimationImportData') {
          n.checked = true;
        } else if (n.kind !== 'RootImportData') {
          n.checked = false;
        }
      }
      rootNode.checked = all.some((n) => n !== rootNode && n.checked);
    }
  };

  presetSelect.addEventListener('change', () => {
    const rawVal = presetSelect.value;
    const prevName = settings.importName;
    let displayLabel = rawVal;
    if (rawVal.startsWith('custom:')) {
      const customName = rawVal.slice('custom:'.length);
      const customs = loadCustomPresets(win);
      if (customs[customName]) {
        activeCustomPresetName = customName;
        deletePresetBtn.disabled = false;
        settings = cloneSettings(customs[customName]);
        displayLabel = customName;
      }
    } else {
      activeCustomPresetName = null;
      deletePresetBtn.disabled = true;
      currentPreset = rawVal as AssetImporterPresetId;
      settings = presetSettings(currentPreset, win);
      applyPresetTreeSelection(currentPreset);
      displayLabel = currentPreset;
    }
    settings.importName = prevName;
    syncPreviewMesh();
    const counts = refreshValidation(false);
    renderTree();
    renderInspector();
    updateStats();
    if (counts.errors > 0) {
      updateStatus(`Applied preset: ${displayLabel} (${counts.errors} error(s)).`, 'error');
    } else if (counts.warnings > 0) {
      updateStatus(`Applied preset: ${displayLabel} (${counts.warnings} warning(s)).`, 'warning');
    } else {
      updateStatus(`Applied preset: ${displayLabel}.`, 'ok');
    }
    if (!activeCustomPresetName) {
      callbacks.onPresetChange?.(currentPreset);
    }
  });

  skipBtn.addEventListener('click', () => {
    if (pendingFileQueue.length === 0) return;
    updateStatus(`Skipped ${fileName}.`, 'ok');
    advanceQueue();
  });

  cancelBtn.addEventListener('click', () => {
    pendingFileQueue = [];
    updateQueuePill();
    callbacks.onCancel?.();
  });

  importBtn.addEventListener('click', () => {
    if (importBtn.disabled) return;
    const selectedNodes = collectNodes(rootNode).filter((n) => n.checked);
    const selectedMeshNodes = selectedNodes.filter((n) => n.kind === 'MeshImportData' && n.mesh);
    const selectedAnimNodes = selectedNodes.filter((n) => n.kind === 'AnimationImportData');
    if (selectedMeshNodes.length === 0 && selectedAnimNodes.length === 0) {
      updateStatus('Select at least one mesh or animation to import.', 'warning');
      return;
    }
    const transformed = selectedMeshNodes.map((n) => {
      const baseMesh = n.mesh as ImportedMeshData;
      const xf = transformImportedMesh(
        { ...baseMesh, name: n.importName || baseMesh.name },
        settings,
      );
      if (n.props.ignoreVertexColors && xf.colors) {
        delete xf.colors;
      }
      if (!n.props.useImportedPivot && !settings.useSceneOriginAsPivot && xf.min && xf.max) {
        xf.origin = {
          x: (xf.min.x + xf.max.x) * 0.5 || 0,
          y: (xf.min.y + xf.max.y) * 0.5 || 0,
          z: (xf.min.z + xf.max.z) * 0.5 || 0,
        };
      }
      return xf;
    });
    const chosenMeshes =
      settings.mergeMeshes && transformed.length > 1
        ? [
            {
              ...mergeImportedMeshes(transformed, settings.importName || 'MergedMesh'),
              ...(settings.useSceneOriginAsPivot ? { origin: { x: 0, y: 0, z: 0 } } : {}),
            },
          ]
        : transformed;

    saveLastImportSettings(settings, win);
    const result: AssetImporterResult = {
      preset: currentPreset,
      fileName,
      settings: cloneSettings(settings),
      meshes: chosenMeshes,
      selectedNodeIds: [
        ...selectedMeshNodes.map((n) => n.id),
        ...selectedAnimNodes.map((n) => n.id),
      ],
      summary: getImportSummary(rootNode, settings),
    };
    const summary =
      result.meshes.length > 0
        ? `${result.meshes.length} mesh(es)`
        : `${selectedAnimNodes.length} animation(s)`;
    updateStatus(`Imported ${summary} from ${fileName}.`, 'ok');
    callbacks.onImport?.(result);

    if (pendingFileQueue.length > 0 && !destroyed) {
      advanceQueue();
    }
  });

  // Sync theme-aware icons & canvas if Studio Light/Dark theme toggles while open.
  const syncThemeIcons = () => {
    const dark = isDarkTheme(doc);
    browseIcon.src = dark
      ? '/studio-icons/asset-importer/btn_dark_filepicker_28x28.png'
      : '/studio-icons/asset-importer/btn_light_filepicker_28x28.png';
    resetIcon.src = dark
      ? '/studio-icons/asset-importer/btn_dark_resetcam_28x28.png'
      : '/studio-icons/asset-importer/btn_light_resetcam_28x28.png';
    renderTree();
    renderInspector();
    preview.render();
  };
  const MutObsCtor = win?.MutationObserver ?? (typeof MutationObserver !== 'undefined' ? MutationObserver : null);
  const themeObserver = MutObsCtor && doc.documentElement
    ? new MutObsCtor(() => {
        if (!destroyed) syncThemeIcons();
      })
    : null;
  themeObserver?.observe(doc.documentElement, {
    attributes: true,
    attributeFilter: ['data-studio-theme', 'data-theme'],
  });

  // Initial render.
  applyPresetTreeSelection(currentPreset);
  syncPreviewMesh();
  updateStats();
  refreshValidation(true);
  renderTree();
  renderInspector();

  return {
    destroy() {
      if (destroyed) return;
      destroyed = true;
      pendingFileQueue = [];
      themeObserver?.disconnect();
      preview.destroy();
      root.remove();
    },
    loadFile,
    getSettings: () => cloneSettings(settings),
    getMeshes: () => [...meshes],
    getTree: () => rootNode,
    validate: () => refreshValidation(false),
  };
}
