export type MeshSourceFormat = 'obj' | 'glb' | 'gltf' | 'fbx' | 'roblox-mesh' | 'stl' | 'unknown';

export type StudioScaleUnit =
  | 'Studs'
  | 'Meters'
  | 'Centimeters'
  | 'Millimeters'
  | 'Feet'
  | 'Inches'
  | 'Custom';

export type StudioRigType = 'None' | 'R15' | 'R6' | 'Custom';

export type MeshDiagnosticSeverity = 'info' | 'warning' | 'error';

export interface MeshImportDiagnostic {
  code: string;
  severity: MeshDiagnosticSeverity;
  message: string;
}

export interface ImportedMaterialInfo {
  name: string;
  baseColor?: [number, number, number, number];
  metallic?: number;
  roughness?: number;
  doubleSided?: boolean;
  diffuseTexture?: string;
  normalTexture?: string;
  metallicRoughnessTexture?: string;
}

export interface ImportedSubmeshRange {
  name: string;
  materialName?: string;
  firstVertex: number;
  vertexCount: number;
}

export interface ImportedRigInfo {
  rigType: StudioRigType;
  boneNames: string[];
  hasSkinning: boolean;
  isValidR15: boolean;
  isValidR6: boolean;
  missingBones: string[];
}

export interface ImportedCageInfo {
  hasOuterCage: boolean;
  hasInnerCage: boolean;
  cageNames: string[];
}

export interface ImportedFacsInfo {
  hasFacs: boolean;
  targetNames: string[];
  recognizedFacs: string[];
  unknownTargets: string[];
}

/**
 * Roblox Studio 0.751 3D Importer options.
 * Accepts both canonical Studio PascalCase keys and camelCase aliases.
 */
export interface MeshImportOptions {
  ImportAsPackage?: boolean;
  importAsPackage?: boolean;
  WorldOrigin?: boolean;
  worldOrigin?: boolean;
  RigType?: StudioRigType;
  rigType?: StudioRigType;
  ScaleUnit?: StudioScaleUnit;
  scaleUnit?: StudioScaleUnit;
  ScaleFactor?: number;
  scaleFactor?: number;
  Anchored?: boolean;
  anchored?: boolean;
  MergeMeshes?: boolean;
  mergeMeshes?: boolean;
  InvertNegativeFaces?: boolean;
  invertNegativeFaces?: boolean;
  FlipUVs?: boolean;
  flipUVs?: boolean;
  MaxTriangles?: number;
  maxTriangles?: number;
}

export interface ResolvedMeshImportOptions {
  ImportAsPackage: boolean;
  WorldOrigin: boolean;
  RigType: StudioRigType;
  ScaleUnit: StudioScaleUnit;
  ScaleFactor: number;
  Anchored: boolean;
  MergeMeshes: boolean;
  InvertNegativeFaces: boolean;
  FlipUVs: boolean;
  MaxTriangles: number;
}

export interface ImportedMeshData {
  name: string;
  vertices: Float32Array;
  normals: Float32Array;
  vertexCount: number;
  triangleCount: number;
  bounds: { sx: number; sy: number; sz: number };
  uvs?: Float32Array;
  colors?: Float32Array;
  origin?: { x: number; y: number; z: number };
  min?: { x: number; y: number; z: number };
  max?: { x: number; y: number; z: number };
  format?: MeshSourceFormat;
  meshVersion?: string;
  materials?: ImportedMaterialInfo[];
  submeshes?: ImportedSubmeshRange[];
  rig?: ImportedRigInfo;
  cage?: ImportedCageInfo;
  facs?: ImportedFacsInfo;
  warnings?: MeshImportDiagnostic[];
  errors?: MeshImportDiagnostic[];
  importOptions?: ResolvedMeshImportOptions;
}

export interface MeshFilePickerOptions {
  ownerDocument?: Document | null;
  accept?: string;
  importOptions?: MeshImportOptions;
}

/** Studio 0.751 soft/hard geometry limits and OOM safety bounds. */
export const STUDIO_MESH_WARN_TRIANGLES = 10_000;
export const STUDIO_MESH_MAX_TRIANGLES = 20_000;
export const STUDIO_MESH_HARD_MAX_TRIANGLES = 500_000;
export const STUDIO_MESH_HARD_MAX_VERTICES = 1_500_000;
export const STUDIO_BASEPART_MAX_SIZE = 2048;
export const STUDIO_STUD_METERS = 0.28;

export const STUDIO_R15_REQUIRED_BONES: readonly string[] = Object.freeze([
  'HumanoidRootPart',
  'LowerTorso',
  'UpperTorso',
  'Head',
  'LeftUpperArm',
  'LeftLowerArm',
  'LeftHand',
  'RightUpperArm',
  'RightLowerArm',
  'RightHand',
  'LeftUpperLeg',
  'LeftLowerLeg',
  'LeftFoot',
  'RightUpperLeg',
  'RightLowerLeg',
  'RightFoot',
]);

export const STUDIO_R6_REQUIRED_BONES: readonly string[] = Object.freeze([
  'HumanoidRootPart',
  'Torso',
  'Head',
  'Left Arm',
  'Right Arm',
  'Left Leg',
  'Right Leg',
]);

export const STUDIO_FACS_CONTROLS: readonly string[] = Object.freeze([
  'ChinRaiser',
  'ChinRaiserUpperLip',
  'Corrugator',
  'EyesLookDown',
  'EyesLookLeft',
  'EyesLookRight',
  'EyesLookUp',
  'FlatPucker',
  'Funneler',
  'JawDrop',
  'JawLeft',
  'JawRight',
  'LeftBrowLowerer',
  'LeftCheekPuff',
  'LeftCheekRaiser',
  'LeftDimpler',
  'LeftEyeClosed',
  'LeftEyeUpperLidRaiser',
  'LeftInnerBrowRaiser',
  'LeftLipCornerDown',
  'LeftLipCornerPuller',
  'LeftLipStretcher',
  'LeftLowerLipDepressor',
  'LeftNoseWrinkler',
  'LeftOuterBrowRaiser',
  'LeftUpperLipRaiser',
  'LipPresser',
  'LipsTogether',
  'LowerLipSuck',
  'MouthLeft',
  'MouthRight',
  'Pucker',
  'RightBrowLowerer',
  'RightCheekPuff',
  'RightCheekRaiser',
  'RightDimpler',
  'RightEyeClosed',
  'RightEyeUpperLidRaiser',
  'RightInnerBrowRaiser',
  'RightLipCornerDown',
  'RightLipCornerPuller',
  'RightLipStretcher',
  'RightLowerLipDepressor',
  'RightNoseWrinkler',
  'RightOuterBrowRaiser',
  'RightUpperLipRaiser',
  'TongueDown',
  'TongueOut',
  'TongueUp',
  'UpperLipSuck',
]);

const STUDIO_FACS_SET = new Set<string>(STUDIO_FACS_CONTROLS.map((c) => c.toLowerCase()));

function normalizeBoneKey(name: string): string {
  return name.toLowerCase().replace(/[\s_-]+/g, '');
}

function enrichRigInfo(
  rig: ImportedRigInfo | undefined,
  requestedRigType: StudioRigType,
): ImportedRigInfo | undefined {
  if (!rig) return undefined;
  const boneKeySet = new Set(rig.boneNames.map(normalizeBoneKey));
  const missingR15 = STUDIO_R15_REQUIRED_BONES.filter((b) => !boneKeySet.has(normalizeBoneKey(b)));
  const missingR6 = STUDIO_R6_REQUIRED_BONES.filter((b) => !boneKeySet.has(normalizeBoneKey(b)));
  const isValidR15 = missingR15.length === 0;
  const isValidR6 = missingR6.length === 0;

  let rigType: StudioRigType = requestedRigType !== 'None' ? requestedRigType : rig.rigType;
  if (requestedRigType === 'None') {
    if (isValidR15) rigType = 'R15';
    else if (isValidR6) rigType = 'R6';
    else rigType = rig.boneNames.length > 0 ? 'Custom' : 'None';
  }

  const missingBones = rigType === 'R15' ? missingR15 : rigType === 'R6' ? missingR6 : [];
  return {
    rigType,
    boneNames: rig.boneNames,
    hasSkinning: rig.hasSkinning,
    isValidR15,
    isValidR6,
    missingBones,
  };
}

function enrichFacsInfo(facs: ImportedFacsInfo | undefined): ImportedFacsInfo | undefined {
  if (!facs) return undefined;
  const recognizedFacs: string[] = [];
  const unknownTargets: string[] = [];
  for (const t of facs.targetNames) {
    if (STUDIO_FACS_SET.has(t.toLowerCase())) {
      recognizedFacs.push(t);
    } else {
      unknownTargets.push(t);
    }
  }
  return {
    hasFacs: facs.hasFacs || facs.targetNames.length > 0,
    targetNames: facs.targetNames,
    recognizedFacs,
    unknownTargets,
  };
}

export const DEFAULT_MESH_IMPORT_OPTIONS: Readonly<ResolvedMeshImportOptions> = Object.freeze({
  ImportAsPackage: false,
  WorldOrigin: false,
  RigType: 'None',
  ScaleUnit: 'Studs',
  ScaleFactor: 1,
  Anchored: true,
  MergeMeshes: true,
  InvertNegativeFaces: false,
  FlipUVs: false,
  MaxTriangles: STUDIO_MESH_HARD_MAX_TRIANGLES,
});

const SCALE_UNIT_TO_STUDS: Readonly<Record<Exclude<StudioScaleUnit, 'Custom'>, number>> = {
  Studs: 1,
  Meters: 1 / STUDIO_STUD_METERS,
  Centimeters: 0.01 / STUDIO_STUD_METERS,
  Millimeters: 0.001 / STUDIO_STUD_METERS,
  Feet: 0.3048 / STUDIO_STUD_METERS,
  Inches: 0.0254 / STUDIO_STUD_METERS,
};

export function getScaleUnitFactor(unit: StudioScaleUnit, customFactor = 1): number {
  if (unit === 'Custom') {
    return Number.isFinite(customFactor) && customFactor > 0 ? customFactor : 1;
  }
  return SCALE_UNIT_TO_STUDS[unit] ?? 1;
}

export function normalizeMeshImportOptions(
  options?: MeshImportOptions,
): ResolvedMeshImportOptions {
  const o = options ?? {};
  const rawScaleUnit = o.ScaleUnit ?? o.scaleUnit ?? DEFAULT_MESH_IMPORT_OPTIONS.ScaleUnit;
  const scaleUnit: StudioScaleUnit =
    rawScaleUnit === 'Studs' ||
    rawScaleUnit === 'Meters' ||
    rawScaleUnit === 'Centimeters' ||
    rawScaleUnit === 'Millimeters' ||
    rawScaleUnit === 'Feet' ||
    rawScaleUnit === 'Inches' ||
    rawScaleUnit === 'Custom'
      ? rawScaleUnit
      : 'Studs';

  const rawRigType = o.RigType ?? o.rigType ?? DEFAULT_MESH_IMPORT_OPTIONS.RigType;
  const rigType: StudioRigType =
    rawRigType === 'None' ||
    rawRigType === 'R15' ||
    rawRigType === 'R6' ||
    rawRigType === 'Custom'
      ? rawRigType
      : 'None';

  const rawScaleFactor = o.ScaleFactor ?? o.scaleFactor ?? DEFAULT_MESH_IMPORT_OPTIONS.ScaleFactor;
  const scaleFactor =
    Number.isFinite(rawScaleFactor) && rawScaleFactor > 0 ? rawScaleFactor : 1;

  const rawMaxTris = o.MaxTriangles ?? o.maxTriangles ?? DEFAULT_MESH_IMPORT_OPTIONS.MaxTriangles;
  const maxTriangles =
    Number.isFinite(rawMaxTris) && rawMaxTris > 0
      ? Math.min(Math.floor(rawMaxTris), STUDIO_MESH_HARD_MAX_TRIANGLES)
      : STUDIO_MESH_HARD_MAX_TRIANGLES;

  return {
    ImportAsPackage: Boolean(o.ImportAsPackage ?? o.importAsPackage ?? false),
    WorldOrigin: Boolean(o.WorldOrigin ?? o.worldOrigin ?? false),
    RigType: rigType,
    ScaleUnit: scaleUnit,
    ScaleFactor: scaleFactor,
    Anchored: Boolean(o.Anchored ?? o.anchored ?? true),
    MergeMeshes: Boolean(o.MergeMeshes ?? o.mergeMeshes ?? true),
    InvertNegativeFaces: Boolean(o.InvertNegativeFaces ?? o.invertNegativeFaces ?? false),
    FlipUVs: Boolean(o.FlipUVs ?? o.flipUVs ?? false),
    MaxTriangles: maxTriangles,
  };
}

function sanitizeFinite(v: number, fallback = 0): number {
  return Number.isFinite(v) ? v : fallback;
}

interface FinalizeExtras {
  uvs?: Float32Array;
  colors?: Float32Array;
  format?: MeshSourceFormat;
  meshVersion?: string;
  materials?: ImportedMaterialInfo[];
  submeshes?: ImportedSubmeshRange[];
  rig?: ImportedRigInfo;
  cage?: ImportedCageInfo;
  facs?: ImportedFacsInfo;
  warnings?: MeshImportDiagnostic[];
  errors?: MeshImportDiagnostic[];
  options?: ResolvedMeshImportOptions;
}

function finalizeMesh(
  name: string,
  vertices: Float32Array,
  normals: Float32Array,
  extras?: FinalizeExtras,
): ImportedMeshData {
  const opts = extras?.options ?? DEFAULT_MESH_IMPORT_OPTIONS;
  const warnings: MeshImportDiagnostic[] = extras?.warnings ? [...extras.warnings] : [];
  const errors: MeshImportDiagnostic[] = extras?.errors ? [...extras.errors] : [];

  const rawVertexCount = Math.floor(vertices.length / 3);
  const triangleCount = Math.floor(rawVertexCount / 3);
  const vertexCount = triangleCount * 3;

  const trimmedVerts =
    vertices.length === vertexCount * 3 ? vertices : vertices.subarray(0, vertexCount * 3);
  const trimmedNorms =
    normals.length === vertexCount * 3 ? normals : normals.subarray(0, vertexCount * 3);
  const trimmedUvs = extras?.uvs
    ? extras.uvs.length >= vertexCount * 2
      ? extras.uvs.subarray(0, vertexCount * 2)
      : undefined
    : undefined;
  const trimmedColors = extras?.colors
    ? extras.colors.length >= vertexCount * 4
      ? extras.colors.subarray(0, vertexCount * 4)
      : undefined
    : undefined;

  const enrichedRig = enrichRigInfo(extras?.rig, opts.RigType);
  const enrichedFacs = enrichFacsInfo(extras?.facs);

  if (vertexCount === 0) {
    warnings.push({
      code: 'EMPTY_MESH',
      severity: 'warning',
      message: 'Imported mesh contains zero valid triangles.',
    });
    return {
      name,
      vertices: new Float32Array(0),
      normals: new Float32Array(0),
      vertexCount: 0,
      triangleCount: 0,
      bounds: { sx: 0, sy: 0, sz: 0 },
      origin: { x: 0, y: 0, z: 0 },
      min: { x: 0, y: 0, z: 0 },
      max: { x: 0, y: 0, z: 0 },
      format: extras?.format,
      meshVersion: extras?.meshVersion,
      materials: extras?.materials,
      submeshes: extras?.submeshes,
      rig: enrichedRig,
      cage: extras?.cage,
      facs: enrichedFacs,
      warnings,
      errors,
      importOptions: opts,
    };
  }

  const unitScale = getScaleUnitFactor(opts.ScaleUnit, opts.ScaleFactor);
  const totalScale = opts.ScaleUnit === 'Custom' ? unitScale : unitScale * opts.ScaleFactor;

  let nonFiniteVerts = 0;
  let nonFiniteNorms = 0;
  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;

  for (let i = 0; i < trimmedVerts.length; i += 3) {
    let x = trimmedVerts[i];
    let y = trimmedVerts[i + 1];
    let z = trimmedVerts[i + 2];
    if (!Number.isFinite(x) || !Number.isFinite(y) || !Number.isFinite(z)) {
      nonFiniteVerts++;
      x = sanitizeFinite(x, 0);
      y = sanitizeFinite(y, 0);
      z = sanitizeFinite(z, 0);
    }
    if (totalScale !== 1) {
      x *= totalScale;
      y *= totalScale;
      z *= totalScale;
    }
    trimmedVerts[i] = x;
    trimmedVerts[i + 1] = y;
    trimmedVerts[i + 2] = z;

    if (x < minX) minX = x;
    if (y < minY) minY = y;
    if (z < minZ) minZ = z;
    if (x > maxX) maxX = x;
    if (y > maxY) maxY = y;
    if (z > maxZ) maxZ = z;
  }

  for (let i = 0; i < trimmedNorms.length; i += 3) {
    let nx = trimmedNorms[i];
    let ny = trimmedNorms[i + 1];
    let nz = trimmedNorms[i + 2];
    if (!Number.isFinite(nx) || !Number.isFinite(ny) || !Number.isFinite(nz)) {
      nonFiniteNorms++;
      nx = 0;
      ny = 1;
      nz = 0;
    }
    trimmedNorms[i] = nx;
    trimmedNorms[i + 1] = ny;
    trimmedNorms[i + 2] = nz;
  }

  if (trimmedUvs) {
    for (let i = 0; i < trimmedUvs.length; i += 2) {
      const u = sanitizeFinite(trimmedUvs[i], 0);
      let v = sanitizeFinite(trimmedUvs[i + 1], 0);
      if (opts.FlipUVs) v = 1 - v;
      trimmedUvs[i] = u;
      trimmedUvs[i + 1] = v;
    }
  }

  if (opts.InvertNegativeFaces) {
    for (let t = 0; t < triangleCount; t++) {
      const b = t * 9;
      for (let c = 0; c < 3; c++) {
        const tmpV = trimmedVerts[b + 3 + c];
        trimmedVerts[b + 3 + c] = trimmedVerts[b + 6 + c];
        trimmedVerts[b + 6 + c] = tmpV;

        const tmpN = trimmedNorms[b + 3 + c];
        trimmedNorms[b + 3 + c] = trimmedNorms[b + 6 + c];
        trimmedNorms[b + 6 + c] = tmpN;
      }
      for (let k = 0; k < 9; k++) {
        trimmedNorms[b + k] = -trimmedNorms[b + k];
      }
      if (trimmedUvs) {
        const ub = t * 6;
        const u1 = trimmedUvs[ub + 2];
        const v1 = trimmedUvs[ub + 3];
        trimmedUvs[ub + 2] = trimmedUvs[ub + 4];
        trimmedUvs[ub + 3] = trimmedUvs[ub + 5];
        trimmedUvs[ub + 4] = u1;
        trimmedUvs[ub + 5] = v1;
      }
      if (trimmedColors) {
        const cb = t * 12;
        for (let c = 0; c < 4; c++) {
          const tmpC = trimmedColors[cb + 4 + c];
          trimmedColors[cb + 4 + c] = trimmedColors[cb + 8 + c];
          trimmedColors[cb + 8 + c] = tmpC;
        }
      }
    }
  }

  const cx = (minX + maxX) * 0.5;
  const cy = (minY + maxY) * 0.5;
  const cz = (minZ + maxZ) * 0.5;

  if (!opts.WorldOrigin) {
    for (let i = 0; i < trimmedVerts.length; i += 3) {
      trimmedVerts[i] -= cx;
      trimmedVerts[i + 1] -= cy;
      trimmedVerts[i + 2] -= cz;
    }
  }

  const sx = Math.max(0, maxX - minX);
  const sy = Math.max(0, maxY - minY);
  const sz = Math.max(0, maxZ - minZ);

  if (nonFiniteVerts > 0) {
    warnings.push({
      code: 'NON_FINITE_VERTICES',
      severity: 'warning',
      message: `Sanitized ${nonFiniteVerts} non-finite vertex coordinate(s) to 0.`,
    });
  }
  if (nonFiniteNorms > 0) {
    warnings.push({
      code: 'NON_FINITE_NORMALS',
      severity: 'warning',
      message: `Sanitized ${nonFiniteNorms} non-finite normal vector(s) to (0, 1, 0).`,
    });
  }
  if (triangleCount > STUDIO_MESH_MAX_TRIANGLES) {
    warnings.push({
      code: 'TRIANGLE_LIMIT_EXCEEDED',
      severity: 'warning',
      message: `Mesh has ${triangleCount.toLocaleString()} triangles, exceeding Roblox Studio's ${STUDIO_MESH_MAX_TRIANGLES.toLocaleString()} triangle MeshPart limit.`,
    });
  } else if (triangleCount > STUDIO_MESH_WARN_TRIANGLES) {
    warnings.push({
      code: 'HIGH_TRIANGLE_COUNT',
      severity: 'info',
      message: `Mesh has ${triangleCount.toLocaleString()} triangles (high poly; Studio recommends <= ${STUDIO_MESH_WARN_TRIANGLES.toLocaleString()}).`,
    });
  }
  if (
    sx > STUDIO_BASEPART_MAX_SIZE ||
    sy > STUDIO_BASEPART_MAX_SIZE ||
    sz > STUDIO_BASEPART_MAX_SIZE
  ) {
    warnings.push({
      code: 'BOUNDS_EXCEED_MAX_SIZE',
      severity: 'warning',
      message: `Mesh dimensions (${sx.toFixed(2)} x ${sy.toFixed(2)} x ${sz.toFixed(2)} studs) exceed Roblox BasePart maximum (${STUDIO_BASEPART_MAX_SIZE} studs).`,
    });
  }

  const out: ImportedMeshData = {
    name,
    vertices: trimmedVerts,
    normals: trimmedNorms,
    vertexCount,
    triangleCount,
    bounds: { sx, sy, sz },
    origin: { x: cx, y: cy, z: cz },
    min: opts.WorldOrigin
      ? { x: minX, y: minY, z: minZ }
      : { x: minX - cx, y: minY - cy, z: minZ - cz },
    max: opts.WorldOrigin
      ? { x: maxX, y: maxY, z: maxZ }
      : { x: maxX - cx, y: maxY - cy, z: maxZ - cz },
    format: extras?.format,
    meshVersion: extras?.meshVersion,
    materials: extras?.materials,
    submeshes: extras?.submeshes,
    rig: enrichedRig,
    cage: extras?.cage,
    facs: enrichedFacs,
    warnings,
    errors,
    importOptions: opts,
  };
  if (trimmedUvs) out.uvs = trimmedUvs;
  if (trimmedColors) out.colors = trimmedColors;
  return out;
}

function resolveObjIndex(raw: string | undefined, length: number): number {
  if (!raw || !/^[+-]?\d+$/.test(raw)) return -1;
  const idx = Number.parseInt(raw, 10);
  if (!Number.isSafeInteger(idx) || idx === 0) return -1;
  return idx > 0 ? idx - 1 : length + idx;
}

function parseFiniteFloat(raw: string | undefined, fallback = 0): number {
  if (!raw) return fallback;
  const v = Number(raw);
  return Number.isFinite(v) ? v : fallback;
}

export function parseObjMesh(
  text: string,
  name = 'ImportedMesh',
  options?: MeshImportOptions,
): ImportedMeshData {
  const opts = normalizeMeshImportOptions(options);
  const positions: number[] = [];
  const rawVertColors: number[] = [];
  const rawNormals: number[] = [];
  const rawUvs: number[] = [];
  const outVerts: number[] = [];
  const outNorms: number[] = [];
  const outUvs: number[] = [];
  const outColors: number[] = [];
  const warnings: MeshImportDiagnostic[] = [];
  const submeshes: ImportedSubmeshRange[] = [];
  const materialNames = new Set<string>();

  let hasAnyUv = false;
  let hasAnyColor = false;
  let activeName = name;
  let currentGroupName = name;
  let currentMaterial: string | undefined;
  let submeshStartVertex = 0;
  let truncated = false;

  const flushSubmesh = () => {
    const currentVertexCount = outVerts.length / 3;
    const count = currentVertexCount - submeshStartVertex;
    if (count > 0) {
      submeshes.push({
        name: currentGroupName || activeName,
        materialName: currentMaterial,
        firstVertex: submeshStartVertex,
        vertexCount: count,
      });
      submeshStartVertex = currentVertexCount;
    }
  };

  const rawLines = text.split(/\r?\n/);
  const lines: string[] = [];
  for (let i = 0; i < rawLines.length; i++) {
    let line = rawLines[i];
    while (line.endsWith('\\') && i + 1 < rawLines.length) {
      line = line.slice(0, -1) + ' ' + rawLines[++i];
    }
    lines.push(line);
  }

  for (let i = 0; i < lines.length; i++) {
    let line = lines[i];
    const hashIdx = line.indexOf('#');
    if (hashIdx >= 0) line = line.slice(0, hashIdx);
    const trimmed = line.trim();
    if (!trimmed) continue;

    const parts = trimmed.split(/\s+/);
    const tag = parts[0];

    if (tag === 'o' || tag === 'g') {
      const label = trimmed.slice(tag.length).trim();
      if (label) {
        flushSubmesh();
        currentGroupName = label;
        if (tag === 'o' && name === 'ImportedMesh' && activeName === 'ImportedMesh') {
          activeName = label;
        }
      }
    } else if (tag === 'usemtl' && parts.length >= 2) {
      const matName = trimmed.slice(6).trim();
      if (matName) {
        flushSubmesh();
        currentMaterial = matName;
        materialNames.add(matName);
      }
    } else if (tag === 'v' && parts.length >= 4) {
      if (positions.length / 3 >= STUDIO_MESH_HARD_MAX_VERTICES) {
        if (!truncated) {
          truncated = true;
          warnings.push({
            code: 'OOM_GUARD_TRUNCATED',
            severity: 'warning',
            message: `OBJ vertex count exceeded safety limit (${STUDIO_MESH_HARD_MAX_VERTICES.toLocaleString()}); remaining data skipped.`,
          });
        }
        continue;
      }
      positions.push(
        parseFiniteFloat(parts[1], 0),
        parseFiniteFloat(parts[2], 0),
        parseFiniteFloat(parts[3], 0),
      );
      if (parts.length >= 7) {
        hasAnyColor = true;
        rawVertColors.push(
          Math.max(0, Math.min(1, parseFiniteFloat(parts[4], 1))),
          Math.max(0, Math.min(1, parseFiniteFloat(parts[5], 1))),
          Math.max(0, Math.min(1, parseFiniteFloat(parts[6], 1))),
          parts.length >= 8 ? Math.max(0, Math.min(1, parseFiniteFloat(parts[7], 1))) : 1,
        );
      } else {
        rawVertColors.push(1, 1, 1, 1);
      }
    } else if (tag === 'vt' && parts.length >= 3) {
      if (rawUvs.length / 2 < STUDIO_MESH_HARD_MAX_VERTICES) {
        rawUvs.push(parseFiniteFloat(parts[1], 0), parseFiniteFloat(parts[2], 0));
      }
    } else if (tag === 'vn' && parts.length >= 4) {
      if (rawNormals.length / 3 < STUDIO_MESH_HARD_MAX_VERTICES) {
        rawNormals.push(
          parseFiniteFloat(parts[1], 0),
          parseFiniteFloat(parts[2], 0),
          parseFiniteFloat(parts[3], 0),
        );
      }
    } else if (tag === 'f' && parts.length >= 4) {
      const posCount = positions.length / 3;
      const uvCount = rawUvs.length / 2;
      const normCount = rawNormals.length / 3;
      const faceVerts: number[] = [];
      const faceUvs: number[] = [];
      const faceNorms: number[] = [];

      for (let j = 1; j < parts.length; j++) {
        const segs = parts[j].split('/');
        const vi = resolveObjIndex(segs[0], posCount);
        const ti = segs.length >= 2 && segs[1] ? resolveObjIndex(segs[1], uvCount) : -1;
        const ni = segs.length >= 3 && segs[2] ? resolveObjIndex(segs[2], normCount) : -1;
        if (vi >= 0 && vi < posCount) {
          faceVerts.push(vi);
          faceUvs.push(ti >= 0 && ti < uvCount ? ti : -1);
          faceNorms.push(ni >= 0 && ni < normCount ? ni : -1);
        }
      }

      if (faceVerts.length < 3) continue;

      for (let j = 1; j < faceVerts.length - 1; j++) {
        if (outVerts.length / 9 >= opts.MaxTriangles) {
          if (!truncated) {
            truncated = true;
            warnings.push({
              code: 'OOM_GUARD_TRUNCATED',
              severity: 'warning',
              message: `OBJ triangle count exceeded cap (${opts.MaxTriangles.toLocaleString()}); remaining faces skipped.`,
            });
          }
          break;
        }

        const i0 = faceVerts[0];
        const i1 = faceVerts[j];
        const i2 = faceVerts[j + 1];

        const ax = positions[i0 * 3];
        const ay = positions[i0 * 3 + 1];
        const az = positions[i0 * 3 + 2];
        const bx = positions[i1 * 3];
        const by = positions[i1 * 3 + 1];
        const bz = positions[i1 * 3 + 2];
        const cx = positions[i2 * 3];
        const cy = positions[i2 * 3 + 1];
        const cz = positions[i2 * 3 + 2];

        outVerts.push(ax, ay, az, bx, by, bz, cx, cy, cz);
        if (hasAnyColor) {
          outColors.push(
            rawVertColors[i0 * 4] ?? 1, rawVertColors[i0 * 4 + 1] ?? 1, rawVertColors[i0 * 4 + 2] ?? 1, rawVertColors[i0 * 4 + 3] ?? 1,
            rawVertColors[i1 * 4] ?? 1, rawVertColors[i1 * 4 + 1] ?? 1, rawVertColors[i1 * 4 + 2] ?? 1, rawVertColors[i1 * 4 + 3] ?? 1,
            rawVertColors[i2 * 4] ?? 1, rawVertColors[i2 * 4 + 1] ?? 1, rawVertColors[i2 * 4 + 2] ?? 1, rawVertColors[i2 * 4 + 3] ?? 1,
          );
        }

        const t0 = faceUvs[0];
        const t1 = faceUvs[j];
        const t2 = faceUvs[j + 1];
        if (t0 >= 0 || t1 >= 0 || t2 >= 0) hasAnyUv = true;
        outUvs.push(
          t0 >= 0 ? rawUvs[t0 * 2] : 0,
          t0 >= 0 ? rawUvs[t0 * 2 + 1] : 0,
          t1 >= 0 ? rawUvs[t1 * 2] : 0,
          t1 >= 0 ? rawUvs[t1 * 2 + 1] : 0,
          t2 >= 0 ? rawUvs[t2 * 2] : 0,
          t2 >= 0 ? rawUvs[t2 * 2 + 1] : 0,
        );

        const n0 = faceNorms[0];
        const n1 = faceNorms[j];
        const n2 = faceNorms[j + 1];

        if (n0 >= 0 && n1 >= 0 && n2 >= 0) {
          const ns = [n0, n1, n2];
          for (let k = 0; k < 3; k++) {
            const ni = ns[k] * 3;
            let nx = rawNormals[ni];
            let ny = rawNormals[ni + 1];
            let nz = rawNormals[ni + 2];
            const len = Math.hypot(nx, ny, nz);
            if (Number.isFinite(len) && len > 1e-8) {
              nx /= len;
              ny /= len;
              nz /= len;
            } else {
              nx = 0;
              ny = 1;
              nz = 0;
            }
            outNorms.push(nx, ny, nz);
          }
        } else {
          const e1x = bx - ax;
          const e1y = by - ay;
          const e1z = bz - az;
          const e2x = cx - ax;
          const e2y = cy - ay;
          const e2z = cz - az;
          let nx = e1y * e2z - e1z * e2y;
          let ny = e1z * e2x - e1x * e2z;
          let nz = e1x * e2y - e1y * e2x;
          const len = Math.hypot(nx, ny, nz);
          if (Number.isFinite(len) && len > 1e-8) {
            nx /= len;
            ny /= len;
            nz /= len;
          } else {
            nx = 0;
            ny = 1;
            nz = 0;
          }
          outNorms.push(nx, ny, nz, nx, ny, nz, nx, ny, nz);
        }
      }
    }
  }

  flushSubmesh();
  const materials: ImportedMaterialInfo[] | undefined =
    materialNames.size > 0
      ? Array.from(materialNames).map((matName) => ({ name: matName }))
      : undefined;

  return finalizeMesh(activeName, new Float32Array(outVerts), new Float32Array(outNorms), {
    uvs: hasAnyUv ? new Float32Array(outUvs) : undefined,
    colors: hasAnyColor ? new Float32Array(outColors) : undefined,
    format: 'obj',
    materials,
    submeshes: submeshes.length > 0 ? submeshes : undefined,
    warnings,
    options: opts,
  });
}

/**
 * Parses a Wavefront .mtl material library into ImportedMaterialInfo entries
 * (Kd base color, d/Tr alpha, Pr/Ns roughness, Pm metallic, map_Kd/map_Bump/map_Pr).
 */
export function parseMtlLibrary(text: string): ImportedMaterialInfo[] {
  const out: ImportedMaterialInfo[] = [];
  let cur: ImportedMaterialInfo | null = null;
  const lines = text.split(/\r?\n/);

  for (let i = 0; i < lines.length; i++) {
    let line = lines[i];
    const hashIdx = line.indexOf('#');
    if (hashIdx >= 0) line = line.slice(0, hashIdx);
    const trimmed = line.trim();
    if (!trimmed) continue;

    const parts = trimmed.split(/\s+/);
    const tag = parts[0];
    if (tag === 'newmtl' && parts.length >= 2) {
      cur = { name: trimmed.slice(6).trim(), baseColor: [1, 1, 1, 1] };
      out.push(cur);
    } else if (!cur) {
      continue;
    } else if (tag === 'Kd' && parts.length >= 4) {
      const a = cur.baseColor ? cur.baseColor[3] : 1;
      cur.baseColor = [
        Math.max(0, Math.min(1, parseFiniteFloat(parts[1], 1))),
        Math.max(0, Math.min(1, parseFiniteFloat(parts[2], 1))),
        Math.max(0, Math.min(1, parseFiniteFloat(parts[3], 1))),
        a,
      ];
    } else if (tag === 'd' && parts.length >= 2) {
      const alpha = Math.max(0, Math.min(1, parseFiniteFloat(parts[1], 1)));
      const bc = cur.baseColor ?? [1, 1, 1, 1];
      cur.baseColor = [bc[0], bc[1], bc[2], alpha];
    } else if (tag === 'Tr' && parts.length >= 2) {
      const alpha = Math.max(0, Math.min(1, 1 - parseFiniteFloat(parts[1], 0)));
      const bc = cur.baseColor ?? [1, 1, 1, 1];
      cur.baseColor = [bc[0], bc[1], bc[2], alpha];
    } else if (tag === 'Pm' && parts.length >= 2) {
      cur.metallic = Math.max(0, Math.min(1, parseFiniteFloat(parts[1], 0)));
    } else if (tag === 'Pr' && parts.length >= 2) {
      cur.roughness = Math.max(0, Math.min(1, parseFiniteFloat(parts[1], 0.5)));
    } else if (tag === 'Ns' && parts.length >= 2 && cur.roughness === undefined) {
      // Convert Phong shininess [0..1000] to approximate PBR roughness [1..0]
      const ns = Math.max(0, Math.min(1000, parseFiniteFloat(parts[1], 0)));
      cur.roughness = Math.max(0.04, Math.min(1, Math.sqrt(2 / (ns + 2))));
    } else if (tag === 'map_Kd' && parts.length >= 2) {
      cur.diffuseTexture = parts[parts.length - 1];
    } else if ((tag === 'map_Bump' || tag === 'bump' || tag === 'norm') && parts.length >= 2) {
      cur.normalTexture = parts[parts.length - 1];
    } else if ((tag === 'map_Pr' || tag === 'map_Pm') && parts.length >= 2) {
      cur.metallicRoughnessTexture = parts[parts.length - 1];
    }
  }

  return out;
}

/**
 * Merges parsed .mtl definitions onto an OBJ ImportedMeshData's materials list.
 */
export function applyMtlToMesh(
  mesh: ImportedMeshData,
  mtlMaterials: ImportedMaterialInfo[],
): ImportedMeshData {
  if (mtlMaterials.length === 0) return mesh;
  const byName = new Map<string, ImportedMaterialInfo>();
  for (const m of mtlMaterials) byName.set(m.name, m);

  const existing = mesh.materials ?? [];
  const merged: ImportedMaterialInfo[] =
    existing.length > 0
      ? existing.map((m) => byName.get(m.name) ?? m)
      : [...mtlMaterials];

  return { ...mesh, materials: merged };
}

/**
 * Combines multiple ImportedMeshData objects into a single merged mesh with
 * submesh ranges and OOM triangle cap enforcement.
 */
export function mergeMeshes(
  meshes: ImportedMeshData[],
  name = 'MergedMesh',
  options?: MeshImportOptions,
): ImportedMeshData {
  const opts = normalizeMeshImportOptions(options);
  let totalVerts = 0;
  let anyUv = false;
  let anyCol = false;

  for (const m of meshes) {
    if (m.vertexCount <= 0) continue;
    totalVerts += m.vertexCount;
    if (m.uvs && m.uvs.length >= m.vertexCount * 2) anyUv = true;
    if (m.colors && m.colors.length >= m.vertexCount * 4) anyCol = true;
  }

  const maxVerts = Math.min(totalVerts, opts.MaxTriangles * 3, STUDIO_MESH_HARD_MAX_VERTICES);
  const outVerts = new Float32Array(maxVerts * 3);
  const outNorms = new Float32Array(maxVerts * 3);
  const outUvs = anyUv ? new Float32Array(maxVerts * 2) : undefined;
  const outCols = anyCol ? new Float32Array(maxVerts * 4) : undefined;
  const submeshes: ImportedSubmeshRange[] = [];
  const materials: ImportedMaterialInfo[] = [];
  const matSeen = new Set<string>();
  const warnings: MeshImportDiagnostic[] = [];

  let cursor = 0;
  for (let i = 0; i < meshes.length; i++) {
    const m = meshes[i];
    if (m.vertexCount <= 0) continue;
    const avail = maxVerts - cursor;
    const copyVerts = Math.floor(Math.min(m.vertexCount, avail) / 3) * 3;
    if (copyVerts <= 0) {
      warnings.push({
        code: 'OOM_GUARD_TRUNCATED',
        severity: 'warning',
        message: `Merged mesh exceeded triangle cap (${opts.MaxTriangles.toLocaleString()}); remaining meshes skipped.`,
      });
      break;
    }

    outVerts.set(m.vertices.subarray(0, copyVerts * 3), cursor * 3);
    outNorms.set(m.normals.subarray(0, copyVerts * 3), cursor * 3);

    if (outUvs) {
      if (m.uvs && m.uvs.length >= copyVerts * 2) {
        outUvs.set(m.uvs.subarray(0, copyVerts * 2), cursor * 2);
      }
    }
    if (outCols) {
      if (m.colors && m.colors.length >= copyVerts * 4) {
        outCols.set(m.colors.subarray(0, copyVerts * 4), cursor * 4);
      } else {
        outCols.fill(1, cursor * 4, (cursor + copyVerts) * 4);
      }
    }

    submeshes.push({
      name: m.name || `Mesh_${i}`,
      materialName: m.materials?.[0]?.name,
      firstVertex: cursor,
      vertexCount: copyVerts,
    });
    for (const mat of m.materials ?? []) {
      if (!matSeen.has(mat.name)) {
        matSeen.add(mat.name);
        materials.push(mat);
      }
    }
    cursor += copyVerts;
  }

  return finalizeMesh(
    name,
    outVerts.subarray(0, cursor * 3),
    outNorms.subarray(0, cursor * 3),
    {
      uvs: outUvs ? outUvs.subarray(0, cursor * 2) : undefined,
      colors: outCols ? outCols.subarray(0, cursor * 4) : undefined,
      format: meshes[0]?.format ?? 'unknown',
      materials: materials.length > 0 ? materials : undefined,
      submeshes: submeshes.length > 0 ? submeshes : undefined,
      warnings,
      options: opts,
    },
  );
}

// ---------------------------------------------------------------------------
// glTF 2.0 & GLB Parser
// ---------------------------------------------------------------------------

interface GltfBuffer {
  uri?: string;
  byteLength: number;
}

interface GltfBufferView {
  buffer?: number;
  byteOffset?: number;
  byteLength: number;
  byteStride?: number;
}

interface GltfAccessorSparse {
  count: number;
  indices: {
    bufferView: number;
    byteOffset?: number;
    componentType: number;
  };
  values: {
    bufferView: number;
    byteOffset?: number;
  };
}

interface GltfAccessor {
  bufferView?: number;
  byteOffset?: number;
  componentType: number;
  count: number;
  type: string;
  normalized?: boolean;
  sparse?: GltfAccessorSparse;
}

interface GltfPrimitive {
  attributes?: Record<string, number>;
  indices?: number;
  material?: number;
  mode?: number;
  targets?: Array<Record<string, number>>;
}

interface GltfMesh {
  name?: string;
  primitives?: GltfPrimitive[];
  extras?: { targetNames?: string[] };
}

interface GltfNode {
  name?: string;
  mesh?: number;
  skin?: number;
  children?: number[];
  matrix?: number[];
  translation?: number[];
  rotation?: number[];
  scale?: number[];
}

interface GltfScene {
  name?: string;
  nodes?: number[];
}

interface GltfSkin {
  name?: string;
  joints?: number[];
}

interface GltfTextureInfo {
  index: number;
  texCoord?: number;
}

interface GltfTexture {
  source?: number;
  sampler?: number;
}

interface GltfImage {
  uri?: string;
  name?: string;
  mimeType?: string;
}

interface GltfMaterial {
  name?: string;
  doubleSided?: boolean;
  normalTexture?: GltfTextureInfo;
  pbrMetallicRoughness?: {
    baseColorFactor?: number[];
    metallicFactor?: number;
    roughnessFactor?: number;
    baseColorTexture?: GltfTextureInfo;
    metallicRoughnessTexture?: GltfTextureInfo;
  };
}

interface GltfJson {
  asset?: { version?: string };
  buffers?: GltfBuffer[];
  accessors?: GltfAccessor[];
  bufferViews?: GltfBufferView[];
  meshes?: GltfMesh[];
  nodes?: GltfNode[];
  scenes?: GltfScene[];
  scene?: number;
  skins?: GltfSkin[];
  materials?: GltfMaterial[];
  textures?: GltfTexture[];
  images?: GltfImage[];
}

const GLB_MAGIC = 0x46546c67;
const GLB_CHUNK_JSON = 0x4e4f534a;
const GLB_CHUNK_BIN = 0x004e4942;

type Mat4 = Float64Array;

function mat4Identity(): Mat4 {
  const m = new Float64Array(16);
  m[0] = 1;
  m[5] = 1;
  m[10] = 1;
  m[15] = 1;
  return m;
}

function mat4Multiply(a: Mat4, b: Mat4): Mat4 {
  const out = new Float64Array(16);
  for (let col = 0; col < 4; col++) {
    const b0 = b[col * 4];
    const b1 = b[col * 4 + 1];
    const b2 = b[col * 4 + 2];
    const b3 = b[col * 4 + 3];
    out[col * 4] = a[0] * b0 + a[4] * b1 + a[8] * b2 + a[12] * b3;
    out[col * 4 + 1] = a[1] * b0 + a[5] * b1 + a[9] * b2 + a[13] * b3;
    out[col * 4 + 2] = a[2] * b0 + a[6] * b1 + a[10] * b2 + a[14] * b3;
    out[col * 4 + 3] = a[3] * b0 + a[7] * b1 + a[11] * b2 + a[15] * b3;
  }
  return out;
}

function mat4FromNode(node: GltfNode): Mat4 {
  if (Array.isArray(node.matrix) && node.matrix.length === 16) {
    const m = new Float64Array(16);
    for (let i = 0; i < 16; i++) {
      m[i] = sanitizeFinite(node.matrix[i], i % 5 === 0 ? 1 : 0);
    }
    return m;
  }
  const tx = sanitizeFinite(node.translation?.[0] ?? 0, 0);
  const ty = sanitizeFinite(node.translation?.[1] ?? 0, 0);
  const tz = sanitizeFinite(node.translation?.[2] ?? 0, 0);

  let qx = sanitizeFinite(node.rotation?.[0] ?? 0, 0);
  let qy = sanitizeFinite(node.rotation?.[1] ?? 0, 0);
  let qz = sanitizeFinite(node.rotation?.[2] ?? 0, 0);
  let qw = sanitizeFinite(node.rotation?.[3] ?? 1, 1);
  const qLen = Math.hypot(qx, qy, qz, qw);
  if (qLen > 1e-8) {
    qx /= qLen;
    qy /= qLen;
    qz /= qLen;
    qw /= qLen;
  } else {
    qx = 0;
    qy = 0;
    qz = 0;
    qw = 1;
  }

  const sx = sanitizeFinite(node.scale?.[0] ?? 1, 1);
  const sy = sanitizeFinite(node.scale?.[1] ?? 1, 1);
  const sz = sanitizeFinite(node.scale?.[2] ?? 1, 1);

  const x2 = qx + qx;
  const y2 = qy + qy;
  const z2 = qz + qz;
  const xx = qx * x2;
  const xy = qx * y2;
  const xz = qx * z2;
  const yy = qy * y2;
  const yz = qy * z2;
  const zz = qz * z2;
  const wx = qw * x2;
  const wy = qw * y2;
  const wz = qw * z2;

  const m = new Float64Array(16);
  m[0] = (1 - (yy + zz)) * sx;
  m[1] = (xy + wz) * sx;
  m[2] = (xz - wy) * sx;
  m[3] = 0;
  m[4] = (xy - wz) * sy;
  m[5] = (1 - (xx + zz)) * sy;
  m[6] = (yz + wx) * sy;
  m[7] = 0;
  m[8] = (xz + wy) * sz;
  m[9] = (yz - wx) * sz;
  m[10] = (1 - (xx + yy)) * sz;
  m[11] = 0;
  m[12] = tx;
  m[13] = ty;
  m[14] = tz;
  m[15] = 1;
  return m;
}

function mat4Upper3x3Det(m: Mat4): number {
  return (
    m[0] * (m[5] * m[10] - m[9] * m[6]) -
    m[4] * (m[1] * m[10] - m[9] * m[2]) +
    m[8] * (m[1] * m[6] - m[5] * m[2])
  );
}

function mat3NormalMatrix(m: Mat4): Float64Array {
  const a00 = m[0], a01 = m[4], a02 = m[8];
  const a10 = m[1], a11 = m[5], a12 = m[9];
  const a20 = m[2], a21 = m[6], a22 = m[10];
  const c00 = a11 * a22 - a12 * a21;
  const c01 = -(a10 * a22 - a12 * a20);
  const c02 = a10 * a21 - a11 * a20;
  const c10 = -(a01 * a22 - a02 * a21);
  const c11 = a00 * a22 - a02 * a20;
  const c12 = -(a00 * a21 - a01 * a20);
  const c20 = a01 * a12 - a02 * a11;
  const c21 = -(a00 * a12 - a02 * a10);
  const c22 = a00 * a11 - a01 * a10;
  const det = a00 * c00 + a01 * c01 + a02 * c02;
  const out = new Float64Array(9);
  if (!Number.isFinite(det) || Math.abs(det) < 1e-12) {
    out[0] = 1;
    out[4] = 1;
    out[8] = 1;
    return out;
  }
  const inv = 1 / det;
  out[0] = c00 * inv;
  out[1] = c01 * inv;
  out[2] = c02 * inv;
  out[3] = c10 * inv;
  out[4] = c11 * inv;
  out[5] = c12 * inv;
  out[6] = c20 * inv;
  out[7] = c21 * inv;
  out[8] = c22 * inv;
  return out;
}

function validateGltfSlice(
  buf: Uint8Array,
  bv: GltfBufferView,
  accessor: GltfAccessor,
  elementBytes: number,
  maxElements: number,
): { view: DataView; start: number; stride: number } {
  if (!Number.isInteger(accessor.count) || accessor.count < 0 || accessor.count > maxElements) {
    throw new Error(`GLB/glTF accessor count out of safe bounds: ${accessor.count}`);
  }
  const bvOffset = bv.byteOffset ?? 0;
  const bvLength = bv.byteLength ?? 0;
  const accOffset = accessor.byteOffset ?? 0;
  if (
    !Number.isInteger(bvOffset) ||
    bvOffset < 0 ||
    !Number.isInteger(bvLength) ||
    bvLength < 0 ||
    !Number.isInteger(accOffset) ||
    accOffset < 0
  ) {
    throw new Error('GLB/glTF negative or invalid bufferView/accessor byte offset');
  }
  if (bvOffset + bvLength > buf.byteLength) {
    throw new Error('GLB/glTF bufferView exceeds buffer bounds');
  }
  const stride = bv.byteStride && bv.byteStride >= elementBytes ? bv.byteStride : elementBytes;
  if (!Number.isInteger(stride) || stride < elementBytes) {
    throw new Error(`GLB/glTF invalid byteStride: ${stride}`);
  }
  if (accessor.count > 0) {
    const lastEnd = accOffset + (accessor.count - 1) * stride + elementBytes;
    if (lastEnd > bvLength || bvOffset + lastEnd > buf.byteLength) {
      throw new Error('GLB/glTF accessor exceeds bufferView bounds');
    }
  }
  const view = new DataView(buf.buffer, buf.byteOffset, buf.byteLength);
  return { view, start: bvOffset + accOffset, stride };
}

function readGltfBuffer(buffers: Uint8Array[], bv: GltfBufferView): Uint8Array {
  const bufIdx = bv.buffer ?? 0;
  const buf = buffers[bufIdx];
  if (!buf) {
    throw new Error(`GLB/glTF buffer ${bufIdx} not found`);
  }
  return buf;
}

function applyGltfSparseVec3(
  json: GltfJson,
  buffers: Uint8Array[],
  accessor: GltfAccessor,
  out: Float32Array,
): void {
  const sp = accessor.sparse;
  if (!sp || !Number.isInteger(sp.count) || sp.count <= 0) return;
  if (sp.count > accessor.count || sp.count > STUDIO_MESH_HARD_MAX_VERTICES) {
    throw new Error(`GLB/glTF sparse accessor count out of safe bounds: ${sp.count}`);
  }
  const idxBv = json.bufferViews?.[sp.indices.bufferView];
  const valBv = json.bufferViews?.[sp.values.bufferView];
  if (!idxBv || !valBv) {
    throw new Error('GLB/glTF sparse accessor bufferView not found');
  }
  const idxComp = sp.indices.componentType;
  const idxBytes = idxComp === 5121 ? 1 : idxComp === 5123 ? 2 : idxComp === 5125 ? 4 : 0;
  if (idxBytes === 0) {
    throw new Error(`Unsupported GLB/glTF sparse index componentType: ${idxComp}`);
  }
  const idxBuf = readGltfBuffer(buffers, idxBv);
  const valBuf = readGltfBuffer(buffers, valBv);
  const idxSlice = validateGltfSlice(
    idxBuf,
    idxBv,
    { componentType: idxComp, count: sp.count, type: 'SCALAR', byteOffset: sp.indices.byteOffset },
    idxBytes,
    STUDIO_MESH_HARD_MAX_VERTICES,
  );
  const valSlice = validateGltfSlice(
    valBuf,
    valBv,
    { componentType: 5126, count: sp.count, type: 'VEC3', byteOffset: sp.values.byteOffset },
    12,
    STUDIO_MESH_HARD_MAX_VERTICES,
  );
  for (let i = 0; i < sp.count; i++) {
    const iOff = idxSlice.start + i * idxSlice.stride;
    const targetIdx =
      idxComp === 5121
        ? idxSlice.view.getUint8(iOff)
        : idxComp === 5123
          ? idxSlice.view.getUint16(iOff, true)
          : idxSlice.view.getUint32(iOff, true);
    if (targetIdx >= accessor.count) continue;
    const vOff = valSlice.start + i * valSlice.stride;
    out[targetIdx * 3] = valSlice.view.getFloat32(vOff, true);
    out[targetIdx * 3 + 1] = valSlice.view.getFloat32(vOff + 4, true);
    out[targetIdx * 3 + 2] = valSlice.view.getFloat32(vOff + 8, true);
  }
}

function readAccessorVec3(
  json: GltfJson,
  buffers: Uint8Array[],
  accessorIndex: number,
): Float32Array {
  const accessor = json.accessors?.[accessorIndex];
  if (!accessor) {
    throw new Error('GLB/glTF accessor not found');
  }
  if (accessor.type !== 'VEC3') {
    throw new Error(`GLB/glTF expected VEC3 accessor, got ${accessor.type}`);
  }
  const comp = accessor.componentType;
  const compBytes =
    comp === 5126 ? 4 : comp === 5122 || comp === 5123 ? 2 : comp === 5120 || comp === 5121 ? 1 : 0;
  if (compBytes === 0) {
    throw new Error(`GLB/glTF unsupported VEC3 componentType: ${comp}`);
  }
  if (accessor.bufferView === undefined) {
    if (!Number.isInteger(accessor.count) || accessor.count < 0 || accessor.count > STUDIO_MESH_HARD_MAX_VERTICES) {
      throw new Error(`GLB/glTF accessor count out of safe bounds: ${accessor.count}`);
    }
    const zeroed = new Float32Array(accessor.count * 3);
    if (accessor.sparse) applyGltfSparseVec3(json, buffers, accessor, zeroed);
    return zeroed;
  }
  const bv = json.bufferViews?.[accessor.bufferView];
  if (!bv) {
    throw new Error('GLB/glTF bufferView not found');
  }
  const buf = readGltfBuffer(buffers, bv);
  const { view, start, stride } = validateGltfSlice(
    buf,
    bv,
    accessor,
    compBytes * 3,
    STUDIO_MESH_HARD_MAX_VERTICES,
  );
  const out = new Float32Array(accessor.count * 3);
  const norm = Boolean(accessor.normalized);
  for (let i = 0; i < accessor.count; i++) {
    const off = start + i * stride;
    for (let c = 0; c < 3; c++) {
      let val: number;
      if (comp === 5126) {
        val = view.getFloat32(off + c * 4, true);
      } else if (comp === 5120) {
        const raw = view.getInt8(off + c);
        val = norm ? Math.max(-1, raw / 127) : raw;
      } else if (comp === 5121) {
        const raw = view.getUint8(off + c);
        val = norm ? raw / 255 : raw;
      } else if (comp === 5122) {
        const raw = view.getInt16(off + c * 2, true);
        val = norm ? Math.max(-1, raw / 32767) : raw;
      } else {
        const raw = view.getUint16(off + c * 2, true);
        val = norm ? raw / 65535 : raw;
      }
      out[i * 3 + c] = val;
    }
  }
  if (accessor.sparse) applyGltfSparseVec3(json, buffers, accessor, out);
  return out;
}

function readAccessorVec2(
  json: GltfJson,
  buffers: Uint8Array[],
  accessorIndex: number,
): Float32Array | null {
  const accessor = json.accessors?.[accessorIndex];
  if (!accessor || accessor.type !== 'VEC2') return null;
  if (accessor.bufferView === undefined) {
    if (!Number.isInteger(accessor.count) || accessor.count < 0 || accessor.count > STUDIO_MESH_HARD_MAX_VERTICES) {
      return null;
    }
    return new Float32Array(accessor.count * 2);
  }
  const bv = json.bufferViews?.[accessor.bufferView];
  if (!bv) return null;
  const buf = readGltfBuffer(buffers, bv);
  const comp = accessor.componentType;
  const compBytes = comp === 5126 ? 4 : comp === 5123 ? 2 : comp === 5121 ? 1 : 0;
  if (compBytes === 0) return null;
  const { view, start, stride } = validateGltfSlice(
    buf,
    bv,
    accessor,
    compBytes * 2,
    STUDIO_MESH_HARD_MAX_VERTICES,
  );
  const out = new Float32Array(accessor.count * 2);
  for (let i = 0; i < accessor.count; i++) {
    const off = start + i * stride;
    if (comp === 5126) {
      out[i * 2] = view.getFloat32(off, true);
      out[i * 2 + 1] = view.getFloat32(off + 4, true);
    } else if (comp === 5123) {
      out[i * 2] = view.getUint16(off, true) / 65535;
      out[i * 2 + 1] = view.getUint16(off + 2, true) / 65535;
    } else {
      out[i * 2] = view.getUint8(off) / 255;
      out[i * 2 + 1] = view.getUint8(off + 1) / 255;
    }
  }
  return out;
}

function readAccessorColor(
  json: GltfJson,
  buffers: Uint8Array[],
  accessorIndex: number,
): Float32Array | null {
  const accessor = json.accessors?.[accessorIndex];
  if (!accessor || (accessor.type !== 'VEC3' && accessor.type !== 'VEC4')) return null;
  if (accessor.bufferView === undefined) return null;
  const bv = json.bufferViews?.[accessor.bufferView];
  if (!bv) return null;
  const buf = readGltfBuffer(buffers, bv);
  const channels = accessor.type === 'VEC4' ? 4 : 3;
  const comp = accessor.componentType;
  const compBytes = comp === 5126 ? 4 : comp === 5123 ? 2 : comp === 5121 ? 1 : 0;
  if (compBytes === 0) return null;
  const { view, start, stride } = validateGltfSlice(
    buf,
    bv,
    accessor,
    compBytes * channels,
    STUDIO_MESH_HARD_MAX_VERTICES,
  );
  const out = new Float32Array(accessor.count * 4);
  for (let i = 0; i < accessor.count; i++) {
    const off = start + i * stride;
    for (let c = 0; c < channels; c++) {
      let val = 1;
      if (comp === 5126) val = view.getFloat32(off + c * 4, true);
      else if (comp === 5123) val = view.getUint16(off + c * 2, true) / 65535;
      else val = view.getUint8(off + c) / 255;
      out[i * 4 + c] = sanitizeFinite(val, 1);
    }
    if (channels === 3) out[i * 4 + 3] = 1;
  }
  return out;
}

function readAccessorIndices(
  json: GltfJson,
  buffers: Uint8Array[],
  accessorIndex: number,
): Uint32Array {
  const accessor = json.accessors?.[accessorIndex];
  if (!accessor || accessor.bufferView === undefined) {
    throw new Error('GLB/glTF index accessor missing bufferView');
  }
  const bv = json.bufferViews?.[accessor.bufferView];
  if (!bv) {
    throw new Error('GLB/glTF index bufferView not found');
  }
  const buf = readGltfBuffer(buffers, bv);
  const compType = accessor.componentType;
  const elemBytes = compType === 5121 ? 1 : compType === 5123 ? 2 : compType === 5125 ? 4 : 0;
  if (elemBytes === 0) {
    throw new Error(`Unsupported GLB/glTF index componentType: ${compType}`);
  }
  const maxIndices = STUDIO_MESH_HARD_MAX_TRIANGLES * 3;
  const { view, start, stride } = validateGltfSlice(buf, bv, accessor, elemBytes, maxIndices);
  const out = new Uint32Array(accessor.count);
  if (compType === 5121) {
    for (let i = 0; i < accessor.count; i++) {
      out[i] = view.getUint8(start + i * stride);
    }
  } else if (compType === 5123) {
    for (let i = 0; i < accessor.count; i++) {
      out[i] = view.getUint16(start + i * stride, true);
    }
  } else {
    for (let i = 0; i < accessor.count; i++) {
      out[i] = view.getUint32(start + i * stride, true);
    }
  }
  return out;
}

function decodeBase64Bytes(b64: string): Uint8Array {
  const clean = b64.replace(/\s+/g, '');
  if (typeof Buffer !== 'undefined') {
    const buf = Buffer.from(clean, 'base64');
    return new Uint8Array(buf.buffer, buf.byteOffset, buf.byteLength);
  }
  const bin = atob(clean);
  const out = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
  return out;
}

function parseGltfSceneInternal(
  json: GltfJson,
  buffers: Uint8Array[],
  name: string,
  format: 'glb' | 'gltf',
  options?: MeshImportOptions,
): ImportedMeshData {
  const opts = normalizeMeshImportOptions(options);
  const meshes = json.meshes ?? [];
  const nodes = json.nodes ?? [];
  const warnings: MeshImportDiagnostic[] = [];

  interface MeshInstance {
    meshIndex: number;
    nodeName?: string;
    worldMatrix: Mat4;
  }

  const instances: MeshInstance[] = [];
  const visited = new Set<number>();

  const walkNode = (nodeIdx: number, parentWorld: Mat4) => {
    if (visited.has(nodeIdx) || nodeIdx < 0 || nodeIdx >= nodes.length) return;
    visited.add(nodeIdx);
    const node = nodes[nodeIdx];
    const world = mat4Multiply(parentWorld, mat4FromNode(node));
    if (typeof node.mesh === 'number' && node.mesh >= 0 && node.mesh < meshes.length) {
      instances.push({ meshIndex: node.mesh, nodeName: node.name, worldMatrix: world });
    }
    if (Array.isArray(node.children)) {
      for (let i = 0; i < node.children.length; i++) {
        walkNode(node.children[i], world);
      }
    }
    visited.delete(nodeIdx);
  };

  if (nodes.length > 0) {
    const sceneIdx = typeof json.scene === 'number' ? json.scene : 0;
    const rootNodes = json.scenes?.[sceneIdx]?.nodes;
    if (Array.isArray(rootNodes) && rootNodes.length > 0) {
      for (let i = 0; i < rootNodes.length; i++) {
        walkNode(rootNodes[i], mat4Identity());
      }
    } else {
      const childSet = new Set<number>();
      for (const n of nodes) {
        if (Array.isArray(n.children)) {
          for (const c of n.children) childSet.add(c);
        }
      }
      for (let i = 0; i < nodes.length; i++) {
        if (!childSet.has(i)) walkNode(i, mat4Identity());
      }
    }
  }

  if (instances.length === 0) {
    for (let i = 0; i < meshes.length; i++) {
      instances.push({ meshIndex: i, nodeName: meshes[i].name, worldMatrix: mat4Identity() });
    }
  }

  const outVerts: number[] = [];
  const outNorms: number[] = [];
  const outUvs: number[] = [];
  const outColors: number[] = [];
  let hasAnyUv = false;
  let hasAnyColor = false;
  let firstMeshName = '';
  let truncated = false;
  const submeshes: ImportedSubmeshRange[] = [];
  const resolveTexUri = (info: GltfTextureInfo | undefined): string | undefined => {
    if (!info || typeof info.index !== 'number') return undefined;
    const tex = json.textures?.[info.index];
    if (!tex || typeof tex.source !== 'number') return undefined;
    const img = json.images?.[tex.source];
    if (!img) return undefined;
    return img.uri || img.name;
  };

  const materials: ImportedMaterialInfo[] = (json.materials ?? []).map((m, idx) => {
    const pbr = m.pbrMetallicRoughness;
    const bc = pbr?.baseColorFactor;
    return {
      name: m.name || `Material_${idx}`,
      baseColor:
        Array.isArray(bc) && bc.length >= 4
          ? [
              sanitizeFinite(bc[0], 1),
              sanitizeFinite(bc[1], 1),
              sanitizeFinite(bc[2], 1),
              sanitizeFinite(bc[3], 1),
            ]
          : undefined,
      metallic: pbr?.metallicFactor !== undefined ? sanitizeFinite(pbr.metallicFactor, 1) : undefined,
      roughness: pbr?.roughnessFactor !== undefined ? sanitizeFinite(pbr.roughnessFactor, 1) : undefined,
      doubleSided: Boolean(m.doubleSided),
      diffuseTexture: resolveTexUri(pbr?.baseColorTexture),
      normalTexture: resolveTexUri(m.normalTexture),
      metallicRoughnessTexture: resolveTexUri(pbr?.metallicRoughnessTexture),
    };
  });

  const maxInstances = opts.MergeMeshes ? instances.length : Math.min(1, instances.length);
  let validPrimitiveCount = 0;

  for (let instIdx = 0; instIdx < maxInstances && !truncated; instIdx++) {
    const inst = instances[instIdx];
    const mesh = meshes[inst.meshIndex];
    if (!mesh) continue;
    const prims = mesh.primitives ?? [];
    const world = inst.worldMatrix;
    const normMat = mat3NormalMatrix(world);
    const det = mat4Upper3x3Det(world);
    const flipWinding = det < 0;

    for (let pIdx = 0; pIdx < prims.length && !truncated; pIdx++) {
      const p = prims[pIdx];
      const mode = p.mode ?? 4;
      if ((mode !== 4 && mode !== 5 && mode !== 6) || !p.attributes || p.attributes.POSITION === undefined) {
        continue;
      }

      const rawPos = readAccessorVec3(json, buffers, p.attributes.POSITION);
      const posVertCount = Math.floor(rawPos.length / 3);
      if (posVertCount === 0) continue;

      const rawNorm =
        p.attributes.NORMAL !== undefined
          ? readAccessorVec3(json, buffers, p.attributes.NORMAL)
          : null;
      const rawUv =
        p.attributes.TEXCOORD_0 !== undefined
          ? readAccessorVec2(json, buffers, p.attributes.TEXCOORD_0)
          : null;
      const rawColor =
        p.attributes.COLOR_0 !== undefined
          ? readAccessorColor(json, buffers, p.attributes.COLOR_0)
          : null;

      let indexArray: Uint32Array | null = null;
      if (p.indices !== undefined) {
        indexArray = readAccessorIndices(json, buffers, p.indices);
      }

      const elemCount = indexArray ? indexArray.length : posVertCount;
      const getIndex = (k: number): number => (indexArray ? indexArray[k] : k);

      const triIndices: number[] = [];
      if (mode === 4) {
        const usable = Math.floor(elemCount / 3) * 3;
        for (let k = 0; k < usable; k += 3) {
          triIndices.push(getIndex(k), getIndex(k + 1), getIndex(k + 2));
        }
      } else if (mode === 5 && elemCount >= 3) {
        for (let k = 0; k < elemCount - 2; k++) {
          if (k % 2 === 0) {
            triIndices.push(getIndex(k), getIndex(k + 1), getIndex(k + 2));
          } else {
            triIndices.push(getIndex(k + 1), getIndex(k), getIndex(k + 2));
          }
        }
      } else if (mode === 6 && elemCount >= 3) {
        const root = getIndex(0);
        for (let k = 1; k < elemCount - 1; k++) {
          triIndices.push(root, getIndex(k), getIndex(k + 1));
        }
      }

      if (triIndices.length === 0) continue;
      validPrimitiveCount++;
      if (!firstMeshName) firstMeshName = mesh.name || inst.nodeName || '';
      if (rawUv) hasAnyUv = true;
      if (rawColor) hasAnyColor = true;

      const submeshStart = outVerts.length / 3;
      const transformPos = (idx: number): [number, number, number] => {
        const x = rawPos[idx * 3];
        const y = rawPos[idx * 3 + 1];
        const z = rawPos[idx * 3 + 2];
        return [
          world[0] * x + world[4] * y + world[8] * z + world[12],
          world[1] * x + world[5] * y + world[9] * z + world[13],
          world[2] * x + world[6] * y + world[10] * z + world[14],
        ];
      };

      const transformNorm = (idx: number): [number, number, number] => {
        const nx0 = rawNorm![idx * 3];
        const ny0 = rawNorm![idx * 3 + 1];
        const nz0 = rawNorm![idx * 3 + 2];
        let nx = normMat[0] * nx0 + normMat[3] * ny0 + normMat[6] * nz0;
        let ny = normMat[1] * nx0 + normMat[4] * ny0 + normMat[7] * nz0;
        let nz = normMat[2] * nx0 + normMat[5] * ny0 + normMat[8] * nz0;
        if (flipWinding) {
          nx = -nx;
          ny = -ny;
          nz = -nz;
        }
        const len = Math.hypot(nx, ny, nz);
        if (Number.isFinite(len) && len > 1e-8) {
          return [nx / len, ny / len, nz / len];
        }
        return [0, 1, 0];
      };

      let skippedOob = 0;
      for (let t = 0; t < triIndices.length; t += 3) {
        if (outVerts.length / 9 >= opts.MaxTriangles) {
          truncated = true;
          warnings.push({
            code: 'OOM_GUARD_TRUNCATED',
            severity: 'warning',
            message: `GLB/glTF triangle count exceeded cap (${opts.MaxTriangles.toLocaleString()}); remaining triangles skipped.`,
          });
          break;
        }

        const i0 = triIndices[t];
        const i1 = flipWinding ? triIndices[t + 2] : triIndices[t + 1];
        const i2 = flipWinding ? triIndices[t + 1] : triIndices[t + 2];

        if (i0 >= posVertCount || i1 >= posVertCount || i2 >= posVertCount) {
          skippedOob++;
          continue;
        }

        const [ax, ay, az] = transformPos(i0);
        const [bx, by, bz] = transformPos(i1);
        const [cx, cy, cz] = transformPos(i2);
        outVerts.push(ax, ay, az, bx, by, bz, cx, cy, cz);

        if (rawNorm && i0 * 3 + 2 < rawNorm.length && i1 * 3 + 2 < rawNorm.length && i2 * 3 + 2 < rawNorm.length) {
          const [n0x, n0y, n0z] = transformNorm(i0);
          const [n1x, n1y, n1z] = transformNorm(i1);
          const [n2x, n2y, n2z] = transformNorm(i2);
          outNorms.push(n0x, n0y, n0z, n1x, n1y, n1z, n2x, n2y, n2z);
        } else {
          const e1x = bx - ax;
          const e1y = by - ay;
          const e1z = bz - az;
          const e2x = cx - ax;
          const e2y = cy - ay;
          const e2z = cz - az;
          let nx = e1y * e2z - e1z * e2y;
          let ny = e1z * e2x - e1x * e2z;
          let nz = e1x * e2y - e1y * e2x;
          const len = Math.hypot(nx, ny, nz);
          if (Number.isFinite(len) && len > 1e-8) {
            nx /= len;
            ny /= len;
            nz /= len;
          } else {
            nx = 0;
            ny = 1;
            nz = 0;
          }
          outNorms.push(nx, ny, nz, nx, ny, nz, nx, ny, nz);
        }

        if (rawUv && i0 * 2 + 1 < rawUv.length && i1 * 2 + 1 < rawUv.length && i2 * 2 + 1 < rawUv.length) {
          outUvs.push(
            rawUv[i0 * 2], rawUv[i0 * 2 + 1],
            rawUv[i1 * 2], rawUv[i1 * 2 + 1],
            rawUv[i2 * 2], rawUv[i2 * 2 + 1],
          );
        } else {
          outUvs.push(0, 0, 0, 0, 0, 0);
        }

        if (rawColor && i0 * 4 + 3 < rawColor.length && i1 * 4 + 3 < rawColor.length && i2 * 4 + 3 < rawColor.length) {
          outColors.push(
            rawColor[i0 * 4], rawColor[i0 * 4 + 1], rawColor[i0 * 4 + 2], rawColor[i0 * 4 + 3],
            rawColor[i1 * 4], rawColor[i1 * 4 + 1], rawColor[i1 * 4 + 2], rawColor[i1 * 4 + 3],
            rawColor[i2 * 4], rawColor[i2 * 4 + 1], rawColor[i2 * 4 + 2], rawColor[i2 * 4 + 3],
          );
        } else {
          outColors.push(1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1);
        }
      }

      if (skippedOob > 0) {
        warnings.push({
          code: 'OOB_VERTEX_INDICES',
          severity: 'warning',
          message: `Skipped ${skippedOob} triangle(s) with out-of-bounds vertex indices.`,
        });
      }

      const addedVerts = outVerts.length / 3 - submeshStart;
      if (addedVerts > 0) {
        const matName =
          p.material !== undefined && materials[p.material]
            ? materials[p.material].name
            : undefined;
        submeshes.push({
          name: mesh.name || inst.nodeName || `Primitive_${pIdx}`,
          materialName: matName,
          firstVertex: submeshStart,
          vertexCount: addedVerts,
        });
      }
    }
  }

  if (validPrimitiveCount === 0) {
    throw new Error('GLB/glTF contains no triangle mesh with POSITION attribute');
  }

  const boneNames: string[] = [];
  if (Array.isArray(json.skins)) {
    const seen = new Set<string>();
    for (const skin of json.skins) {
      for (const jIdx of skin.joints ?? []) {
        const jName = nodes[jIdx]?.name;
        if (jName && !seen.has(jName)) {
          seen.add(jName);
          boneNames.push(jName);
        }
      }
    }
  }

  let hasSkinWeights = false;
  const targetNames: string[] = [];
  for (const m of meshes) {
    let maxPrimTargets = 0;
    for (const p of m.primitives ?? []) {
      if (p.attributes && p.attributes.JOINTS_0 !== undefined && p.attributes.WEIGHTS_0 !== undefined) {
        hasSkinWeights = true;
      }
      if (Array.isArray(p.targets) && p.targets.length > maxPrimTargets) {
        maxPrimTargets = p.targets.length;
      }
    }
    if (Array.isArray(m.extras?.targetNames) && m.extras.targetNames.length > 0) {
      for (const tn of m.extras.targetNames) {
        if (typeof tn === 'string' && !targetNames.includes(tn)) targetNames.push(tn);
      }
    } else if (maxPrimTargets > 0) {
      for (let ti = 0; ti < maxPrimTargets; ti++) {
        const synth = `Target_${ti}`;
        if (!targetNames.includes(synth)) targetNames.push(synth);
      }
    }
  }

  if (boneNames.length > 0 && !hasSkinWeights) {
    warnings.push({
      code: 'RIG_MISSING_SKIN_WEIGHTS',
      severity: 'warning',
      message: 'glTF/GLB defines skeleton skins/joints but no primitive has JOINTS_0 + WEIGHTS_0 skinning attributes.',
    });
  }

  const cageNames: string[] = [];
  for (const n of nodes) {
    if (n.name && /_(Outer|Inner)Cage$/i.test(n.name)) cageNames.push(n.name);
  }
  for (const m of meshes) {
    if (m.name && /_(Outer|Inner)Cage$/i.test(m.name) && !cageNames.includes(m.name)) {
      cageNames.push(m.name);
    }
  }

  return finalizeMesh(
    firstMeshName || name,
    new Float32Array(outVerts),
    new Float32Array(outNorms),
    {
      uvs: hasAnyUv ? new Float32Array(outUvs) : undefined,
      colors: hasAnyColor ? new Float32Array(outColors) : undefined,
      format,
      meshVersion: json.asset?.version ? `glTF ${json.asset.version}` : 'glTF 2.0',
      materials: materials.length > 0 ? materials : undefined,
      submeshes: submeshes.length > 0 ? submeshes : undefined,
      rig:
        boneNames.length > 0
          ? {
              rigType: opts.RigType !== 'None' ? opts.RigType : 'Custom',
              boneNames,
              hasSkinning: hasSkinWeights,
              isValidR15: false,
              isValidR6: false,
              missingBones: [],
            }
          : undefined,
      cage:
        cageNames.length > 0
          ? {
              hasOuterCage: cageNames.some((c) => /_OuterCage$/i.test(c)),
              hasInnerCage: cageNames.some((c) => /_InnerCage$/i.test(c)),
              cageNames,
            }
          : undefined,
      facs:
        targetNames.length > 0
          ? {
              hasFacs: true,
              targetNames,
              recognizedFacs: [],
              unknownTargets: targetNames,
            }
          : undefined,
      warnings,
      options: opts,
    },
  );
}

export function parseGlbMesh(
  bytes: Uint8Array,
  name = 'ImportedMesh',
  options?: MeshImportOptions,
): ImportedMeshData {
  if (bytes.byteLength < 20) {
    throw new Error('GLB data is too short');
  }
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const magic = view.getUint32(0, true);
  if (magic !== GLB_MAGIC) {
    throw new Error('Invalid GLB magic header');
  }
  const version = view.getUint32(4, true);
  if (version !== 2) {
    throw new Error(`Unsupported GLB version: ${version}`);
  }
  const declaredLength = view.getUint32(8, true);
  if (declaredLength < 20) {
    throw new Error('GLB declared length is invalid');
  }
  const totalLength = Math.min(declaredLength, bytes.byteLength);

  let jsonText = '';
  let binSlice: Uint8Array | null = null;
  let offset = 12;

  while (offset + 8 <= totalLength) {
    const chunkLength = view.getUint32(offset, true);
    const chunkType = view.getUint32(offset + 4, true);
    const dataStart = offset + 8;
    if (chunkLength > totalLength - dataStart) break;
    if (chunkType === GLB_CHUNK_JSON) {
      const slice = bytes.subarray(dataStart, dataStart + chunkLength);
      jsonText = new TextDecoder('utf-8').decode(slice);
    } else if (chunkType === GLB_CHUNK_BIN && !binSlice) {
      binSlice = bytes.subarray(dataStart, dataStart + chunkLength);
    }
    offset = dataStart + chunkLength;
  }

  if (!jsonText) {
    throw new Error('GLB missing JSON chunk');
  }
  if (!binSlice) {
    throw new Error('GLB missing BIN chunk');
  }

  let json: GltfJson;
  try {
    json = JSON.parse(jsonText) as GltfJson;
  } catch (err) {
    throw new Error(`GLB contains invalid JSON chunk: ${(err as Error).message}`);
  }

  return parseGltfSceneInternal(json, [binSlice], name, 'glb', options);
}

export function parseGltfMesh(
  text: string,
  name = 'ImportedMesh',
  options?: MeshImportOptions,
): ImportedMeshData {
  let json: GltfJson;
  try {
    json = JSON.parse(text) as GltfJson;
  } catch (err) {
    throw new Error(`glTF contains invalid JSON: ${(err as Error).message}`);
  }
  const buffers: Uint8Array[] = [];
  for (const bufDesc of json.buffers ?? []) {
    if (bufDesc.uri && /^data:[^,]*;base64,/i.test(bufDesc.uri)) {
      const commaIdx = bufDesc.uri.indexOf(',');
      buffers.push(decodeBase64Bytes(bufDesc.uri.slice(commaIdx + 1)));
    } else {
      throw new Error(
        'External glTF .bin buffer URIs cannot be loaded standalone; embed buffers as base64 or use .glb.',
      );
    }
  }
  return parseGltfSceneInternal(json, buffers, name, 'gltf', options);
}

// ---------------------------------------------------------------------------
// Roblox Mesh v1.00 - v5.00 Parser
// ---------------------------------------------------------------------------

function readCString(bytes: Uint8Array, start: number, end: number): string {
  if (start < 0 || start >= end || end > bytes.byteLength) return '';
  let stop = start;
  while (stop < end && bytes[stop] !== 0) stop++;
  return new TextDecoder('utf-8').decode(bytes.subarray(start, stop));
}

function readNullSeparatedStrings(bytes: Uint8Array, start: number, length: number): string[] {
  const out: string[] = [];
  const end = Math.min(bytes.byteLength, start + length);
  let pos = start;
  while (pos < end) {
    let nul = pos;
    while (nul < end && bytes[nul] !== 0) nul++;
    if (nul > pos) {
      const s = new TextDecoder('utf-8').decode(bytes.subarray(pos, nul)).trim();
      if (s) out.push(s);
    }
    pos = nul + 1;
  }
  return out;
}

export function parseRobloxMesh(
  input: Uint8Array | string,
  name = 'ImportedMesh',
  options?: MeshImportOptions,
): ImportedMeshData {
  const opts = normalizeMeshImportOptions(options);
  const bytes = typeof input === 'string' ? new TextEncoder().encode(input) : input;
  if (bytes.byteLength < 13) {
    throw new Error('Roblox Mesh data is too short');
  }

  let nlIdx = -1;
  const maxHeaderScan = Math.min(bytes.byteLength, 32);
  for (let i = 0; i < maxHeaderScan; i++) {
    if (bytes[i] === 0x0a) {
      nlIdx = i;
      break;
    }
  }
  if (nlIdx < 0) {
    throw new Error('Invalid Roblox Mesh header: missing version line');
  }

  const headerLine = new TextDecoder('utf-8')
    .decode(bytes.subarray(0, nlIdx))
    .replace(/\r$/, '')
    .trim();
  const verMatch = /^version\s+(\d+)\.(\d{2})$/.exec(headerLine);
  if (!verMatch) {
    throw new Error(`Invalid Roblox Mesh version header: "${headerLine}"`);
  }

  const major = Number.parseInt(verMatch[1], 10);
  const minor = Number.parseInt(verMatch[2], 10);
  const versionStr = `${major}.${verMatch[2]}`;
  const bodyStart = nlIdx + 1;
  const warnings: MeshImportDiagnostic[] = [];

  if (major === 1) {
    const text = new TextDecoder('utf-8').decode(bytes.subarray(bodyStart));
    const lines = text.split(/\r?\n/);
    let lineIdx = 0;
    while (lineIdx < lines.length && !lines[lineIdx].trim()) lineIdx++;
    if (lineIdx >= lines.length) {
      throw new Error('Roblox Mesh v1 missing face count line');
    }
    const declaredFaces = Number.parseInt(lines[lineIdx].trim(), 10);
    if (!Number.isInteger(declaredFaces) || declaredFaces < 0 || declaredFaces > STUDIO_MESH_HARD_MAX_TRIANGLES) {
      throw new Error(`Roblox Mesh v1 face count out of safe bounds: ${declaredFaces}`);
    }
    const dataText = lines.slice(lineIdx + 1).join('');
    const bracketRe = /\[([^\]]+)\]/g;
    const scaleV1 = minor === 0 ? 0.5 : 1.0;

    const maxFaces = Math.min(declaredFaces, opts.MaxTriangles);
    if (declaredFaces > opts.MaxTriangles) {
      warnings.push({
        code: 'OOM_GUARD_TRUNCATED',
        severity: 'warning',
        message: `Roblox Mesh v${versionStr} face count (${declaredFaces}) exceeded cap (${opts.MaxTriangles}); truncated.`,
      });
    }

    const outVerts = new Float32Array(maxFaces * 9);
    const outNorms = new Float32Array(maxFaces * 9);
    const outUvs = new Float32Array(maxFaces * 6);
    let actualVerts = 0;
    const targetVerts = maxFaces * 3;

    for (let v = 0; v < targetVerts; v++) {
      const mPos = bracketRe.exec(dataText);
      const mNorm = bracketRe.exec(dataText);
      const mUv = bracketRe.exec(dataText);
      if (!mPos || !mNorm || !mUv) break;

      const pParts = mPos[1].split(',');
      const nParts = mNorm[1].split(',');
      const uParts = mUv[1].split(',');

      outVerts[v * 3] = parseFiniteFloat(pParts[0], 0) * scaleV1;
      outVerts[v * 3 + 1] = parseFiniteFloat(pParts[1], 0) * scaleV1;
      outVerts[v * 3 + 2] = parseFiniteFloat(pParts[2], 0) * scaleV1;

      let nx = parseFiniteFloat(nParts[0], 0);
      let ny = parseFiniteFloat(nParts[1], 1);
      let nz = parseFiniteFloat(nParts[2], 0);
      const len = Math.hypot(nx, ny, nz);
      if (Number.isFinite(len) && len > 1e-8) {
        nx /= len; ny /= len; nz /= len;
      } else {
        nx = 0; ny = 1; nz = 0;
      }
      outNorms[v * 3] = nx;
      outNorms[v * 3 + 1] = ny;
      outNorms[v * 3 + 2] = nz;

      outUvs[v * 2] = parseFiniteFloat(uParts[0], 0);
      outUvs[v * 2 + 1] = 1 - parseFiniteFloat(uParts[1], 0);
      actualVerts++;
    }

    const usableVerts = Math.floor(actualVerts / 3) * 3;
    return finalizeMesh(
      name,
      outVerts.subarray(0, usableVerts * 3),
      outNorms.subarray(0, usableVerts * 3),
      {
        uvs: outUvs.subarray(0, usableVerts * 2),
        format: 'roblox-mesh',
        meshVersion: `Roblox Mesh v${versionStr}`,
        warnings,
        options: opts,
      },
    );
  }

  if (major < 2 || major > 5) {
    throw new Error(`Unsupported Roblox Mesh version: ${versionStr}`);
  }

  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  let off = bodyStart;
  const ensureBytes = (need: number, label: string) => {
    if (need < 0 || off + need > bytes.byteLength) {
      throw new Error(`Roblox Mesh v${versionStr} truncated while reading ${label}`);
    }
  };

  let sizeofHeader = 0;
  let sizeofVertex = 40;
  let sizeofFace = 12;
  let sizeofLod = 4;
  let numLods = 0;
  let numVerts = 0;
  let numFaces = 0;
  let numBones = 0;
  let sizeofBoneNames = 0;
  let numSubsets = 0;
  let facsDataFormat = 0;
  let facsDataSize = 0;

  if (major === 2) {
    ensureBytes(12, 'v2 header');
    sizeofHeader = view.getUint16(off, true);
    sizeofVertex = view.getUint8(off + 2);
    sizeofFace = view.getUint8(off + 3);
    numVerts = view.getUint32(off + 4, true);
    numFaces = view.getUint32(off + 8, true);
    if (sizeofHeader < 12) throw new Error(`Invalid Roblox Mesh v2 header size: ${sizeofHeader}`);
    off += sizeofHeader;
  } else if (major === 3) {
    ensureBytes(16, 'v3 header');
    sizeofHeader = view.getUint16(off, true);
    sizeofVertex = view.getUint8(off + 2);
    sizeofFace = view.getUint8(off + 3);
    sizeofLod = view.getUint16(off + 4, true);
    numLods = view.getUint16(off + 6, true);
    numVerts = view.getUint32(off + 8, true);
    numFaces = view.getUint32(off + 12, true);
    if (sizeofHeader < 16) throw new Error(`Invalid Roblox Mesh v3 header size: ${sizeofHeader}`);
    off += sizeofHeader;
  } else {
    const minHdr = major === 5 ? 32 : 24;
    ensureBytes(minHdr, `v${major} header`);
    sizeofHeader = view.getUint16(off, true);
    numVerts = view.getUint32(off + 4, true);
    numFaces = view.getUint32(off + 8, true);
    numLods = view.getUint16(off + 12, true);
    numBones = view.getUint16(off + 14, true);
    sizeofBoneNames = view.getUint32(off + 16, true);
    numSubsets = view.getUint16(off + 20, true);
    if (major === 5) {
      facsDataFormat = view.getUint32(off + 24, true);
      facsDataSize = view.getUint32(off + 28, true);
    }
    if (sizeofHeader < minHdr) {
      throw new Error(`Invalid Roblox Mesh v${major} header size: ${sizeofHeader}`);
    }
    sizeofVertex = 40;
    sizeofFace = 12;
    sizeofLod = 4;
    off += sizeofHeader;
  }

  if (sizeofVertex < 36 || sizeofFace < 12) {
    throw new Error(`Invalid Roblox Mesh vertex/face stride: ${sizeofVertex}/${sizeofFace}`);
  }
  if (numVerts > STUDIO_MESH_HARD_MAX_VERTICES) {
    throw new Error(`Roblox Mesh vertex count out of safe bounds: ${numVerts}`);
  }
  if (numFaces > STUDIO_MESH_HARD_MAX_TRIANGLES) {
    throw new Error(`Roblox Mesh face count out of safe bounds: ${numFaces}`);
  }

  const vertsByteLen = numVerts * sizeofVertex;
  ensureBytes(vertsByteLen, 'vertex buffer');
  const vertBase = off;
  const hasVertexColors = sizeofVertex >= 40;
  off += vertsByteLen;

  if (major >= 4 && numBones > 0) {
    const envBytes = numVerts * 8;
    ensureBytes(envBytes, 'skinning envelopes');
    off += envBytes;
  }

  const facesByteLen = numFaces * sizeofFace;
  ensureBytes(facesByteLen, 'face buffer');
  const faceBase = off;
  off += facesByteLen;

  let lod0Start = 0;
  let lod0End = numFaces;
  if (major >= 3 && numLods > 0) {
    const lodBytes = numLods * sizeofLod;
    ensureBytes(lodBytes, 'LOD table');
    if (sizeofLod >= 4 && numLods >= 2) {
      const l0 = view.getUint32(off, true);
      const l1 = view.getUint32(off + sizeofLod, true);
      if (l0 < l1 && l1 <= numFaces) {
        lod0Start = l0;
        lod0End = l1;
      }
    }
    off += lodBytes;
  }

  const boneNames: string[] = [];
  const submeshes: ImportedSubmeshRange[] = [];
  if (major >= 4) {
    const bonesBytes = numBones * 60;
    ensureBytes(bonesBytes, 'bones table');
    const boneNameOffsets: number[] = [];
    for (let b = 0; b < numBones; b++) {
      boneNameOffsets.push(view.getUint32(off + b * 60, true));
    }
    off += bonesBytes;

    ensureBytes(sizeofBoneNames, 'bone names buffer');
    const boneNamesStart = off;
    const boneNamesEnd = off + sizeofBoneNames;
    for (let b = 0; b < boneNameOffsets.length; b++) {
      const bn = readCString(bytes, boneNamesStart + boneNameOffsets[b], boneNamesEnd);
      if (bn) boneNames.push(bn);
    }
    off += sizeofBoneNames;

    const subsetsBytes = numSubsets * 72;
    ensureBytes(subsetsBytes, 'subsets table');
    for (let s = 0; s < numSubsets; s++) {
      const sOff = off + s * 72;
      const fBegin = view.getUint32(sOff, true);
      const fLen = view.getUint32(sOff + 4, true);
      if (fLen > 0 && fBegin >= lod0Start && fBegin + fLen <= lod0End) {
        submeshes.push({
          name: `${name}_Subset_${s}`,
          firstVertex: (fBegin - lod0Start) * 3,
          vertexCount: fLen * 3,
        });
      }
    }
    off += subsetsBytes;
  }

  let facsInfo: ImportedFacsInfo | undefined;
  if (major === 5 && facsDataSize > 0) {
    ensureBytes(facsDataSize, 'FACS data block');
    const facsStart = off;
    const targetNames: string[] = [];
    if (facsDataFormat === 1 && facsDataSize >= 24) {
      const faceBoneBlobSize = view.getUint32(facsStart, true);
      const faceControlBlobSize = view.getUint32(facsStart + 4, true);
      const blobsStart = facsStart + 24;
      if (blobsStart + faceBoneBlobSize + faceControlBlobSize <= facsStart + facsDataSize) {
        const ctrlNames = readNullSeparatedStrings(
          bytes,
          blobsStart + faceBoneBlobSize,
          faceControlBlobSize,
        );
        for (const cn of ctrlNames) targetNames.push(cn);
      }
    }
    facsInfo = {
      hasFacs: true,
      targetNames,
      recognizedFacs: [],
      unknownTargets: targetNames,
    };
    off += facsDataSize;
  }

  const faceCountToEmit = Math.min(lod0End - lod0Start, opts.MaxTriangles);
  if (lod0End - lod0Start > opts.MaxTriangles) {
    warnings.push({
      code: 'OOM_GUARD_TRUNCATED',
      severity: 'warning',
      message: `Roblox Mesh v${versionStr} LOD0 face count (${lod0End - lod0Start}) exceeded cap (${opts.MaxTriangles}); truncated.`,
    });
  }

  const outVerts = new Float32Array(faceCountToEmit * 9);
  const outNorms = new Float32Array(faceCountToEmit * 9);
  const outUvs = new Float32Array(faceCountToEmit * 6);
  const outColors = hasVertexColors ? new Float32Array(faceCountToEmit * 12) : undefined;

  let emittedTris = 0;
  let skippedOob = 0;
  for (let f = 0; f < faceCountToEmit; f++) {
    const fOff = faceBase + (lod0Start + f) * sizeofFace;
    const i0 = view.getUint32(fOff, true);
    const i1 = view.getUint32(fOff + 4, true);
    const i2 = view.getUint32(fOff + 8, true);
    if (i0 >= numVerts || i1 >= numVerts || i2 >= numVerts) {
      skippedOob++;
      continue;
    }

    const triBase = emittedTris * 9;
    const uvBase = emittedTris * 6;
    const colBase = emittedTris * 12;
    const idxList = [i0, i1, i2];
    for (let k = 0; k < 3; k++) {
      const vOff = vertBase + idxList[k] * sizeofVertex;
      outVerts[triBase + k * 3] = view.getFloat32(vOff, true);
      outVerts[triBase + k * 3 + 1] = view.getFloat32(vOff + 4, true);
      outVerts[triBase + k * 3 + 2] = view.getFloat32(vOff + 8, true);

      let nx = view.getFloat32(vOff + 12, true);
      let ny = view.getFloat32(vOff + 16, true);
      let nz = view.getFloat32(vOff + 20, true);
      const len = Math.hypot(nx, ny, nz);
      if (Number.isFinite(len) && len > 1e-8) {
        nx /= len; ny /= len; nz /= len;
      } else {
        nx = 0; ny = 1; nz = 0;
      }
      outNorms[triBase + k * 3] = nx;
      outNorms[triBase + k * 3 + 1] = ny;
      outNorms[triBase + k * 3 + 2] = nz;

      outUvs[uvBase + k * 2] = view.getFloat32(vOff + 24, true);
      outUvs[uvBase + k * 2 + 1] = view.getFloat32(vOff + 28, true);

      if (outColors) {
        outColors[colBase + k * 4] = view.getUint8(vOff + 36) / 255;
        outColors[colBase + k * 4 + 1] = view.getUint8(vOff + 37) / 255;
        outColors[colBase + k * 4 + 2] = view.getUint8(vOff + 38) / 255;
        outColors[colBase + k * 4 + 3] = view.getUint8(vOff + 39) / 255;
      }
    }
    emittedTris++;
  }

  if (skippedOob > 0) {
    warnings.push({
      code: 'OOB_VERTEX_INDICES',
      severity: 'warning',
      message: `Skipped ${skippedOob} Roblox Mesh face(s) with out-of-bounds vertex indices.`,
    });
  }

  return finalizeMesh(
    name,
    outVerts.subarray(0, emittedTris * 9),
    outNorms.subarray(0, emittedTris * 9),
    {
      uvs: outUvs.subarray(0, emittedTris * 6),
      colors: outColors ? outColors.subarray(0, emittedTris * 12) : undefined,
      format: 'roblox-mesh',
      meshVersion: `Roblox Mesh v${versionStr}`,
      submeshes: submeshes.length > 0 ? submeshes : undefined,
      rig:
        boneNames.length > 0
          ? {
              rigType: opts.RigType !== 'None' ? opts.RigType : 'Custom',
              boneNames,
              hasSkinning: major >= 4 && numBones > 0,
              isValidR15: false,
              isValidR6: false,
              missingBones: [],
            }
          : undefined,
      facs: facsInfo,
      warnings,
      options: opts,
    },
  );
}

// ---------------------------------------------------------------------------
// Zero-dependency synchronous RFC 1950/1951 zlib inflate for FBX
// ---------------------------------------------------------------------------

interface HuffmanTable {
  counts: Int32Array;
  symbols: Int32Array;
  maxBits: number;
}

function buildHuffmanTable(lengths: Uint8Array, offset: number, count: number): HuffmanTable {
  const counts = new Int32Array(16);
  let maxBits = 0;
  for (let i = 0; i < count; i++) {
    const len = lengths[offset + i];
    if (len > 15) throw new Error('Invalid deflate Huffman code length');
    if (len > 0) {
      counts[len]++;
      if (len > maxBits) maxBits = len;
    }
  }
  const offsets = new Int32Array(16);
  for (let b = 1; b < 15; b++) {
    offsets[b + 1] = offsets[b] + counts[b];
  }
  const symbols = new Int32Array(count);
  for (let i = 0; i < count; i++) {
    const len = lengths[offset + i];
    if (len > 0) {
      symbols[offsets[len]++] = i;
    }
  }
  return { counts, symbols, maxBits };
}

const DEFLATE_LEN_BASE = new Uint16Array([
  3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
  35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258,
]);
const DEFLATE_LEN_EXTRA = new Uint8Array([
  0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
  3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0,
]);
const DEFLATE_DIST_BASE = new Uint16Array([
  1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
  257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
  8193, 12289, 16385, 24577,
]);
const DEFLATE_DIST_EXTRA = new Uint8Array([
  0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
  7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13,
]);
const DEFLATE_CLEN_ORDER = new Uint8Array([
  16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15,
]);

let FIXED_LIT_TABLE: HuffmanTable | null = null;
let FIXED_DIST_TABLE: HuffmanTable | null = null;

function getFixedDeflateTables(): { lit: HuffmanTable; dist: HuffmanTable } {
  if (!FIXED_LIT_TABLE || !FIXED_DIST_TABLE) {
    const litLens = new Uint8Array(288);
    litLens.fill(8, 0, 144);
    litLens.fill(9, 144, 256);
    litLens.fill(7, 256, 280);
    litLens.fill(8, 280, 288);
    const distLens = new Uint8Array(32);
    distLens.fill(5);
    FIXED_LIT_TABLE = buildHuffmanTable(litLens, 0, 288);
    FIXED_DIST_TABLE = buildHuffmanTable(distLens, 0, 32);
  }
  return { lit: FIXED_LIT_TABLE, dist: FIXED_DIST_TABLE };
}

function inflateZlib(src: Uint8Array, expectedBytes: number, maxBytes: number): Uint8Array {
  if (src.byteLength < 6) {
    throw new Error('Zlib stream too short');
  }
  const cmf = src[0];
  const flg = src[1];
  if ((cmf & 0x0f) !== 8 || ((cmf << 8) + flg) % 31 !== 0) {
    throw new Error('Invalid zlib header');
  }
  let bytePos = 2;
  if (flg & 0x20) bytePos += 4;
  let bitBuf = 0;
  let bitCount = 0;

  const readBits = (n: number): number => {
    while (bitCount < n) {
      if (bytePos >= src.byteLength) throw new Error('Unexpected EOF in deflate stream');
      bitBuf |= src[bytePos++] << bitCount;
      bitCount += 8;
    }
    const val = bitBuf & ((1 << n) - 1);
    bitBuf >>>= n;
    bitCount -= n;
    return val;
  };

  const decodeSym = (tbl: HuffmanTable): number => {
    let code = 0;
    let first = 0;
    let index = 0;
    for (let len = 1; len <= tbl.maxBits; len++) {
      code |= readBits(1);
      const count = tbl.counts[len];
      if (code - count < first) {
        return tbl.symbols[index + (code - first)];
      }
      index += count;
      first = (first + count) << 1;
      code <<= 1;
    }
    throw new Error('Invalid deflate Huffman symbol');
  };

  const cap = Math.min(Math.max(expectedBytes, 64), maxBytes);
  let out = new Uint8Array(cap);
  let outPos = 0;

  const ensureOut = (need: number) => {
    if (outPos + need > maxBytes) {
      throw new Error(`Inflated FBX array exceeds safety limit (${maxBytes} bytes)`);
    }
    if (outPos + need > out.length) {
      const nextSize = Math.min(maxBytes, Math.max(out.length * 2, outPos + need));
      const grown = new Uint8Array(nextSize);
      grown.set(out.subarray(0, outPos));
      out = grown;
    }
  };

  let bfinal = 0;
  while (!bfinal) {
    bfinal = readBits(1);
    const btype = readBits(2);
    if (btype === 0) {
      bitBuf = 0;
      bitCount = 0;
      if (bytePos + 4 > src.byteLength) throw new Error('Truncated stored deflate block');
      const len = src[bytePos] | (src[bytePos + 1] << 8);
      const nlen = src[bytePos + 2] | (src[bytePos + 3] << 8);
      bytePos += 4;
      if ((len ^ 0xffff) !== nlen) throw new Error('Corrupt stored deflate block length');
      if (bytePos + len > src.byteLength) throw new Error('Stored deflate block exceeds input');
      ensureOut(len);
      out.set(src.subarray(bytePos, bytePos + len), outPos);
      bytePos += len;
      outPos += len;
    } else if (btype === 1 || btype === 2) {
      let litTbl: HuffmanTable;
      let distTbl: HuffmanTable;
      if (btype === 1) {
        const fixed = getFixedDeflateTables();
        litTbl = fixed.lit;
        distTbl = fixed.dist;
      } else {
        const hlit = readBits(5) + 257;
        const hdist = readBits(5) + 1;
        const hclen = readBits(4) + 4;
        const clenLens = new Uint8Array(19);
        for (let i = 0; i < hclen; i++) {
          clenLens[DEFLATE_CLEN_ORDER[i]] = readBits(3);
        }
        const clenTbl = buildHuffmanTable(clenLens, 0, 19);
        const totalLens = hlit + hdist;
        const allLens = new Uint8Array(totalLens);
        let idx = 0;
        while (idx < totalLens) {
          const sym = decodeSym(clenTbl);
          if (sym < 16) {
            allLens[idx++] = sym;
          } else if (sym === 16) {
            if (idx === 0) throw new Error('Invalid deflate repeat code');
            const rep = readBits(2) + 3;
            const prev = allLens[idx - 1];
            for (let r = 0; r < rep && idx < totalLens; r++) allLens[idx++] = prev;
          } else if (sym === 17) {
            const rep = readBits(3) + 3;
            for (let r = 0; r < rep && idx < totalLens; r++) allLens[idx++] = 0;
          } else if (sym === 18) {
            const rep = readBits(7) + 11;
            for (let r = 0; r < rep && idx < totalLens; r++) allLens[idx++] = 0;
          }
        }
        litTbl = buildHuffmanTable(allLens, 0, hlit);
        distTbl = buildHuffmanTable(allLens, hlit, hdist);
      }

      for (;;) {
        const sym = decodeSym(litTbl);
        if (sym < 256) {
          ensureOut(1);
          out[outPos++] = sym;
        } else if (sym === 256) {
          break;
        } else {
          const lenIdx = sym - 257;
          if (lenIdx >= DEFLATE_LEN_BASE.length) throw new Error('Invalid deflate length code');
          const length = DEFLATE_LEN_BASE[lenIdx] + readBits(DEFLATE_LEN_EXTRA[lenIdx]);
          const distSym = decodeSym(distTbl);
          if (distSym >= DEFLATE_DIST_BASE.length) throw new Error('Invalid deflate distance code');
          const dist = DEFLATE_DIST_BASE[distSym] + readBits(DEFLATE_DIST_EXTRA[distSym]);
          if (dist > outPos) throw new Error('Invalid deflate back-reference distance');
          ensureOut(length);
          for (let k = 0; k < length; k++) {
            out[outPos] = out[outPos - dist];
            outPos++;
          }
        }
      }
    } else {
      throw new Error(`Invalid deflate block type: ${btype}`);
    }
  }

  return out.subarray(0, outPos);
}

// ---------------------------------------------------------------------------
// FBX (Binary v7100-v7700 + ASCII) Parser
// ---------------------------------------------------------------------------

const FBX_BINARY_MAGIC = 'Kaydara FBX Binary  \x00\x1a\x00';
const FBX_MAX_ARRAY_BYTES = 64 * 1024 * 1024;

interface FbxNode {
  name: string;
  props: unknown[];
  children: FbxNode[];
}

function readFbxUint64Safe(view: DataView, off: number): number {
  const lo = view.getUint32(off, true);
  const hi = view.getUint32(off + 4, true);
  if (hi > 0x1fffff) {
    throw new Error('FBX 64-bit offset exceeds safe integer range');
  }
  return hi * 0x100000000 + lo;
}

function readFbxBinaryProperty(
  bytes: Uint8Array,
  view: DataView,
  off: number,
  endLimit: number,
): { value: unknown; nextOffset: number } {
  if (off >= endLimit) throw new Error('FBX property truncated');
  const code = String.fromCharCode(bytes[off++]);
  switch (code) {
    case 'Y':
      if (off + 2 > endLimit) throw new Error('FBX int16 truncated');
      return { value: view.getInt16(off, true), nextOffset: off + 2 };
    case 'C':
      if (off + 1 > endLimit) throw new Error('FBX bool truncated');
      return { value: bytes[off] !== 0, nextOffset: off + 1 };
    case 'I':
      if (off + 4 > endLimit) throw new Error('FBX int32 truncated');
      return { value: view.getInt32(off, true), nextOffset: off + 4 };
    case 'F':
      if (off + 4 > endLimit) throw new Error('FBX float32 truncated');
      return { value: view.getFloat32(off, true), nextOffset: off + 4 };
    case 'D':
      if (off + 8 > endLimit) throw new Error('FBX float64 truncated');
      return { value: view.getFloat64(off, true), nextOffset: off + 8 };
    case 'L': {
      if (off + 8 > endLimit) throw new Error('FBX int64 truncated');
      const lo = view.getUint32(off, true);
      const hi = view.getInt32(off + 4, true);
      return { value: hi * 0x100000000 + lo, nextOffset: off + 8 };
    }
    case 'S':
    case 'R': {
      if (off + 4 > endLimit) throw new Error('FBX string/raw header truncated');
      const len = view.getUint32(off, true);
      off += 4;
      if (len > endLimit - off) throw new Error('FBX string/raw payload exceeds bounds');
      const slice = bytes.subarray(off, off + len);
      const value = code === 'S' ? new TextDecoder('utf-8').decode(slice) : slice;
      return { value, nextOffset: off + len };
    }
    case 'f':
    case 'd':
    case 'i':
    case 'l':
    case 'b': {
      if (off + 12 > endLimit) throw new Error('FBX array header truncated');
      const arrayLen = view.getUint32(off, true);
      const encoding = view.getUint32(off + 4, true);
      const compLen = view.getUint32(off + 8, true);
      off += 12;
      if (compLen > endLimit - off) throw new Error('FBX array data exceeds bounds');
      const elemBytes = code === 'd' || code === 'l' ? 8 : code === 'f' || code === 'i' ? 4 : 1;
      const expectedBytes = arrayLen * elemBytes;
      if (expectedBytes > FBX_MAX_ARRAY_BYTES) {
        throw new Error(`FBX array size (${expectedBytes} bytes) exceeds safety cap`);
      }
      const rawSlice = bytes.subarray(off, off + compLen);
      const dataBytes =
        encoding === 1
          ? inflateZlib(rawSlice, expectedBytes, FBX_MAX_ARRAY_BYTES)
          : rawSlice;
      if (dataBytes.byteLength < expectedBytes) {
        throw new Error('FBX array decoded length is shorter than declared element count');
      }
      const dv = new DataView(dataBytes.buffer, dataBytes.byteOffset, dataBytes.byteLength);
      let arr: Float64Array | Float32Array | Int32Array | Uint8Array;
      if (code === 'd') {
        arr = new Float64Array(arrayLen);
        for (let k = 0; k < arrayLen; k++) arr[k] = dv.getFloat64(k * 8, true);
      } else if (code === 'f') {
        arr = new Float32Array(arrayLen);
        for (let k = 0; k < arrayLen; k++) arr[k] = dv.getFloat32(k * 4, true);
      } else if (code === 'i') {
        arr = new Int32Array(arrayLen);
        for (let k = 0; k < arrayLen; k++) arr[k] = dv.getInt32(k * 4, true);
      } else if (code === 'l') {
        arr = new Float64Array(arrayLen);
        for (let k = 0; k < arrayLen; k++) {
          arr[k] = dv.getInt32(k * 8 + 4, true) * 0x100000000 + dv.getUint32(k * 8, true);
        }
      } else {
        arr = dataBytes.subarray(0, arrayLen);
      }
      return { value: arr, nextOffset: off + compLen };
    }
    default:
      throw new Error(`Unsupported FBX property type code: "${code}"`);
  }
}

function parseFbxBinaryNodes(
  bytes: Uint8Array,
  view: DataView,
  start: number,
  end: number,
  is64: boolean,
  depth = 0,
): FbxNode[] {
  if (depth > 32) throw new Error('FBX node nesting exceeds safe depth');
  const nodes: FbxNode[] = [];
  const headerSize = is64 ? 25 : 13;
  let off = start;

  while (off + headerSize <= end) {
    const endOffset = is64 ? readFbxUint64Safe(view, off) : view.getUint32(off, true);
    const numProps = is64 ? readFbxUint64Safe(view, off + 8) : view.getUint32(off + 4, true);
    const propListLen = is64 ? readFbxUint64Safe(view, off + 16) : view.getUint32(off + 8, true);
    const nameLen = bytes[off + headerSize - 1];

    if (endOffset === 0 && numProps === 0 && propListLen === 0 && nameLen === 0) {
      break;
    }
    if (endOffset <= off || endOffset > end) {
      throw new Error(`Invalid FBX node endOffset: ${endOffset}`);
    }
    const nameStart = off + headerSize;
    const propStart = nameStart + nameLen;
    const propEnd = propStart + propListLen;
    if (propEnd > endOffset) {
      throw new Error('FBX property list exceeds node bounds');
    }

    const nodeName = new TextDecoder('utf-8').decode(bytes.subarray(nameStart, propStart));
    const props: unknown[] = [];
    let pOff = propStart;
    for (let p = 0; p < numProps && pOff < propEnd; p++) {
      const res = readFbxBinaryProperty(bytes, view, pOff, propEnd);
      props.push(res.value);
      pOff = res.nextOffset;
    }

    let children: FbxNode[] = [];
    if (propEnd < endOffset) {
      children = parseFbxBinaryNodes(bytes, view, propEnd, endOffset, is64, depth + 1);
    }
    nodes.push({ name: nodeName, props, children });
    off = endOffset;
  }

  return nodes;
}

function cleanFbxObjectName(raw: unknown): string {
  if (typeof raw !== 'string') return '';
  const nulIdx = raw.indexOf('\x00');
  let s = nulIdx >= 0 ? raw.slice(0, nulIdx) : raw;
  const colonIdx = s.indexOf('::');
  if (colonIdx >= 0) s = s.slice(colonIdx + 2);
  return s.trim();
}

interface FbxGeometryExtract {
  name: string;
  vertices: ArrayLike<number>;
  polyIndices: ArrayLike<number>;
  normals?: ArrayLike<number>;
  normalsIndex?: ArrayLike<number>;
  normalMapping?: string;
  normalRef?: string;
  uvs?: ArrayLike<number>;
  uvsIndex?: ArrayLike<number>;
  uvMapping?: string;
  uvRef?: string;
}

function findFbxChild(node: FbxNode, name: string): FbxNode | undefined {
  return node.children.find((c) => c.name === name);
}

function extractFbxNumberArray(node: FbxNode | undefined): ArrayLike<number> | undefined {
  if (!node || node.props.length === 0) return undefined;
  const p = node.props[0];
  if (
    p instanceof Float64Array ||
    p instanceof Float32Array ||
    p instanceof Int32Array ||
    Array.isArray(p)
  ) {
    return p;
  }
  return undefined;
}

function buildFbxMeshFromExtracts(
  geometries: FbxGeometryExtract[],
  boneNames: string[],
  cageNames: string[],
  facsNames: string[],
  fallbackName: string,
  versionLabel: string,
  options?: MeshImportOptions,
  unitScaleFactor?: number,
): ImportedMeshData {
  const opts = normalizeMeshImportOptions(options);
  const warnings: MeshImportDiagnostic[] = [];
  if (
    unitScaleFactor !== undefined &&
    Number.isFinite(unitScaleFactor) &&
    unitScaleFactor > 0 &&
    opts.ScaleUnit === 'Studs'
  ) {
    const unitHint =
      Math.abs(unitScaleFactor - 100) < 1e-3
        ? 'Meters'
        : Math.abs(unitScaleFactor - 1) < 1e-3
          ? 'Centimeters'
          : Math.abs(unitScaleFactor - 2.54) < 1e-2
            ? 'Inches'
            : `${unitScaleFactor} cm/unit`;
    warnings.push({
      code: 'FBX_UNIT_SCALE_INFO',
      severity: 'info',
      message: `FBX GlobalSettings.UnitScaleFactor=${unitScaleFactor} (${unitHint}); ScaleUnit is currently "Studs".`,
    });
  }

  const outVerts: number[] = [];
  const outNorms: number[] = [];
  const outUvs: number[] = [];
  const submeshes: ImportedSubmeshRange[] = [];
  let hasAnyUv = false;
  let truncated = false;
  let firstGeoName = '';

  const maxGeos = opts.MergeMeshes ? geometries.length : Math.min(1, geometries.length);

  for (let g = 0; g < maxGeos && !truncated; g++) {
    const geo = geometries[g];
    const verts = geo.vertices;
    const polys = geo.polyIndices;
    const posCount = Math.floor(verts.length / 3);
    if (posCount === 0 || polys.length === 0) continue;
    if (!firstGeoName && geo.name) firstGeoName = geo.name;

    const submeshStart = outVerts.length / 3;
    const normals = geo.normals;
    const normalsIdx = geo.normalsIndex;
    const normMap = geo.normalMapping ?? 'ByPolygonVertex';
    const normIndexed = geo.normalRef === 'IndexToDirect' && Boolean(normalsIdx);

    const uvs = geo.uvs;
    const uvsIdx = geo.uvsIndex;
    const uvMap = geo.uvMapping ?? 'ByPolygonVertex';
    const uvIndexed = geo.uvRef === 'IndexToDirect' && Boolean(uvsIdx);
    if (uvs && uvs.length >= 2) hasAnyUv = true;

    const resolveFbxSlot = (
      mapping: string,
      polyVertIdx: number,
      ctrlPtIdx: number,
      polyIdx: number,
    ): number => {
      if (mapping === 'AllSame') return 0;
      if (mapping === 'ByPolygon') return polyIdx;
      if (mapping === 'ByPolygonVertex') return polyVertIdx;
      return ctrlPtIdx;
    };

    const readNorm = (
      polyVertIdx: number,
      ctrlPtIdx: number,
      polyIdx: number,
    ): [number, number, number] | null => {
      if (!normals || normals.length < 3) return null;
      const slot = resolveFbxSlot(normMap, polyVertIdx, ctrlPtIdx, polyIdx);
      const directIdx = normIndexed ? (normalsIdx![slot] ?? -1) : slot;
      if (directIdx < 0 || directIdx * 3 + 2 >= normals.length) return null;
      let nx = sanitizeFinite(normals[directIdx * 3], 0);
      let ny = sanitizeFinite(normals[directIdx * 3 + 1], 1);
      let nz = sanitizeFinite(normals[directIdx * 3 + 2], 0);
      const len = Math.hypot(nx, ny, nz);
      if (len > 1e-8) return [nx / len, ny / len, nz / len];
      return [0, 1, 0];
    };

    const readUv = (
      polyVertIdx: number,
      ctrlPtIdx: number,
      polyIdx: number,
    ): [number, number] => {
      if (!uvs || uvs.length < 2) return [0, 0];
      const slot = resolveFbxSlot(uvMap, polyVertIdx, ctrlPtIdx, polyIdx);
      const directIdx = uvIndexed ? (uvsIdx![slot] ?? -1) : slot;
      if (directIdx < 0 || directIdx * 2 + 1 >= uvs.length) return [0, 0];
      return [sanitizeFinite(uvs[directIdx * 2], 0), sanitizeFinite(uvs[directIdx * 2 + 1], 0)];
    };

    let polyVerts: number[] = [];
    let polySlots: number[] = [];
    let polyIdx = 0;
    let skippedOob = 0;

    for (let i = 0; i < polys.length && !truncated; i++) {
      const rawIdx = polys[i];
      const isEnd = rawIdx < 0;
      const vi = isEnd ? rawIdx ^ -1 : rawIdx;
      polyVerts.push(vi);
      polySlots.push(i);

      if (isEnd) {
        if (polyVerts.length >= 3) {
          for (let k = 1; k < polyVerts.length - 1; k++) {
            if (outVerts.length / 9 >= opts.MaxTriangles) {
              truncated = true;
              warnings.push({
                code: 'OOM_GUARD_TRUNCATED',
                severity: 'warning',
                message: `FBX triangle count exceeded cap (${opts.MaxTriangles.toLocaleString()}); remaining faces skipped.`,
              });
              break;
            }
            const i0 = polyVerts[0];
            const i1 = polyVerts[k];
            const i2 = polyVerts[k + 1];
            const s0 = polySlots[0];
            const s1 = polySlots[k];
            const s2 = polySlots[k + 1];
            if (
              i0 < 0 || i0 >= posCount ||
              i1 < 0 || i1 >= posCount ||
              i2 < 0 || i2 >= posCount
            ) {
              skippedOob++;
              continue;
            }

            const ax = sanitizeFinite(verts[i0 * 3], 0);
            const ay = sanitizeFinite(verts[i0 * 3 + 1], 0);
            const az = sanitizeFinite(verts[i0 * 3 + 2], 0);
            const bx = sanitizeFinite(verts[i1 * 3], 0);
            const by = sanitizeFinite(verts[i1 * 3 + 1], 0);
            const bz = sanitizeFinite(verts[i1 * 3 + 2], 0);
            const cx = sanitizeFinite(verts[i2 * 3], 0);
            const cy = sanitizeFinite(verts[i2 * 3 + 1], 0);
            const cz = sanitizeFinite(verts[i2 * 3 + 2], 0);
            outVerts.push(ax, ay, az, bx, by, bz, cx, cy, cz);

            const n0 = readNorm(s0, i0, polyIdx);
            const n1 = readNorm(s1, i1, polyIdx);
            const n2 = readNorm(s2, i2, polyIdx);
            if (n0 && n1 && n2) {
              outNorms.push(n0[0], n0[1], n0[2], n1[0], n1[1], n1[2], n2[0], n2[1], n2[2]);
            } else {
              const e1x = bx - ax, e1y = by - ay, e1z = bz - az;
              const e2x = cx - ax, e2y = cy - ay, e2z = cz - az;
              let nx = e1y * e2z - e1z * e2y;
              let ny = e1z * e2x - e1x * e2z;
              let nz = e1x * e2y - e1y * e2x;
              const len = Math.hypot(nx, ny, nz);
              if (Number.isFinite(len) && len > 1e-8) {
                nx /= len; ny /= len; nz /= len;
              } else {
                nx = 0; ny = 1; nz = 0;
              }
              outNorms.push(nx, ny, nz, nx, ny, nz, nx, ny, nz);
            }

            const [u0, v0] = readUv(s0, i0, polyIdx);
            const [u1, v1] = readUv(s1, i1, polyIdx);
            const [u2, v2] = readUv(s2, i2, polyIdx);
            outUvs.push(u0, v0, u1, v1, u2, v2);
          }
        }
        polyVerts = [];
        polySlots = [];
        polyIdx++;
      }
    }

    if (skippedOob > 0) {
      warnings.push({
        code: 'OOB_VERTEX_INDICES',
        severity: 'warning',
        message: `Skipped ${skippedOob} FBX triangle(s) with out-of-bounds vertex indices.`,
      });
    }

    const added = outVerts.length / 3 - submeshStart;
    if (added > 0) {
      submeshes.push({
        name: geo.name || `Geometry_${g}`,
        firstVertex: submeshStart,
        vertexCount: added,
      });
    }
  }

  return finalizeMesh(
    firstGeoName || fallbackName,
    new Float32Array(outVerts),
    new Float32Array(outNorms),
    {
      uvs: hasAnyUv ? new Float32Array(outUvs) : undefined,
      format: 'fbx',
      meshVersion: versionLabel,
      submeshes: submeshes.length > 0 ? submeshes : undefined,
      rig:
        boneNames.length > 0
          ? {
              rigType: opts.RigType !== 'None' ? opts.RigType : 'Custom',
              boneNames,
              hasSkinning: true,
              isValidR15: false,
              isValidR6: false,
              missingBones: [],
            }
          : undefined,
      cage:
        cageNames.length > 0
          ? {
              hasOuterCage: cageNames.some((c) => /_OuterCage$/i.test(c)),
              hasInnerCage: cageNames.some((c) => /_InnerCage$/i.test(c)),
              cageNames,
            }
          : undefined,
      facs:
        facsNames.length > 0
          ? {
              hasFacs: true,
              targetNames: facsNames,
              recognizedFacs: [],
              unknownTargets: facsNames,
            }
          : undefined,
      warnings,
      options: opts,
    },
  );
}

function parseFbxAsciiNumberBlock(block: string, key: string): number[] | undefined {
  const re = new RegExp(`\\b${key}\\s*:\\s*\\*\\d+\\s*\\{\\s*a\\s*:\\s*([^}]+)\\}`, 'm');
  const m = re.exec(block);
  if (!m) return undefined;
  const nums: number[] = [];
  const tokens = m[1].split(',');
  for (let i = 0; i < tokens.length; i++) {
    const t = tokens[i].trim();
    if (!t) continue;
    const v = Number(t);
    nums.push(Number.isFinite(v) ? v : 0);
  }
  return nums;
}

function parseFbxAsciiMesh(
  text: string,
  name: string,
  options?: MeshImportOptions,
): ImportedMeshData {
  const geometries: FbxGeometryExtract[] = [];
  const boneNames: string[] = [];
  const cageNames: string[] = [];
  const facsNames: string[] = [];

  const geoRe = /Geometry\s*:\s*(?:\d+\s*,\s*)?"([^"]*)"\s*,\s*"Mesh"\s*\{/g;
  let gm: RegExpExecArray | null;
  while ((gm = geoRe.exec(text)) !== null) {
    const geoName = cleanFbxObjectName(gm[1]);
    let depth = 1;
    let idx = geoRe.lastIndex;
    while (idx < text.length && depth > 0) {
      const ch = text.charCodeAt(idx);
      if (ch === 123) depth++;
      else if (ch === 125) depth--;
      idx++;
    }
    const body = text.slice(geoRe.lastIndex, idx - 1);
    const vertices = parseFbxAsciiNumberBlock(body, 'Vertices');
    const polyIndices = parseFbxAsciiNumberBlock(body, 'PolygonVertexIndex');
    if (vertices && polyIndices) {
      const normals = parseFbxAsciiNumberBlock(body, 'Normals');
      const normalsIndex = parseFbxAsciiNumberBlock(body, 'NormalsIndex');
      const uvs = parseFbxAsciiNumberBlock(body, 'UV');
      const uvsIndex = parseFbxAsciiNumberBlock(body, 'UVIndex');
      const normMapM = /LayerElementNormal[\s\S]*?MappingInformationType\s*:\s*"([^"]+)"/.exec(body);
      const normRefM = /LayerElementNormal[\s\S]*?ReferenceInformationType\s*:\s*"([^"]+)"/.exec(body);
      const uvMapM = /LayerElementUV[\s\S]*?MappingInformationType\s*:\s*"([^"]+)"/.exec(body);
      const uvRefM = /LayerElementUV[\s\S]*?ReferenceInformationType\s*:\s*"([^"]+)"/.exec(body);
      geometries.push({
        name: geoName,
        vertices,
        polyIndices,
        normals,
        normalsIndex,
        normalMapping: normMapM?.[1],
        normalRef: normRefM?.[1],
        uvs,
        uvsIndex,
        uvMapping: uvMapM?.[1],
        uvRef: uvRefM?.[1],
      });
    }
  }

  const modelRe = /Model\s*:\s*(?:\d+\s*,\s*)?"([^"]*)"\s*,\s*"([^"]*)"/g;
  let mm: RegExpExecArray | null;
  while ((mm = modelRe.exec(text)) !== null) {
    const mName = cleanFbxObjectName(mm[1]);
    const mType = mm[2];
    if (mName) {
      if ((mType === 'LimbNode' || mType === 'Limb') && !boneNames.includes(mName)) {
        boneNames.push(mName);
      }
      if (/_(Outer|Inner)Cage$/i.test(mName) && !cageNames.includes(mName)) {
        cageNames.push(mName);
      }
    }
  }

  const defRe = /Deformer\s*:\s*(?:\d+\s*,\s*)?"([^"]*)"\s*,\s*"([^"]*)"/g;
  let dm: RegExpExecArray | null;
  while ((dm = defRe.exec(text)) !== null) {
    const dName = cleanFbxObjectName(dm[1]);
    const dType = dm[2];
    if (dName && dType === 'BlendShapeChannel' && !facsNames.includes(dName)) {
      facsNames.push(dName);
    }
  }

  if (geometries.length === 0) {
    throw new Error('ASCII FBX contains no Geometry Mesh nodes');
  }

  const verM = /;\s*FBX\s+([\d.]+)/.exec(text);
  const unitM = /P\s*:\s*"UnitScaleFactor"\s*,\s*"[^"]*"\s*,\s*"[^"]*"\s*,\s*"[^"]*"\s*,\s*([+-]?\d+(?:\.\d+)?(?:[eE][+-]?\d+)?)/.exec(text);
  const unitScaleFactor = unitM ? Number(unitM[1]) : undefined;
  return buildFbxMeshFromExtracts(
    geometries,
    boneNames,
    cageNames,
    facsNames,
    name,
    verM ? `FBX ASCII ${verM[1]}` : 'FBX ASCII',
    options,
    unitScaleFactor,
  );
}

export function parseFbxMesh(
  input: Uint8Array | string,
  name = 'ImportedMesh',
  options?: MeshImportOptions,
): ImportedMeshData {
  if (typeof input === 'string') {
    return parseFbxAsciiMesh(input, name, options);
  }
  if (input.byteLength < 27) {
    throw new Error('FBX data is too short');
  }

  let isBinary = true;
  for (let i = 0; i < FBX_BINARY_MAGIC.length; i++) {
    if (input[i] !== FBX_BINARY_MAGIC.charCodeAt(i)) {
      isBinary = false;
      break;
    }
  }

  if (!isBinary) {
    const text = new TextDecoder('utf-8').decode(input);
    return parseFbxAsciiMesh(text, name, options);
  }

  const view = new DataView(input.buffer, input.byteOffset, input.byteLength);
  const version = view.getUint32(23, true);
  if (version < 7000 || version > 8000) {
    throw new Error(`Unsupported binary FBX version: ${version}`);
  }
  const is64 = version >= 7500;
  const topNodes = parseFbxBinaryNodes(input, view, 27, input.byteLength, is64);

  const objectsNode = topNodes.find((n) => n.name === 'Objects');
  if (!objectsNode) {
    throw new Error('Binary FBX missing Objects section');
  }

  const geometries: FbxGeometryExtract[] = [];
  const boneNames: string[] = [];
  const cageNames: string[] = [];
  const facsNames: string[] = [];

  for (const child of objectsNode.children) {
    if (child.name === 'Geometry') {
      const geoType = child.props[2] ?? child.props[1];
      if (geoType !== 'Mesh') continue;
      const geoName = cleanFbxObjectName(child.props[1] ?? child.props[0]);
      const vertices = extractFbxNumberArray(findFbxChild(child, 'Vertices'));
      const polyIndices = extractFbxNumberArray(findFbxChild(child, 'PolygonVertexIndex'));
      if (!vertices || !polyIndices) continue;

      const normLayer = findFbxChild(child, 'LayerElementNormal');
      const uvLayer = findFbxChild(child, 'LayerElementUV');
      geometries.push({
        name: geoName,
        vertices,
        polyIndices,
        normals: extractFbxNumberArray(normLayer ? findFbxChild(normLayer, 'Normals') : undefined),
        normalsIndex: extractFbxNumberArray(
          normLayer ? findFbxChild(normLayer, 'NormalsIndex') : undefined,
        ),
        normalMapping:
          String(
            normLayer ? (findFbxChild(normLayer, 'MappingInformationType')?.props[0] ?? '') : '',
          ) || undefined,
        normalRef:
          String(
            normLayer ? (findFbxChild(normLayer, 'ReferenceInformationType')?.props[0] ?? '') : '',
          ) || undefined,
        uvs: extractFbxNumberArray(uvLayer ? findFbxChild(uvLayer, 'UV') : undefined),
        uvsIndex: extractFbxNumberArray(uvLayer ? findFbxChild(uvLayer, 'UVIndex') : undefined),
        uvMapping:
          String(
            uvLayer ? (findFbxChild(uvLayer, 'MappingInformationType')?.props[0] ?? '') : '',
          ) || undefined,
        uvRef:
          String(
            uvLayer ? (findFbxChild(uvLayer, 'ReferenceInformationType')?.props[0] ?? '') : '',
          ) || undefined,
      });
    } else if (child.name === 'Model') {
      const mName = cleanFbxObjectName(child.props[1] ?? child.props[0]);
      const mType = String(child.props[2] ?? child.props[1] ?? '');
      if (mName) {
        if ((mType === 'LimbNode' || mType === 'Limb') && !boneNames.includes(mName)) {
          boneNames.push(mName);
        }
        if (/_(Outer|Inner)Cage$/i.test(mName) && !cageNames.includes(mName)) {
          cageNames.push(mName);
        }
      }
    } else if (child.name === 'Deformer') {
      const dName = cleanFbxObjectName(child.props[1] ?? child.props[0]);
      const dType = String(child.props[2] ?? child.props[1] ?? '');
      if (dName && dType === 'BlendShapeChannel' && !facsNames.includes(dName)) {
        facsNames.push(dName);
      }
    }
  }

  if (geometries.length === 0) {
    throw new Error('Binary FBX contains no Geometry Mesh nodes');
  }

  let unitScaleFactor: number | undefined;
  const globalSettings = topNodes.find((n) => n.name === 'GlobalSettings');
  const props70 = globalSettings ? findFbxChild(globalSettings, 'Properties70') : undefined;
  if (props70) {
    for (const pNode of props70.children) {
      if (pNode.name === 'P' && pNode.props[0] === 'UnitScaleFactor') {
        const val = Number(pNode.props[4]);
        if (Number.isFinite(val) && val > 0) unitScaleFactor = val;
        break;
      }
    }
  }

  return buildFbxMeshFromExtracts(
    geometries,
    boneNames,
    cageNames,
    facsNames,
    name,
    `FBX Binary ${version}`,
    options,
    unitScaleFactor,
  );
}

// ---------------------------------------------------------------------------
// STL (Binary + ASCII) Parser, Quality Metrics, Validation & Auto-Detection
// ---------------------------------------------------------------------------

export interface MeshQualityMetrics {
  surfaceArea: number;
  signedVolume: number;
  degenerateTriangles: number;
  openBoundaryEdges: number;
  isWatertight: boolean;
  isInsideOut: boolean;
}

export function computeMeshQualityMetrics(mesh: ImportedMeshData): MeshQualityMetrics {
  const triCount = mesh.triangleCount;
  if (triCount === 0) {
    return {
      surfaceArea: 0,
      signedVolume: 0,
      degenerateTriangles: 0,
      openBoundaryEdges: 0,
      isWatertight: false,
      isInsideOut: false,
    };
  }

  const verts = mesh.vertices;
  let surfaceArea = 0;
  let signedVolume = 0;
  let degenerateTriangles = 0;

  const trackEdges = triCount <= 50_000;
  const edgeCounts = trackEdges ? new Map<string, number>() : null;
  const qv = (x: number, y: number, z: number): string =>
    `${Math.round(x * 1e4)},${Math.round(y * 1e4)},${Math.round(z * 1e4)}`;

  for (let t = 0; t < triCount; t++) {
    const b = t * 9;
    const ax = verts[b], ay = verts[b + 1], az = verts[b + 2];
    const bx = verts[b + 3], by = verts[b + 4], bz = verts[b + 5];
    const cx = verts[b + 6], cy = verts[b + 7], cz = verts[b + 8];

    const e1x = bx - ax, e1y = by - ay, e1z = bz - az;
    const e2x = cx - ax, e2y = cy - ay, e2z = cz - az;
    const crx = e1y * e2z - e1z * e2y;
    const cry = e1z * e2x - e1x * e2z;
    const crz = e1x * e2y - e1y * e2x;
    const area = 0.5 * Math.hypot(crx, cry, crz);
    if (!Number.isFinite(area) || area < 1e-10) {
      degenerateTriangles++;
    } else {
      surfaceArea += area;
    }

    const bxcX = by * cz - bz * cy;
    const bxcY = bz * cx - bx * cz;
    const bxcZ = bx * cy - by * cx;
    const vol = (ax * bxcX + ay * bxcY + az * bxcZ) / 6;
    if (Number.isFinite(vol)) signedVolume += vol;

    if (edgeCounts) {
      const k0 = qv(ax, ay, az);
      const k1 = qv(bx, by, bz);
      const k2 = qv(cx, cy, cz);
      const pairs: [string, string][] = [[k0, k1], [k1, k2], [k2, k0]];
      for (const [u, v] of pairs) {
        if (u === v) continue;
        const ek = u < v ? `${u}|${v}` : `${v}|${u}`;
        edgeCounts.set(ek, (edgeCounts.get(ek) ?? 0) + 1);
      }
    }
  }

  let openBoundaryEdges = -1;
  if (edgeCounts) {
    openBoundaryEdges = 0;
    for (const count of edgeCounts.values()) {
      if (count === 1) openBoundaryEdges++;
    }
  }

  const isWatertight = openBoundaryEdges === 0 && triCount >= 4;
  const isInsideOut = isWatertight && signedVolume < -1e-6;

  return {
    surfaceArea,
    signedVolume,
    degenerateTriangles,
    openBoundaryEdges,
    isWatertight,
    isInsideOut,
  };
}

export function parseStlMesh(
  input: Uint8Array | string,
  name = 'ImportedMesh',
  options?: MeshImportOptions,
): ImportedMeshData {
  const opts = normalizeMeshImportOptions(options);
  const warnings: MeshImportDiagnostic[] = [];

  if (typeof input !== 'string' && input.byteLength >= 84) {
    const dv = new DataView(input.buffer, input.byteOffset, input.byteLength);
    const triCount = dv.getUint32(80, true);
    if (triCount > 0 && 84 + triCount * 50 === input.byteLength) {
      if (triCount > STUDIO_MESH_HARD_MAX_TRIANGLES) {
        throw new Error(`Binary STL triangle count out of safe bounds: ${triCount}`);
      }
      const emitTris = Math.min(triCount, opts.MaxTriangles);
      if (triCount > opts.MaxTriangles) {
        warnings.push({
          code: 'OOM_GUARD_TRUNCATED',
          severity: 'warning',
          message: `Binary STL triangle count (${triCount}) exceeded cap (${opts.MaxTriangles}); truncated.`,
        });
      }
      const outVerts = new Float32Array(emitTris * 9);
      const outNorms = new Float32Array(emitTris * 9);
      for (let t = 0; t < emitTris; t++) {
        const off = 84 + t * 50;
        let nx = dv.getFloat32(off, true);
        let ny = dv.getFloat32(off + 4, true);
        let nz = dv.getFloat32(off + 8, true);
        const ax = dv.getFloat32(off + 12, true);
        const ay = dv.getFloat32(off + 16, true);
        const az = dv.getFloat32(off + 20, true);
        const bx = dv.getFloat32(off + 24, true);
        const by = dv.getFloat32(off + 28, true);
        const bz = dv.getFloat32(off + 32, true);
        const cx = dv.getFloat32(off + 36, true);
        const cy = dv.getFloat32(off + 40, true);
        const cz = dv.getFloat32(off + 44, true);

        const vb = t * 9;
        outVerts[vb] = ax; outVerts[vb + 1] = ay; outVerts[vb + 2] = az;
        outVerts[vb + 3] = bx; outVerts[vb + 4] = by; outVerts[vb + 5] = bz;
        outVerts[vb + 6] = cx; outVerts[vb + 7] = cy; outVerts[vb + 8] = cz;

        let len = Math.hypot(nx, ny, nz);
        if (!Number.isFinite(len) || len <= 1e-8) {
          const e1x = bx - ax, e1y = by - ay, e1z = bz - az;
          const e2x = cx - ax, e2y = cy - ay, e2z = cz - az;
          nx = e1y * e2z - e1z * e2y;
          ny = e1z * e2x - e1x * e2z;
          nz = e1x * e2y - e1y * e2x;
          len = Math.hypot(nx, ny, nz);
        }
        if (Number.isFinite(len) && len > 1e-8) {
          nx /= len; ny /= len; nz /= len;
        } else {
          nx = 0; ny = 1; nz = 0;
        }
        for (let k = 0; k < 3; k++) {
          outNorms[vb + k * 3] = nx;
          outNorms[vb + k * 3 + 1] = ny;
          outNorms[vb + k * 3 + 2] = nz;
        }
      }
      return finalizeMesh(name, outVerts, outNorms, {
        format: 'stl',
        meshVersion: 'STL Binary',
        warnings,
        options: opts,
      });
    }
  }

  const text = typeof input === 'string' ? input : new TextDecoder('utf-8').decode(input);
  const outVerts: number[] = [];
  const outNorms: number[] = [];
  const lines = text.split(/\r?\n/);
  let curNorm: [number, number, number] = [0, 1, 0];
  let facetVerts: number[] = [];
  let solidName = name;
  let truncated = false;

  for (let i = 0; i < lines.length; i++) {
    const trimmed = lines[i].trim();
    if (!trimmed) continue;
    const lower = trimmed.toLowerCase();
    if (lower.startsWith('solid ') && solidName === 'ImportedMesh') {
      const label = trimmed.slice(6).trim();
      if (label) solidName = label;
    } else if (lower.startsWith('facet normal')) {
      const p = trimmed.split(/\s+/);
      const nx = parseFiniteFloat(p[2], 0);
      const ny = parseFiniteFloat(p[3], 1);
      const nz = parseFiniteFloat(p[4], 0);
      const len = Math.hypot(nx, ny, nz);
      curNorm = Number.isFinite(len) && len > 1e-8 ? [nx / len, ny / len, nz / len] : [0, 1, 0];
      facetVerts = [];
    } else if (lower.startsWith('vertex')) {
      const p = trimmed.split(/\s+/);
      if (p.length >= 4) {
        facetVerts.push(
          parseFiniteFloat(p[1], 0),
          parseFiniteFloat(p[2], 0),
          parseFiniteFloat(p[3], 0),
        );
      }
    } else if (lower.startsWith('endfacet')) {
      if (facetVerts.length >= 9) {
        if (outVerts.length / 9 >= opts.MaxTriangles) {
          if (!truncated) {
            truncated = true;
            warnings.push({
              code: 'OOM_GUARD_TRUNCATED',
              severity: 'warning',
              message: `ASCII STL triangle count exceeded cap (${opts.MaxTriangles}); remaining facets skipped.`,
            });
          }
          continue;
        }
        outVerts.push(
          facetVerts[0], facetVerts[1], facetVerts[2],
          facetVerts[3], facetVerts[4], facetVerts[5],
          facetVerts[6], facetVerts[7], facetVerts[8],
        );
        outNorms.push(
          curNorm[0], curNorm[1], curNorm[2],
          curNorm[0], curNorm[1], curNorm[2],
          curNorm[0], curNorm[1], curNorm[2],
        );
      }
      facetVerts = [];
    }
  }

  return finalizeMesh(solidName, new Float32Array(outVerts), new Float32Array(outNorms), {
    format: 'stl',
    meshVersion: 'STL ASCII',
    warnings,
    options: opts,
  });
}

export interface UvBoundsInfo {
  minU: number;
  minV: number;
  maxU: number;
  maxV: number;
  outOfRangeCount: number;
  hasTiling: boolean;
}

/**
 * Computes UV bounds and checks for tiled/out-of-range coordinates outside [0, 1].
 */
export function computeUvBoundsAndTiling(mesh: ImportedMeshData): UvBoundsInfo | null {
  const uvs = mesh.uvs;
  const vCount = mesh.vertexCount;
  if (!uvs || vCount === 0 || uvs.length < vCount * 2) return null;

  let minU = Infinity, minV = Infinity;
  let maxU = -Infinity, maxV = -Infinity;
  let outOfRangeCount = 0;

  for (let i = 0; i < vCount; i++) {
    const u = uvs[i * 2];
    const v = uvs[i * 2 + 1];
    if (!Number.isFinite(u) || !Number.isFinite(v)) {
      outOfRangeCount++;
      continue;
    }
    if (u < minU) minU = u;
    if (v < minV) minV = v;
    if (u > maxU) maxU = u;
    if (v > maxV) maxV = v;
    if (u < -1e-4 || u > 1 + 1e-4 || v < -1e-4 || v > 1 + 1e-4) {
      outOfRangeCount++;
    }
  }

  if (!Number.isFinite(minU)) {
    return { minU: 0, minV: 0, maxU: 0, maxV: 0, outOfRangeCount, hasTiling: false };
  }
  return {
    minU,
    minV,
    maxU,
    maxV,
    outOfRangeCount,
    hasTiling: outOfRangeCount > 0,
  };
}

export interface MeshValidationReport {
  passed: boolean;
  warnings: MeshImportDiagnostic[];
  errors: MeshImportDiagnostic[];
  rig?: ImportedRigInfo;
  cage?: ImportedCageInfo;
  facs?: ImportedFacsInfo;
  quality?: MeshQualityMetrics;
  uvBounds?: UvBoundsInfo;
}

export function validateMeshImport(
  mesh: ImportedMeshData,
  options?: MeshImportOptions,
): MeshValidationReport {
  const opts = normalizeMeshImportOptions(options ?? mesh.importOptions);
  const warnings: MeshImportDiagnostic[] = [...(mesh.warnings ?? [])];
  const errors: MeshImportDiagnostic[] = [...(mesh.errors ?? [])];

  if (mesh.triangleCount === 0) {
    errors.push({
      code: 'NO_TRIANGLES',
      severity: 'error',
      message: 'Mesh has zero triangles and cannot be imported as a MeshPart.',
    });
  }

  const maxAxis = Math.max(mesh.bounds.sx, mesh.bounds.sy, mesh.bounds.sz);
  if (mesh.triangleCount > 0 && maxAxis < 1e-4) {
    warnings.push({
      code: 'DEGENERATE_BOUNDS',
      severity: 'warning',
      message: 'Mesh bounding box is near-zero; consider adjusting ScaleUnit or ScaleFactor.',
    });
  }

  if (mesh.triangleCount > 0 && (!mesh.uvs || mesh.uvs.length < mesh.vertexCount * 2)) {
    warnings.push({
      code: 'UV_MISSING',
      severity: 'info',
      message: 'Mesh has no UV texture coordinates; textures will not map cleanly.',
    });
  }

  const rig = enrichRigInfo(mesh.rig, opts.RigType);
  if (opts.RigType === 'R15' || opts.RigType === 'R6') {
    if (!rig || rig.boneNames.length === 0) {
      errors.push({
        code: 'MISSING_RIG_BONES',
        severity: 'error',
        message: `RigType "${opts.RigType}" requested, but no skeleton bones were found in the mesh.`,
      });
    } else if (rig.missingBones.length > 0) {
      warnings.push({
        code: opts.RigType === 'R15' ? 'MISSING_R15_BONES' : 'MISSING_R6_BONES',
        severity: 'warning',
        message: `${opts.RigType} rig is missing ${rig.missingBones.length} bone(s): ${rig.missingBones.slice(0, 6).join(', ')}${rig.missingBones.length > 6 ? '...' : ''}.`,
      });
    }
  }

  const cage = mesh.cage;
  if (cage && cage.hasOuterCage !== cage.hasInnerCage) {
    warnings.push({
      code: 'INCOMPLETE_CAGE_PAIR',
      severity: 'warning',
      message: `Layered Clothing cage has ${cage.hasOuterCage ? '_OuterCage without _InnerCage' : '_InnerCage without _OuterCage'}.`,
    });
  }
  if (cage && (cage.hasOuterCage || cage.hasInnerCage) && mesh.triangleCount > 4000) {
    warnings.push({
      code: 'CAGE_HIGH_POLY',
      severity: 'info',
      message: `Cage mesh contains ${mesh.triangleCount.toLocaleString()} triangles (Studio recommends <= 4,000 for Layered Clothing cages).`,
    });
  }

  const facs = enrichFacsInfo(mesh.facs);
  if (facs && facs.hasFacs) {
    if (facs.recognizedFacs.length === 0 && facs.targetNames.length > 0) {
      warnings.push({
        code: 'UNRECOGNIZED_FACS_TARGETS',
        severity: 'warning',
        message: `Found ${facs.targetNames.length} morph/FACS target(s), none matching standard Studio 0.751 FaceControls names.`,
      });
    } else if (facs.unknownTargets.length > 0) {
      warnings.push({
        code: 'UNKNOWN_FACS_TARGETS',
        severity: 'info',
        message: `${facs.recognizedFacs.length} standard FACS FaceControls recognized; ${facs.unknownTargets.length} custom target(s) will be ignored by FaceControls.`,
      });
    }
  }

  const quality = computeMeshQualityMetrics(mesh);
  if (quality.degenerateTriangles > 0) {
    warnings.push({
      code: 'DEGENERATE_TRIANGLES',
      severity: 'info',
      message: `Mesh contains ${quality.degenerateTriangles} degenerate (zero-area) triangle(s).`,
    });
  }
  if (quality.isInsideOut && !opts.InvertNegativeFaces) {
    warnings.push({
      code: 'INVERTED_WINDING_DETECTED',
      severity: 'warning',
      message: 'Closed mesh has negative signed volume (inside-out winding); enable InvertNegativeFaces.',
    });
  }

  const uvBounds = computeUvBoundsAndTiling(mesh) ?? undefined;
  if (uvBounds && uvBounds.hasTiling) {
    warnings.push({
      code: 'UV_OUT_OF_RANGE',
      severity: 'info',
      message: `${uvBounds.outOfRangeCount} UV coordinate(s) lie outside [0, 1] (U: [${uvBounds.minU.toFixed(2)}, ${uvBounds.maxU.toFixed(2)}], V: [${uvBounds.minV.toFixed(2)}, ${uvBounds.maxV.toFixed(2)}]).`,
    });
  }

  return {
    passed: errors.length === 0,
    warnings,
    errors,
    rig,
    cage,
    facs,
    quality,
    uvBounds,
  };
}

export function detectMeshFormat(
  input: Uint8Array | string,
  fileName?: string,
): MeshSourceFormat {
  if (typeof input !== 'string') {
    if (input.byteLength >= 4) {
      const dv = new DataView(input.buffer, input.byteOffset, input.byteLength);
      if (dv.getUint32(0, true) === GLB_MAGIC) return 'glb';
    }
    if (input.byteLength >= FBX_BINARY_MAGIC.length) {
      let match = true;
      for (let i = 0; i < FBX_BINARY_MAGIC.length; i++) {
        if (input[i] !== FBX_BINARY_MAGIC.charCodeAt(i)) {
          match = false;
          break;
        }
      }
      if (match) return 'fbx';
    }
    const head = new TextDecoder('utf-8')
      .decode(input.subarray(0, Math.min(input.byteLength, 128)))
      .trimStart();
    if (/^version\s+\d+\.\d{2}\b/.test(head)) return 'roblox-mesh';
    if (head.startsWith('{') && /"(asset|meshes|bufferViews)"/.test(head)) return 'gltf';
    if (/^;\s*FBX\b/i.test(head) || /\bFBXHeaderExtension\s*:/.test(head)) return 'fbx';
    if (input.byteLength >= 84) {
      const dv = new DataView(input.buffer, input.byteOffset, input.byteLength);
      const triCount = dv.getUint32(80, true);
      if (triCount > 0 && 84 + triCount * 50 === input.byteLength) return 'stl';
    }
    if (/^solid\b/i.test(head) && /\bfacet\s+normal\b/i.test(head)) return 'stl';
  } else {
    const head = input.slice(0, 256).trimStart();
    if (/^version\s+\d+\.\d{2}\b/.test(head)) return 'roblox-mesh';
    if (head.startsWith('{') && /"(asset|meshes|bufferViews)"/.test(head)) return 'gltf';
    if (/^;\s*FBX\b/i.test(head) || /\bFBXHeaderExtension\s*:/.test(head)) return 'fbx';
    if (/^solid\b/i.test(head) && /\bfacet\s+normal\b/i.test(head)) return 'stl';
  }

  const lower = (fileName ?? '').toLowerCase();
  if (lower.endsWith('.glb')) return 'glb';
  if (lower.endsWith('.gltf')) return 'gltf';
  if (lower.endsWith('.fbx')) return 'fbx';
  if (lower.endsWith('.mesh')) return 'roblox-mesh';
  if (lower.endsWith('.stl')) return 'stl';
  if (lower.endsWith('.obj')) return 'obj';
  return 'unknown';
}

export function parseMeshBuffer(
  input: Uint8Array | string,
  fileName = 'ImportedMesh',
  options?: MeshImportOptions,
): ImportedMeshData {
  const baseName = fileName.replace(/\.(obj|glb|gltf|fbx|mesh|stl)$/i, '') || 'ImportedMesh';
  const fmt = detectMeshFormat(input, fileName);
  switch (fmt) {
    case 'glb': {
      const bytes = typeof input === 'string' ? new TextEncoder().encode(input) : input;
      return parseGlbMesh(bytes, baseName, options);
    }
    case 'gltf': {
      const text = typeof input === 'string' ? input : new TextDecoder('utf-8').decode(input);
      return parseGltfMesh(text, baseName, options);
    }
    case 'roblox-mesh':
      return parseRobloxMesh(input, baseName, options);
    case 'fbx':
      return parseFbxMesh(input, baseName, options);
    case 'stl':
      return parseStlMesh(input, baseName, options);
    case 'obj':
    default: {
      const text = typeof input === 'string' ? input : new TextDecoder('utf-8').decode(input);
      return parseObjMesh(text, baseName, options);
    }
  }
}

export function parseMeshScene(
  input: Uint8Array | string,
  fileName = 'ImportedMesh',
  options?: MeshImportOptions,
): ImportedMeshData[] {
  const opts = normalizeMeshImportOptions(options);
  if (opts.MergeMeshes) {
    return [parseMeshBuffer(input, fileName, opts)];
  }
  const combined = parseMeshBuffer(input, fileName, {
    ...opts,
    MergeMeshes: true,
    WorldOrigin: true,
    ScaleUnit: 'Studs',
    ScaleFactor: 1,
    InvertNegativeFaces: false,
    FlipUVs: false,
  });
  const ranges = combined.submeshes;
  if (!ranges || ranges.length <= 1) {
    return [parseMeshBuffer(input, fileName, opts)];
  }
  const parts: ImportedMeshData[] = [];
  for (let i = 0; i < ranges.length; i++) {
    const r = ranges[i];
    if (r.vertexCount < 3) continue;
    const vStart = r.firstVertex * 3;
    const vEnd = (r.firstVertex + r.vertexCount) * 3;
    const uStart = r.firstVertex * 2;
    const uEnd = (r.firstVertex + r.vertexCount) * 2;
    const cStart = r.firstVertex * 4;
    const cEnd = (r.firstVertex + r.vertexCount) * 4;
    parts.push(
      finalizeMesh(
        r.name || `${combined.name}_${i}`,
        combined.vertices.slice(vStart, vEnd),
        combined.normals.slice(vStart, vEnd),
        {
          uvs: combined.uvs ? combined.uvs.slice(uStart, uEnd) : undefined,
          colors: combined.colors ? combined.colors.slice(cStart, cEnd) : undefined,
          format: combined.format,
          meshVersion: combined.meshVersion,
          materials: r.materialName ? [{ name: r.materialName }] : combined.materials,
          rig: combined.rig,
          cage: combined.cage,
          facs: combined.facs,
          options: opts,
        },
      ),
    );
  }
  return parts.length > 0 ? parts : [parseMeshBuffer(input, fileName, opts)];
}

// ---------------------------------------------------------------------------
// Normals, Transforms, Decimation, Preview, Serializers & Studio Import Plan
// ---------------------------------------------------------------------------

export interface MeshPreviewOptions {
  yaw?: number;
  pitch?: number;
  wireframe?: boolean;
  showBounds?: boolean;
  background?: string;
  baseColor?: [number, number, number];
  maxTriangles?: number;
}

export function computeSmoothNormals(
  mesh: ImportedMeshData,
  creaseAngleDeg = 180,
): Float32Array {
  const triCount = mesh.triangleCount;
  const out = new Float32Array(triCount * 9);
  if (triCount === 0) return out;

  const verts = mesh.vertices;
  const faceNormals = new Float32Array(triCount * 3);
  const faceAreas = new Float32Array(triCount);
  const posBuckets = new Map<string, number[]>();

  const qKey = (x: number, y: number, z: number): string =>
    `${Math.round(x * 1e5)},${Math.round(y * 1e5)},${Math.round(z * 1e5)}`;

  for (let t = 0; t < triCount; t++) {
    const b = t * 9;
    const ax = verts[b], ay = verts[b + 1], az = verts[b + 2];
    const bx = verts[b + 3], by = verts[b + 4], bz = verts[b + 5];
    const cx = verts[b + 6], cy = verts[b + 7], cz = verts[b + 8];
    const e1x = bx - ax, e1y = by - ay, e1z = bz - az;
    const e2x = cx - ax, e2y = cy - ay, e2z = cz - az;
    const nx = e1y * e2z - e1z * e2y;
    const ny = e1z * e2x - e1x * e2z;
    const nz = e1x * e2y - e1y * e2x;
    const area2 = Math.hypot(nx, ny, nz);
    faceAreas[t] = area2;
    if (Number.isFinite(area2) && area2 > 1e-10) {
      faceNormals[t * 3] = nx / area2;
      faceNormals[t * 3 + 1] = ny / area2;
      faceNormals[t * 3 + 2] = nz / area2;
    } else {
      faceNormals[t * 3] = 0;
      faceNormals[t * 3 + 1] = 1;
      faceNormals[t * 3 + 2] = 0;
    }

    for (let k = 0; k < 3; k++) {
      const key = qKey(verts[b + k * 3], verts[b + k * 3 + 1], verts[b + k * 3 + 2]);
      let list = posBuckets.get(key);
      if (!list) {
        list = [];
        posBuckets.set(key, list);
      }
      list.push(t);
    }
  }

  const clampedCrease = Math.max(0, Math.min(180, sanitizeFinite(creaseAngleDeg, 180)));
  const cosCrease = Math.cos((clampedCrease * Math.PI) / 180);

  for (let t = 0; t < triCount; t++) {
    const b = t * 9;
    const fnx = faceNormals[t * 3];
    const fny = faceNormals[t * 3 + 1];
    const fnz = faceNormals[t * 3 + 2];

    for (let k = 0; k < 3; k++) {
      const key = qKey(verts[b + k * 3], verts[b + k * 3 + 1], verts[b + k * 3 + 2]);
      const adj = posBuckets.get(key);
      let sx = 0, sy = 0, sz = 0;
      if (adj) {
        for (let i = 0; i < adj.length; i++) {
          const ot = adj[i];
          const onx = faceNormals[ot * 3];
          const ony = faceNormals[ot * 3 + 1];
          const onz = faceNormals[ot * 3 + 2];
          const dot = fnx * onx + fny * ony + fnz * onz;
          if (clampedCrease >= 179.99 || dot >= cosCrease) {
            const w = faceAreas[ot] > 1e-10 ? faceAreas[ot] : 1;
            sx += onx * w;
            sy += ony * w;
            sz += onz * w;
          }
        }
      }
      const len = Math.hypot(sx, sy, sz);
      if (Number.isFinite(len) && len > 1e-8) {
        out[b + k * 3] = sx / len;
        out[b + k * 3 + 1] = sy / len;
        out[b + k * 3 + 2] = sz / len;
      } else {
        out[b + k * 3] = fnx;
        out[b + k * 3 + 1] = fny;
        out[b + k * 3 + 2] = fnz;
      }
    }
  }

  return out;
}

export interface MeshTransformOptions extends MeshImportOptions {
  recomputeSmoothNormals?: boolean;
  creaseAngleDeg?: number;
}

export function transformMesh(
  mesh: ImportedMeshData,
  options?: MeshTransformOptions,
): ImportedMeshData {
  const opts = normalizeMeshImportOptions(options);
  const verts = new Float32Array(mesh.vertices);
  const norms = options?.recomputeSmoothNormals
    ? computeSmoothNormals(mesh, options.creaseAngleDeg ?? 60)
    : new Float32Array(mesh.normals);
  const uvs = mesh.uvs ? new Float32Array(mesh.uvs) : undefined;
  const colors = mesh.colors ? new Float32Array(mesh.colors) : undefined;

  return finalizeMesh(mesh.name, verts, norms, {
    uvs,
    colors,
    format: mesh.format,
    meshVersion: mesh.meshVersion,
    materials: mesh.materials,
    submeshes: mesh.submeshes,
    rig: mesh.rig,
    cage: mesh.cage,
    facs: mesh.facs,
    options: opts,
  });
}

export function decimateMeshUniform(
  mesh: ImportedMeshData,
  targetTriangles = STUDIO_MESH_MAX_TRIANGLES,
): ImportedMeshData {
  const cap = Math.max(1, Math.floor(sanitizeFinite(targetTriangles, STUDIO_MESH_MAX_TRIANGLES)));
  if (mesh.triangleCount <= cap || mesh.triangleCount === 0) {
    return mesh;
  }

  const verts = mesh.vertices;
  const norms = mesh.normals;
  const uvs = mesh.uvs;
  const cols = mesh.colors;
  const hasUvs = Boolean(uvs && uvs.length >= mesh.vertexCount * 2);
  const hasCols = Boolean(cols && cols.length >= mesh.vertexCount * 4);

  const minX = mesh.min?.x ?? -mesh.bounds.sx * 0.5;
  const minY = mesh.min?.y ?? -mesh.bounds.sy * 0.5;
  const minZ = mesh.min?.z ?? -mesh.bounds.sz * 0.5;
  const sx = Math.max(1e-6, mesh.bounds.sx);
  const sy = Math.max(1e-6, mesh.bounds.sy);
  const sz = Math.max(1e-6, mesh.bounds.sz);

  const ratio = Math.max(0.01, Math.min(1, cap / mesh.triangleCount));
  let gridRes = Math.max(2, Math.round(Math.cbrt(mesh.vertexCount * ratio) * 1.15));

  interface Cluster {
    px: number; py: number; pz: number;
    nx: number; ny: number; nz: number;
    u: number; v: number;
    r: number; g: number; b: number; a: number;
    count: number;
  }

  let outVerts: number[] = [];
  let outNorms: number[] = [];
  let outUvs: number[] = [];
  let outCols: number[] = [];

  for (let attempt = 0; attempt < 5; attempt++) {
    const clusters = new Map<string, Cluster>();
    const triKeys = new Array<string>(mesh.vertexCount);

    for (let i = 0; i < mesh.vertexCount; i++) {
      const x = verts[i * 3];
      const y = verts[i * 3 + 1];
      const z = verts[i * 3 + 2];
      const gx = Math.min(gridRes - 1, Math.max(0, Math.floor(((x - minX) / sx) * gridRes)));
      const gy = Math.min(gridRes - 1, Math.max(0, Math.floor(((y - minY) / sy) * gridRes)));
      const gz = Math.min(gridRes - 1, Math.max(0, Math.floor(((z - minZ) / sz) * gridRes)));
      const key = `${gx},${gy},${gz}`;
      triKeys[i] = key;

      let cl = clusters.get(key);
      if (!cl) {
        cl = { px: 0, py: 0, pz: 0, nx: 0, ny: 0, nz: 0, u: 0, v: 0, r: 0, g: 0, b: 0, a: 0, count: 0 };
        clusters.set(key, cl);
      }
      cl.px += x; cl.py += y; cl.pz += z;
      cl.nx += norms[i * 3]; cl.ny += norms[i * 3 + 1]; cl.nz += norms[i * 3 + 2];
      if (hasUvs) { cl.u += uvs![i * 2]; cl.v += uvs![i * 2 + 1]; }
      if (hasCols) {
        cl.r += cols![i * 4]; cl.g += cols![i * 4 + 1];
        cl.b += cols![i * 4 + 2]; cl.a += cols![i * 4 + 3];
      }
      cl.count++;
    }

    for (const cl of clusters.values()) {
      const inv = 1 / cl.count;
      cl.px *= inv; cl.py *= inv; cl.pz *= inv;
      const nLen = Math.hypot(cl.nx, cl.ny, cl.nz);
      if (Number.isFinite(nLen) && nLen > 1e-8) {
        cl.nx /= nLen; cl.ny /= nLen; cl.nz /= nLen;
      } else {
        cl.nx = 0; cl.ny = 1; cl.nz = 0;
      }
      cl.u *= inv; cl.v *= inv;
      cl.r *= inv; cl.g *= inv; cl.b *= inv; cl.a *= inv;
    }

    outVerts = [];
    outNorms = [];
    outUvs = [];
    outCols = [];
    const seenTris = new Set<string>();

    for (let t = 0; t < mesh.triangleCount; t++) {
      const k0 = triKeys[t * 3];
      const k1 = triKeys[t * 3 + 1];
      const k2 = triKeys[t * 3 + 2];
      if (k0 === k1 || k1 === k2 || k2 === k0) continue;
      const triSig = `${k0}|${k1}|${k2}`;
      if (seenTris.has(triSig)) continue;
      seenTris.add(triSig);

      const c0 = clusters.get(k0)!;
      const c1 = clusters.get(k1)!;
      const c2 = clusters.get(k2)!;
      outVerts.push(c0.px, c0.py, c0.pz, c1.px, c1.py, c1.pz, c2.px, c2.py, c2.pz);
      outNorms.push(c0.nx, c0.ny, c0.nz, c1.nx, c1.ny, c1.nz, c2.nx, c2.ny, c2.nz);
      if (hasUvs) outUvs.push(c0.u, c0.v, c1.u, c1.v, c2.u, c2.v);
      if (hasCols) {
        outCols.push(
          c0.r, c0.g, c0.b, c0.a,
          c1.r, c1.g, c1.b, c1.a,
          c2.r, c2.g, c2.b, c2.a,
        );
      }
    }

    if (outVerts.length / 9 <= cap || gridRes <= 2) break;
    gridRes = Math.max(2, Math.floor(gridRes * 0.65));
  }

  return finalizeMesh(
    mesh.name,
    new Float32Array(outVerts),
    new Float32Array(outNorms),
    {
      uvs: hasUvs ? new Float32Array(outUvs) : undefined,
      colors: hasCols ? new Float32Array(outCols) : undefined,
      format: mesh.format,
      meshVersion: mesh.meshVersion,
      materials: mesh.materials,
      rig: mesh.rig,
      cage: mesh.cage,
      facs: mesh.facs,
      warnings: [
        {
          code: 'MESH_DECIMATED',
          severity: 'info',
          message: `Decimated mesh from ${mesh.triangleCount.toLocaleString()} to ${(outVerts.length / 9).toLocaleString()} triangles.`,
        },
      ],
      options: mesh.importOptions,
    },
  );
}

export function renderMeshPreviewToCanvas(
  mesh: ImportedMeshData,
  canvas: HTMLCanvasElement | null | undefined,
  options?: MeshPreviewOptions,
): boolean {
  if (!canvas || typeof canvas.getContext !== 'function') return false;
  const ctx = canvas.getContext('2d');
  if (!ctx) return false;

  const w = Math.max(1, canvas.width || 240);
  const h = Math.max(1, canvas.height || 180);
  const bg = options?.background ?? '#1e2024';
  ctx.fillStyle = bg;
  ctx.fillRect(0, 0, w, h);

  if (mesh.triangleCount === 0) return true;

  const yaw = sanitizeFinite(options?.yaw ?? 0.65, 0.65);
  const pitch = sanitizeFinite(options?.pitch ?? 0.35, 0.35);
  const cy = Math.cos(yaw), sy = Math.sin(yaw);
  const cp = Math.cos(pitch), sp = Math.sin(pitch);

  const radius = Math.max(
    1e-4,
    0.5 * Math.hypot(mesh.bounds.sx, mesh.bounds.sy, mesh.bounds.sz),
  );
  const camDist = radius * 2.8;
  const focal = Math.min(w, h) * 0.85;
  const cx = mesh.importOptions?.WorldOrigin && mesh.origin ? mesh.origin.x : 0;
  const cy0 = mesh.importOptions?.WorldOrigin && mesh.origin ? mesh.origin.y : 0;
  const cz = mesh.importOptions?.WorldOrigin && mesh.origin ? mesh.origin.z : 0;

  const project = (x: number, y: number, z: number): [number, number, number] => {
    const dx = x - cx;
    const dy = y - cy0;
    const dz = z - cz;
    const rx = dx * cy - dz * sy;
    const rz1 = dx * sy + dz * cy;
    const ry = dy * cp - rz1 * sp;
    const rz = dy * sp + rz1 * cp + camDist;
    const inv = focal / Math.max(1e-3, rz);
    return [w * 0.5 + rx * inv, h * 0.5 - ry * inv, rz];
  };

  const maxDrawTris = Math.max(1, Math.min(mesh.triangleCount, options?.maxTriangles ?? 4000));
  const step = Math.max(1, Math.floor(mesh.triangleCount / maxDrawTris));
  const [br, bgc, bb] = options?.baseColor ?? [163, 178, 198];

  interface DrawTri {
    ax: number; ay: number;
    bx: number; by: number;
    cx: number; cy: number;
    depth: number;
    shade: number;
    r: number; g: number; b: number;
  }
  const tris: DrawTri[] = [];
  const verts = mesh.vertices;
  const norms = mesh.normals;
  const cols = mesh.colors;

  for (let t = 0; t < mesh.triangleCount; t += step) {
    const b = t * 9;
    const p0 = project(verts[b], verts[b + 1], verts[b + 2]);
    const p1 = project(verts[b + 3], verts[b + 4], verts[b + 5]);
    const p2 = project(verts[b + 6], verts[b + 7], verts[b + 8]);
    const cross2d = (p1[0] - p0[0]) * (p2[1] - p0[1]) - (p1[1] - p0[1]) * (p2[0] - p0[0]);
    if (!options?.wireframe && cross2d > 0) continue;

    const nx = (norms[b] + norms[b + 3] + norms[b + 6]) / 3;
    const ny = (norms[b + 1] + norms[b + 4] + norms[b + 7]) / 3;
    const nz = (norms[b + 2] + norms[b + 5] + norms[b + 8]) / 3;
    const ndl = Math.max(0, nx * 0.45 + ny * 0.75 + nz * 0.48);
    const shade = 0.25 + 0.75 * ndl;

    let trR = br, trG = bgc, trB = bb;
    if (cols && t * 12 + 11 < cols.length) {
      const cb = t * 12;
      trR = ((cols[cb] + cols[cb + 4] + cols[cb + 8]) / 3) * 255;
      trG = ((cols[cb + 1] + cols[cb + 5] + cols[cb + 9]) / 3) * 255;
      trB = ((cols[cb + 2] + cols[cb + 6] + cols[cb + 10]) / 3) * 255;
    }

    tris.push({
      ax: p0[0], ay: p0[1],
      bx: p1[0], by: p1[1],
      cx: p2[0], cy: p2[1],
      depth: (p0[2] + p1[2] + p2[2]) / 3,
      shade,
      r: trR, g: trG, b: trB,
    });
  }

  tris.sort((a, b) => b.depth - a.depth);
  for (let i = 0; i < tris.length; i++) {
    const tr = tris[i];
    ctx.beginPath();
    ctx.moveTo(tr.ax, tr.ay);
    ctx.lineTo(tr.bx, tr.by);
    ctx.lineTo(tr.cx, tr.cy);
    ctx.closePath();
    if (!options?.wireframe) {
      const r = Math.min(255, Math.max(0, Math.round(tr.r * tr.shade)));
      const g = Math.min(255, Math.max(0, Math.round(tr.g * tr.shade)));
      const b = Math.min(255, Math.max(0, Math.round(tr.b * tr.shade)));
      ctx.fillStyle = `rgb(${r},${g},${b})`;
      ctx.fill();
    } else {
      ctx.strokeStyle = 'rgba(110, 195, 255, 0.85)';
      ctx.lineWidth = 1;
      ctx.stroke();
    }
  }

  if (options?.showBounds && mesh.min && mesh.max) {
    const { x: x0, y: y0, z: z0 } = mesh.min;
    const { x: x1, y: y1, z: z1 } = mesh.max;
    const corners = [
      project(x0, y0, z0), project(x1, y0, z0), project(x1, y1, z0), project(x0, y1, z0),
      project(x0, y0, z1), project(x1, y0, z1), project(x1, y1, z1), project(x0, y1, z1),
    ];
    const edges: [number, number][] = [
      [0, 1], [1, 2], [2, 3], [3, 0],
      [4, 5], [5, 6], [6, 7], [7, 4],
      [0, 4], [1, 5], [2, 6], [3, 7],
    ];
    ctx.strokeStyle = 'rgba(0, 162, 255, 0.65)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    for (const [a, b] of edges) {
      ctx.moveTo(corners[a][0], corners[a][1]);
      ctx.lineTo(corners[b][0], corners[b][1]);
    }
    ctx.stroke();
  }

  return true;
}

export function serializeRobloxMeshV2(mesh: ImportedMeshData): Uint8Array {
  const numVerts = mesh.vertexCount;
  const numFaces = mesh.triangleCount;
  if (numVerts > STUDIO_MESH_HARD_MAX_VERTICES || numFaces > STUDIO_MESH_HARD_MAX_TRIANGLES) {
    throw new Error(`Mesh exceeds safe Roblox Mesh v2 serialization limits (${numVerts} verts, ${numFaces} faces)`);
  }

  const headerPrefix = new TextEncoder().encode('version 2.00\n');
  const sizeofHeader = 12;
  const sizeofVertex = 40;
  const sizeofFace = 12;
  const totalBytes =
    headerPrefix.byteLength + sizeofHeader + numVerts * sizeofVertex + numFaces * sizeofFace;

  const out = new Uint8Array(totalBytes);
  out.set(headerPrefix, 0);
  const dv = new DataView(out.buffer, out.byteOffset, out.byteLength);

  let off = headerPrefix.byteLength;
  dv.setUint16(off, sizeofHeader, true);
  dv.setUint8(off + 2, sizeofVertex);
  dv.setUint8(off + 3, sizeofFace);
  dv.setUint32(off + 4, numVerts, true);
  dv.setUint32(off + 8, numFaces, true);
  off += sizeofHeader;

  const verts = mesh.vertices;
  const norms = mesh.normals;
  const uvs = mesh.uvs;
  const cols = mesh.colors;
  const tangents = computeMeshTangents(mesh);

  const packSnorm8 = (v: number): number =>
    Math.max(-127, Math.min(127, Math.round(sanitizeFinite(v, 0) * 127)));
  const packUnorm8 = (v: number): number =>
    Math.max(0, Math.min(255, Math.round(sanitizeFinite(v, 1) * 255)));

  for (let vi = 0; vi < numVerts; vi++) {
    const vOff = off + vi * sizeofVertex;
    dv.setFloat32(vOff, sanitizeFinite(verts[vi * 3], 0), true);
    dv.setFloat32(vOff + 4, sanitizeFinite(verts[vi * 3 + 1], 0), true);
    dv.setFloat32(vOff + 8, sanitizeFinite(verts[vi * 3 + 2], 0), true);

    dv.setFloat32(vOff + 12, sanitizeFinite(norms[vi * 3], 0), true);
    dv.setFloat32(vOff + 16, sanitizeFinite(norms[vi * 3 + 1], 1), true);
    dv.setFloat32(vOff + 20, sanitizeFinite(norms[vi * 3 + 2], 0), true);

    const u = uvs && vi * 2 + 1 < uvs.length ? sanitizeFinite(uvs[vi * 2], 0) : 0;
    const v = uvs && vi * 2 + 1 < uvs.length ? sanitizeFinite(uvs[vi * 2 + 1], 0) : 0;
    dv.setFloat32(vOff + 24, u, true);
    dv.setFloat32(vOff + 28, v, true);

    dv.setInt8(vOff + 32, packSnorm8(tangents[vi * 4]));
    dv.setInt8(vOff + 33, packSnorm8(tangents[vi * 4 + 1]));
    dv.setInt8(vOff + 34, packSnorm8(tangents[vi * 4 + 2]));
    dv.setInt8(vOff + 35, tangents[vi * 4 + 3] >= 0 ? 127 : -127);

    if (cols && vi * 4 + 3 < cols.length) {
      dv.setUint8(vOff + 36, packUnorm8(cols[vi * 4]));
      dv.setUint8(vOff + 37, packUnorm8(cols[vi * 4 + 1]));
      dv.setUint8(vOff + 38, packUnorm8(cols[vi * 4 + 2]));
      dv.setUint8(vOff + 39, packUnorm8(cols[vi * 4 + 3]));
    } else {
      dv.setUint8(vOff + 36, 255);
      dv.setUint8(vOff + 37, 255);
      dv.setUint8(vOff + 38, 255);
      dv.setUint8(vOff + 39, 255);
    }
  }

  off += numVerts * sizeofVertex;
  for (let f = 0; f < numFaces; f++) {
    const fOff = off + f * sizeofFace;
    dv.setUint32(fOff, f * 3, true);
    dv.setUint32(fOff + 4, f * 3 + 1, true);
    dv.setUint32(fOff + 8, f * 3 + 2, true);
  }

  return out;
}

export function serializeObjMesh(mesh: ImportedMeshData): string {
  const lines: string[] = [];
  const safeName = (mesh.name || 'ImportedMesh').replace(/[\r\n]+/g, ' ').trim();
  lines.push('# Exported by Roblox Studio Mesh Importer');
  lines.push(`o ${safeName}`);

  const verts = mesh.vertices;
  const norms = mesh.normals;
  const uvs = mesh.uvs;
  const cols = mesh.colors;
  const vCount = mesh.vertexCount;
  const tCount = mesh.triangleCount;
  const hasUvs = Boolean(uvs && uvs.length >= vCount * 2);
  const hasCols = Boolean(cols && cols.length >= vCount * 4);

  const fmt = (n: number): string => {
    const f = sanitizeFinite(n, 0);
    return Number.isInteger(f) ? String(f) : f.toFixed(6).replace(/\.?0+$/, '');
  };

  for (let i = 0; i < vCount; i++) {
    const x = fmt(verts[i * 3]);
    const y = fmt(verts[i * 3 + 1]);
    const z = fmt(verts[i * 3 + 2]);
    if (hasCols) {
      lines.push(`v ${x} ${y} ${z} ${fmt(cols![i * 4])} ${fmt(cols![i * 4 + 1])} ${fmt(cols![i * 4 + 2])}`);
    } else {
      lines.push(`v ${x} ${y} ${z}`);
    }
  }

  if (hasUvs) {
    for (let i = 0; i < vCount; i++) {
      lines.push(`vt ${fmt(uvs![i * 2])} ${fmt(uvs![i * 2 + 1])}`);
    }
  }

  for (let i = 0; i < vCount; i++) {
    lines.push(`vn ${fmt(norms[i * 3])} ${fmt(norms[i * 3 + 1])} ${fmt(norms[i * 3 + 2])}`);
  }

  const subByStart = new Map<number, ImportedSubmeshRange>();
  if (mesh.submeshes) {
    for (const sm of mesh.submeshes) {
      subByStart.set(sm.firstVertex, sm);
    }
  }

  for (let t = 0; t < tCount; t++) {
    const v0 = t * 3;
    const sm = subByStart.get(v0);
    if (sm) {
      if (sm.name) lines.push(`g ${sm.name.replace(/[\r\n]+/g, ' ').trim()}`);
      if (sm.materialName) lines.push(`usemtl ${sm.materialName.replace(/[\r\n]+/g, ' ').trim()}`);
    }
    const a = v0 + 1;
    const b = v0 + 2;
    const c = v0 + 3;
    if (hasUvs) {
      lines.push(`f ${a}/${a}/${a} ${b}/${b}/${b} ${c}/${c}/${c}`);
    } else {
      lines.push(`f ${a}//${a} ${b}//${b} ${c}//${c}`);
    }
  }

  return lines.join('\n') + '\n';
}

/**
 * Computes per-vertex tangent vectors (x, y, z, w handedness) suitable for
 * PBR normal mapping. Uses triangle UVs when available, otherwise falls back
 * to a deterministic orthonormal frame derived from each vertex normal.
 */
export function computeMeshTangents(mesh: ImportedMeshData): Float32Array {
  const vCount = mesh.vertexCount;
  const out = new Float32Array(vCount * 4);
  if (vCount === 0) return out;

  const verts = mesh.vertices;
  const norms = mesh.normals;
  const uvs = mesh.uvs;
  const hasUvs = Boolean(uvs && uvs.length >= vCount * 2);

  for (let t = 0; t < mesh.triangleCount; t++) {
    const vb = t * 9;
    const ub = t * 6;
    let tx = 1, ty = 0, tz = 0;
    let bx = 0, by = 1, bz = 0;
    let fromUv = false;

    if (hasUvs) {
      const du1 = uvs![ub + 2] - uvs![ub];
      const dv1 = uvs![ub + 3] - uvs![ub + 1];
      const du2 = uvs![ub + 4] - uvs![ub];
      const dv2 = uvs![ub + 5] - uvs![ub + 1];
      const det = du1 * dv2 - du2 * dv1;
      if (Number.isFinite(det) && Math.abs(det) > 1e-8) {
        const inv = 1 / det;
        const e1x = verts[vb + 3] - verts[vb];
        const e1y = verts[vb + 4] - verts[vb + 1];
        const e1z = verts[vb + 5] - verts[vb + 2];
        const e2x = verts[vb + 6] - verts[vb];
        const e2y = verts[vb + 7] - verts[vb + 1];
        const e2z = verts[vb + 8] - verts[vb + 2];
        tx = (e1x * dv2 - e2x * dv1) * inv;
        ty = (e1y * dv2 - e2y * dv1) * inv;
        tz = (e1z * dv2 - e2z * dv1) * inv;
        bx = (e2x * du1 - e1x * du2) * inv;
        by = (e2y * du1 - e1y * du2) * inv;
        bz = (e2z * du1 - e1z * du2) * inv;
        fromUv = true;
      }
    }

    for (let k = 0; k < 3; k++) {
      const vi = t * 3 + k;
      const nx = sanitizeFinite(norms[vi * 3], 0);
      const ny = sanitizeFinite(norms[vi * 3 + 1], 1);
      const nz = sanitizeFinite(norms[vi * 3 + 2], 0);

      let lx = tx, ly = ty, lz = tz;
      if (!fromUv) {
        const ax = Math.abs(nx) < 0.9 ? 1 : 0;
        const ay = Math.abs(nx) < 0.9 ? 0 : 1;
        lx = ny * 0 - nz * ay;
        ly = nz * ax - nx * 0;
        lz = nx * ay - ny * ax;
      } else {
        // Gram-Schmidt orthogonalize tangent against vertex normal
        const dot = nx * lx + ny * ly + nz * lz;
        lx -= nx * dot;
        ly -= ny * dot;
        lz -= nz * dot;
      }

      const len = Math.hypot(lx, ly, lz);
      if (Number.isFinite(len) && len > 1e-8) {
        lx /= len; ly /= len; lz /= len;
      } else {
        lx = 1; ly = 0; lz = 0;
      }

      let w = 1;
      if (fromUv) {
        const cx = ny * lz - nz * ly;
        const cy = nz * lx - nx * lz;
        const cz = nx * ly - ny * lx;
        w = cx * bx + cy * by + cz * bz < 0 ? -1 : 1;
      }

      out[vi * 4] = lx;
      out[vi * 4 + 1] = ly;
      out[vi * 4 + 2] = lz;
      out[vi * 4 + 3] = w;
    }
  }

  return out;
}

/**
 * Serializes an ImportedMeshData into ASCII STL text.
 */
export function serializeStlAscii(mesh: ImportedMeshData): string {
  const safeName = (mesh.name || 'ImportedMesh').replace(/[\r\n]+/g, ' ').trim();
  const lines: string[] = [`solid ${safeName}`];
  const verts = mesh.vertices;
  const norms = mesh.normals;

  const fmt = (n: number): string => {
    const f = sanitizeFinite(n, 0);
    return Number.isInteger(f) ? String(f) : f.toFixed(6).replace(/\.?0+$/, '');
  };

  for (let t = 0; t < mesh.triangleCount; t++) {
    const b = t * 9;
    let nx = (norms[b] + norms[b + 3] + norms[b + 6]) / 3;
    let ny = (norms[b + 1] + norms[b + 4] + norms[b + 7]) / 3;
    let nz = (norms[b + 2] + norms[b + 5] + norms[b + 8]) / 3;
    const len = Math.hypot(nx, ny, nz);
    if (Number.isFinite(len) && len > 1e-8) {
      nx /= len; ny /= len; nz /= len;
    } else {
      nx = 0; ny = 1; nz = 0;
    }
    lines.push(`  facet normal ${fmt(nx)} ${fmt(ny)} ${fmt(nz)}`);
    lines.push('    outer loop');
    for (let k = 0; k < 3; k++) {
      lines.push(
        `      vertex ${fmt(verts[b + k * 3])} ${fmt(verts[b + k * 3 + 1])} ${fmt(verts[b + k * 3 + 2])}`,
      );
    }
    lines.push('    endloop');
    lines.push('  endfacet');
  }

  lines.push(`endsolid ${safeName}`);
  return lines.join('\n') + '\n';
}

/**
 * Serializes an ImportedMeshData into a binary STL buffer (80-byte header +
 * u32 triangle count + 50-byte little-endian facets).
 */
export function serializeStlBinary(mesh: ImportedMeshData): Uint8Array {
  const numTris = mesh.triangleCount;
  if (numTris > STUDIO_MESH_HARD_MAX_TRIANGLES) {
    throw new Error(`Mesh triangle count (${numTris}) exceeds safe STL serialization limit`);
  }

  const out = new Uint8Array(84 + numTris * 50);
  const headerStr = `Roblox Studio Mesh Importer: ${mesh.name || 'ImportedMesh'}`.slice(0, 80);
  for (let i = 0; i < headerStr.length; i++) {
    out[i] = headerStr.charCodeAt(i) & 0x7f;
  }
  const dv = new DataView(out.buffer);
  dv.setUint32(80, numTris, true);

  const verts = mesh.vertices;
  const norms = mesh.normals;
  for (let t = 0; t < numTris; t++) {
    const vb = t * 9;
    let nx = (norms[vb] + norms[vb + 3] + norms[vb + 6]) / 3;
    let ny = (norms[vb + 1] + norms[vb + 4] + norms[vb + 7]) / 3;
    let nz = (norms[vb + 2] + norms[vb + 5] + norms[vb + 8]) / 3;
    const len = Math.hypot(nx, ny, nz);
    if (Number.isFinite(len) && len > 1e-8) {
      nx /= len; ny /= len; nz /= len;
    } else {
      nx = 0; ny = 1; nz = 0;
    }

    const off = 84 + t * 50;
    dv.setFloat32(off, nx, true);
    dv.setFloat32(off + 4, ny, true);
    dv.setFloat32(off + 8, nz, true);

    for (let k = 0; k < 9; k++) {
      dv.setFloat32(off + 12 + k * 4, sanitizeFinite(verts[vb + k], 0), true);
    }
    dv.setUint16(off + 48, 0, true);
  }

  return out;
}

export function serializeGlbMesh(mesh: ImportedMeshData): Uint8Array {
  const vCount = mesh.vertexCount;
  if (vCount > STUDIO_MESH_HARD_MAX_VERTICES) {
    throw new Error(`Mesh vertex count (${vCount}) exceeds safe GLB serialization limit`);
  }

  const posBytes = new Uint8Array(vCount * 12);
  const posDv = new DataView(posBytes.buffer);
  let minX = Infinity, minY = Infinity, minZ = Infinity;
  let maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity;
  for (let i = 0; i < vCount; i++) {
    const x = sanitizeFinite(mesh.vertices[i * 3], 0);
    const y = sanitizeFinite(mesh.vertices[i * 3 + 1], 0);
    const z = sanitizeFinite(mesh.vertices[i * 3 + 2], 0);
    posDv.setFloat32(i * 12, x, true);
    posDv.setFloat32(i * 12 + 4, y, true);
    posDv.setFloat32(i * 12 + 8, z, true);
    if (x < minX) minX = x;
    if (y < minY) minY = y;
    if (z < minZ) minZ = z;
    if (x > maxX) maxX = x;
    if (y > maxY) maxY = y;
    if (z > maxZ) maxZ = z;
  }
  if (vCount === 0) {
    minX = minY = minZ = 0;
    maxX = maxY = maxZ = 0;
  }

  const normBytes = new Uint8Array(vCount * 12);
  const normDv = new DataView(normBytes.buffer);
  for (let i = 0; i < vCount; i++) {
    normDv.setFloat32(i * 12, sanitizeFinite(mesh.normals[i * 3], 0), true);
    normDv.setFloat32(i * 12 + 4, sanitizeFinite(mesh.normals[i * 3 + 1], 1), true);
    normDv.setFloat32(i * 12 + 8, sanitizeFinite(mesh.normals[i * 3 + 2], 0), true);
  }

  const hasUvs = Boolean(mesh.uvs && mesh.uvs.length >= vCount * 2);
  const hasCols = Boolean(mesh.colors && mesh.colors.length >= vCount * 4);

  const chunks: Uint8Array[] = [posBytes, normBytes];
  const bufferViews: Array<{ buffer: number; byteOffset: number; byteLength: number }> = [];
  const accessors: Array<Record<string, unknown>> = [];
  const attributes: Record<string, number> = {};

  let binOffset = 0;
  const pushView = (data: Uint8Array): number => {
    const idx = bufferViews.length;
    bufferViews.push({ buffer: 0, byteOffset: binOffset, byteLength: data.byteLength });
    binOffset += data.byteLength;
    return idx;
  };

  const posBv = pushView(posBytes);
  attributes.POSITION = accessors.length;
  accessors.push({
    bufferView: posBv,
    componentType: 5126,
    count: vCount,
    type: 'VEC3',
    min: [minX, minY, minZ],
    max: [maxX, maxY, maxZ],
  });

  const normBv = pushView(normBytes);
  attributes.NORMAL = accessors.length;
  accessors.push({
    bufferView: normBv,
    componentType: 5126,
    count: vCount,
    type: 'VEC3',
  });

  if (hasUvs) {
    const uvBytes = new Uint8Array(vCount * 8);
    const uvDv = new DataView(uvBytes.buffer);
    for (let i = 0; i < vCount; i++) {
      uvDv.setFloat32(i * 8, sanitizeFinite(mesh.uvs![i * 2], 0), true);
      uvDv.setFloat32(i * 8 + 4, sanitizeFinite(mesh.uvs![i * 2 + 1], 0), true);
    }
    chunks.push(uvBytes);
    const uvBv = pushView(uvBytes);
    attributes.TEXCOORD_0 = accessors.length;
    accessors.push({
      bufferView: uvBv,
      componentType: 5126,
      count: vCount,
      type: 'VEC2',
    });
  }

  if (hasCols) {
    const colBytes = new Uint8Array(vCount * 16);
    const colDv = new DataView(colBytes.buffer);
    for (let i = 0; i < vCount; i++) {
      colDv.setFloat32(i * 16, sanitizeFinite(mesh.colors![i * 4], 1), true);
      colDv.setFloat32(i * 16 + 4, sanitizeFinite(mesh.colors![i * 4 + 1], 1), true);
      colDv.setFloat32(i * 16 + 8, sanitizeFinite(mesh.colors![i * 4 + 2], 1), true);
      colDv.setFloat32(i * 16 + 12, sanitizeFinite(mesh.colors![i * 4 + 3], 1), true);
    }
    chunks.push(colBytes);
    const colBv = pushView(colBytes);
    attributes.COLOR_0 = accessors.length;
    accessors.push({
      bufferView: colBv,
      componentType: 5126,
      count: vCount,
      type: 'VEC4',
    });
  }

  const binPad = (4 - (binOffset % 4)) % 4;
  const binChunk = new Uint8Array(binOffset + binPad);
  let cursor = 0;
  for (const ch of chunks) {
    binChunk.set(ch, cursor);
    cursor += ch.byteLength;
  }

  const gltfJson = {
    asset: { version: '2.0', generator: 'Roblox Studio Mesh Importer' },
    scene: 0,
    scenes: [{ nodes: [0] }],
    nodes: [{ name: mesh.name || 'ImportedMesh', mesh: 0 }],
    meshes: [{ name: mesh.name || 'ImportedMesh', primitives: [{ mode: 4, attributes }] }],
    buffers: [{ byteLength: binOffset }],
    bufferViews,
    accessors,
  };

  const jsonRaw = new TextEncoder().encode(JSON.stringify(gltfJson));
  const jsonPad = (4 - (jsonRaw.byteLength % 4)) % 4;
  const jsonChunk = new Uint8Array(jsonRaw.byteLength + jsonPad);
  jsonChunk.set(jsonRaw, 0);
  jsonChunk.fill(0x20, jsonRaw.byteLength);

  const totalLength = 12 + 8 + jsonChunk.byteLength + 8 + binChunk.byteLength;
  const out = new Uint8Array(totalLength);
  const dv = new DataView(out.buffer);
  dv.setUint32(0, GLB_MAGIC, true);
  dv.setUint32(4, 2, true);
  dv.setUint32(8, totalLength, true);

  dv.setUint32(12, jsonChunk.byteLength, true);
  dv.setUint32(16, GLB_CHUNK_JSON, true);
  out.set(jsonChunk, 20);

  const binHeaderOff = 20 + jsonChunk.byteLength;
  dv.setUint32(binHeaderOff, binChunk.byteLength, true);
  dv.setUint32(binHeaderOff + 4, GLB_CHUNK_BIN, true);
  out.set(binChunk, binHeaderOff + 8);

  return out;
}

function encodeBase64Bytes(bytes: Uint8Array): string {
  if (typeof Buffer !== 'undefined') {
    return Buffer.from(bytes.buffer, bytes.byteOffset, bytes.byteLength).toString('base64');
  }
  let binary = '';
  const chunk = 0x8000;
  for (let i = 0; i < bytes.length; i += chunk) {
    binary += String.fromCharCode(...bytes.subarray(i, Math.min(bytes.length, i + chunk)));
  }
  return btoa(binary);
}

/**
 * Serializes an ImportedMeshData into a standalone .gltf 2.0 JSON document
 * with an embedded base64 data URI buffer.
 */
export function serializeGltfMesh(mesh: ImportedMeshData): string {
  const glb = serializeGlbMesh(mesh);
  const dv = new DataView(glb.buffer, glb.byteOffset, glb.byteLength);
  const jsonLen = dv.getUint32(12, true);
  const jsonText = new TextDecoder('utf-8').decode(glb.subarray(20, 20 + jsonLen)).trim();
  const binHdrOff = 20 + jsonLen;
  const binLen = dv.getUint32(binHdrOff, true);
  const binBytes = glb.subarray(binHdrOff + 8, binHdrOff + 8 + binLen);

  const parsed = JSON.parse(jsonText) as {
    buffers?: Array<{ byteLength: number; uri?: string }>;
  };
  const actualByteLen = parsed.buffers?.[0]?.byteLength ?? binBytes.byteLength;
  const trimmedBin = binBytes.subarray(0, actualByteLen);
  if (parsed.buffers && parsed.buffers[0]) {
    parsed.buffers[0].uri = `data:application/octet-stream;base64,${encodeBase64Bytes(trimmedBin)}`;
  }
  return JSON.stringify(parsed, null, 2);
}

export interface MeshHeaderMetadata {
  format: MeshSourceFormat;
  version?: string;
  declaredVertices?: number;
  declaredTriangles?: number;
  byteLength: number;
}

/**
 * Fast header-only mesh metadata inspector (avoids full geometry allocation
 * when validating file sizes or rendering file picker badges).
 */
export function readMeshMetadata(
  input: Uint8Array | string,
  fileName?: string,
): MeshHeaderMetadata {
  const bytes = typeof input === 'string' ? new TextEncoder().encode(input) : input;
  const format = detectMeshFormat(bytes, fileName);
  const base: MeshHeaderMetadata = { format, byteLength: bytes.byteLength };

  if (format === 'roblox-mesh' && bytes.byteLength >= 13) {
    let nlIdx = -1;
    for (let i = 0; i < Math.min(bytes.byteLength, 32); i++) {
      if (bytes[i] === 0x0a) { nlIdx = i; break; }
    }
    if (nlIdx > 0) {
      const hdr = new TextDecoder('utf-8').decode(bytes.subarray(0, nlIdx)).trim();
      base.version = hdr;
      const body = nlIdx + 1;
      const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
      if (/^version\s+2\./.test(hdr) && body + 12 <= bytes.byteLength) {
        base.declaredVertices = dv.getUint32(body + 4, true);
        base.declaredTriangles = dv.getUint32(body + 8, true);
      } else if (/^version\s+3\./.test(hdr) && body + 16 <= bytes.byteLength) {
        base.declaredVertices = dv.getUint32(body + 8, true);
        base.declaredTriangles = dv.getUint32(body + 12, true);
      } else if (/^version\s+[45]\./.test(hdr) && body + 12 <= bytes.byteLength) {
        base.declaredVertices = dv.getUint32(body + 4, true);
        base.declaredTriangles = dv.getUint32(body + 8, true);
      }
    }
  } else if (format === 'glb' && bytes.byteLength >= 12) {
    const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    base.version = `glTF ${dv.getUint32(4, true)}`;
  } else if (format === 'fbx' && bytes.byteLength >= 27) {
    const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const v = dv.getUint32(23, true);
    if (v >= 7000 && v <= 8000) base.version = `FBX Binary ${v}`;
  } else if (format === 'stl' && bytes.byteLength >= 84) {
    const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const tris = dv.getUint32(80, true);
    if (tris > 0 && 84 + tris * 50 === bytes.byteLength) {
      base.version = 'STL Binary';
      base.declaredTriangles = tris;
      base.declaredVertices = tris * 3;
    } else {
      base.version = 'STL ASCII';
    }
  }

  return base;
}

export interface StudioImportInstanceNode {
  className: 'Model' | 'MeshPart' | 'PackageLink' | 'Humanoid' | 'WrapLayer' | 'WrapTarget' | 'FaceControls';
  name: string;
  properties: Record<string, unknown>;
  children: StudioImportInstanceNode[];
}

export interface StudioImportPlan {
  root: StudioImportInstanceNode;
  options: ResolvedMeshImportOptions;
  totalTriangles: number;
  totalVertices: number;
  validations: MeshValidationReport[];
  passed: boolean;
}

function clampStudioAxis(v: number): number {
  if (!Number.isFinite(v)) return 0.05;
  return Math.max(0.001, Math.min(STUDIO_BASEPART_MAX_SIZE, v));
}

export function buildStudioImportPlan(
  meshes: ImportedMeshData[],
  options?: MeshImportOptions,
): StudioImportPlan {
  const opts = normalizeMeshImportOptions(options ?? meshes[0]?.importOptions);
  const validations = meshes.map((m) => validateMeshImport(m, opts));
  const passed = validations.every((v) => v.passed);
  const totalTriangles = meshes.reduce((sum, m) => sum + m.triangleCount, 0);
  const totalVertices = meshes.reduce((sum, m) => sum + m.vertexCount, 0);

  const hasRig =
    opts.RigType === 'R15' ||
    opts.RigType === 'R6' ||
    meshes.some((m) => m.rig && (m.rig.isValidR15 || m.rig.isValidR6));
  const resolvedRigType: StudioRigType =
    opts.RigType !== 'None'
      ? opts.RigType
      : meshes.some((m) => m.rig?.isValidR15)
        ? 'R15'
        : meshes.some((m) => m.rig?.isValidR6)
          ? 'R6'
          : 'None';

  const hasCage = meshes.some((m) => m.cage && (m.cage.hasOuterCage || m.cage.hasInnerCage));
  const hasFacs = meshes.some((m) => m.facs && m.facs.recognizedFacs.length > 0);

  const meshPartNodes: StudioImportInstanceNode[] = meshes.map((m) => {
    const pos = opts.WorldOrigin
      ? { x: 0, y: 0, z: 0 }
      : m.origin
        ? { x: m.origin.x, y: m.origin.y, z: m.origin.z }
        : { x: 0, y: 0, z: 0 };
    const doubleSided = Boolean(m.materials?.some((mat) => mat.doubleSided));
    const children: StudioImportInstanceNode[] = [];

    if (m.cage?.hasOuterCage && m.cage?.hasInnerCage) {
      children.push({
        className: 'WrapLayer',
        name: 'WrapLayer',
        properties: { Enabled: true, ReferenceOrigin: { x: 0, y: 0, z: 0 } },
        children: [],
      });
    } else if (m.cage?.hasOuterCage) {
      children.push({
        className: 'WrapTarget',
        name: 'WrapTarget',
        properties: { Stiffness: 0 },
        children: [],
      });
    }

    if (m.facs && m.facs.recognizedFacs.length > 0) {
      children.push({
        className: 'FaceControls',
        name: 'FaceControls',
        properties: { Controls: [...m.facs.recognizedFacs] },
        children: [],
      });
    }

    return {
      className: 'MeshPart',
      name: m.name || 'MeshPart',
      properties: {
        Anchored: opts.Anchored,
        CanCollide: true,
        DoubleSided: doubleSided,
        Size: {
          x: clampStudioAxis(m.bounds.sx),
          y: clampStudioAxis(m.bounds.sy),
          z: clampStudioAxis(m.bounds.sz),
        },
        Position: pos,
        TriangleCount: m.triangleCount,
        VertexCount: m.vertexCount,
      },
      children,
    };
  });

  const needsModelWrapper =
    meshPartNodes.length !== 1 ||
    opts.ImportAsPackage ||
    hasRig ||
    hasCage ||
    hasFacs;

  if (!needsModelWrapper && meshPartNodes.length === 1) {
    return {
      root: meshPartNodes[0],
      options: opts,
      totalTriangles,
      totalVertices,
      validations,
      passed,
    };
  }

  const rootChildren: StudioImportInstanceNode[] = [...meshPartNodes];
  if (opts.ImportAsPackage) {
    rootChildren.push({
      className: 'PackageLink',
      name: 'PackageLink',
      properties: { AutoUpdate: false },
      children: [],
    });
  }
  if (hasRig && (resolvedRigType === 'R15' || resolvedRigType === 'R6')) {
    rootChildren.push({
      className: 'Humanoid',
      name: 'Humanoid',
      properties: { RigType: resolvedRigType },
      children: [],
    });
  }

  return {
    root: {
      className: 'Model',
      name: meshes[0]?.name || 'ImportedModel',
      properties: {
        WorldPivot: opts.WorldOrigin
          ? { x: 0, y: 0, z: 0 }
          : (meshes[0]?.origin ?? { x: 0, y: 0, z: 0 }),
      },
      children: rootChildren,
    },
    options: opts,
    totalTriangles,
    totalVertices,
    validations,
    passed,
  };
}

export interface MeshBatchEntry {
  fileName: string;
  data: Uint8Array | string;
}

export interface MeshBatchResult {
  meshes: ImportedMeshData[];
  failures: Array<{ fileName: string; error: string }>;
  totalTriangles: number;
  totalVertices: number;
  plan: StudioImportPlan;
}

/**
 * Multi-file Studio 3D Importer batch pipeline with per-file error isolation
 * so one corrupt asset does not abort the rest of the batch.
 */
export function parseMeshBatch(
  entries: MeshBatchEntry[],
  options?: MeshImportOptions,
): MeshBatchResult {
  const opts = normalizeMeshImportOptions(options);
  const meshes: ImportedMeshData[] = [];
  const failures: Array<{ fileName: string; error: string }> = [];

  for (const entry of entries) {
    try {
      const parsed = parseMeshScene(entry.data, entry.fileName, opts);
      for (const m of parsed) meshes.push(m);
    } catch (err) {
      failures.push({
        fileName: entry.fileName,
        error: err instanceof Error ? err.message : String(err),
      });
    }
  }

  const totalTriangles = meshes.reduce((s, m) => s + m.triangleCount, 0);
  const totalVertices = meshes.reduce((s, m) => s + m.vertexCount, 0);
  const plan = buildStudioImportPlan(meshes, opts);

  return {
    meshes,
    failures,
    totalTriangles,
    totalVertices,
    plan,
  };
}

/**
 * Pure helper that flips triangle winding and negates vertex normals (equivalent
 * to Studio 0.751's InvertNegativeFaces action on an already-parsed mesh).
 */
export function flipMeshWinding(mesh: ImportedMeshData): ImportedMeshData {
  return transformMesh(mesh, {
    ...(mesh.importOptions ?? {}),
    ScaleUnit: 'Studs',
    ScaleFactor: 1,
    FlipUVs: false,
    InvertNegativeFaces: true,
  });
}

/**
 * Pure helper that re-centers a mesh's vertices around its bounding box center
 * (WorldOrigin: false) without re-scaling or flipping UVs/winding.
 */
export function centerMeshToOrigin(mesh: ImportedMeshData): ImportedMeshData {
  return transformMesh(mesh, {
    ...(mesh.importOptions ?? {}),
    ScaleUnit: 'Studs',
    ScaleFactor: 1,
    FlipUVs: false,
    InvertNegativeFaces: false,
    WorldOrigin: false,
  });
}

/**
 * Pure helper that flips the vertical UV coordinate (V -> 1 - V).
 */
export function flipMeshUvs(mesh: ImportedMeshData): ImportedMeshData {
  return transformMesh(mesh, {
    ...(mesh.importOptions ?? {}),
    ScaleUnit: 'Studs',
    ScaleFactor: 1,
    FlipUVs: true,
    InvertNegativeFaces: false,
  });
}

/**
 * Pure helper that uniformly scales a mesh so its largest bounding-box axis
 * does not exceed maxStuds (defaults to Studio's 2048-stud BasePart max).
 */
export function scaleMeshToMaxExtent(
  mesh: ImportedMeshData,
  maxStuds = STUDIO_BASEPART_MAX_SIZE,
): ImportedMeshData {
  const limit = Number.isFinite(maxStuds) && maxStuds > 0 ? maxStuds : STUDIO_BASEPART_MAX_SIZE;
  const maxAxis = Math.max(mesh.bounds.sx, mesh.bounds.sy, mesh.bounds.sz);
  if (!Number.isFinite(maxAxis) || maxAxis <= limit || maxAxis <= 1e-8) {
    return mesh;
  }
  const factor = limit / maxAxis;
  return transformMesh(mesh, {
    ...(mesh.importOptions ?? {}),
    ScaleUnit: 'Custom',
    ScaleFactor: factor,
    FlipUVs: false,
    InvertNegativeFaces: false,
  });
}

export interface MeshSummary {
  name: string;
  format: MeshSourceFormat;
  meshVersion?: string;
  triangles: number;
  vertices: number;
  boundsText: string;
  hasUvs: boolean;
  hasColors: boolean;
  materialCount: number;
  submeshCount: number;
  boneCount: number;
  facsCount: number;
  hasCage: boolean;
  warningCount: number;
  errorCount: number;
}

/**
 * Removes zero-area (degenerate) triangles from a mesh while preserving valid
 * vertex normals, UVs, colors, and metadata.
 */
export function removeDegenerateTriangles(
  mesh: ImportedMeshData,
  minArea = 1e-10,
): ImportedMeshData {
  const triCount = mesh.triangleCount;
  if (triCount === 0) return mesh;

  const verts = mesh.vertices;
  const norms = mesh.normals;
  const uvs = mesh.uvs;
  const cols = mesh.colors;
  const hasUvs = Boolean(uvs && uvs.length >= mesh.vertexCount * 2);
  const hasCols = Boolean(cols && cols.length >= mesh.vertexCount * 4);
  const thresh = Number.isFinite(minArea) && minArea >= 0 ? minArea : 1e-10;

  const outVerts: number[] = [];
  const outNorms: number[] = [];
  const outUvs: number[] = [];
  const outCols: number[] = [];
  let removed = 0;

  for (let t = 0; t < triCount; t++) {
    const b = t * 9;
    const ax = verts[b], ay = verts[b + 1], az = verts[b + 2];
    const bx = verts[b + 3], by = verts[b + 4], bz = verts[b + 5];
    const cx = verts[b + 6], cy = verts[b + 7], cz = verts[b + 8];
    const e1x = bx - ax, e1y = by - ay, e1z = bz - az;
    const e2x = cx - ax, e2y = cy - ay, e2z = cz - az;
    const area =
      0.5 *
      Math.hypot(
        e1y * e2z - e1z * e2y,
        e1z * e2x - e1x * e2z,
        e1x * e2y - e1y * e2x,
      );
    if (!Number.isFinite(area) || area <= thresh) {
      removed++;
      continue;
    }
    for (let k = 0; k < 9; k++) {
      outVerts.push(verts[b + k]);
      outNorms.push(norms[b + k]);
    }
    if (hasUvs) {
      const ub = t * 6;
      for (let k = 0; k < 6; k++) outUvs.push(uvs![ub + k]);
    }
    if (hasCols) {
      const cb = t * 12;
      for (let k = 0; k < 12; k++) outCols.push(cols![cb + k]);
    }
  }

  if (removed === 0) return mesh;

  return finalizeMesh(
    mesh.name,
    new Float32Array(outVerts),
    new Float32Array(outNorms),
    {
      uvs: hasUvs ? new Float32Array(outUvs) : undefined,
      colors: hasCols ? new Float32Array(outCols) : undefined,
      format: mesh.format,
      meshVersion: mesh.meshVersion,
      materials: mesh.materials,
      rig: mesh.rig,
      cage: mesh.cage,
      facs: mesh.facs,
      warnings: [
        ...(mesh.warnings ?? []),
        {
          code: 'DEGENERATE_TRIANGLES_REMOVED',
          severity: 'info',
          message: `Removed ${removed} degenerate (zero-area) triangle(s).`,
        },
      ],
      options: mesh.importOptions,
    },
  );
}

/**
 * Produces a compact telemetry snapshot for Studio 3D Importer preview panels.
 */
export function computeMeshSummary(mesh: ImportedMeshData): MeshSummary {
  return {
    name: mesh.name,
    format: mesh.format ?? 'unknown',
    meshVersion: mesh.meshVersion,
    triangles: mesh.triangleCount,
    vertices: mesh.vertexCount,
    boundsText: `${mesh.bounds.sx.toFixed(2)} x ${mesh.bounds.sy.toFixed(2)} x ${mesh.bounds.sz.toFixed(2)} studs`,
    hasUvs: Boolean(mesh.uvs && mesh.uvs.length >= mesh.vertexCount * 2),
    hasColors: Boolean(mesh.colors && mesh.colors.length >= mesh.vertexCount * 4),
    materialCount: mesh.materials?.length ?? 0,
    submeshCount: mesh.submeshes?.length ?? 0,
    boneCount: mesh.rig?.boneNames.length ?? 0,
    facsCount: mesh.facs?.targetNames.length ?? 0,
    hasCage: Boolean(mesh.cage && (mesh.cage.hasOuterCage || mesh.cage.hasInnerCage)),
    warningCount: mesh.warnings?.length ?? 0,
    errorCount: mesh.errors?.length ?? 0,
  };
}

export interface MeshImporterReport {
  summary: MeshSummary;
  validation: MeshValidationReport;
  plan: StudioImportPlan;
}

/**
 * Generates a single JSON-serializable report combining summary telemetry,
 * Studio 0.751 validation diagnostics, and Workspace import blueprint.
 */
export function createMeshImporterReport(
  mesh: ImportedMeshData,
  options?: MeshImportOptions,
): MeshImporterReport {
  const validation = validateMeshImport(mesh, options);
  const summary = computeMeshSummary(mesh);
  const plan = buildStudioImportPlan([mesh], options);
  return { summary, validation, plan };
}

export interface ViewportMeshRenderItem {
  className: 'MeshPart' | 'SpecialMesh' | 'UnionOperation';
  name: string;
  meshId?: string;
  textureId?: string;
  size: { x: number; y: number; z: number };
  position: { x: number; y: number; z: number };
  doubleSided: boolean;
  vertexCount: number;
  triangleCount: number;
  hasUvs: boolean;
  hasColors: boolean;
  /** Interleaved flat triangle buffer: [ax,ay,az, bx,by,bz, cx,cy,cz, ...]. */
  vertices: Float32Array;
  normals: Float32Array;
  uvs?: Float32Array;
  colors?: Float32Array;
  /** Optional AABB min/max in the mesh's active coordinate frame. */
  min: { x: number; y: number; z: number };
  max: { x: number; y: number; z: number };
  /** True when MeshPart requires inverted-face winding in viewport rendering. */
  invertNegativeFaces: boolean;
  /** Optional Roblox SpecialMesh scale override (defaults to 1,1,1). */
  meshScale: { x: number; y: number; z: number };
}

/**
 * Converts an ImportedMeshData into a viewport-ready render item for
 * MeshPart / SpecialMesh / UnionOperation rendering paths in Studio 0.751.
 * Respects WorldOrigin, DoubleSided, InvertNegativeFaces, and BasePart 2048 clamp.
 */
export function buildViewportMeshRenderItem(
  mesh: ImportedMeshData,
  overrides?: {
    className?: 'MeshPart' | 'SpecialMesh' | 'UnionOperation';
    meshId?: string;
    textureId?: string;
    position?: { x: number; y: number; z: number };
    meshScale?: { x: number; y: number; z: number };
    doubleSided?: boolean;
  },
): ViewportMeshRenderItem {
  const opts = mesh.importOptions ?? DEFAULT_MESH_IMPORT_OPTIONS;
  const className = overrides?.className ?? 'MeshPart';
  const matDoubleSided = Boolean(mesh.materials?.some((m) => m.doubleSided));
  const textureId =
    overrides?.textureId ?? mesh.materials?.find((m) => m.diffuseTexture)?.diffuseTexture;

  const position = overrides?.position
    ? {
        x: sanitizeFinite(overrides.position.x, 0),
        y: sanitizeFinite(overrides.position.y, 0),
        z: sanitizeFinite(overrides.position.z, 0),
      }
    : opts.WorldOrigin
      ? { x: 0, y: 0, z: 0 }
      : mesh.origin
        ? { x: mesh.origin.x, y: mesh.origin.y, z: mesh.origin.z }
        : { x: 0, y: 0, z: 0 };

  const rawScale = overrides?.meshScale;
  const meshScale = rawScale
    ? {
        x: sanitizeFinite(rawScale.x, 1),
        y: sanitizeFinite(rawScale.y, 1),
        z: sanitizeFinite(rawScale.z, 1),
      }
    : { x: 1, y: 1, z: 1 };

  const sx = clampStudioAxis(mesh.bounds.sx * Math.abs(meshScale.x));
  const sy = clampStudioAxis(mesh.bounds.sy * Math.abs(meshScale.y));
  const sz = clampStudioAxis(mesh.bounds.sz * Math.abs(meshScale.z));

  const halfX = sx * 0.5;
  const halfY = sy * 0.5;
  const halfZ = sz * 0.5;
  const min = mesh.min
    ? { x: mesh.min.x, y: mesh.min.y, z: mesh.min.z }
    : { x: -halfX, y: -halfY, z: -halfZ };
  const max = mesh.max
    ? { x: mesh.max.x, y: mesh.max.y, z: mesh.max.z }
    : { x: halfX, y: halfY, z: halfZ };

  return {
    className,
    name: mesh.name || className,
    meshId: overrides?.meshId,
    textureId,
    size: { x: sx, y: sy, z: sz },
    position,
    doubleSided: overrides?.doubleSided ?? matDoubleSided,
    vertexCount: mesh.vertexCount,
    triangleCount: mesh.triangleCount,
    hasUvs: Boolean(mesh.uvs && mesh.uvs.length >= mesh.vertexCount * 2),
    hasColors: Boolean(mesh.colors && mesh.colors.length >= mesh.vertexCount * 4),
    vertices: mesh.vertices,
    normals: mesh.normals,
    uvs: mesh.uvs,
    colors: mesh.colors,
    min,
    max,
    invertNegativeFaces: opts.InvertNegativeFaces,
    meshScale,
  };
}

/**
 * Computes a Roblox SpecialMesh effective scale multiplier so the imported mesh
 * fits inside a target BasePart Size (matching Studio SpecialMesh.Scale semantics).
 */
export function computeSpecialMeshScale(
  mesh: ImportedMeshData,
  targetPartSize: { x: number; y: number; z: number },
): { x: number; y: number; z: number } {
  const tx = Math.max(0.001, sanitizeFinite(targetPartSize.x, 1));
  const ty = Math.max(0.001, sanitizeFinite(targetPartSize.y, 1));
  const tz = Math.max(0.001, sanitizeFinite(targetPartSize.z, 1));
  const sx = mesh.bounds.sx > 1e-6 ? tx / mesh.bounds.sx : 1;
  const sy = mesh.bounds.sy > 1e-6 ? ty / mesh.bounds.sy : 1;
  const sz = mesh.bounds.sz > 1e-6 ? tz / mesh.bounds.sz : 1;
  return { x: sx, y: sy, z: sz };
}

export type StudioCollisionFidelity = 'Default' | 'Hull' | 'Box' | 'PreciseConvexDecomposition';

export interface MeshPhysicalPropertiesSummary {
  volume: number;
  density: number;
  mass: number;
  centerOfMass: { x: number; y: number; z: number };
  usedBoundingBoxFallback: boolean;
}

/**
 * Estimates Roblox Studio PhysicalProperties / BasePart.Mass from mesh volume
 * (signed volume when watertight, AABB fallback otherwise).
 */
export function computeMeshPhysicalProperties(
  mesh: ImportedMeshData,
  materialDensity = 0.7,
): MeshPhysicalPropertiesSummary {
  const density = Number.isFinite(materialDensity) && materialDensity >= 0 ? materialDensity : 0.7;
  const q = computeMeshQualityMetrics(mesh);
  let volume = 0;
  let usedBoundingBoxFallback = false;

  if (q.isWatertight && Number.isFinite(q.signedVolume) && Math.abs(q.signedVolume) > 1e-8) {
    volume = Math.abs(q.signedVolume);
  } else {
    volume = Math.max(0, mesh.bounds.sx * mesh.bounds.sy * mesh.bounds.sz);
    usedBoundingBoxFallback = true;
  }

  let cx = 0, cy = 0, cz = 0;
  if (mesh.vertexCount > 0) {
    for (let i = 0; i < mesh.vertexCount; i++) {
      cx += mesh.vertices[i * 3];
      cy += mesh.vertices[i * 3 + 1];
      cz += mesh.vertices[i * 3 + 2];
    }
    const inv = 1 / mesh.vertexCount;
    cx *= inv;
    cy *= inv;
    cz *= inv;
  }

  return {
    volume,
    density,
    mass: volume * density,
    centerOfMass: { x: cx, y: cy, z: cz },
    usedBoundingBoxFallback,
  };
}

export interface MeshCollisionBounds {
  fidelity: StudioCollisionFidelity;
  boxMin: { x: number; y: number; z: number };
  boxMax: { x: number; y: number; z: number };
  boxSize: { x: number; y: number; z: number };
  hullPoints?: Float32Array;
  estimatedHullCount: number;
}

/**
 * Computes Studio CollisionFidelity bounds metadata for imported MeshParts.
 * For Box it uses the AABB; for Hull / Default / PreciseConvexDecomposition it
 * also extracts up to 256 sampled unique surface points for convex hull prep.
 */
export function buildMeshCollisionBounds(
  mesh: ImportedMeshData,
  fidelity: StudioCollisionFidelity = 'Default',
): MeshCollisionBounds {
  const halfX = mesh.bounds.sx * 0.5;
  const halfY = mesh.bounds.sy * 0.5;
  const halfZ = mesh.bounds.sz * 0.5;
  const boxMin = mesh.min
    ? { x: mesh.min.x, y: mesh.min.y, z: mesh.min.z }
    : { x: -halfX, y: -halfY, z: -halfZ };
  const boxMax = mesh.max
    ? { x: mesh.max.x, y: mesh.max.y, z: mesh.max.z }
    : { x: halfX, y: halfY, z: halfZ };
  const boxSize = {
    x: clampStudioAxis(mesh.bounds.sx),
    y: clampStudioAxis(mesh.bounds.sy),
    z: clampStudioAxis(mesh.bounds.sz),
  };

  if (fidelity === 'Box' || mesh.vertexCount === 0) {
    return { fidelity, boxMin, boxMax, boxSize, estimatedHullCount: 1 };
  }

  const maxPts = 256;
  const step = Math.max(1, Math.floor(mesh.vertexCount / maxPts));
  const seen = new Set<string>();
  const pts: number[] = [];
  for (let i = 0; i < mesh.vertexCount && pts.length / 3 < maxPts; i += step) {
    const x = mesh.vertices[i * 3];
    const y = mesh.vertices[i * 3 + 1];
    const z = mesh.vertices[i * 3 + 2];
    const key = `${Math.round(x * 1e3)},${Math.round(y * 1e3)},${Math.round(z * 1e3)}`;
    if (seen.has(key)) continue;
    seen.add(key);
    pts.push(x, y, z);
  }

  const estimatedHullCount =
    fidelity === 'Hull'
      ? 1
      : fidelity === 'PreciseConvexDecomposition'
        ? Math.max(1, Math.min(32, Math.ceil(mesh.triangleCount / 128)))
        : Math.max(1, Math.min(8, Math.ceil(mesh.triangleCount / 512)));

  return {
    fidelity,
    boxMin,
    boxMax,
    boxSize,
    hullPoints: new Float32Array(pts),
    estimatedHullCount,
  };
}

export type StudioRenderFidelity = 'Automatic' | 'Precise' | 'Performance';

export interface MeshPartPropertySnapshot {
  ClassName: 'MeshPart';
  Name: string;
  Size: { x: number; y: number; z: number };
  Position: { x: number; y: number; z: number };
  PivotOffset: { x: number; y: number; z: number };
  Anchored: boolean;
  CanCollide: boolean;
  DoubleSided: boolean;
  CollisionFidelity: StudioCollisionFidelity;
  RenderFidelity: StudioRenderFidelity;
  Mass: number;
  MeshId: string;
  TextureID: string;
  TriangleCount: number;
  VertexCount: number;
}

/**
 * Produces a canonical Roblox Studio 0.751 Properties-panel snapshot for an
 * imported MeshPart, synchronized with computeMeshPhysicalProperties().
 */
export function buildMeshPropertySnapshot(
  mesh: ImportedMeshData,
  overrides?: {
    Anchored?: boolean;
    CanCollide?: boolean;
    DoubleSided?: boolean;
    CollisionFidelity?: StudioCollisionFidelity;
    RenderFidelity?: StudioRenderFidelity;
    MaterialDensity?: number;
    MeshId?: string;
    TextureID?: string;
  },
): MeshPartPropertySnapshot {
  const opts = mesh.importOptions ?? DEFAULT_MESH_IMPORT_OPTIONS;
  const phys = computeMeshPhysicalProperties(mesh, overrides?.MaterialDensity ?? 0.7);
  const pos = opts.WorldOrigin
    ? { x: 0, y: 0, z: 0 }
    : mesh.origin
      ? { x: mesh.origin.x, y: mesh.origin.y, z: mesh.origin.z }
      : { x: 0, y: 0, z: 0 };
  const matDoubleSided = Boolean(mesh.materials?.some((m) => m.doubleSided));
  const diffuseTex = mesh.materials?.find((m) => m.diffuseTexture)?.diffuseTexture ?? '';

  return {
    ClassName: 'MeshPart',
    Name: mesh.name || 'MeshPart',
    Size: {
      x: clampStudioAxis(mesh.bounds.sx),
      y: clampStudioAxis(mesh.bounds.sy),
      z: clampStudioAxis(mesh.bounds.sz),
    },
    Position: pos,
    PivotOffset: { x: 0, y: 0, z: 0 },
    Anchored: overrides?.Anchored ?? opts.Anchored,
    CanCollide: overrides?.CanCollide ?? true,
    DoubleSided: overrides?.DoubleSided ?? matDoubleSided,
    CollisionFidelity: overrides?.CollisionFidelity ?? 'Default',
    RenderFidelity: overrides?.RenderFidelity ?? 'Automatic',
    Mass: phys.mass,
    MeshId: overrides?.MeshId ?? '',
    TextureID: overrides?.TextureID ?? diffuseTex,
    TriangleCount: mesh.triangleCount,
    VertexCount: mesh.vertexCount,
  };
}

/**
 * Pure helper that shifts a mesh's local vertices by -pivotOffset so the
 * desired point becomes the local origin (matching Studio Edit Pivot / PivotOffset).
 */
export function setMeshPivotOffset(
  mesh: ImportedMeshData,
  pivotOffset: { x: number; y: number; z: number },
): ImportedMeshData {
  const px = sanitizeFinite(pivotOffset.x, 0);
  const py = sanitizeFinite(pivotOffset.y, 0);
  const pz = sanitizeFinite(pivotOffset.z, 0);
  const verts = new Float32Array(mesh.vertices);
  const norms = new Float32Array(mesh.normals);
  const uvs = mesh.uvs ? new Float32Array(mesh.uvs) : undefined;
  const colors = mesh.colors ? new Float32Array(mesh.colors) : undefined;

  for (let i = 0; i < mesh.vertexCount; i++) {
    verts[i * 3] -= px;
    verts[i * 3 + 1] -= py;
    verts[i * 3 + 2] -= pz;
  }

  let minX = Infinity, minY = Infinity, minZ = Infinity;
  let maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity;
  for (let i = 0; i < mesh.vertexCount; i++) {
    const x = verts[i * 3];
    const y = verts[i * 3 + 1];
    const z = verts[i * 3 + 2];
    if (x < minX) minX = x;
    if (y < minY) minY = y;
    if (z < minZ) minZ = z;
    if (x > maxX) maxX = x;
    if (y > maxY) maxY = y;
    if (z > maxZ) maxZ = z;
  }
  if (mesh.vertexCount === 0) {
    minX = minY = minZ = 0;
    maxX = maxY = maxZ = 0;
  }

  const prevOrigin = mesh.origin ?? { x: 0, y: 0, z: 0 };
  return {
    ...mesh,
    vertices: verts,
    normals: norms,
    uvs,
    colors,
    origin: {
      x: prevOrigin.x + px,
      y: prevOrigin.y + py,
      z: prevOrigin.z + pz,
    },
    min: { x: minX, y: minY, z: minZ },
    max: { x: maxX, y: maxY, z: maxZ },
  };
}

/**
 * Produces a JSON-serializable Asset Manager / Toolbox metadata payload for
 * an imported mesh asset.
 */
export function buildMeshAssetMetadataJson(mesh: ImportedMeshData): string {
  const summary = computeMeshSummary(mesh);
  const phys = computeMeshPhysicalProperties(mesh);
  return JSON.stringify(
    {
      name: summary.name,
      assetType: 'Mesh',
      format: summary.format,
      version: summary.meshVersion ?? 'unknown',
      triangles: summary.triangles,
      vertices: summary.vertices,
      size: {
        x: clampStudioAxis(mesh.bounds.sx),
        y: clampStudioAxis(mesh.bounds.sy),
        z: clampStudioAxis(mesh.bounds.sz),
      },
      volume: phys.volume,
      mass: phys.mass,
      hasUvs: summary.hasUvs,
      hasColors: summary.hasColors,
      materials: (mesh.materials ?? []).map((m) => m.name),
      submeshes: summary.submeshCount,
      bones: summary.boneCount,
      facsTargets: summary.facsCount,
      hasCage: summary.hasCage,
    },
    null,
    2,
  );
}

/**
 * Computes approximate CPU/GPU typed-array memory usage (in bytes) for an
 * imported mesh across positions, normals, UVs, and vertex colors.
 */
export function computeMeshMemoryBytes(mesh: ImportedMeshData): number {
  return (
    mesh.vertices.byteLength +
    mesh.normals.byteLength +
    (mesh.uvs?.byteLength ?? 0) +
    (mesh.colors?.byteLength ?? 0)
  );
}

/**
 * Formats a compact single-line diagnostics summary suitable for Studio 0.751
 * 3D Importer status bars or Output panel logs.
 */
export function getMeshDiagnosticsSummary(report: MeshValidationReport): string {
  const errCount = report.errors.length;
  const warnCount = report.warnings.filter((w) => w.severity === 'warning').length;
  const infoCount = report.warnings.filter((w) => w.severity === 'info').length;
  if (errCount === 0 && warnCount === 0 && infoCount === 0) {
    return 'Ready to import (0 issues)';
  }
  const parts: string[] = [];
  if (errCount > 0) parts.push(`${errCount} error${errCount === 1 ? '' : 's'}`);
  if (warnCount > 0) parts.push(`${warnCount} warning${warnCount === 1 ? '' : 's'}`);
  if (infoCount > 0) parts.push(`${infoCount} info`);
  return `${report.passed ? 'Ready with notices' : 'Blocked'}: ${parts.join(', ')}`;
}

/**
 * Deep-clones an ImportedMeshData (all typed arrays and metadata objects) so
 * ChangeHistoryService Undo/Redo snapshots never alias mutable buffers.
 */
export function cloneMesh(mesh: ImportedMeshData): ImportedMeshData {
  return {
    ...mesh,
    vertices: new Float32Array(mesh.vertices),
    normals: new Float32Array(mesh.normals),
    uvs: mesh.uvs ? new Float32Array(mesh.uvs) : undefined,
    colors: mesh.colors ? new Float32Array(mesh.colors) : undefined,
    bounds: { ...mesh.bounds },
    origin: mesh.origin ? { ...mesh.origin } : undefined,
    min: mesh.min ? { ...mesh.min } : undefined,
    max: mesh.max ? { ...mesh.max } : undefined,
    materials: mesh.materials
      ? mesh.materials.map((m) => ({
          ...m,
          baseColor: m.baseColor ? [...m.baseColor] : undefined,
        }))
      : undefined,
    submeshes: mesh.submeshes ? mesh.submeshes.map((s) => ({ ...s })) : undefined,
    rig: mesh.rig
      ? {
          ...mesh.rig,
          boneNames: [...mesh.rig.boneNames],
          missingBones: [...mesh.rig.missingBones],
        }
      : undefined,
    cage: mesh.cage ? { ...mesh.cage, cageNames: [...mesh.cage.cageNames] } : undefined,
    facs: mesh.facs
      ? {
          ...mesh.facs,
          targetNames: [...mesh.facs.targetNames],
          recognizedFacs: [...mesh.facs.recognizedFacs],
          unknownTargets: [...mesh.facs.unknownTargets],
        }
      : undefined,
    warnings: mesh.warnings ? mesh.warnings.map((w) => ({ ...w })) : undefined,
    errors: mesh.errors ? mesh.errors.map((e) => ({ ...e })) : undefined,
    importOptions: mesh.importOptions ? { ...mesh.importOptions } : undefined,
  };
}

/**
 * Pure helper that translates a mesh's vertices and bounds by (dx, dy, dz).
 */
export function translateMesh(
  mesh: ImportedMeshData,
  dx: number,
  dy: number,
  dz: number,
): ImportedMeshData {
  const tx = sanitizeFinite(dx, 0);
  const ty = sanitizeFinite(dy, 0);
  const tz = sanitizeFinite(dz, 0);
  const out = cloneMesh(mesh);
  for (let i = 0; i < out.vertexCount; i++) {
    out.vertices[i * 3] += tx;
    out.vertices[i * 3 + 1] += ty;
    out.vertices[i * 3 + 2] += tz;
  }
  if (out.min) {
    out.min = { x: out.min.x + tx, y: out.min.y + ty, z: out.min.z + tz };
  }
  if (out.max) {
    out.max = { x: out.max.x + tx, y: out.max.y + ty, z: out.max.z + tz };
  }
  if (out.origin) {
    out.origin = { x: out.origin.x + tx, y: out.origin.y + ty, z: out.origin.z + tz };
  }
  return out;
}

/**
 * Pure helper that rotates a mesh's vertices and normals around its local origin
 * using intrinsic XYZ Euler angles (degrees), updating AABB bounds.
 */
export function rotateMeshEulerDeg(
  mesh: ImportedMeshData,
  rxDeg: number,
  ryDeg: number,
  rzDeg: number,
): ImportedMeshData {
  const rad = Math.PI / 180;
  const rx = sanitizeFinite(rxDeg, 0) * rad;
  const ry = sanitizeFinite(ryDeg, 0) * rad;
  const rz = sanitizeFinite(rzDeg, 0) * rad;
  const cx = Math.cos(rx), sx = Math.sin(rx);
  const cy = Math.cos(ry), sy = Math.sin(ry);
  const cz = Math.cos(rz), sz = Math.sin(rz);

  // R = Rz * Ry * Rx
  const r00 = cz * cy;
  const r01 = cz * sy * sx - sz * cx;
  const r02 = cz * sy * cx + sz * sx;
  const r10 = sz * cy;
  const r11 = sz * sy * sx + cz * cx;
  const r12 = sz * sy * cx - cz * sx;
  const r20 = -sy;
  const r21 = cy * sx;
  const r22 = cy * cx;

  const out = cloneMesh(mesh);
  let minX = Infinity, minY = Infinity, minZ = Infinity;
  let maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity;

  for (let i = 0; i < out.vertexCount; i++) {
    const x = out.vertices[i * 3];
    const y = out.vertices[i * 3 + 1];
    const z = out.vertices[i * 3 + 2];
    const nx = r00 * x + r01 * y + r02 * z;
    const ny = r10 * x + r11 * y + r12 * z;
    const nz = r20 * x + r21 * y + r22 * z;
    out.vertices[i * 3] = nx;
    out.vertices[i * 3 + 1] = ny;
    out.vertices[i * 3 + 2] = nz;
    if (nx < minX) minX = nx;
    if (ny < minY) minY = ny;
    if (nz < minZ) minZ = nz;
    if (nx > maxX) maxX = nx;
    if (ny > maxY) maxY = ny;
    if (nz > maxZ) maxZ = nz;

    const vx = out.normals[i * 3];
    const vy = out.normals[i * 3 + 1];
    const vz = out.normals[i * 3 + 2];
    let rnx = r00 * vx + r01 * vy + r02 * vz;
    let rny = r10 * vx + r11 * vy + r12 * vz;
    let rnz = r20 * vx + r21 * vy + r22 * vz;
    const len = Math.hypot(rnx, rny, rnz);
    if (Number.isFinite(len) && len > 1e-8) {
      rnx /= len; rny /= len; rnz /= len;
    } else {
      rnx = 0; rny = 1; rnz = 0;
    }
    out.normals[i * 3] = rnx;
    out.normals[i * 3 + 1] = rny;
    out.normals[i * 3 + 2] = rnz;
  }

  if (out.vertexCount === 0) {
    minX = minY = minZ = 0;
    maxX = maxY = maxZ = 0;
  }
  out.min = { x: minX, y: minY, z: minZ };
  out.max = { x: maxX, y: maxY, z: maxZ };
  out.bounds = {
    sx: Math.max(0, maxX - minX),
    sy: Math.max(0, maxY - minY),
    sz: Math.max(0, maxZ - minZ),
  };
  return out;
}

/**
 * Pure helper that shifts a mesh vertically so its bounding-box bottom rests
 * on groundY (default Y = 0, matching Studio ground-aligned insertion).
 */
export function alignMeshBottomToGround(
  mesh: ImportedMeshData,
  groundY = 0,
): ImportedMeshData {
  if (mesh.vertexCount === 0) return mesh;
  const minY = mesh.min ? mesh.min.y : -mesh.bounds.sy * 0.5;
  const targetY = sanitizeFinite(groundY, 0);
  const deltaY = targetY - minY;
  if (Math.abs(deltaY) < 1e-8) return mesh;
  return translateMesh(mesh, 0, deltaY, 0);
}

export interface MeshBoundingSphere {
  center: { x: number; y: number; z: number };
  radius: number;
}

/**
 * Computes a bounding sphere (AABB center + max vertex distance) suitable for
 * Studio Focus Camera (F), frustum culling, and preview turntable framing.
 */
export function computeMeshBoundingSphere(mesh: ImportedMeshData): MeshBoundingSphere {
  if (mesh.vertexCount === 0) {
    return { center: { x: 0, y: 0, z: 0 }, radius: 0 };
  }
  const min = mesh.min ?? {
    x: -mesh.bounds.sx * 0.5,
    y: -mesh.bounds.sy * 0.5,
    z: -mesh.bounds.sz * 0.5,
  };
  const max = mesh.max ?? {
    x: mesh.bounds.sx * 0.5,
    y: mesh.bounds.sy * 0.5,
    z: mesh.bounds.sz * 0.5,
  };
  const cx = (min.x + max.x) * 0.5;
  const cy = (min.y + max.y) * 0.5;
  const cz = (min.z + max.z) * 0.5;

  let maxR2 = 0;
  for (let i = 0; i < mesh.vertexCount; i++) {
    const dx = mesh.vertices[i * 3] - cx;
    const dy = mesh.vertices[i * 3 + 1] - cy;
    const dz = mesh.vertices[i * 3 + 2] - cz;
    const r2 = dx * dx + dy * dy + dz * dz;
    if (r2 > maxR2) maxR2 = r2;
  }

  return {
    center: { x: cx, y: cy, z: cz },
    radius: Math.sqrt(maxR2),
  };
}

/**
 * Extracts a single submesh range by index as an independent finalized
 * ImportedMeshData (useful for Studio 3D Importer per-part selection/export).
 */
export function extractMeshSubmesh(
  mesh: ImportedMeshData,
  submeshIndex: number,
): ImportedMeshData | null {
  const ranges = mesh.submeshes;
  if (!ranges || !Number.isInteger(submeshIndex) || submeshIndex < 0 || submeshIndex >= ranges.length) {
    return null;
  }
  const r = ranges[submeshIndex];
  const vStart = r.firstVertex * 3;
  const vEnd = (r.firstVertex + r.vertexCount) * 3;
  if (r.vertexCount < 3 || vStart < 0 || vEnd > mesh.vertices.length) {
    return null;
  }
  const uStart = r.firstVertex * 2;
  const uEnd = (r.firstVertex + r.vertexCount) * 2;
  const cStart = r.firstVertex * 4;
  const cEnd = (r.firstVertex + r.vertexCount) * 4;
  const matchedMat = r.materialName
    ? mesh.materials?.filter((m) => m.name === r.materialName)
    : undefined;

  return finalizeMesh(
    r.name || `${mesh.name}_${submeshIndex}`,
    mesh.vertices.slice(vStart, vEnd),
    mesh.normals.slice(vStart, vEnd),
    {
      uvs: mesh.uvs && uEnd <= mesh.uvs.length ? mesh.uvs.slice(uStart, uEnd) : undefined,
      colors: mesh.colors && cEnd <= mesh.colors.length ? mesh.colors.slice(cStart, cEnd) : undefined,
      format: mesh.format,
      meshVersion: mesh.meshVersion,
      materials: matchedMat && matchedMat.length > 0 ? matchedMat : undefined,
      options: mesh.importOptions,
    },
  );
}

/**
 * Unified export dispatcher converting an ImportedMeshData into the requested
 * Studio 3D Importer format (OBJ, GLB, glTF, Roblox Mesh v2.00, STL binary/ASCII).
 */
export function exportMeshToFormat(
  mesh: ImportedMeshData,
  format: 'obj' | 'glb' | 'gltf' | 'roblox-mesh' | 'stl' | 'stl-ascii',
): Uint8Array | string {
  switch (format) {
    case 'obj':
      return serializeObjMesh(mesh);
    case 'glb':
      return serializeGlbMesh(mesh);
    case 'gltf':
      return serializeGltfMesh(mesh);
    case 'roblox-mesh':
      return serializeRobloxMeshV2(mesh);
    case 'stl-ascii':
      return serializeStlAscii(mesh);
    case 'stl':
    default:
      return serializeStlBinary(mesh);
  }
}

/**
 * Splits a multi-material mesh into one ImportedMeshData per material name.
 * Falls back to [mesh] when submeshes or material labels are absent.
 */
export function splitMeshByMaterial(mesh: ImportedMeshData): ImportedMeshData[] {
  const ranges = mesh.submeshes;
  if (!ranges || ranges.length <= 1) return [mesh];

  const grouped = new Map<string, ImportedMeshData[]>();
  for (let i = 0; i < ranges.length; i++) {
    const part = extractMeshSubmesh(mesh, i);
    if (!part) continue;
    const key = ranges[i].materialName || ranges[i].name || `Material_${i}`;
    let list = grouped.get(key);
    if (!list) {
      list = [];
      grouped.set(key, list);
    }
    list.push(part);
  }

  if (grouped.size === 0) return [mesh];
  const out: ImportedMeshData[] = [];
  for (const [matKey, list] of grouped.entries()) {
    if (list.length === 1) {
      out.push({ ...list[0], name: matKey });
    } else {
      out.push(mergeMeshes(list, matKey, mesh.importOptions));
    }
  }
  return out;
}

export interface MeshRayHit {
  distance: number;
  triangleIndex: number;
  point: { x: number; y: number; z: number };
  normal: { x: number; y: number; z: number };
}

/**
 * Moller-Trumbore ray-triangle intersection test for viewport click/hover
 * selection on imported MeshPart geometry (local mesh coordinates).
 */
export function findMeshRayIntersection(
  mesh: ImportedMeshData,
  rayOrigin: { x: number; y: number; z: number },
  rayDir: { x: number; y: number; z: number },
  doubleSided = true,
): MeshRayHit | null {
  if (mesh.triangleCount === 0) return null;
  const ox = sanitizeFinite(rayOrigin.x, 0);
  const oy = sanitizeFinite(rayOrigin.y, 0);
  const oz = sanitizeFinite(rayOrigin.z, 0);
  let dx = sanitizeFinite(rayDir.x, 0);
  let dy = sanitizeFinite(rayDir.y, 0);
  let dz = sanitizeFinite(rayDir.z, -1);
  const dLen = Math.hypot(dx, dy, dz);
  if (!Number.isFinite(dLen) || dLen < 1e-8) return null;
  dx /= dLen; dy /= dLen; dz /= dLen;

  const verts = mesh.vertices;
  const norms = mesh.normals;
  let bestT = Infinity;
  let bestTri = -1;
  const eps = 1e-7;

  for (let t = 0; t < mesh.triangleCount; t++) {
    const b = t * 9;
    const ax = verts[b], ay = verts[b + 1], az = verts[b + 2];
    const e1x = verts[b + 3] - ax, e1y = verts[b + 4] - ay, e1z = verts[b + 5] - az;
    const e2x = verts[b + 6] - ax, e2y = verts[b + 7] - ay, e2z = verts[b + 8] - az;

    const px = dy * e2z - dz * e2y;
    const py = dz * e2x - dx * e2z;
    const pz = dx * e2y - dy * e2x;
    const det = e1x * px + e1y * py + e1z * pz;
    if (doubleSided ? Math.abs(det) < eps : det < eps) continue;

    const invDet = 1 / det;
    const sx = ox - ax, sy = oy - ay, sz = oz - az;
    const u = invDet * (sx * px + sy * py + sz * pz);
    if (u < 0 || u > 1) continue;

    const qx = sy * e1z - sz * e1y;
    const qy = sz * e1x - sx * e1z;
    const qz = sx * e1y - sy * e1x;
    const v = invDet * (dx * qx + dy * qy + dz * qz);
    if (v < 0 || u + v > 1) continue;

    const dist = invDet * (e2x * qx + e2y * qy + e2z * qz);
    if (dist > eps && dist < bestT) {
      bestT = dist;
      bestTri = t;
    }
  }

  if (bestTri < 0) return null;
  const nb = bestTri * 9;
  let nx = (norms[nb] + norms[nb + 3] + norms[nb + 6]) / 3;
  let ny = (norms[nb + 1] + norms[nb + 4] + norms[nb + 7]) / 3;
  let nz = (norms[nb + 2] + norms[nb + 5] + norms[nb + 8]) / 3;
  const nLen = Math.hypot(nx, ny, nz);
  if (Number.isFinite(nLen) && nLen > 1e-8) {
    nx /= nLen; ny /= nLen; nz /= nLen;
  } else {
    nx = 0; ny = 1; nz = 0;
  }

  return {
    distance: bestT,
    triangleIndex: bestTri,
    point: { x: ox + dx * bestT, y: oy + dy * bestT, z: oz + dz * bestT },
    normal: { x: nx, y: ny, z: nz },
  };
}

export interface MeshLodChain {
  lod0: ImportedMeshData;
  lod1: ImportedMeshData;
  lod2: ImportedMeshData;
  ratios: [number, number, number];
}

/**
 * Generates a 3-tier Studio RenderFidelity='Automatic' LOD chain (LOD0 full
 * detail, LOD1 ~50%, LOD2 ~20%) using uniform spatial vertex clustering.
 */
export function buildMeshLodChain(
  mesh: ImportedMeshData,
  ratios: [number, number, number] = [1, 0.5, 0.2],
): MeshLodChain {
  const r1 = Math.max(0.05, Math.min(1, sanitizeFinite(ratios[1], 0.5)));
  const r2 = Math.max(0.02, Math.min(r1, sanitizeFinite(ratios[2], 0.2)));
  const t1 = Math.max(4, Math.floor(mesh.triangleCount * r1));
  const t2 = Math.max(4, Math.floor(mesh.triangleCount * r2));
  const lod1 = mesh.triangleCount > t1 ? decimateMeshUniform(mesh, t1) : mesh;
  const lod2 = lod1.triangleCount > t2 ? decimateMeshUniform(lod1, t2) : lod1;
  return {
    lod0: mesh,
    lod1,
    lod2,
    ratios: [1, r1, r2],
  };
}

/**
 * Selects the appropriate LOD tier for a given camera distance (in studs),
 * matching Studio RenderFidelity='Automatic' distance switching.
 */
export function selectMeshLodForDistance(
  chain: MeshLodChain,
  distance: number,
  nearDist = 40,
  farDist = 120,
): ImportedMeshData {
  const d = Number.isFinite(distance) && distance >= 0 ? distance : 0;
  const near = Number.isFinite(nearDist) && nearDist >= 0 ? nearDist : 40;
  const far = Number.isFinite(farDist) && farDist > near ? farDist : Math.max(near + 1, 120);
  if (d <= near) return chain.lod0;
  if (d <= far) return chain.lod1;
  return chain.lod2;
}

/**
 * Pure helper that normalizes all vertex normals to unit length and replaces
 * zero/non-finite vectors with (0, 1, 0).
 */
export function normalizeMeshNormals(mesh: ImportedMeshData): ImportedMeshData {
  const out = cloneMesh(mesh);
  for (let i = 0; i < out.vertexCount; i++) {
    let nx = out.normals[i * 3];
    let ny = out.normals[i * 3 + 1];
    let nz = out.normals[i * 3 + 2];
    const len = Math.hypot(nx, ny, nz);
    if (Number.isFinite(len) && len > 1e-8) {
      nx /= len; ny /= len; nz /= len;
    } else {
      nx = 0; ny = 1; nz = 0;
    }
    out.normals[i * 3] = nx;
    out.normals[i * 3 + 1] = ny;
    out.normals[i * 3 + 2] = nz;
  }
  return out;
}

/**
 * Computes total triangle surface area grouped by material/submesh name.
 */
export function computeMeshAreaByMaterial(mesh: ImportedMeshData): Record<string, number> {
  const out: Record<string, number> = {};
  if (mesh.triangleCount === 0) return out;
  const verts = mesh.vertices;

  const ranges = mesh.submeshes && mesh.submeshes.length > 0
    ? mesh.submeshes
    : [{ name: mesh.name || 'Default', firstVertex: 0, vertexCount: mesh.vertexCount }];

  for (const r of ranges) {
    const key = r.materialName || r.name || 'Default';
    const firstTri = Math.floor(r.firstVertex / 3);
    const triCount = Math.floor(r.vertexCount / 3);
    let areaSum = 0;
    for (let i = 0; i < triCount; i++) {
      const t = firstTri + i;
      if (t >= mesh.triangleCount) break;
      const b = t * 9;
      const e1x = verts[b + 3] - verts[b];
      const e1y = verts[b + 4] - verts[b + 1];
      const e1z = verts[b + 5] - verts[b + 2];
      const e2x = verts[b + 6] - verts[b];
      const e2y = verts[b + 7] - verts[b + 1];
      const e2z = verts[b + 8] - verts[b + 2];
      const area = 0.5 * Math.hypot(
        e1y * e2z - e1z * e2y,
        e1z * e2x - e1x * e2z,
        e1x * e2y - e1y * e2x,
      );
      if (Number.isFinite(area)) areaSum += area;
    }
    out[key] = (out[key] ?? 0) + areaSum;
  }
  return out;
}

/**
 * Fast check whether a mesh fits within Roblox Studio 0.751 MeshPart limits
 * (1..20,000 triangles and max bounding axis <= 2048 studs).
 */
export function isMeshWithinStudioLimits(mesh: ImportedMeshData): boolean {
  if (mesh.triangleCount <= 0 || mesh.triangleCount > STUDIO_MESH_MAX_TRIANGLES) {
    return false;
  }
  const maxAxis = Math.max(mesh.bounds.sx, mesh.bounds.sy, mesh.bounds.sz);
  return Number.isFinite(maxAxis) && maxAxis <= STUDIO_BASEPART_MAX_SIZE;
}

/**
 * Returns true when the mesh carries a full UV coordinate buffer.
 */
export function hasMeshUvs(mesh: ImportedMeshData): mesh is ImportedMeshData & { uvs: Float32Array } {
  return Boolean(mesh.uvs && mesh.vertexCount > 0 && mesh.uvs.length >= mesh.vertexCount * 2);
}

/**
 * Returns true when the mesh carries a full RGBA vertex color buffer.
 */
export function hasMeshVertexColors(
  mesh: ImportedMeshData,
): mesh is ImportedMeshData & { colors: Float32Array } {
  return Boolean(
    mesh.colors && mesh.vertexCount > 0 && mesh.colors.length >= mesh.vertexCount * 4,
  );
}

/**
 * Bounds-checked accessor for a single vertex position.
 */
export function getMeshVertexPosition(
  mesh: ImportedMeshData,
  vertexIndex: number,
): { x: number; y: number; z: number } | null {
  if (!Number.isInteger(vertexIndex) || vertexIndex < 0 || vertexIndex >= mesh.vertexCount) {
    return null;
  }
  const b = vertexIndex * 3;
  return { x: mesh.vertices[b], y: mesh.vertices[b + 1], z: mesh.vertices[b + 2] };
}

/**
 * Bounds-checked accessor for a single vertex normal.
 */
export function getMeshVertexNormal(
  mesh: ImportedMeshData,
  vertexIndex: number,
): { x: number; y: number; z: number } | null {
  if (!Number.isInteger(vertexIndex) || vertexIndex < 0 || vertexIndex >= mesh.vertexCount) {
    return null;
  }
  const b = vertexIndex * 3;
  return { x: mesh.normals[b], y: mesh.normals[b + 1], z: mesh.normals[b + 2] };
}

/**
 * Bounds-checked accessor for a single triangle's three vertex positions.
 */
export function getMeshTriangleVertices(
  mesh: ImportedMeshData,
  triangleIndex: number,
): [
  { x: number; y: number; z: number },
  { x: number; y: number; z: number },
  { x: number; y: number; z: number },
] | null {
  if (!Number.isInteger(triangleIndex) || triangleIndex < 0 || triangleIndex >= mesh.triangleCount) {
    return null;
  }
  const b = triangleIndex * 9;
  const v = mesh.vertices;
  return [
    { x: v[b], y: v[b + 1], z: v[b + 2] },
    { x: v[b + 3], y: v[b + 4], z: v[b + 5] },
    { x: v[b + 6], y: v[b + 7], z: v[b + 8] },
  ];
}

/**
 * Computes the average vertex position (geometric centroid) of a mesh.
 */
export function computeMeshCentroid(
  mesh: ImportedMeshData,
): { x: number; y: number; z: number } {
  if (mesh.vertexCount === 0) return { x: 0, y: 0, z: 0 };
  let x = 0, y = 0, z = 0;
  for (let i = 0; i < mesh.vertexCount; i++) {
    x += mesh.vertices[i * 3];
    y += mesh.vertices[i * 3 + 1];
    z += mesh.vertices[i * 3 + 2];
  }
  const inv = 1 / mesh.vertexCount;
  return { x: x * inv, y: y * inv, z: z * inv };
}

/**
 * Counts unique undirected edges in a mesh using quantized vertex positions.
 */
export function getMeshUniqueEdgeCount(mesh: ImportedMeshData): number {
  if (mesh.triangleCount === 0) return 0;
  const edges = new Set<string>();
  const v = mesh.vertices;
  const qv = (x: number, y: number, z: number): string =>
    `${Math.round(x * 1e4)},${Math.round(y * 1e4)},${Math.round(z * 1e4)}`;

  for (let t = 0; t < mesh.triangleCount; t++) {
    const b = t * 9;
    const k0 = qv(v[b], v[b + 1], v[b + 2]);
    const k1 = qv(v[b + 3], v[b + 4], v[b + 5]);
    const k2 = qv(v[b + 6], v[b + 7], v[b + 8]);
    const pairs: [string, string][] = [[k0, k1], [k1, k2], [k2, k0]];
    for (const [a, c] of pairs) {
      if (a === c) continue;
      edges.add(a < c ? `${a}|${c}` : `${c}|${a}`);
    }
  }
  return edges.size;
}

/**
 * Counts unique quantized vertex positions in a mesh.
 */
export function getMeshUniqueVertexCount(mesh: ImportedMeshData): number {
  if (mesh.vertexCount === 0) return 0;
  const verts = new Set<string>();
  const v = mesh.vertices;
  for (let i = 0; i < mesh.vertexCount; i++) {
    const b = i * 3;
    verts.add(`${Math.round(v[b] * 1e4)},${Math.round(v[b + 1] * 1e4)},${Math.round(v[b + 2] * 1e4)}`);
  }
  return verts.size;
}

/**
 * Computes the mesh Euler characteristic (V - E + F). A closed genus-0 manifold
 * (like a sphere, cube, or tetrahedron) yields 2.
 */
export function computeMeshEulerCharacteristic(mesh: ImportedMeshData): number {
  if (mesh.triangleCount === 0) return 0;
  const V = getMeshUniqueVertexCount(mesh);
  const E = getMeshUniqueEdgeCount(mesh);
  const F = mesh.triangleCount;
  return V - E + F;
}

/**
 * Returns true when the mesh is watertight (zero open boundary edges) and has
 * an even Euler characteristic consistent with a closed orientable manifold.
 */
export function isMeshClosedManifold(mesh: ImportedMeshData): boolean {
  if (mesh.triangleCount < 4) return false;
  const q = computeMeshQualityMetrics(mesh);
  if (!q.isWatertight) return false;
  const chi = computeMeshEulerCharacteristic(mesh);
  return chi <= 2 && chi % 2 === 0;
}

/**
 * Returns the length of the mesh's axis-aligned bounding box diagonal.
 */
export function computeMeshBoundingBoxDiagonal(mesh: ImportedMeshData): number {
  return Math.hypot(mesh.bounds.sx, mesh.bounds.sy, mesh.bounds.sz);
}

/**
 * Pure helper that uniformly scales a mesh by a positive finite factor.
 */
export function scaleMeshUniformly(
  mesh: ImportedMeshData,
  factor: number,
): ImportedMeshData {
  if (!Number.isFinite(factor) || factor <= 0 || Math.abs(factor - 1) < 1e-8) {
    return mesh;
  }
  return transformMesh(mesh, {
    ...(mesh.importOptions ?? {}),
    ScaleUnit: 'Custom',
    ScaleFactor: factor,
    FlipUVs: false,
    InvertNegativeFaces: false,
  });
}

/**
 * Returns a deduplicated list of material names referenced by the mesh.
 */
export function getMeshMaterialNames(mesh: ImportedMeshData): string[] {
  const seen = new Set<string>();
  for (const m of mesh.materials ?? []) {
    if (m.name) seen.add(m.name);
  }
  for (const s of mesh.submeshes ?? []) {
    if (s.materialName) seen.add(s.materialName);
  }
  return Array.from(seen);
}

/**
 * Returns true when the mesh contains no triangles.
 */
export function isMeshEmpty(mesh: ImportedMeshData): boolean {
  return mesh.triangleCount <= 0 || mesh.vertexCount <= 0;
}

/**
 * Returns the mesh's triangle count (clamped non-negative).
 */
export function getMeshTriangleCount(mesh: ImportedMeshData): number {
  return Math.max(0, mesh.triangleCount);
}

/**
 * Returns the mesh's vertex count (clamped non-negative).
 */
export function getMeshVertexCount(mesh: ImportedMeshData): number {
  return Math.max(0, mesh.vertexCount);
}

/**
 * Returns the number of submesh ranges carried by the mesh.
 */
export function getMeshSubmeshCount(mesh: ImportedMeshData): number {
  return mesh.submeshes?.length ?? 0;
}

/**
 * Returns the number of material entries attached to the mesh.
 */
export function getMeshMaterialCount(mesh: ImportedMeshData): number {
  return mesh.materials?.length ?? 0;
}

/**
 * Returns true when the mesh includes skeleton bone data.
 */
export function hasMeshRig(mesh: ImportedMeshData): boolean {
  return Boolean(mesh.rig && mesh.rig.boneNames.length > 0);
}

/**
 * Returns true when the mesh includes FACS / morph target data.
 */
export function hasMeshFacs(mesh: ImportedMeshData): boolean {
  return Boolean(mesh.facs && (mesh.facs.hasFacs || mesh.facs.targetNames.length > 0));
}

/**
 * Returns true when the mesh includes Layered Clothing cage metadata.
 */
export function hasMeshCage(mesh: ImportedMeshData): boolean {
  return Boolean(mesh.cage && (mesh.cage.hasOuterCage || mesh.cage.hasInnerCage));
}

/**
 * Returns the number of warning diagnostics recorded on the mesh.
 */
export function getMeshWarningCount(mesh: ImportedMeshData): number {
  return mesh.warnings?.length ?? 0;
}

/**
 * Returns the number of error diagnostics recorded on the mesh.
 */
export function getMeshErrorCount(mesh: ImportedMeshData): number {
  return mesh.errors?.length ?? 0;
}

/**
 * Returns true when the mesh has one or more error diagnostics.
 */
export function hasMeshErrors(mesh: ImportedMeshData): boolean {
  return (mesh.errors?.length ?? 0) > 0;
}

/**
 * Returns a human-readable display label for a detected mesh source format.
 */
export function getMeshFormatLabel(format: MeshSourceFormat | undefined): string {
  switch (format) {
    case 'obj':
      return 'Wavefront OBJ';
    case 'glb':
      return 'glTF 2.0 Binary (GLB)';
    case 'gltf':
      return 'glTF 2.0 JSON';
    case 'fbx':
      return 'Autodesk FBX';
    case 'roblox-mesh':
      return 'Roblox Mesh';
    case 'stl':
      return 'Stereolithography (STL)';
    default:
      return 'Unknown';
  }
}

/**
 * Returns a copy of the mesh's bounding-box dimensions { sx, sy, sz }.
 */
export function getMeshBoundsSize(
  mesh: ImportedMeshData,
): { sx: number; sy: number; sz: number } {
  return { sx: mesh.bounds.sx, sy: mesh.bounds.sy, sz: mesh.bounds.sz };
}

/**
 * Returns the largest bounding-box axis extent of the mesh.
 */
export function getMeshMaxExtent(mesh: ImportedMeshData): number {
  return Math.max(mesh.bounds.sx, mesh.bounds.sy, mesh.bounds.sz);
}

/**
 * Returns a copy of the mesh's world/pre-centered origin { x, y, z }.
 */
export function getMeshOrigin(
  mesh: ImportedMeshData,
): { x: number; y: number; z: number } {
  return mesh.origin ? { x: mesh.origin.x, y: mesh.origin.y, z: mesh.origin.z } : { x: 0, y: 0, z: 0 };
}

export function openMeshSceneFilePicker(
  pickerOptions?: MeshFilePickerOptions,
): Promise<ImportedMeshData[] | null> {
  return new Promise((resolve, reject) => {
    const doc =
      pickerOptions?.ownerDocument ??
      (typeof document !== 'undefined' ? document : null);
    if (!doc || typeof doc.createElement !== 'function') {
      reject(new Error('No ownerDocument available to open mesh file picker.'));
      return;
    }

    const input = doc.createElement('input');
    input.type = 'file';
    input.accept = pickerOptions?.accept ?? '.obj,.glb,.gltf,.fbx,.mesh,.stl';
    input.style.display = 'none';
    let settled = false;

    const cleanup = () => {
      try {
        input.remove();
      } catch {
        // Ignore already-detached elements
      }
    };

    const done = (result: ImportedMeshData[] | null) => {
      if (settled) return;
      settled = true;
      cleanup();
      resolve(result);
    };

    input.addEventListener('cancel', () => done(null));

    input.addEventListener('change', async () => {
      const file = input.files?.[0];
      if (!file) {
        done(null);
        return;
      }
      try {
        const buf = await file.arrayBuffer();
        done(parseMeshScene(new Uint8Array(buf), file.name, pickerOptions?.importOptions));
      } catch (err) {
        if (!settled) {
          settled = true;
          cleanup();
          reject(err);
        }
      }
    });

    const host = doc.body ?? doc.documentElement;
    if (!host || typeof host.appendChild !== 'function') {
      reject(new Error('ownerDocument has no attachable body or documentElement.'));
      return;
    }
    host.appendChild(input);
    input.click();
  });
}

export function openMeshFilePicker(
  pickerOptions?: MeshFilePickerOptions,
): Promise<ImportedMeshData | null> {
  return new Promise((resolve, reject) => {
    const doc =
      pickerOptions?.ownerDocument ??
      (typeof document !== 'undefined' ? document : null);
    if (!doc || typeof doc.createElement !== 'function') {
      reject(new Error('No ownerDocument available to open mesh file picker.'));
      return;
    }

    const input = doc.createElement('input');
    input.type = 'file';
    input.accept = pickerOptions?.accept ?? '.obj,.glb,.gltf,.fbx,.mesh,.stl';
    input.style.display = 'none';
    let settled = false;

    const cleanup = () => {
      try {
        input.remove();
      } catch {
        // Ignore already-detached elements
      }
    };

    const done = (result: ImportedMeshData | null) => {
      if (settled) return;
      settled = true;
      cleanup();
      resolve(result);
    };

    input.addEventListener('cancel', () => done(null));

    input.addEventListener('change', async () => {
      const file = input.files?.[0];
      if (!file) {
        done(null);
        return;
      }
      try {
        const buf = await file.arrayBuffer();
        done(parseMeshBuffer(new Uint8Array(buf), file.name, pickerOptions?.importOptions));
      } catch (err) {
        if (!settled) {
          settled = true;
          cleanup();
          reject(err);
        }
      }
    });

    const host = doc.body ?? doc.documentElement;
    if (!host || typeof host.appendChild !== 'function') {
      reject(new Error('ownerDocument has no attachable body or documentElement.'));
      return;
    }
    host.appendChild(input);
    input.click();
  });
}
