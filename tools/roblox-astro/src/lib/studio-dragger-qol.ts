// Pure, browser-safe Dragger QoL, interactive alignment, DragDetector preview,
// and two-click constraint authoring math for Roblox Studio (/studio).
// Side-effect free at import time; no DOM, WebGL, or Node dependencies.

export interface DraggerVec3 {
  x: number;
  y: number;
  z: number;
}

/** Row-major 3x3 rotation matrix: [m00, m01, m02, m10, m11, m12, m20, m21, m22]. */
export type DraggerMat3 = readonly [
  number, number, number,
  number, number, number,
  number, number, number,
];

export interface DraggerQuat {
  x: number;
  y: number;
  z: number;
  w: number;
}

export interface DraggerCFrame {
  position: DraggerVec3;
  rotation: DraggerMat3;
}

export type DraggerAxis = 'X' | 'Y' | 'Z';
export type DraggerPlane = 'XY' | 'YZ' | 'XZ';

export const DEG_TO_RAD = Math.PI / 180;
export const RAD_TO_DEG = 180 / Math.PI;

/** Structural shape matching GlStudioPart in studio-webgl-viewport.ts. */
export interface DraggerPart {
  id: number;
  name?: string;
  className?: string;
  x: number;
  y: number;
  z: number;
  sx: number;
  sy: number;
  sz: number;
  rx?: number;
  ry?: number;
  rz?: number;
  /** Optional Roblox BasePart.PivotOffset (local-space CFrame relative to part CFrame). */
  pivotOffset?: DraggerCFrame;
  /** Optional Anchored flag used by Physical dragger & Join Surfaces. */
  anchored?: boolean;
  /** Optional CanCollide flag (defaults to true when omitted). */
  canCollide?: boolean;
  /** Optional CanQuery flag used by raycastParts (defaults to true when omitted). */
  canQuery?: boolean;
  /** Optional Locked flag (Studio Lock tool; locked parts are skipped when picking/dragging). */
  locked?: boolean;
}

/** Filters out locked parts (`part.locked === true`) before drag/align/transform operations. */
export function filterUnlockedParts(parts: readonly DraggerPart[]): DraggerPart[] {
  return parts.filter((p) => !p.locked);
}

export function vec3(x: number, y: number, z: number): DraggerVec3 {
  return { x, y, z };
}

export function add3(a: DraggerVec3, b: DraggerVec3): DraggerVec3 {
  return { x: a.x + b.x, y: a.y + b.y, z: a.z + b.z };
}

export function sub3(a: DraggerVec3, b: DraggerVec3): DraggerVec3 {
  return { x: a.x - b.x, y: a.y - b.y, z: a.z - b.z };
}

export function scale3(a: DraggerVec3, s: number): DraggerVec3 {
  return { x: a.x * s, y: a.y * s, z: a.z * s };
}

export function dot3(a: DraggerVec3, b: DraggerVec3): number {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}

export function cross3(a: DraggerVec3, b: DraggerVec3): DraggerVec3 {
  return {
    x: a.y * b.z - a.z * b.y,
    y: a.z * b.x - a.x * b.z,
    z: a.x * b.y - a.y * b.x,
  };
}

export function len3(a: DraggerVec3): number {
  return Math.hypot(a.x, a.y, a.z);
}

export function dist3(a: DraggerVec3, b: DraggerVec3): number {
  return Math.hypot(a.x - b.x, a.y - b.y, a.z - b.z);
}

export function normalize3(a: DraggerVec3, fallback: DraggerVec3 = { x: 0, y: 1, z: 0 }): DraggerVec3 {
  const l = len3(a);
  if (l <= 1e-8) return { x: fallback.x, y: fallback.y, z: fallback.z };
  return { x: a.x / l, y: a.y / l, z: a.z / l };
}

export function clamp(v: number, min: number, max: number): number {
  if (v < min) return min;
  if (v > max) return max;
  return v;
}

/** Eliminates -0 and tiny floating-point noise near zero. */
export function cleanZero(v: number, eps = 1e-12): number {
  if (!Number.isFinite(v)) return 0;
  return Math.abs(v) < eps ? 0 : v;
}

/** Snaps a scalar to step while avoiding -0 and decimal IEEE-754 artifacts (e.g. 0.30000000000000004). */
export function snapScalarValue(value: number, step: number): number {
  if (!Number.isFinite(value) || !Number.isFinite(step) || step <= 0) return value;
  const snapped = Math.round(value / step) * step;
  const rounded = Math.round(snapped * 1e9) / 1e9;
  return cleanZero(rounded);
}

export const MAT3_IDENTITY: DraggerMat3 = Object.freeze([
  1, 0, 0,
  0, 1, 0,
  0, 0, 1,
]);

/** Builds a row-major 3x3 rotation matrix from intrinsic XYZ Euler angles (radians). */
export function mat3FromEulerXYZ(rx = 0, ry = 0, rz = 0): DraggerMat3 {
  const cx = Math.cos(rx);
  const sx = Math.sin(rx);
  const cy = Math.cos(ry);
  const sy = Math.sin(ry);
  const cz = Math.cos(rz);
  const sz = Math.sin(rz);

  return [
    cy * cz, -cy * sz, sy,
    cx * sz + sx * sy * cz, cx * cz - sx * sy * sz, -sx * cy,
    sx * sz - cx * sy * cz, sx * cz + cx * sy * sz, cx * cy,
  ];
}

/** Extracts intrinsic XYZ Euler angles (radians) from a row-major 3x3 matrix. */
export function mat3ToEulerXYZ(m: DraggerMat3): DraggerVec3 {
  const sy = clamp(m[2], -1, 1);
  const ry = Math.asin(sy);
  if (Math.abs(sy) < 0.999999) {
    return {
      x: cleanZero(Math.atan2(-m[5], m[8])),
      y: cleanZero(ry),
      z: cleanZero(Math.atan2(-m[1], m[0])),
    };
  }
  return {
    x: cleanZero(Math.atan2(m[7], m[4])),
    y: cleanZero(ry),
    z: 0,
  };
}

/**
 * Builds a row-major 3x3 rotation matrix using Roblox's Orientation / CFrame.fromOrientation
 * convention (intrinsic YXZ: Ry * Rx * Rz, angles in radians).
 */
export function mat3FromOrientationYXZ(rx = 0, ry = 0, rz = 0): DraggerMat3 {
  const cx = Math.cos(rx);
  const sx = Math.sin(rx);
  const cy = Math.cos(ry);
  const sy = Math.sin(ry);
  const cz = Math.cos(rz);
  const sz = Math.sin(rz);

  return [
    cy * cz + sy * sx * sz, -cy * sz + sy * sx * cz, sy * cx,
    cx * sz, cx * cz, -sx,
    -sy * cz + cy * sx * sz, sy * sz + cy * sx * cz, cy * cx,
  ];
}

/**
 * Extracts Roblox Orientation angles (intrinsic YXZ, radians) from a row-major 3x3 matrix.
 */
export function mat3ToOrientationYXZ(m: DraggerMat3): DraggerVec3 {
  const sx = clamp(-m[5], -1, 1);
  const rx = Math.asin(sx);
  if (Math.abs(sx) < 0.999999) {
    return {
      x: cleanZero(rx),
      y: cleanZero(Math.atan2(m[2], m[8])),
      z: cleanZero(Math.atan2(m[3], m[4])),
    };
  }
  return {
    x: cleanZero(rx),
    y: cleanZero(Math.atan2(-m[6], m[0])),
    z: 0,
  };
}

/** Re-orthonormalizes a 3x3 rotation matrix via Gram-Schmidt (prevents drift over repeated drags). */
export function mat3Orthonormalize(m: DraggerMat3): DraggerMat3 {
  const right = normalize3(vec3(m[0], m[3], m[6]), vec3(1, 0, 0));
  const upRaw = vec3(m[1], m[4], m[7]);
  const upProj = sub3(upRaw, scale3(right, dot3(upRaw, right)));
  let up = normalize3(upProj, vec3(0, 1, 0));
  if (len3(upProj) <= 1e-8) {
    const fallbackRef = Math.abs(right.y) < 0.9 ? vec3(0, 1, 0) : vec3(0, 0, 1);
    up = normalize3(cross3(fallbackRef, right), vec3(0, 1, 0));
  }
  const back = normalize3(cross3(right, up), vec3(0, 0, 1));
  return mat3FromColumns(right, up, back);
}

export function quatIdentity(): DraggerQuat {
  return { x: 0, y: 0, z: 0, w: 1 };
}

export function quatNormalize(q: DraggerQuat): DraggerQuat {
  const l = Math.hypot(q.x, q.y, q.z, q.w);
  if (l <= 1e-12) return quatIdentity();
  return { x: q.x / l, y: q.y / l, z: q.z / l, w: q.w / l };
}

export function quatConjugate(q: DraggerQuat): DraggerQuat {
  return { x: -q.x, y: -q.y, z: -q.z, w: q.w };
}

export function quatMul(a: DraggerQuat, b: DraggerQuat): DraggerQuat {
  return {
    x: a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
    y: a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
    z: a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
    w: a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
  };
}

export function quatFromAxisAngle(axis: DraggerVec3, angleRad: number): DraggerQuat {
  const n = normalize3(axis, vec3(0, 1, 0));
  const half = angleRad * 0.5;
  const s = Math.sin(half);
  return quatNormalize({
    x: n.x * s,
    y: n.y * s,
    z: n.z * s,
    w: Math.cos(half),
  });
}

export function quatFromMat3(m: DraggerMat3): DraggerQuat {
  const m00 = m[0], m01 = m[1], m02 = m[2];
  const m10 = m[3], m11 = m[4], m12 = m[5];
  const m20 = m[6], m21 = m[7], m22 = m[8];
  const trace = m00 + m11 + m22;

  if (trace > 0) {
    const s = Math.sqrt(trace + 1.0) * 2;
    return quatNormalize({
      w: 0.25 * s,
      x: (m21 - m12) / s,
      y: (m02 - m20) / s,
      z: (m10 - m01) / s,
    });
  }
  if (m00 > m11 && m00 > m22) {
    const s = Math.sqrt(Math.max(0, 1.0 + m00 - m11 - m22)) * 2;
    return quatNormalize({
      w: (m21 - m12) / s,
      x: 0.25 * s,
      y: (m01 + m10) / s,
      z: (m02 + m20) / s,
    });
  }
  if (m11 > m22) {
    const s = Math.sqrt(Math.max(0, 1.0 + m11 - m00 - m22)) * 2;
    return quatNormalize({
      w: (m02 - m20) / s,
      x: (m01 + m10) / s,
      y: 0.25 * s,
      z: (m12 + m21) / s,
    });
  }
  const s = Math.sqrt(Math.max(0, 1.0 + m22 - m00 - m11)) * 2;
  return quatNormalize({
    w: (m10 - m01) / s,
    x: (m02 + m20) / s,
    y: (m12 + m21) / s,
    z: 0.25 * s,
  });
}

export function quatToMat3(qIn: DraggerQuat): DraggerMat3 {
  const q = quatNormalize(qIn);
  const { x, y, z, w } = q;
  const xx = x * x, yy = y * y, zz = z * z;
  const xy = x * y, xz = x * z, yz = y * z;
  const wx = w * x, wy = w * y, wz = w * z;

  return [
    1 - 2 * (yy + zz), 2 * (xy - wz), 2 * (xz + wy),
    2 * (xy + wz), 1 - 2 * (xx + zz), 2 * (yz - wx),
    2 * (xz - wy), 2 * (yz + wx), 1 - 2 * (xx + yy),
  ];
}

export function quatRotateVec(qIn: DraggerQuat, v: DraggerVec3): DraggerVec3 {
  const q = quatNormalize(qIn);
  const qv = vec3(q.x, q.y, q.z);
  const t = scale3(cross3(qv, v), 2);
  return add3(v, add3(scale3(t, q.w), cross3(qv, t)));
}

/** Shortest-arc quaternion rotating unit vector `from` onto unit vector `to` (handles parallel & anti-parallel safely). */
export function quatFromTo(from: DraggerVec3, to: DraggerVec3): DraggerQuat {
  const u = normalize3(from, vec3(0, 1, 0));
  const v = normalize3(to, vec3(0, 1, 0));
  const d = clamp(dot3(u, v), -1, 1);
  if (d > 0.999999) return quatIdentity();
  if (d < -0.999999) {
    const ortho = buildOrthonormalBasis(u).secondaryAxis;
    return quatFromAxisAngle(ortho, Math.PI);
  }
  const c = cross3(u, v);
  return quatNormalize({ x: c.x, y: c.y, z: c.z, w: 1 + d });
}

export function quatSlerp(aIn: DraggerQuat, bIn: DraggerQuat, t: number): DraggerQuat {
  const a = quatNormalize(aIn);
  let b = quatNormalize(bIn);
  let dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
  if (dot < 0) {
    dot = -dot;
    b = { x: -b.x, y: -b.y, z: -b.z, w: -b.w };
  }
  const u = clamp(t, 0, 1);
  if (dot > 0.9995) {
    return quatNormalize({
      x: a.x + (b.x - a.x) * u,
      y: a.y + (b.y - a.y) * u,
      z: a.z + (b.z - a.z) * u,
      w: a.w + (b.w - a.w) * u,
    });
  }
  const theta0 = Math.acos(clamp(dot, -1, 1));
  const theta = theta0 * u;
  const sinTheta = Math.sin(theta);
  const sinTheta0 = Math.sin(theta0);
  const s0 = Math.cos(theta) - dot * (sinTheta / sinTheta0);
  const s1 = sinTheta / sinTheta0;
  return quatNormalize({
    x: s0 * a.x + s1 * b.x,
    y: s0 * a.y + s1 * b.y,
    z: s0 * a.z + s1 * b.z,
    w: s0 * a.w + s1 * b.w,
  });
}

export function mat3Transpose(m: DraggerMat3): DraggerMat3 {
  return [
    m[0], m[3], m[6],
    m[1], m[4], m[7],
    m[2], m[5], m[8],
  ];
}

export function mat3Mul(a: DraggerMat3, b: DraggerMat3): DraggerMat3 {
  return [
    a[0] * b[0] + a[1] * b[3] + a[2] * b[6],
    a[0] * b[1] + a[1] * b[4] + a[2] * b[7],
    a[0] * b[2] + a[1] * b[5] + a[2] * b[8],

    a[3] * b[0] + a[4] * b[3] + a[5] * b[6],
    a[3] * b[1] + a[4] * b[4] + a[5] * b[7],
    a[3] * b[2] + a[4] * b[5] + a[5] * b[8],

    a[6] * b[0] + a[7] * b[3] + a[8] * b[6],
    a[6] * b[1] + a[7] * b[4] + a[8] * b[7],
    a[6] * b[2] + a[7] * b[5] + a[8] * b[8],
  ];
}

export function mat3MulVec(m: DraggerMat3, v: DraggerVec3): DraggerVec3 {
  return {
    x: m[0] * v.x + m[1] * v.y + m[2] * v.z,
    y: m[3] * v.x + m[4] * v.y + m[5] * v.z,
    z: m[6] * v.x + m[7] * v.y + m[8] * v.z,
  };
}

export function mat3FromAxisAngle(axis: DraggerVec3, angleRad: number): DraggerMat3 {
  const n = normalize3(axis);
  const c = Math.cos(angleRad);
  const s = Math.sin(angleRad);
  const t = 1 - c;
  const x = n.x;
  const y = n.y;
  const z = n.z;
  return [
    t * x * x + c, t * x * y - s * z, t * x * z + s * y,
    t * x * y + s * z, t * y * y + c, t * y * z - s * x,
    t * x * z - s * y, t * y * z + s * x, t * z * z + c,
  ];
}

export function buildOrthonormalBasis(primary: DraggerVec3): {
  axis: DraggerVec3;
  secondaryAxis: DraggerVec3;
  tertiaryAxis: DraggerVec3;
} {
  const axis = normalize3(primary, { x: 1, y: 0, z: 0 });
  const ref = Math.abs(axis.y) < 0.9 ? vec3(0, 1, 0) : vec3(0, 0, 1);
  const secondaryAxis = normalize3(cross3(ref, axis), { x: 0, y: 1, z: 0 });
  const tertiaryAxis = normalize3(cross3(axis, secondaryAxis), { x: 0, y: 0, z: 1 });
  return { axis, secondaryAxis, tertiaryAxis };
}

export function mat3FromColumns(right: DraggerVec3, up: DraggerVec3, back: DraggerVec3): DraggerMat3 {
  return [
    right.x, up.x, back.x,
    right.y, up.y, back.y,
    right.z, up.z, back.z,
  ];
}

export function cframeIdentity(): DraggerCFrame {
  return { position: vec3(0, 0, 0), rotation: MAT3_IDENTITY };
}

export function cframeFromPart(part: DraggerPart): DraggerCFrame {
  return {
    position: vec3(
      Number.isFinite(part.x) ? part.x : 0,
      Number.isFinite(part.y) ? part.y : 0,
      Number.isFinite(part.z) ? part.z : 0,
    ),
    rotation: mat3FromEulerXYZ(
      Number.isFinite(part.rx ?? 0) ? (part.rx ?? 0) : 0,
      Number.isFinite(part.ry ?? 0) ? (part.ry ?? 0) : 0,
      Number.isFinite(part.rz ?? 0) ? (part.rz ?? 0) : 0,
    ),
  };
}

export function cframePointToWorld(cf: DraggerCFrame, localPt: DraggerVec3): DraggerVec3 {
  return add3(cf.position, mat3MulVec(cf.rotation, localPt));
}

export function cframePointToObject(cf: DraggerCFrame, worldPt: DraggerVec3): DraggerVec3 {
  return mat3MulVec(mat3Transpose(cf.rotation), sub3(worldPt, cf.position));
}

export function cframeVectorToWorld(cf: DraggerCFrame, localVec: DraggerVec3): DraggerVec3 {
  return mat3MulVec(cf.rotation, localVec);
}

export function cframeVectorToObject(cf: DraggerCFrame, worldVec: DraggerVec3): DraggerVec3 {
  return mat3MulVec(mat3Transpose(cf.rotation), worldVec);
}

export function cframeInverse(cf: DraggerCFrame): DraggerCFrame {
  const rotT = mat3Transpose(cf.rotation);
  return {
    position: scale3(mat3MulVec(rotT, cf.position), -1),
    rotation: rotT,
  };
}

export function cframeMul(a: DraggerCFrame, b: DraggerCFrame): DraggerCFrame {
  return {
    position: add3(a.position, mat3MulVec(a.rotation, b.position)),
    rotation: mat3Mul(a.rotation, b.rotation),
  };
}

/** Returns a part's world-space Pivot CFrame (PVInstance:GetPivot()). */
export function getPartWorldPivot(part: DraggerPart): DraggerCFrame {
  const partCf = cframeFromPart(part);
  if (!part.pivotOffset) return partCf;
  return cframeMul(partCf, part.pivotOffset);
}

/**
 * Computes the new part CFrame & Euler angles that move a part so its world pivot
 * equals targetWorldPivot (exact PVInstance:PivotTo() math: newPartCf = targetPivot * pivotOffset^-1).
 */
export function pivotPartTo(
  part: DraggerPart,
  targetWorldPivot: DraggerCFrame,
): { cframe: DraggerCFrame; position: DraggerVec3; rotation: DraggerMat3; euler: DraggerVec3 } {
  const nextCf = part.pivotOffset
    ? cframeMul(targetWorldPivot, cframeInverse(part.pivotOffset))
    : { position: { ...targetWorldPivot.position }, rotation: [...targetWorldPivot.rotation] as DraggerMat3 };
  const rotation = mat3Orthonormalize(nextCf.rotation);
  const cframe: DraggerCFrame = { position: nextCf.position, rotation };
  return {
    cframe,
    position: cframe.position,
    rotation,
    euler: mat3ToEulerXYZ(rotation),
  };
}

/**
 * Moves a multi-part selection / Model so its current selection pivot equals `targetWorldPivot`
 * (exact Roblox `Model:PivotTo()` math: preserves every part's relative CFrame to the pivot).
 */
export function pivotSelectionTo(
  parts: readonly DraggerPart[],
  targetWorldPivot: DraggerCFrame,
  options?: SelectionBoundsOptions,
): TransformPartUpdate[] {
  if (parts.length === 0) return [];
  const bounds = computeSelectionBoundingBox(parts, options);
  if (!bounds) return [];
  const curPivotInv = cframeInverse(bounds.pivot);
  const targetClean: DraggerCFrame = {
    position: { ...targetWorldPivot.position },
    rotation: mat3Orthonormalize(targetWorldPivot.rotation),
  };

  return parts.map((p) => {
    const rel = cframeMul(curPivotInv, cframeFromPart(p));
    const nextCf = cframeMul(targetClean, rel);
    const rotation = mat3Orthonormalize(nextCf.rotation);
    return {
      id: p.id,
      position: nextCf.position,
      rotation,
      euler: mat3ToEulerXYZ(rotation),
      size: vec3(p.sx, p.sy, p.sz),
    };
  });
}

/**
 * Uniformly scales a multi-part selection / Model about its current selection pivot
 * (exact Roblox `Model:ScaleTo(scaleFactor)` math: scales relative positions and sizes,
 * clamping the effective factor globally to `[minPartSize, maxPartSize]` to preserve proportions).
 */
export function scaleSelectionTo(
  parts: readonly DraggerPart[],
  scaleFactor: number,
  options?: SelectionBoundsOptions & { minPartSize?: number; maxPartSize?: number },
): { appliedScale: number; pivot: DraggerCFrame; parts: TransformPartUpdate[] } {
  if (parts.length === 0) {
    return { appliedScale: 1, pivot: cframeIdentity(), parts: [] };
  }
  const bounds = computeSelectionBoundingBox(parts, options);
  if (!bounds) {
    return { appliedScale: 1, pivot: cframeIdentity(), parts: [] };
  }
  const minSize = Number.isFinite(options?.minPartSize) ? Math.max(1e-4, options!.minPartSize!) : 0.001;
  const maxSize = Number.isFinite(options?.maxPartSize) ? Math.max(minSize, options!.maxPartSize!) : 2048;
  let ratio = Number.isFinite(scaleFactor) && scaleFactor > 0 ? scaleFactor : 1;

  let minRatio = 0;
  let maxRatio = Infinity;
  for (const p of parts) {
    for (const d of [p.sx, p.sy, p.sz]) {
      const ad = Number.isFinite(d) ? Math.abs(d) : 0;
      if (ad > 1e-6) {
        minRatio = Math.max(minRatio, minSize / ad);
        maxRatio = Math.min(maxRatio, maxSize / ad);
      }
    }
  }
  if (minRatio <= maxRatio) {
    ratio = clamp(ratio, minRatio, maxRatio);
  }

  const pivotPos = bounds.pivot.position;
  const updates: TransformPartUpdate[] = parts.map((p) => {
    const cf = cframeFromPart(p);
    const arm = sub3(cf.position, pivotPos);
    const position = add3(pivotPos, scale3(arm, ratio));
    const sx = Number.isFinite(p.sx) ? Math.abs(p.sx) : 0;
    const sy = Number.isFinite(p.sy) ? Math.abs(p.sy) : 0;
    const sz = Number.isFinite(p.sz) ? Math.abs(p.sz) : 0;
    const update: TransformPartUpdate = {
      id: p.id,
      position,
      rotation: cf.rotation,
      euler: mat3ToEulerXYZ(cf.rotation),
      size: vec3(
        clamp(sx * ratio, minSize, maxSize),
        clamp(sy * ratio, minSize, maxSize),
        clamp(sz * ratio, minSize, maxSize),
      ),
    };
    if (p.pivotOffset) {
      update.pivotOffset = {
        position: scale3(p.pivotOffset.position, ratio),
        rotation: p.pivotOffset.rotation,
      };
    }
    return update;
  });

  return { appliedScale: ratio, pivot: bounds.pivot, parts: updates };
}

/** Computes the 8 world-space corner vertices of a possibly rotated DraggerPart. */
export function getPartWorldCorners(part: DraggerPart): DraggerVec3[] {
  const cf = cframeFromPart(part);
  const hx = Number.isFinite(part.sx) ? Math.abs(part.sx) * 0.5 : 0;
  const hy = Number.isFinite(part.sy) ? Math.abs(part.sy) * 0.5 : 0;
  const hz = Number.isFinite(part.sz) ? Math.abs(part.sz) * 0.5 : 0;
  const corners: DraggerVec3[] = [];
  for (const sx of [-hx, hx]) {
    for (const sy of [-hy, hy]) {
      for (const sz of [-hz, hz]) {
        corners.push(cframePointToWorld(cf, vec3(sx, sy, sz)));
      }
    }
  }
  return corners;
}

export function axisVector(axis: DraggerAxis): DraggerVec3 {
  if (axis === 'X') return vec3(1, 0, 0);
  if (axis === 'Y') return vec3(0, 1, 0);
  return vec3(0, 0, 1);
}

export interface RayAxisProjection {
  valid: boolean;
  /** Signed distance along `axisDir` from `axisOrigin`. */
  tAxis: number;
  /** Ray parameter `t` from `rayOrigin` along `rayDir`. */
  tRay: number;
  /** Closest world-space point on the axis line. */
  point: DraggerVec3;
}

/**
 * Projects a 3D camera pointer ray onto a 3D drag axis line (exact closest point).
 * Guards against grazing/parallel rays (`denom < 1e-4`), behind-camera hits, and
 * extreme far-plane explosions (`maxDist`).
 */
export function projectRayToAxis(
  rayOrigin: DraggerVec3,
  rayDir: DraggerVec3,
  axisOrigin: DraggerVec3,
  axisDir: DraggerVec3,
  maxDist = 10000,
): RayAxisProjection {
  const d1 = normalize3(rayDir, vec3(0, 0, -1));
  const d2 = normalize3(axisDir, vec3(1, 0, 0));
  const w0 = sub3(rayOrigin, axisOrigin);
  const b = dot3(d1, d2);
  const denom = 1 - b * b;
  if (denom < 1e-4) {
    return { valid: false, tAxis: 0, tRay: 0, point: { ...axisOrigin } };
  }
  const d = dot3(d1, w0);
  const e = dot3(d2, w0);
  const tRay = (b * e - d) / denom;
  const tAxis = (e - b * d) / denom;
  if (tRay <= 0 || !Number.isFinite(tAxis) || Math.abs(tAxis) > maxDist) {
    return { valid: false, tAxis: 0, tRay, point: { ...axisOrigin } };
  }
  return {
    valid: true,
    tAxis,
    tRay,
    point: add3(axisOrigin, scale3(d2, tAxis)),
  };
}

export interface RayPlaneProjection {
  valid: boolean;
  tRay: number;
  point: DraggerVec3;
}

/**
 * Intersects a 3D camera pointer ray with a plane `(planeOrigin, planeNormal)`.
 * Guards against edge-on grazing rays (`|dot(rayDir, normal)| < 1e-4`), behind-camera hits,
 * and excessive distance (`maxDist`).
 */
export function projectRayToPlane(
  rayOrigin: DraggerVec3,
  rayDir: DraggerVec3,
  planeOrigin: DraggerVec3,
  planeNormal: DraggerVec3,
  maxDist = 10000,
): RayPlaneProjection {
  const d = normalize3(rayDir, vec3(0, 0, -1));
  const n = normalize3(planeNormal, vec3(0, 1, 0));
  const denom = dot3(d, n);
  if (Math.abs(denom) < 1e-4) {
    return { valid: false, tRay: 0, point: { ...planeOrigin } };
  }
  const tRay = dot3(sub3(planeOrigin, rayOrigin), n) / denom;
  if (tRay <= 0 || !Number.isFinite(tRay) || tRay > maxDist) {
    return { valid: false, tRay, point: { ...planeOrigin } };
  }
  const point = add3(rayOrigin, scale3(d, tRay));
  if (dist3(point, planeOrigin) > maxDist) {
    return { valid: false, tRay, point: { ...planeOrigin } };
  }
  return { valid: true, tRay, point };
}

/**
 * Computes the signed angle (radians in `[-PI, PI]`) of a pointer ray projected onto
 * a rotation gizmo's plane `(center, axisNormal)`, ready for `beginRotate`/`updateRotate`.
 */
export function computeRayAngleOnPlane(
  rayOrigin: DraggerVec3,
  rayDir: DraggerVec3,
  center: DraggerVec3,
  axisNormal: DraggerVec3,
  refAxis?: DraggerVec3,
): { valid: boolean; angleRad: number; hitPoint: DraggerVec3 } {
  const hit = projectRayToPlane(rayOrigin, rayDir, center, axisNormal);
  if (!hit.valid) {
    return { valid: false, angleRad: 0, hitPoint: { ...center } };
  }
  const radial = sub3(hit.point, center);
  if (len3(radial) <= 1e-6) {
    return { valid: false, angleRad: 0, hitPoint: hit.point };
  }
  const n = normalize3(axisNormal, vec3(0, 1, 0));
  let u: DraggerVec3;
  if (refAxis && len3(refAxis) > 1e-6) {
    const proj = sub3(refAxis, scale3(n, dot3(refAxis, n)));
    u = len3(proj) > 1e-6 ? normalize3(proj) : buildOrthonormalBasis(n).secondaryAxis;
  } else {
    u = buildOrthonormalBasis(n).secondaryAxis;
  }
  const v = normalize3(cross3(n, u));
  const angleRad = Math.atan2(dot3(radial, v), dot3(radial, u));
  return { valid: true, angleRad: cleanZero(angleRad), hitPoint: hit.point };
}

/**
 * Computes perspective-invariant gizmo handle scale in world studs so Move/Rotate/Scale/Pivot
 * handles maintain constant apparent screen size at any camera distance (Studio 0.751).
 */
export function computeGizmoWorldScale(
  cameraPos: DraggerVec3,
  gizmoCenter: DraggerVec3,
  fovYRad = 70 * DEG_TO_RAD,
  screenFraction = 0.14,
  minScale = 0.25,
  maxScale = 500,
): number {
  const dist = dist3(cameraPos, gizmoCenter);
  if (!Number.isFinite(dist) || dist <= 1e-5) return minScale;
  const tanHalf = Math.tan(clamp(fovYRad, 0.05, Math.PI - 0.05) * 0.5);
  return clamp(dist * tanHalf * screenFraction, minScale, maxScale);
}

export interface PartRaycastHit {
  partId: number;
  part: DraggerPart;
  distance: number;
  worldPoint: DraggerVec3;
  worldNormal: DraggerVec3;
  faceAxis: DraggerAxis;
  faceSign: 1 | -1;
}

/**
 * Exact Kay-Kajiya slab 3D Ray-vs-OBB intersection for an arbitrarily rotated `DraggerPart`.
 * Returns hit distance, world point, and exact outward world face normal (compatible with
 * `ConstraintPickHit` and `computeSurfacePlacement`).
 */
export function raycastPartObb(
  rayOrigin: DraggerVec3,
  rayDir: DraggerVec3,
  part: DraggerPart,
  maxDist = 10000,
): PartRaycastHit | null {
  if (!Number.isFinite(maxDist) || maxDist <= 0) return null;
  if (!Number.isFinite(rayOrigin.x) || !Number.isFinite(rayOrigin.y) || !Number.isFinite(rayOrigin.z)) return null;
  const dir = normalize3(rayDir, vec3(0, 0, -1));
  const cf = cframeFromPart(part);
  const localOrigin = cframePointToObject(cf, rayOrigin);
  const localDir = cframeVectorToObject(cf, dir);
  const half: readonly [number, number, number] = [
    Number.isFinite(part.sx) ? Math.abs(part.sx) * 0.5 : 0,
    Number.isFinite(part.sy) ? Math.abs(part.sy) * 0.5 : 0,
    Number.isFinite(part.sz) ? Math.abs(part.sz) * 0.5 : 0,
  ];
  const origArr: readonly [number, number, number] = [localOrigin.x, localOrigin.y, localOrigin.z];
  const dirArr: readonly [number, number, number] = [localDir.x, localDir.y, localDir.z];
  const axes: readonly [DraggerAxis, DraggerAxis, DraggerAxis] = ['X', 'Y', 'Z'];

  let tMin = 0;
  let tMax = maxDist;
  let hitAxisIdx = -1;
  let hitSign: 1 | -1 = 1;

  for (let i = 0; i < 3; i++) {
    const o = origArr[i];
    const d = dirArr[i];
    const h = half[i];
    if (Math.abs(d) < 1e-8) {
      if (o < -h || o > h) return null;
      continue;
    }
    let t1 = (-h - o) / d;
    let t2 = (h - o) / d;
    let sign: 1 | -1 = -1;
    if (t1 > t2) {
      const tmp = t1;
      t1 = t2;
      t2 = tmp;
      sign = 1;
    }
    if (t1 > tMin) {
      tMin = t1;
      hitAxisIdx = i;
      hitSign = sign;
    }
    if (t2 < tMax) {
      tMax = t2;
    }
    if (tMin > tMax) return null;
  }

  if (tMax < 0 || tMin > maxDist) return null;
  const dist = tMin;
  const worldPoint = add3(rayOrigin, scale3(dir, dist));

  // If ray started inside the OBB (hitAxisIdx === -1), pick nearest face normal
  if (hitAxisIdx === -1) {
    let minGap = Infinity;
    for (let i = 0; i < 3; i++) {
      const gapPos = Math.abs(half[i] - origArr[i]);
      const gapNeg = Math.abs(origArr[i] + half[i]);
      if (gapPos < minGap) { minGap = gapPos; hitAxisIdx = i; hitSign = 1; }
      if (gapNeg < minGap) { minGap = gapNeg; hitAxisIdx = i; hitSign = -1; }
    }
  }

  const faceAxis = axes[hitAxisIdx];
  const localNormal = scale3(axisVector(faceAxis), hitSign);
  const worldNormal = normalize3(cframeVectorToWorld(cf, localNormal), localNormal);

  return {
    partId: part.id,
    part,
    distance: dist,
    worldPoint,
    worldNormal,
    faceAxis,
    faceSign: hitSign,
  };
}

/** Raycasts against a list of parts, returning the closest `PartRaycastHit` (or `null`). */
export function raycastParts(
  rayOrigin: DraggerVec3,
  rayDir: DraggerVec3,
  parts: readonly DraggerPart[],
  options?: {
    ignoreIds?: ReadonlySet<number>;
    maxDist?: number;
    respectCanQuery?: boolean;
    /** Skip parts with `locked === true` (matches Studio viewport click picking, default false). */
    ignoreLocked?: boolean;
  },
): PartRaycastHit | null {
  let maxDist = options?.maxDist ?? 10000;
  const ignore = options?.ignoreIds;
  const respectCanQuery = options?.respectCanQuery ?? true;
  const ignoreLocked = Boolean(options?.ignoreLocked);
  let best: PartRaycastHit | null = null;
  for (const p of parts) {
    if (ignore && ignore.has(p.id)) continue;
    if (respectCanQuery && p.canQuery === false) continue;
    if (ignoreLocked && p.locked) continue;
    const hit = raycastPartObb(rayOrigin, rayDir, p, maxDist);
    if (hit && hit.distance < maxDist) {
      maxDist = hit.distance;
      best = hit;
    }
  }
  return best;
}

// ---------------------------------------------------------------------------
// 1. ConstraintToolController + 3D Adornment Geometry Generator
// ---------------------------------------------------------------------------

export const CONSTRAINT_CLASSES = Object.freeze([
  'WeldConstraint',
  'RigidConstraint',
  'HingeConstraint',
  'SpringConstraint',
  'TorsionSpringConstraint',
  'RopeConstraint',
  'RodConstraint',
  'PrismaticConstraint',
  'CylindricalConstraint',
  'PlaneConstraint',
  'BallSocketConstraint',
  'UniversalConstraint',
  'AlignPosition',
  'AlignOrientation',
  'LinearVelocity',
  'AngularVelocity',
  'VectorForce',
  'Torque',
  'LineForce',
  'Beam',
  'Trail',
  'NoCollisionConstraint',
] as const);

export type ConstraintClassName = (typeof CONSTRAINT_CLASSES)[number];

export interface ConstraintClassMetadata {
  readonly className: ConstraintClassName;
  readonly usesAttachments: boolean;
  readonly singleAttachmentAllowed: boolean;
  readonly color: readonly [number, number, number];
}

export const CONSTRAINT_METADATA: Readonly<Record<ConstraintClassName, ConstraintClassMetadata>> = Object.freeze({
  WeldConstraint: Object.freeze({ className: 'WeldConstraint', usesAttachments: false, singleAttachmentAllowed: false, color: [0.35, 0.92, 0.45] }),
  RigidConstraint: Object.freeze({ className: 'RigidConstraint', usesAttachments: true, singleAttachmentAllowed: false, color: [0.42, 0.95, 0.62] }),
  HingeConstraint: Object.freeze({ className: 'HingeConstraint', usesAttachments: true, singleAttachmentAllowed: false, color: [0.22, 0.85, 0.98] }),
  SpringConstraint: Object.freeze({ className: 'SpringConstraint', usesAttachments: true, singleAttachmentAllowed: false, color: [0.98, 0.82, 0.22] }),
  TorsionSpringConstraint: Object.freeze({ className: 'TorsionSpringConstraint', usesAttachments: true, singleAttachmentAllowed: false, color: [0.98, 0.72, 0.28] }),
  RopeConstraint: Object.freeze({ className: 'RopeConstraint', usesAttachments: true, singleAttachmentAllowed: false, color: [0.95, 0.56, 0.2] }),
  RodConstraint: Object.freeze({ className: 'RodConstraint', usesAttachments: true, singleAttachmentAllowed: false, color: [0.76, 0.62, 0.38] }),
  PrismaticConstraint: Object.freeze({ className: 'PrismaticConstraint', usesAttachments: true, singleAttachmentAllowed: false, color: [0.32, 0.62, 0.98] }),
  CylindricalConstraint: Object.freeze({ className: 'CylindricalConstraint', usesAttachments: true, singleAttachmentAllowed: false, color: [0.38, 0.72, 0.96] }),
  PlaneConstraint: Object.freeze({ className: 'PlaneConstraint', usesAttachments: true, singleAttachmentAllowed: false, color: [0.45, 0.78, 0.92] }),
  BallSocketConstraint: Object.freeze({ className: 'BallSocketConstraint', usesAttachments: true, singleAttachmentAllowed: false, color: [0.92, 0.42, 0.88] }),
  UniversalConstraint: Object.freeze({ className: 'UniversalConstraint', usesAttachments: true, singleAttachmentAllowed: false, color: [0.28, 0.88, 0.78] }),
  AlignPosition: Object.freeze({ className: 'AlignPosition', usesAttachments: true, singleAttachmentAllowed: false, color: [0.98, 0.68, 0.18] }),
  AlignOrientation: Object.freeze({ className: 'AlignOrientation', usesAttachments: true, singleAttachmentAllowed: false, color: [0.96, 0.52, 0.32] }),
  LinearVelocity: Object.freeze({ className: 'LinearVelocity', usesAttachments: true, singleAttachmentAllowed: true, color: [0.96, 0.32, 0.32] }),
  AngularVelocity: Object.freeze({ className: 'AngularVelocity', usesAttachments: true, singleAttachmentAllowed: true, color: [0.92, 0.28, 0.56] }),
  VectorForce: Object.freeze({ className: 'VectorForce', usesAttachments: true, singleAttachmentAllowed: true, color: [0.98, 0.42, 0.28] }),
  Torque: Object.freeze({ className: 'Torque', usesAttachments: true, singleAttachmentAllowed: true, color: [0.94, 0.36, 0.68] }),
  LineForce: Object.freeze({ className: 'LineForce', usesAttachments: true, singleAttachmentAllowed: false, color: [0.96, 0.58, 0.34] }),
  Beam: Object.freeze({ className: 'Beam', usesAttachments: true, singleAttachmentAllowed: false, color: [0.95, 0.95, 0.98] }),
  Trail: Object.freeze({ className: 'Trail', usesAttachments: true, singleAttachmentAllowed: false, color: [0.85, 0.92, 0.98] }),
  NoCollisionConstraint: Object.freeze({ className: 'NoCollisionConstraint', usesAttachments: false, singleAttachmentAllowed: false, color: [0.68, 0.72, 0.78] }),
});

export type ConstraintToolPhase = 'idle' | 'pick_first_attachment' | 'pick_second_attachment';

export interface ConstraintPickHit {
  partId: number;
  worldPoint: DraggerVec3;
  worldNormal: DraggerVec3;
  part: DraggerPart;
}

export interface ConstraintAttachmentDescriptor {
  id: string;
  name: string;
  className: 'Attachment';
  partId: number;
  /** Local-space position offset relative to parent part CFrame. */
  position: DraggerVec3;
  /** Local-space primary axis. */
  axis: DraggerVec3;
  /** Local-space secondary axis. */
  secondaryAxis: DraggerVec3;
  /** Local-space CFrame relative to parent part CFrame. */
  cframe: DraggerCFrame;
  /** World-space position snapshot at authoring time. */
  worldPosition: DraggerVec3;
}

export interface ConstraintDescriptor {
  id: string;
  name: string;
  className: ConstraintClassName;
  attachment0Id: string | null;
  attachment1Id: string | null;
  part0Id: number;
  part1Id: number | null;
  worldStart: DraggerVec3;
  worldEnd: DraggerVec3;
  restLength: number;
  enabled: boolean;
  color: readonly [number, number, number];
  properties: Record<string, number | boolean | string>;
}

export interface ConstraintToolEmitResult {
  attachments: ConstraintAttachmentDescriptor[];
  constraint: ConstraintDescriptor;
}

export interface ConstraintToolOptions {
  /** Keep tool in pick_first_attachment after emitting instead of returning to idle. */
  continuous?: boolean;
  idPrefix?: string;
}

export interface ConstraintHoverPreview {
  className: ConstraintClassName;
  start: DraggerVec3;
  end: DraggerVec3;
  length: number;
  color: readonly [number, number, number];
}

export interface ConstraintAdornmentSegment {
  a: DraggerVec3;
  b: DraggerVec3;
  color: readonly [number, number, number];
  alpha: number;
  alwaysOnTop: boolean;
  kind: 'line' | 'ring' | 'coil' | 'rope' | 'arrow' | 'attachment';
}

export interface ConstraintAdornmentBatch {
  segments: ConstraintAdornmentSegment[];
  /** Packed gl.LINES vertex positions: [ax,ay,az,bx,by,bz, ...]. */
  vertices: Float32Array;
  /** Packed gl.LINES vertex RGB colors: [r,g,b,r,g,b, ...]. */
  colors: Float32Array;
  vertexCount: number;
}

export function isConstraintClassName(value: unknown): value is ConstraintClassName {
  return typeof value === 'string' && Object.prototype.hasOwnProperty.call(CONSTRAINT_METADATA, value);
}

function defaultConstraintProperties(
  className: ConstraintClassName,
  restLength: number,
  axisWorld: DraggerVec3,
): Record<string, number | boolean | string> {
  switch (className) {
    case 'SpringConstraint':
      return {
        FreeLength: Math.max(0.1, restLength),
        Stiffness: 1000,
        Damping: 10,
        Coils: 6,
        Radius: 0.4,
      };
    case 'RopeConstraint':
      return {
        Length: Math.max(0.1, restLength),
        Thickness: 0.1,
        Restitution: 0,
      };
    case 'RodConstraint':
      return {
        Length: Math.max(0.1, restLength),
        Thickness: 0.1,
      };
    case 'HingeConstraint':
      return {
        ActuatorType: 'None',
        LimitsEnabled: false,
        LowerAngle: -45,
        UpperAngle: 45,
      };
    case 'PrismaticConstraint':
    case 'CylindricalConstraint':
      return {
        LimitsEnabled: false,
        LowerLimit: -5,
        UpperLimit: 5,
      };
    case 'BallSocketConstraint':
      return {
        LimitsEnabled: false,
        UpperAngle: 45,
        TwistLimitsEnabled: false,
      };
    case 'UniversalConstraint':
      return {
        LimitsEnabled: false,
        MaxAngle: 45,
      };
    case 'AlignPosition':
      return {
        MaxForce: 10000,
        Responsiveness: 10,
        RigidityEnabled: false,
      };
    case 'AlignOrientation':
      return {
        MaxTorque: 10000,
        Responsiveness: 10,
        RigidityEnabled: false,
      };
    case 'LinearVelocity':
      return {
        MaxForce: 10000,
        VectorVelocityX: axisWorld.x * 10,
        VectorVelocityY: axisWorld.y * 10,
        VectorVelocityZ: axisWorld.z * 10,
      };
    case 'AngularVelocity':
      return {
        MaxTorque: 10000,
        AngularVelocityX: axisWorld.x * 2,
        AngularVelocityY: axisWorld.y * 2,
        AngularVelocityZ: axisWorld.z * 2,
      };
    case 'Beam':
      return {
        Width0: 1,
        Width1: 1,
        CurveSize0: 0,
        CurveSize1: 0,
        Segments: 10,
      };
    case 'Trail':
      return {
        Lifetime: 2,
        MinLength: 0.1,
        FaceCamera: false,
      };
    case 'TorsionSpringConstraint':
      return {
        Stiffness: 100,
        Damping: 5,
        Coils: 4,
        Radius: 0.4,
        LimitsEnabled: false,
        MaxAngle: 45,
      };
    case 'VectorForce':
      return {
        ForceX: axisWorld.x * 1000,
        ForceY: axisWorld.y * 1000,
        ForceZ: axisWorld.z * 1000,
        ApplyAtCenterOfMass: false,
      };
    case 'Torque':
      return {
        TorqueX: axisWorld.x * 1000,
        TorqueY: axisWorld.y * 1000,
        TorqueZ: axisWorld.z * 1000,
      };
    case 'LineForce':
      return {
        Magnitude: 1000,
        InverseSquareLaw: false,
        ReactionForceEnabled: false,
      };
    case 'PlaneConstraint':
    case 'RigidConstraint':
    case 'WeldConstraint':
    case 'NoCollisionConstraint':
    default:
      return {};
  }
}

export class ConstraintToolController {
  private phase: ConstraintToolPhase = 'idle';
  private activeClass: ConstraintClassName | null = null;
  private firstPick: ConstraintPickHit | null = null;
  private seq = 1;
  private continuous = false;
  private idPrefix = 'studio';

  constructor(options?: ConstraintToolOptions) {
    if (options?.continuous) this.continuous = true;
    if (options?.idPrefix) this.idPrefix = options.idPrefix;
  }

  getPhase(): ConstraintToolPhase {
    return this.phase;
  }

  getActiveClass(): ConstraintClassName | null {
    return this.activeClass;
  }

  getFirstPick(): ConstraintPickHit | null {
    return this.firstPick;
  }

  setContinuous(value: boolean): void {
    this.continuous = value;
  }

  begin(className: ConstraintClassName): void {
    this.activeClass = className;
    this.firstPick = null;
    this.phase = 'pick_first_attachment';
  }

  cancel(): void {
    this.phase = 'idle';
    this.activeClass = null;
    this.firstPick = null;
  }

  getHoverPreview(hoverHit: ConstraintPickHit | null): ConstraintHoverPreview | null {
    if (this.phase !== 'pick_second_attachment' || !this.activeClass || !this.firstPick || !hoverHit) {
      return null;
    }
    const meta = CONSTRAINT_METADATA[this.activeClass];
    const start = this.firstPick.worldPoint;
    const end = hoverHit.worldPoint;
    return {
      className: this.activeClass,
      start,
      end,
      length: dist3(start, end),
      color: meta.color,
    };
  }

  pick(hit: ConstraintPickHit, options?: { finishSingle?: boolean }): ConstraintToolEmitResult | null {
    if (this.phase === 'idle' || !this.activeClass) return null;

    const meta = CONSTRAINT_METADATA[this.activeClass];
    if (this.phase === 'pick_first_attachment') {
      this.firstPick = {
        partId: hit.partId,
        worldPoint: { ...hit.worldPoint },
        worldNormal: normalize3(hit.worldNormal),
        part: { ...hit.part },
      };

      if (meta.singleAttachmentAllowed && options?.finishSingle) {
        return this.emit(this.firstPick, null);
      }
      this.phase = 'pick_second_attachment';
      return null;
    }

    if (this.phase === 'pick_second_attachment' && !meta.usesAttachments && this.firstPick?.partId === hit.partId) {
      return null;
    }

    return this.emit(this.firstPick!, hit);
  }

  private buildAttachment(
    name: string,
    hit: ConstraintPickHit,
    worldAxisHint: DraggerVec3,
  ): ConstraintAttachmentDescriptor {
    const partCf = cframeFromPart(hit.part);
    const localPos = cframePointToObject(partCf, hit.worldPoint);
    const basis = buildOrthonormalBasis(worldAxisHint);
    const localAxis = normalize3(cframeVectorToObject(partCf, basis.axis), vec3(1, 0, 0));
    const localSecondary = normalize3(cframeVectorToObject(partCf, basis.secondaryAxis), vec3(0, 1, 0));
    const localTertiary = normalize3(cross3(localAxis, localSecondary), vec3(0, 0, 1));
    const id = `${this.idPrefix}_att_${this.seq++}`;

    return {
      id,
      name,
      className: 'Attachment',
      partId: hit.partId,
      position: localPos,
      axis: localAxis,
      secondaryAxis: localSecondary,
      cframe: {
        position: localPos,
        rotation: mat3FromColumns(localAxis, localSecondary, localTertiary),
      },
      worldPosition: { ...hit.worldPoint },
    };
  }

  private emit(first: ConstraintPickHit, second: ConstraintPickHit | null): ConstraintToolEmitResult {
    const className = this.activeClass!;
    const meta = CONSTRAINT_METADATA[className];
    const start = first.worldPoint;
    const end = second ? second.worldPoint : add3(start, scale3(first.worldNormal, 2));
    const restLength = second ? dist3(start, end) : 0;
    const axisWorld = second
      ? normalize3(sub3(end, start), first.worldNormal)
      : normalize3(first.worldNormal);

    const attachments: ConstraintAttachmentDescriptor[] = [];
    let attachment0Id: string | null = null;
    let attachment1Id: string | null = null;

    if (meta.usesAttachments) {
      const a0 = this.buildAttachment('Attachment0', first, axisWorld);
      attachments.push(a0);
      attachment0Id = a0.id;
      if (second) {
        const a1 = this.buildAttachment('Attachment1', second, axisWorld);
        attachments.push(a1);
        attachment1Id = a1.id;
      }
    }

    const constraintId = `${this.idPrefix}_cst_${this.seq++}`;
    const constraint: ConstraintDescriptor = {
      id: constraintId,
      name: className,
      className,
      attachment0Id,
      attachment1Id,
      part0Id: first.partId,
      part1Id: second ? second.partId : null,
      worldStart: { ...start },
      worldEnd: { ...end },
      restLength,
      enabled: true,
      color: meta.color,
      properties: defaultConstraintProperties(className, restLength, axisWorld),
    };

    this.firstPick = null;
    if (this.continuous) {
      this.phase = 'pick_first_attachment';
    } else {
      this.phase = 'idle';
      this.activeClass = null;
    }

    return { attachments, constraint };
  }
}

function pushRing(
  out: ConstraintAdornmentSegment[],
  center: DraggerVec3,
  normal: DraggerVec3,
  radius: number,
  steps: number,
  color: readonly [number, number, number],
  kind: ConstraintAdornmentSegment['kind'],
): void {
  const { secondaryAxis, tertiaryAxis } = buildOrthonormalBasis(normal);
  let prev: DraggerVec3 | null = null;
  for (let i = 0; i <= steps; i++) {
    const t = (i / steps) * Math.PI * 2;
    const pt = add3(
      center,
      add3(scale3(secondaryAxis, Math.cos(t) * radius), scale3(tertiaryAxis, Math.sin(t) * radius)),
    );
    if (prev) {
      out.push({ a: prev, b: pt, color, alpha: 0.95, alwaysOnTop: true, kind });
    }
    prev = pt;
  }
}

function pushAttachmentMarker(
  out: ConstraintAdornmentSegment[],
  pos: DraggerVec3,
  size: number,
): void {
  const red: readonly [number, number, number] = [0.95, 0.3, 0.3];
  const green: readonly [number, number, number] = [0.3, 0.95, 0.35];
  const blue: readonly [number, number, number] = [0.3, 0.55, 0.98];
  out.push({ a: add3(pos, vec3(-size, 0, 0)), b: add3(pos, vec3(size, 0, 0)), color: red, alpha: 0.9, alwaysOnTop: true, kind: 'attachment' });
  out.push({ a: add3(pos, vec3(0, -size, 0)), b: add3(pos, vec3(0, size, 0)), color: green, alpha: 0.9, alwaysOnTop: true, kind: 'attachment' });
  out.push({ a: add3(pos, vec3(0, 0, -size)), b: add3(pos, vec3(0, 0, size)), color: blue, alpha: 0.9, alwaysOnTop: true, kind: 'attachment' });
}

function pushArrowHead(
  out: ConstraintAdornmentSegment[],
  tip: DraggerVec3,
  dir: DraggerVec3,
  size: number,
  color: readonly [number, number, number],
): void {
  const { axis, secondaryAxis, tertiaryAxis } = buildOrthonormalBasis(dir);
  const base = add3(tip, scale3(axis, -size));
  out.push({ a: tip, b: add3(base, scale3(secondaryAxis, size * 0.45)), color, alpha: 1, alwaysOnTop: true, kind: 'arrow' });
  out.push({ a: tip, b: add3(base, scale3(secondaryAxis, -size * 0.45)), color, alpha: 1, alwaysOnTop: true, kind: 'arrow' });
  out.push({ a: tip, b: add3(base, scale3(tertiaryAxis, size * 0.45)), color, alpha: 1, alwaysOnTop: true, kind: 'arrow' });
  out.push({ a: tip, b: add3(base, scale3(tertiaryAxis, -size * 0.45)), color, alpha: 1, alwaysOnTop: true, kind: 'arrow' });
}

function resolveAttachmentWorld(
  att: ConstraintAttachmentDescriptor,
  partMap: Map<number, DraggerPart>,
): { pos: DraggerVec3; axis: DraggerVec3 } {
  const part = partMap.get(att.partId);
  if (!part) {
    return { pos: att.worldPosition, axis: att.axis };
  }
  const cf = cframeFromPart(part);
  return {
    pos: cframePointToWorld(cf, att.position),
    axis: normalize3(cframeVectorToWorld(cf, att.axis)),
  };
}

/**
 * Generates color-coded 3D adornment geometry (lines, rings, coils, catenary ropes,
 * arrows, attachment markers) ready for WebGL2 gl.LINES rendering.
 */
export function buildConstraintAdornments(
  constraints: readonly ConstraintDescriptor[],
  attachments: readonly ConstraintAttachmentDescriptor[],
  parts: readonly DraggerPart[],
): ConstraintAdornmentBatch {
  const partMap = new Map<number, DraggerPart>();
  for (const p of parts) partMap.set(p.id, p);

  const attMap = new Map<string, ConstraintAttachmentDescriptor>();
  for (const a of attachments) attMap.set(a.id, a);

  const segments: ConstraintAdornmentSegment[] = [];
  const markedAttachments = new Set<string>();

  for (const c of constraints) {
    if (!c.enabled) continue;
    const color = c.color ?? CONSTRAINT_METADATA[c.className].color;

    const a0 = c.attachment0Id ? attMap.get(c.attachment0Id) : undefined;
    const a1 = c.attachment1Id ? attMap.get(c.attachment1Id) : undefined;

    let start = c.worldStart;
    let end = c.worldEnd;
    let axis = normalize3(sub3(end, start), vec3(0, 1, 0));

    if (a0) {
      const r0 = resolveAttachmentWorld(a0, partMap);
      start = r0.pos;
      axis = r0.axis;
      if (!markedAttachments.has(a0.id)) {
        markedAttachments.add(a0.id);
        pushAttachmentMarker(segments, r0.pos, 0.25);
      }
    } else {
      const p0 = partMap.get(c.part0Id);
      if (p0) start = vec3(p0.x, p0.y, p0.z);
    }

    if (a1) {
      const r1 = resolveAttachmentWorld(a1, partMap);
      end = r1.pos;
      if (!markedAttachments.has(a1.id)) {
        markedAttachments.add(a1.id);
        pushAttachmentMarker(segments, r1.pos, 0.25);
      }
    } else if (c.part1Id !== null) {
      const p1 = partMap.get(c.part1Id);
      if (p1) end = vec3(p1.x, p1.y, p1.z);
    }

    const delta = sub3(end, start);
    const length = len3(delta);
    const lineDir = length > 1e-6 ? scale3(delta, 1 / length) : axis;

    switch (c.className) {
      case 'SpringConstraint': {
        const rawCoils = Number(c.properties.Coils ?? 6);
        const coils = clamp(Number.isFinite(rawCoils) ? rawCoils : 6, 2, 64);
        const rawRadius = Number(c.properties.Radius ?? 0.4);
        const radius = clamp(Number.isFinite(rawRadius) ? rawRadius : 0.4, 0.05, 50);
        const { secondaryAxis, tertiaryAxis } = buildOrthonormalBasis(lineDir);
        const samples = Math.round(coils * 10);
        let prev = start;
        for (let i = 1; i <= samples; i++) {
          const t = i / samples;
          const envelope = Math.sin(Math.min(1, Math.min(t * 8, (1 - t) * 8)) * (Math.PI / 2));
          const angle = t * coils * Math.PI * 2;
          const base = add3(start, scale3(delta, t));
          const offset = add3(
            scale3(secondaryAxis, Math.cos(angle) * radius * envelope),
            scale3(tertiaryAxis, Math.sin(angle) * radius * envelope),
          );
          const pt = add3(base, offset);
          segments.push({ a: prev, b: pt, color, alpha: 0.95, alwaysOnTop: true, kind: 'coil' });
          prev = pt;
        }
        break;
      }

      case 'RopeConstraint': {
        const rawTargetLen = Number(c.properties.Length ?? c.restLength);
        const targetLen = Number.isFinite(rawTargetLen) ? rawTargetLen : (Number.isFinite(c.restLength) ? c.restLength : length);
        const slack = Math.max(0, targetLen - length);
        const sag = clamp(slack * 0.6, 0, 6);
        const steps = 16;
        let prev = start;
        for (let i = 1; i <= steps; i++) {
          const t = i / steps;
          const pt = add3(start, scale3(delta, t));
          pt.y -= 4 * sag * t * (1 - t);
          segments.push({ a: prev, b: pt, color, alpha: 0.95, alwaysOnTop: true, kind: 'rope' });
          prev = pt;
        }
        break;
      }

      case 'HingeConstraint': {
        const radius = 0.7;
        pushRing(segments, start, lineDir, radius, 20, color, 'ring');
        segments.push({
          a: add3(start, scale3(lineDir, -0.9)),
          b: add3(start, scale3(lineDir, 0.9)),
          color,
          alpha: 0.95,
          alwaysOnTop: true,
          kind: 'line',
        });
        if (length > 0.05) {
          segments.push({ a: start, b: end, color, alpha: 0.85, alwaysOnTop: true, kind: 'line' });
        }
        break;
      }

      case 'AngularVelocity':
      case 'Torque': {
        pushRing(segments, start, axis, 0.85, 20, color, 'ring');
        const arrowEnd = add3(start, scale3(axis, 1.4));
        segments.push({ a: start, b: arrowEnd, color, alpha: 1, alwaysOnTop: true, kind: 'line' });
        pushArrowHead(segments, arrowEnd, axis, 0.35, color);
        break;
      }

      case 'TorsionSpringConstraint': {
        const rawRadius = Number(c.properties.Radius ?? 0.4);
        const outerR = clamp(Number.isFinite(rawRadius) ? rawRadius * 1.625 : 0.65, 0.1, 50);
        const innerR = outerR * 0.62;
        pushRing(segments, start, axis, outerR, 20, color, 'coil');
        pushRing(segments, start, axis, innerR, 16, color, 'coil');
        if (length > 0.05) {
          segments.push({ a: start, b: end, color, alpha: 0.85, alwaysOnTop: true, kind: 'line' });
        }
        break;
      }

      case 'PlaneConstraint': {
        const { secondaryAxis, tertiaryAxis } = buildOrthonormalBasis(axis);
        const r = 0.8;
        const c0 = add3(start, add3(scale3(secondaryAxis, -r), scale3(tertiaryAxis, -r)));
        const c1 = add3(start, add3(scale3(secondaryAxis, r), scale3(tertiaryAxis, -r)));
        const c2 = add3(start, add3(scale3(secondaryAxis, r), scale3(tertiaryAxis, r)));
        const c3 = add3(start, add3(scale3(secondaryAxis, -r), scale3(tertiaryAxis, r)));
        segments.push({ a: c0, b: c1, color, alpha: 0.9, alwaysOnTop: true, kind: 'line' });
        segments.push({ a: c1, b: c2, color, alpha: 0.9, alwaysOnTop: true, kind: 'line' });
        segments.push({ a: c2, b: c3, color, alpha: 0.9, alwaysOnTop: true, kind: 'line' });
        segments.push({ a: c3, b: c0, color, alpha: 0.9, alwaysOnTop: true, kind: 'line' });
        if (length > 0.05) {
          segments.push({ a: start, b: end, color, alpha: 0.85, alwaysOnTop: true, kind: 'line' });
        }
        break;
      }

      case 'BallSocketConstraint':
      case 'UniversalConstraint': {
        const { secondaryAxis, tertiaryAxis } = buildOrthonormalBasis(lineDir);
        pushRing(segments, start, secondaryAxis, 0.55, 16, color, 'ring');
        pushRing(segments, start, tertiaryAxis, 0.55, 16, color, 'ring');
        if (length > 0.05) {
          segments.push({ a: start, b: end, color, alpha: 0.9, alwaysOnTop: true, kind: 'line' });
        }
        break;
      }

      case 'CylindricalConstraint': {
        pushRing(segments, start, lineDir, 0.5, 16, color, 'ring');
        segments.push({ a: start, b: end, color, alpha: 0.95, alwaysOnTop: true, kind: 'line' });
        pushArrowHead(segments, end, lineDir, 0.35, color);
        break;
      }

      case 'PrismaticConstraint':
      case 'LinearVelocity':
      case 'VectorForce':
      case 'LineForce': {
        const isSingle = c.className === 'LinearVelocity' || c.className === 'VectorForce';
        const arrowEnd = isSingle && length < 0.05
          ? add3(start, scale3(axis, 2.0))
          : end;
        const dir = normalize3(sub3(arrowEnd, start), axis);
        segments.push({ a: start, b: arrowEnd, color, alpha: 0.95, alwaysOnTop: true, kind: 'line' });
        pushArrowHead(segments, arrowEnd, dir, 0.35, color);
        break;
      }

      case 'AlignPosition':
      case 'AlignOrientation': {
        segments.push({ a: start, b: end, color, alpha: 0.9, alwaysOnTop: true, kind: 'line' });
        pushRing(segments, end, lineDir, 0.45, 14, color, 'ring');
        break;
      }

      case 'Beam': {
        const rawCurve0 = Number(c.properties.CurveSize0 ?? 0);
        const rawCurve1 = Number(c.properties.CurveSize1 ?? 0);
        const rawSteps = Number(c.properties.Segments ?? 12);
        const curve0 = Number.isFinite(rawCurve0) ? rawCurve0 : 0;
        const curve1 = Number.isFinite(rawCurve1) ? rawCurve1 : 0;
        const steps = clamp(Math.round(Number.isFinite(rawSteps) ? rawSteps : 12), 4, 48);
        const { secondaryAxis } = buildOrthonormalBasis(lineDir);
        const c0 = add3(start, scale3(secondaryAxis, curve0));
        const c1 = add3(end, scale3(secondaryAxis, curve1));
        let prev = start;
        for (let i = 1; i <= steps; i++) {
          const t = i / steps;
          const u = 1 - t;
          const pt = vec3(
            u * u * u * start.x + 3 * u * u * t * c0.x + 3 * u * t * t * c1.x + t * t * t * end.x,
            u * u * u * start.y + 3 * u * u * t * c0.y + 3 * u * t * t * c1.y + t * t * t * end.y,
            u * u * u * start.z + 3 * u * u * t * c0.z + 3 * u * t * t * c1.z + t * t * t * end.z,
          );
          segments.push({ a: prev, b: pt, color, alpha: 0.9, alwaysOnTop: true, kind: 'line' });
          prev = pt;
        }
        break;
      }

      case 'Trail': {
        const { secondaryAxis } = buildOrthonormalBasis(lineDir);
        const offset = scale3(secondaryAxis, 0.25);
        segments.push({ a: start, b: end, color, alpha: 0.95, alwaysOnTop: true, kind: 'line' });
        segments.push({ a: add3(start, offset), b: add3(end, offset), color, alpha: 0.7, alwaysOnTop: true, kind: 'line' });
        segments.push({ a: sub3(start, offset), b: sub3(end, offset), color, alpha: 0.7, alwaysOnTop: true, kind: 'line' });
        break;
      }

      case 'RigidConstraint': {
        segments.push({ a: start, b: end, color, alpha: 0.95, alwaysOnTop: true, kind: 'line' });
        pushRing(segments, start, lineDir, 0.3, 12, color, 'ring');
        pushRing(segments, end, lineDir, 0.3, 12, color, 'ring');
        break;
      }

      case 'WeldConstraint':
      case 'NoCollisionConstraint':
      case 'RodConstraint':
      default: {
        segments.push({ a: start, b: end, color, alpha: 0.95, alwaysOnTop: true, kind: 'line' });
        pushRing(segments, start, lineDir, 0.18, 6, color, 'ring');
        pushRing(segments, end, lineDir, 0.18, 6, color, 'ring');
        break;
      }
    }
  }

  const vertexCount = segments.length * 2;
  const vertices = new Float32Array(vertexCount * 3);
  const colors = new Float32Array(vertexCount * 3);

  let ptr = 0;
  for (const s of segments) {
    vertices[ptr] = s.a.x;
    vertices[ptr + 1] = s.a.y;
    vertices[ptr + 2] = s.a.z;
    colors[ptr] = s.color[0];
    colors[ptr + 1] = s.color[1];
    colors[ptr + 2] = s.color[2];
    ptr += 3;

    vertices[ptr] = s.b.x;
    vertices[ptr + 1] = s.b.y;
    vertices[ptr + 2] = s.b.z;
    colors[ptr] = s.color[0];
    colors[ptr + 1] = s.color[1];
    colors[ptr + 2] = s.color[2];
    ptr += 3;
  }

  return { segments, vertices, colors, vertexCount };
}

// ---------------------------------------------------------------------------
// 2. TransformDraggerState (Combined Move + Rotate Gizmo Math)
// ---------------------------------------------------------------------------

export interface TransformDraggerOptions {
  useLocalSpace?: boolean;
  snapMoveEnabled?: boolean;
  snapMoveStep?: number;
  snapRotateEnabled?: boolean;
  snapRotateStepDeg?: number;
  /** Multiplier applied when Shift fine-snap is held (default 0.2 = 1/5th of snap step). */
  fineSnapMultiplier?: number;
  /** Optional explicit fine-snap move step (overrides snapMoveStep * fineSnapMultiplier). */
  fineSnapMoveStep?: number;
  /** Optional explicit fine-snap rotate step in degrees. */
  fineSnapRotateStepDeg?: number;
  pivotOffset?: DraggerVec3;
  /** Minimum part dimension along any axis during Scale drags (Roblox BasePart min is 0.001). */
  minPartSize?: number;
  /** Maximum part dimension along any axis during Scale drags (Roblox BasePart max is 2048). */
  maxPartSize?: number;
}

export interface DragModifierKeys {
  /** Shift: fine snap for Move/Rotate, uniform 3-axis scale for Resize. */
  shift?: boolean;
  /** Alt: temporarily bypass snap (free move/rotate), symmetric scale from center for Resize. */
  alt?: boolean;
  /** Ctrl/Cmd modifier. */
  ctrl?: boolean;
}

export interface TransformPartUpdate {
  id: number;
  position: DraggerVec3;
  rotation: DraggerMat3;
  euler: DraggerVec3;
  size: DraggerVec3;
  pivotOffset?: DraggerCFrame;
}

export interface TransformTranslateResult {
  axis: DraggerAxis;
  axisDirection: DraggerVec3;
  rawDistance: number;
  snappedDistance: number;
  delta: DraggerVec3;
  position: DraggerVec3;
  effectiveStep: number;
  snapped: boolean;
}

export interface TransformRotateResult {
  axis: DraggerAxis;
  axisDirection: DraggerVec3;
  rawAngleRad: number;
  snappedAngleRad: number;
  rotation: DraggerMat3;
  euler: DraggerVec3;
  position: DraggerVec3;
  effectiveStepDeg: number;
  snapped: boolean;
}

export interface TransformSelectionTranslateResult {
  axis: DraggerAxis;
  axisDirection: DraggerVec3;
  rawDistance: number;
  snappedDistance: number;
  delta: DraggerVec3;
  effectiveStep: number;
  snapped: boolean;
  parts: TransformPartUpdate[];
}

export interface TransformSelectionPlaneTranslateResult {
  plane: DraggerPlane;
  uAxis: DraggerVec3;
  vAxis: DraggerVec3;
  normal: DraggerVec3;
  rawU: number;
  rawV: number;
  snappedU: number;
  snappedV: number;
  delta: DraggerVec3;
  effectiveStep: number;
  snapped: boolean;
  parts: TransformPartUpdate[];
}

export interface TransformSelectionRotateResult {
  axis: DraggerAxis;
  axisDirection: DraggerVec3;
  pivotWorld: DraggerVec3;
  rawAngleRad: number;
  snappedAngleRad: number;
  effectiveStepDeg: number;
  snapped: boolean;
  parts: TransformPartUpdate[];
}

export interface TransformSelectionScaleResult {
  axis: DraggerAxis;
  sign: 1 | -1;
  axisDirection: DraggerVec3;
  rawDistance: number;
  snappedDistance: number;
  scaleFactor: DraggerVec3;
  uniform: boolean;
  symmetric: boolean;
  parts: TransformPartUpdate[];
}

/** Wraps an angle delta into (-PI, PI] for continuous multi-turn unwrapping across +/-PI. */
export function unwrapAngleDelta(prevWrappedRad: number, nextWrappedRad: number): number {
  let d = nextWrappedRad - prevWrappedRad;
  while (d > Math.PI) d -= Math.PI * 2;
  while (d <= -Math.PI) d += Math.PI * 2;
  return d;
}

export class TransformDraggerState {
  useLocalSpace: boolean;
  snapMoveEnabled: boolean;
  snapMoveStep: number;
  snapRotateEnabled: boolean;
  snapRotateStepDeg: number;
  fineSnapMultiplier: number;
  fineSnapMoveStep: number | null;
  fineSnapRotateStepDeg: number | null;
  minPartSize: number;
  maxPartSize: number;
  pivotOffset: DraggerVec3;

  private mode: 'idle' | 'translate' | 'translate_plane' | 'rotate' | 'scale' = 'idle';
  private activeAxis: DraggerAxis | null = null;
  private activePlane: DraggerPlane | null = null;
  private planeUAxis: DraggerVec3 | null = null;
  private planeVAxis: DraggerVec3 | null = null;
  private planeNormal: DraggerVec3 | null = null;
  private scaleSign: 1 | -1 = 1;
  private startPart: DraggerPart | null = null;
  private startParts: DraggerPart[] = [];
  private startCfs: DraggerCFrame[] = [];
  private startBounds: SelectionBoundingBox | null = null;
  private startCf: DraggerCFrame | null = null;
  private startPivotWorld: DraggerVec3 | null = null;
  private startAxisDir: DraggerVec3 | null = null;
  private startPoint: DraggerVec3 | null = null;
  private startAngleRad = 0;
  private lastRayWrappedAngleRad: number | null = null;
  private accumulatedRayAngleRad = 0;

  constructor(options?: TransformDraggerOptions) {
    this.useLocalSpace = options?.useLocalSpace ?? false;
    this.snapMoveEnabled = options?.snapMoveEnabled ?? true;
    this.snapMoveStep = Math.max(1e-4, options?.snapMoveStep ?? 1);
    this.snapRotateEnabled = options?.snapRotateEnabled ?? true;
    this.snapRotateStepDeg = Math.max(0.1, options?.snapRotateStepDeg ?? 45);
    this.fineSnapMultiplier = clamp(options?.fineSnapMultiplier ?? 0.2, 0.01, 1);
    this.fineSnapMoveStep = options?.fineSnapMoveStep != null && options.fineSnapMoveStep > 0
      ? options.fineSnapMoveStep
      : null;
    this.fineSnapRotateStepDeg = options?.fineSnapRotateStepDeg != null && options.fineSnapRotateStepDeg > 0
      ? options.fineSnapRotateStepDeg
      : null;
    this.minPartSize = Math.max(1e-4, options?.minPartSize ?? 0.001);
    this.maxPartSize = Math.max(this.minPartSize, options?.maxPartSize ?? 2048);
    this.pivotOffset = options?.pivotOffset ? { ...options.pivotOffset } : vec3(0, 0, 0);
  }

  isDragging(): boolean {
    return this.mode !== 'idle';
  }

  getMode(): 'idle' | 'translate' | 'translate_plane' | 'rotate' | 'scale' {
    return this.mode;
  }

  setUseLocalSpace(useLocal: boolean): void {
    this.useLocalSpace = useLocal;
  }

  /** Toggles between World and Local space (Studio Ctrl+L shortcut) and returns the new state. */
  toggleLocalSpace(): boolean {
    this.useLocalSpace = !this.useLocalSpace;
    return this.useLocalSpace;
  }

  setPivotOffset(offset: DraggerVec3): void {
    this.pivotOffset = { ...offset };
  }

  setSnapMove(enabled: boolean, step?: number): void {
    this.snapMoveEnabled = enabled;
    if (step !== undefined && step > 0) this.snapMoveStep = step;
  }

  setSnapRotate(enabled: boolean, stepDeg?: number): void {
    this.snapRotateEnabled = enabled;
    if (stepDeg !== undefined && stepDeg > 0) this.snapRotateStepDeg = stepDeg;
  }

  getEffectiveMoveStep(modifiers?: DragModifierKeys): { enabled: boolean; step: number } {
    if (modifiers?.alt || !this.snapMoveEnabled || this.snapMoveStep <= 0) {
      return { enabled: false, step: 0 };
    }
    if (modifiers?.shift) {
      const fine = this.fineSnapMoveStep ?? Math.max(1e-4, this.snapMoveStep * this.fineSnapMultiplier);
      return { enabled: true, step: fine };
    }
    return { enabled: true, step: this.snapMoveStep };
  }

  getEffectiveRotateStepDeg(modifiers?: DragModifierKeys): { enabled: boolean; stepDeg: number } {
    if (modifiers?.alt || !this.snapRotateEnabled || this.snapRotateStepDeg <= 0) {
      return { enabled: false, stepDeg: 0 };
    }
    if (modifiers?.shift) {
      const fine = this.fineSnapRotateStepDeg ?? Math.max(0.1, this.snapRotateStepDeg * this.fineSnapMultiplier);
      return { enabled: true, stepDeg: fine };
    }
    return { enabled: true, stepDeg: this.snapRotateStepDeg };
  }

  getPivotWorld(part: DraggerPart): DraggerVec3 {
    if (part.pivotOffset) {
      const wp = getPartWorldPivot(part);
      return add3(wp.position, mat3MulVec(wp.rotation, this.pivotOffset));
    }
    const cf = cframeFromPart(part);
    return cframePointToWorld(cf, this.pivotOffset);
  }

  getAxisDirection(part: DraggerPart, axis: DraggerAxis): DraggerVec3 {
    const base = axisVector(axis);
    if (!this.useLocalSpace) return base;
    const pivotCf = getPartWorldPivot(part);
    return normalize3(cframeVectorToWorld(pivotCf, base), base);
  }

  snapScalar(
    value: number,
    step = this.snapMoveStep,
    enabled = this.snapMoveEnabled,
    modifiers?: DragModifierKeys,
  ): number {
    if (modifiers) {
      const eff = this.getEffectiveMoveStep(modifiers);
      if (!eff.enabled) return cleanZero(value);
      return snapScalarValue(value, eff.step);
    }
    if (!enabled || step <= 0) return cleanZero(value);
    return snapScalarValue(value, step);
  }

  snapAngleRad(
    angleRad: number,
    stepDeg = this.snapRotateStepDeg,
    enabled = this.snapRotateEnabled,
    modifiers?: DragModifierKeys,
  ): number {
    if (modifiers) {
      const eff = this.getEffectiveRotateStepDeg(modifiers);
      if (!eff.enabled) return cleanZero(angleRad);
      const stepRad = eff.stepDeg * DEG_TO_RAD;
      return cleanZero(Math.round(angleRad / stepRad) * stepRad);
    }
    if (!enabled || stepDeg <= 0) return cleanZero(angleRad);
    const stepRad = stepDeg * DEG_TO_RAD;
    return cleanZero(Math.round(angleRad / stepRad) * stepRad);
  }

  beginTranslate(part: DraggerPart, axis: DraggerAxis, startPoint: DraggerVec3): void {
    this.mode = 'translate';
    this.activeAxis = axis;
    this.startPart = { ...part };
    this.startParts = [{ ...part }];
    this.startCf = cframeFromPart(part);
    this.startCfs = [this.startCf];
    this.startBounds = computeSelectionBoundingBox(this.startParts, { useLocalSpace: this.useLocalSpace });
    this.startPivotWorld = this.getPivotWorld(part);
    this.startAxisDir = this.getAxisDirection(part, axis);
    this.startPoint = { ...startPoint };
  }

  updateTranslate(currentPoint: DraggerVec3, modifiers?: DragModifierKeys): TransformTranslateResult | null {
    if (this.mode !== 'translate' || !this.activeAxis || !this.startCf || !this.startAxisDir || !this.startPoint) {
      return null;
    }
    const rawDelta = sub3(currentPoint, this.startPoint);
    const rawDistance = dot3(rawDelta, this.startAxisDir);
    const eff = this.getEffectiveMoveStep(modifiers);
    const snappedDistance = eff.enabled ? snapScalarValue(rawDistance, eff.step) : cleanZero(rawDistance);
    const delta = scale3(this.startAxisDir, snappedDistance);
    const position = add3(this.startCf.position, delta);
    return {
      axis: this.activeAxis,
      axisDirection: { ...this.startAxisDir },
      rawDistance,
      snappedDistance,
      delta,
      position,
      effectiveStep: eff.step,
      snapped: eff.enabled,
    };
  }

  beginTranslateSelection(
    parts: readonly DraggerPart[],
    axis: DraggerAxis,
    startPoint: DraggerVec3,
    activePartId?: number | null,
  ): void {
    if (parts.length === 0) return;
    const bounds = computeSelectionBoundingBox(parts, {
      useLocalSpace: this.useLocalSpace,
      activePartId,
    });
    if (!bounds) return;
    this.mode = 'translate';
    this.activeAxis = axis;
    this.startParts = parts.map((p) => ({ ...p }));
    this.startCfs = parts.map((p) => cframeFromPart(p));
    this.startPart = this.startParts[this.startParts.length - 1];
    this.startCf = this.startCfs[this.startCfs.length - 1];
    this.startBounds = bounds;
    this.startPivotWorld = { ...bounds.pivot.position };
    const baseAxis = axisVector(axis);
    this.startAxisDir = this.useLocalSpace
      ? normalize3(mat3MulVec(bounds.cframe.rotation, baseAxis), baseAxis)
      : baseAxis;
    this.startPoint = { ...startPoint };
  }

  updateTranslateSelection(
    currentPoint: DraggerVec3,
    modifiers?: DragModifierKeys,
  ): TransformSelectionTranslateResult | null {
    if (
      this.mode !== 'translate'
      || !this.activeAxis
      || !this.startAxisDir
      || !this.startPoint
      || this.startParts.length === 0
    ) {
      return null;
    }
    const rawDelta = sub3(currentPoint, this.startPoint);
    const rawDistance = dot3(rawDelta, this.startAxisDir);
    const eff = this.getEffectiveMoveStep(modifiers);
    const snappedDistance = eff.enabled ? snapScalarValue(rawDistance, eff.step) : cleanZero(rawDistance);
    const delta = scale3(this.startAxisDir, snappedDistance);
    const parts: TransformPartUpdate[] = this.startParts.map((p, i) => {
      const cf = this.startCfs[i];
      return {
        id: p.id,
        position: add3(cf.position, delta),
        rotation: cf.rotation,
        euler: mat3ToEulerXYZ(cf.rotation),
        size: vec3(p.sx, p.sy, p.sz),
      };
    });
    return {
      axis: this.activeAxis,
      axisDirection: { ...this.startAxisDir },
      rawDistance,
      snappedDistance,
      delta,
      effectiveStep: eff.step,
      snapped: eff.enabled,
      parts,
    };
  }

  /**
   * Begins a 2D planar translation drag (`XY`, `YZ`, or `XZ` plane in World or Local space),
   * matching Roblox Studio 0.751's Move/Transform planar handles.
   */
  beginTranslatePlaneSelection(
    parts: readonly DraggerPart[],
    plane: DraggerPlane,
    startPoint: DraggerVec3,
    activePartId?: number | null,
  ): void {
    if (parts.length === 0) return;
    const bounds = computeSelectionBoundingBox(parts, {
      useLocalSpace: this.useLocalSpace,
      activePartId,
    });
    if (!bounds) return;

    const uBase = axisVector(plane[0] as DraggerAxis);
    const vBase = axisVector(plane[1] as DraggerAxis);
    const nBase = normalize3(cross3(uBase, vBase), vec3(0, 1, 0));
    const rot = this.useLocalSpace ? bounds.cframe.rotation : MAT3_IDENTITY;

    this.mode = 'translate_plane';
    this.activeAxis = null;
    this.activePlane = plane;
    this.planeUAxis = normalize3(mat3MulVec(rot, uBase), uBase);
    this.planeVAxis = normalize3(mat3MulVec(rot, vBase), vBase);
    this.planeNormal = normalize3(mat3MulVec(rot, nBase), nBase);
    this.startParts = parts.map((p) => ({ ...p }));
    this.startCfs = parts.map((p) => cframeFromPart(p));
    this.startPart = this.startParts[this.startParts.length - 1];
    this.startCf = this.startCfs[this.startCfs.length - 1];
    this.startBounds = bounds;
    this.startPivotWorld = { ...bounds.pivot.position };
    this.startPoint = { ...startPoint };
  }

  updateTranslatePlaneSelection(
    currentPoint: DraggerVec3,
    modifiers?: DragModifierKeys,
  ): TransformSelectionPlaneTranslateResult | null {
    if (
      this.mode !== 'translate_plane'
      || !this.activePlane
      || !this.planeUAxis
      || !this.planeVAxis
      || !this.planeNormal
      || !this.startPoint
      || this.startParts.length === 0
    ) {
      return null;
    }
    const rawDelta = sub3(currentPoint, this.startPoint);
    const rawU = dot3(rawDelta, this.planeUAxis);
    const rawV = dot3(rawDelta, this.planeVAxis);
    const eff = this.getEffectiveMoveStep(modifiers);
    const snappedU = eff.enabled ? snapScalarValue(rawU, eff.step) : cleanZero(rawU);
    const snappedV = eff.enabled ? snapScalarValue(rawV, eff.step) : cleanZero(rawV);
    const delta = add3(scale3(this.planeUAxis, snappedU), scale3(this.planeVAxis, snappedV));

    const parts: TransformPartUpdate[] = this.startParts.map((p, i) => {
      const cf = this.startCfs[i];
      return {
        id: p.id,
        position: add3(cf.position, delta),
        rotation: cf.rotation,
        euler: mat3ToEulerXYZ(cf.rotation),
        size: vec3(p.sx, p.sy, p.sz),
      };
    });

    return {
      plane: this.activePlane,
      uAxis: { ...this.planeUAxis },
      vAxis: { ...this.planeVAxis },
      normal: { ...this.planeNormal },
      rawU,
      rawV,
      snappedU,
      snappedV,
      delta,
      effectiveStep: eff.step,
      snapped: eff.enabled,
      parts,
    };
  }

  updateTranslatePlaneFromRay(
    rayOrigin: DraggerVec3,
    rayDir: DraggerVec3,
    modifiers?: DragModifierKeys,
  ): TransformSelectionPlaneTranslateResult | null {
    if (this.mode !== 'translate_plane' || !this.startPoint || !this.planeNormal) return null;
    const hit = projectRayToPlane(rayOrigin, rayDir, this.startPoint, this.planeNormal);
    if (!hit.valid) return null;
    return this.updateTranslatePlaneSelection(hit.point, modifiers);
  }

  beginRotate(part: DraggerPart, axis: DraggerAxis, startAngleRad = 0): void {
    this.mode = 'rotate';
    this.activeAxis = axis;
    this.startPart = { ...part };
    this.startParts = [{ ...part }];
    this.startCf = cframeFromPart(part);
    this.startCfs = [this.startCf];
    this.startBounds = computeSelectionBoundingBox(this.startParts, { useLocalSpace: this.useLocalSpace });
    this.startPivotWorld = this.getPivotWorld(part);
    this.startAxisDir = this.getAxisDirection(part, axis);
    this.startAngleRad = startAngleRad;
    this.lastRayWrappedAngleRad = null;
    this.accumulatedRayAngleRad = startAngleRad;
  }

  updateRotate(currentAngleRad: number, modifiers?: DragModifierKeys): TransformRotateResult | null {
    if (this.mode !== 'rotate' || !this.activeAxis || !this.startCf || !this.startPivotWorld || !this.startAxisDir) {
      return null;
    }
    const rawAngleRad = currentAngleRad - this.startAngleRad;
    const eff = this.getEffectiveRotateStepDeg(modifiers);
    const snappedAngleRad = eff.enabled
      ? cleanZero(Math.round(rawAngleRad / (eff.stepDeg * DEG_TO_RAD)) * (eff.stepDeg * DEG_TO_RAD))
      : cleanZero(rawAngleRad);
    const deltaRot = mat3FromAxisAngle(this.startAxisDir, snappedAngleRad);
    const rotation = mat3Orthonormalize(mat3Mul(deltaRot, this.startCf.rotation));
    const arm = sub3(this.startCf.position, this.startPivotWorld);
    const rotatedArm = mat3MulVec(deltaRot, arm);
    const position = add3(this.startPivotWorld, rotatedArm);
    return {
      axis: this.activeAxis,
      axisDirection: { ...this.startAxisDir },
      rawAngleRad,
      snappedAngleRad,
      rotation,
      euler: mat3ToEulerXYZ(rotation),
      position,
      effectiveStepDeg: eff.stepDeg,
      snapped: eff.enabled,
    };
  }

  beginRotateSelection(
    parts: readonly DraggerPart[],
    axis: DraggerAxis,
    startAngleRad = 0,
    activePartId?: number | null,
  ): void {
    if (parts.length === 0) return;
    const bounds = computeSelectionBoundingBox(parts, {
      useLocalSpace: this.useLocalSpace,
      activePartId,
    });
    if (!bounds) return;
    this.mode = 'rotate';
    this.activeAxis = axis;
    this.startParts = parts.map((p) => ({ ...p }));
    this.startCfs = parts.map((p) => cframeFromPart(p));
    this.startPart = this.startParts[this.startParts.length - 1];
    this.startCf = this.startCfs[this.startCfs.length - 1];
    this.startBounds = bounds;
    this.startPivotWorld = { ...bounds.pivot.position };
    const baseAxis = axisVector(axis);
    this.startAxisDir = this.useLocalSpace
      ? normalize3(mat3MulVec(bounds.cframe.rotation, baseAxis), baseAxis)
      : baseAxis;
    this.startAngleRad = startAngleRad;
    this.lastRayWrappedAngleRad = null;
    this.accumulatedRayAngleRad = startAngleRad;
  }

  updateRotateSelection(
    currentAngleRad: number,
    modifiers?: DragModifierKeys,
  ): TransformSelectionRotateResult | null {
    if (
      this.mode !== 'rotate'
      || !this.activeAxis
      || !this.startPivotWorld
      || !this.startAxisDir
      || this.startParts.length === 0
    ) {
      return null;
    }
    const rawAngleRad = currentAngleRad - this.startAngleRad;
    const eff = this.getEffectiveRotateStepDeg(modifiers);
    const snappedAngleRad = eff.enabled
      ? cleanZero(Math.round(rawAngleRad / (eff.stepDeg * DEG_TO_RAD)) * (eff.stepDeg * DEG_TO_RAD))
      : cleanZero(rawAngleRad);
    const deltaRot = mat3FromAxisAngle(this.startAxisDir, snappedAngleRad);
    const pivotWorld = this.startPivotWorld;
    const parts: TransformPartUpdate[] = this.startParts.map((p, i) => {
      const cf = this.startCfs[i];
      const rotation = mat3Orthonormalize(mat3Mul(deltaRot, cf.rotation));
      const arm = sub3(cf.position, pivotWorld);
      const position = add3(pivotWorld, mat3MulVec(deltaRot, arm));
      return {
        id: p.id,
        position,
        rotation,
        euler: mat3ToEulerXYZ(rotation),
        size: vec3(p.sx, p.sy, p.sz),
      };
    });
    return {
      axis: this.activeAxis,
      axisDirection: { ...this.startAxisDir },
      pivotWorld: { ...pivotWorld },
      rawAngleRad,
      snappedAngleRad,
      effectiveStepDeg: eff.stepDeg,
      snapped: eff.enabled,
      parts,
    };
  }

  /**
   * Begins a Studio 0.751 Scale drag on 1 or more parts along `axis` (`sign = +1` for +face, `-1` for -face).
   * - Single part: resizes along the part's local axis (with Alt = symmetric from center, Shift = uniform 3-axis).
   * - Multi-select: scales the selection bounding box uniformly (Studio always scales multi-part selections uniformly or along box axis).
   */
  beginScaleSelection(
    parts: readonly DraggerPart[],
    axis: DraggerAxis,
    sign: 1 | -1,
    startPoint: DraggerVec3,
    activePartId?: number | null,
  ): void {
    if (parts.length === 0) return;
    const useLocal = parts.length === 1 ? true : this.useLocalSpace;
    const bounds = computeSelectionBoundingBox(parts, {
      useLocalSpace: useLocal,
      activePartId,
    });
    if (!bounds) return;
    this.mode = 'scale';
    this.activeAxis = axis;
    this.scaleSign = sign;
    this.startParts = parts.map((p) => ({ ...p }));
    this.startCfs = parts.map((p) => cframeFromPart(p));
    this.startPart = this.startParts[this.startParts.length - 1];
    this.startCf = this.startCfs[this.startCfs.length - 1];
    this.startBounds = bounds;
    this.startPivotWorld = { ...bounds.center };
    const baseAxis = axisVector(axis);
    this.startAxisDir = normalize3(mat3MulVec(bounds.cframe.rotation, baseAxis), baseAxis);
    this.startPoint = { ...startPoint };
  }

  updateScaleSelection(
    currentPoint: DraggerVec3,
    modifiers?: DragModifierKeys,
  ): TransformSelectionScaleResult | null {
    if (
      this.mode !== 'scale'
      || !this.activeAxis
      || !this.startBounds
      || !this.startAxisDir
      || !this.startPoint
      || this.startParts.length === 0
    ) {
      return null;
    }
    const uniform = Boolean(modifiers?.shift);
    const symmetric = Boolean(modifiers?.alt);
    const rawDelta = sub3(currentPoint, this.startPoint);
    const rawDistance = dot3(rawDelta, this.startAxisDir) * this.scaleSign;
    const snappedDistance = this.snapMoveEnabled && this.snapMoveStep > 0
      ? snapScalarValue(rawDistance, this.snapMoveStep)
      : cleanZero(rawDistance);

    const boxSize = this.startBounds.size;
    const axisExtent = Math.max(
      this.minPartSize,
      this.activeAxis === 'X' ? boxSize.x : this.activeAxis === 'Y' ? boxSize.y : boxSize.z,
    );
    const deltaExtent = symmetric ? snappedDistance * 2 : snappedDistance;
    let ratio = Math.max(this.minPartSize, axisExtent + deltaExtent) / axisExtent;

    // Clamp group scale ratio globally so NO part breaches Roblox BasePart [minPartSize, maxPartSize]
    // and multi-select proportions stay intact.
    const boxCf = this.startBounds.cframe;
    let minAllowedRatio = 0;
    let maxAllowedRatio = Infinity;
    for (let i = 0; i < this.startParts.length; i++) {
      const p = this.startParts[i];
      const cf = this.startCfs[i];
      const dims = [Math.abs(p.sx), Math.abs(p.sy), Math.abs(p.sz)];
      if (uniform) {
        for (const d of dims) {
          if (d > 1e-6) {
            minAllowedRatio = Math.max(minAllowedRatio, this.minPartSize / d);
            maxAllowedRatio = Math.min(maxAllowedRatio, this.maxPartSize / d);
          }
        }
      } else {
        const partAxesWorld: readonly [DraggerVec3, DraggerVec3, DraggerVec3] = [
          vec3(cf.rotation[0], cf.rotation[3], cf.rotation[6]),
          vec3(cf.rotation[1], cf.rotation[4], cf.rotation[7]),
          vec3(cf.rotation[2], cf.rotation[5], cf.rotation[8]),
        ];
        for (let k = 0; k < 3; k++) {
          const inBox = cframeVectorToObject(boxCf, partAxesWorld[k]);
          const alignment = Math.abs(
            this.activeAxis === 'X' ? inBox.x : this.activeAxis === 'Y' ? inBox.y : inBox.z,
          );
          if (alignment > 1e-4 && dims[k] > 1e-6) {
            minAllowedRatio = Math.max(minAllowedRatio, this.minPartSize / dims[k]);
            maxAllowedRatio = Math.min(maxAllowedRatio, this.maxPartSize / dims[k]);
          }
        }
      }
    }
    if (minAllowedRatio <= maxAllowedRatio) {
      ratio = clamp(ratio, minAllowedRatio, maxAllowedRatio);
    }

    const targetExtent = axisExtent * ratio;
    const clampedDeltaExtent = targetExtent - axisExtent;

    const scaleFactor = uniform
      ? vec3(ratio, ratio, ratio)
      : vec3(
          this.activeAxis === 'X' ? ratio : 1,
          this.activeAxis === 'Y' ? ratio : 1,
          this.activeAxis === 'Z' ? ratio : 1,
        );

    // Anchor point in box local space: opposite face if not symmetric, center if symmetric
    const anchorLocal = symmetric
      ? vec3(0, 0, 0)
      : vec3(
          this.activeAxis === 'X' ? -this.scaleSign * boxSize.x * 0.5 : 0,
          this.activeAxis === 'Y' ? -this.scaleSign * boxSize.y * 0.5 : 0,
          this.activeAxis === 'Z' ? -this.scaleSign * boxSize.z * 0.5 : 0,
        );

    const parts: TransformPartUpdate[] = this.startParts.map((p, i) => {
      const cf = this.startCfs[i];
      if (this.startParts.length === 1) {
        const newSize = vec3(
          clamp(p.sx * scaleFactor.x, this.minPartSize, this.maxPartSize),
          clamp(p.sy * scaleFactor.y, this.minPartSize, this.maxPartSize),
          clamp(p.sz * scaleFactor.z, this.minPartSize, this.maxPartSize),
        );
        const shift = symmetric ? 0 : this.scaleSign * clampedDeltaExtent * 0.5;
        const pos = add3(cf.position, scale3(this.startAxisDir!, shift));
        return {
          id: p.id,
          position: pos,
          rotation: cf.rotation,
          euler: mat3ToEulerXYZ(cf.rotation),
          size: newSize,
        };
      }
      // Multi-part scale: scale each part's offset from anchor in box frame + project scale onto part's own rotated axes
      const relLocal = sub3(cframePointToObject(boxCf, cf.position), anchorLocal);
      const scaledRel = vec3(
        relLocal.x * scaleFactor.x,
        relLocal.y * scaleFactor.y,
        relLocal.z * scaleFactor.z,
      );
      const nextPos = cframePointToWorld(boxCf, add3(anchorLocal, scaledRel));
      let sxScale = ratio;
      let syScale = ratio;
      let szScale = ratio;
      if (!uniform) {
        const partAxesWorld: readonly [DraggerVec3, DraggerVec3, DraggerVec3] = [
          vec3(cf.rotation[0], cf.rotation[3], cf.rotation[6]),
          vec3(cf.rotation[1], cf.rotation[4], cf.rotation[7]),
          vec3(cf.rotation[2], cf.rotation[5], cf.rotation[8]),
        ];
        const axisScale = (wAxis: DraggerVec3): number => {
          const inBox = cframeVectorToObject(boxCf, wAxis);
          return Math.hypot(
            inBox.x * scaleFactor.x,
            inBox.y * scaleFactor.y,
            inBox.z * scaleFactor.z,
          );
        };
        sxScale = axisScale(partAxesWorld[0]);
        syScale = axisScale(partAxesWorld[1]);
        szScale = axisScale(partAxesWorld[2]);
      }
      const nextSize = vec3(
        clamp(p.sx * sxScale, this.minPartSize, this.maxPartSize),
        clamp(p.sy * syScale, this.minPartSize, this.maxPartSize),
        clamp(p.sz * szScale, this.minPartSize, this.maxPartSize),
      );
      return {
        id: p.id,
        position: nextPos,
        rotation: cf.rotation,
        euler: mat3ToEulerXYZ(cf.rotation),
        size: nextSize,
      };
    });

    return {
      axis: this.activeAxis,
      sign: this.scaleSign,
      axisDirection: { ...this.startAxisDir },
      rawDistance,
      snappedDistance,
      scaleFactor,
      uniform,
      symmetric,
      parts,
    };
  }

  endDrag(): void {
    this.mode = 'idle';
    this.activeAxis = null;
    this.activePlane = null;
    this.planeUAxis = null;
    this.planeVAxis = null;
    this.planeNormal = null;
    this.scaleSign = 1;
    this.startPart = null;
    this.startParts = [];
    this.startCfs = [];
    this.startBounds = null;
    this.startCf = null;
    this.startPivotWorld = null;
    this.startAxisDir = null;
    this.startPoint = null;
    this.startAngleRad = 0;
    this.lastRayWrappedAngleRad = null;
    this.accumulatedRayAngleRad = 0;
  }

  /**
   * Projects a 3D camera ray onto the active translation axis and updates the selection drag.
   * Returns `null` safely on grazing/behind-camera rays (holds previous valid transform).
   */
  updateTranslateFromRay(
    rayOrigin: DraggerVec3,
    rayDir: DraggerVec3,
    modifiers?: DragModifierKeys,
  ): TransformSelectionTranslateResult | null {
    if (this.mode !== 'translate' || !this.startPoint || !this.startAxisDir) return null;
    const proj = projectRayToAxis(rayOrigin, rayDir, this.startPoint, this.startAxisDir);
    if (!proj.valid) return null;
    return this.updateTranslateSelection(proj.point, modifiers);
  }

  /**
   * Projects a 3D camera ray onto the active rotation ring plane with continuous `+/-PI`
   * branch-cut unwrapping (supports smooth multi-turn >360 deg drags without jumps).
   */
  updateRotateFromRay(
    rayOrigin: DraggerVec3,
    rayDir: DraggerVec3,
    modifiers?: DragModifierKeys,
  ): TransformSelectionRotateResult | null {
    if (this.mode !== 'rotate' || !this.startPivotWorld || !this.startAxisDir) return null;
    const ang = computeRayAngleOnPlane(rayOrigin, rayDir, this.startPivotWorld, this.startAxisDir);
    if (!ang.valid) return null;
    if (this.lastRayWrappedAngleRad === null) {
      this.lastRayWrappedAngleRad = ang.angleRad;
      this.accumulatedRayAngleRad = this.startAngleRad;
    } else {
      const step = unwrapAngleDelta(this.lastRayWrappedAngleRad, ang.angleRad);
      this.lastRayWrappedAngleRad = ang.angleRad;
      this.accumulatedRayAngleRad += step;
    }
    return this.updateRotateSelection(this.accumulatedRayAngleRad, modifiers);
  }

  /**
   * Projects a 3D camera ray onto the active scale handle's axis and updates the selection scale.
   * Returns `null` safely on grazing/behind-camera rays.
   */
  updateScaleFromRay(
    rayOrigin: DraggerVec3,
    rayDir: DraggerVec3,
    modifiers?: DragModifierKeys,
  ): TransformSelectionScaleResult | null {
    if (this.mode !== 'scale' || !this.startPoint || !this.startAxisDir) return null;
    const proj = projectRayToAxis(rayOrigin, rayDir, this.startPoint, this.startAxisDir);
    if (!proj.valid) return null;
    return this.updateScaleSelection(proj.point, modifiers);
  }

  getStartPart(): DraggerPart | null {
    return this.startPart;
  }

  getSelectionBounds(): SelectionBoundingBox | null {
    return this.startBounds;
  }
}

// ---------------------------------------------------------------------------
// 2b. Edit Pivot / Reset Pivot Controller (Studio 0.751 Pivot Editor)
// ---------------------------------------------------------------------------

export type PivotSnapKind = 'center' | 'face' | 'edge' | 'corner';

export interface PivotSnapPoint {
  kind: PivotSnapKind;
  localPosition: DraggerVec3;
  worldPosition: DraggerVec3;
  localNormal: DraggerVec3;
  worldNormal: DraggerVec3;
}

/** Computes the 27 canonical Studio 0.751 pivot snap points on a part. */
export function computePartPivotSnapPoints(part: DraggerPart): PivotSnapPoint[] {
  const cf = cframeFromPart(part);
  const hx = Number.isFinite(part.sx) ? Math.abs(part.sx) * 0.5 : 0;
  const hy = Number.isFinite(part.sy) ? Math.abs(part.sy) * 0.5 : 0;
  const hz = Number.isFinite(part.sz) ? Math.abs(part.sz) * 0.5 : 0;
  const pts: PivotSnapPoint[] = [];

  for (const ix of [-1, 0, 1]) {
    for (const iy of [-1, 0, 1]) {
      for (const iz of [-1, 0, 1]) {
        const nonZero = Math.abs(ix) + Math.abs(iy) + Math.abs(iz);
        const kind: PivotSnapKind = nonZero === 0
          ? 'center'
          : nonZero === 1
            ? 'face'
            : nonZero === 2
              ? 'edge'
              : 'corner';
        const localPosition = vec3(ix * hx, iy * hy, iz * hz);
        const localNormal = nonZero === 0 ? vec3(0, 1, 0) : normalize3(vec3(ix, iy, iz));
        pts.push({
          kind,
          localPosition,
          worldPosition: cframePointToWorld(cf, localPosition),
          localNormal,
          worldNormal: normalize3(cframeVectorToWorld(cf, localNormal)),
        });
      }
    }
  }
  return pts;
}

/** Snaps a world-space pivot position to the nearest of the part's 27 geometry snap targets. */
export function snapWorldPointToPartPivot(
  part: DraggerPart,
  worldPoint: DraggerVec3,
  maxSnapDistance = 0.5,
): { snapped: boolean; worldPosition: DraggerVec3; localPosition: DraggerVec3; target: PivotSnapPoint | null } {
  const candidates = computePartPivotSnapPoints(part);
  let best: PivotSnapPoint | null = null;
  let bestDist = Number.isFinite(maxSnapDistance) && maxSnapDistance >= 0 ? maxSnapDistance : -1;
  for (const c of candidates) {
    const d = dist3(worldPoint, c.worldPosition);
    if (d <= bestDist) {
      bestDist = d;
      best = c;
    }
  }
  if (best) {
    return {
      snapped: true,
      worldPosition: { ...best.worldPosition },
      localPosition: { ...best.localPosition },
      target: best,
    };
  }
  const cf = cframeFromPart(part);
  return {
    snapped: false,
    worldPosition: { ...worldPoint },
    localPosition: cframePointToObject(cf, worldPoint),
    target: null,
  };
}

export class EditPivotController {
  private active = false;
  snapToGeometry = true;
  snapDistance = 0.5;

  private dragKind: 'idle' | 'axis' | 'plane' | 'ring' = 'idle';
  private dragPart: DraggerPart | null = null;
  private dragStartWorldPivot: DraggerCFrame | null = null;
  private dragAxisDir: DraggerVec3 | null = null;
  private dragPlaneU: DraggerVec3 | null = null;
  private dragPlaneV: DraggerVec3 | null = null;
  private dragPlaneNormal: DraggerVec3 | null = null;
  private dragStartPoint: DraggerVec3 | null = null;
  private dragLastWrappedAngle: number | null = null;
  private dragAccumAngle = 0;

  isActive(): boolean {
    return this.active;
  }

  isDragging(): boolean {
    return this.dragKind !== 'idle';
  }

  enter(): void {
    this.active = true;
  }

  exit(): void {
    this.active = false;
    this.endPivotDrag();
  }

  toggle(): boolean {
    if (this.active) this.exit();
    else this.enter();
    return this.active;
  }

  /** Starts a 3D ray-driven Edit Pivot drag from a gizmo handle hit without moving part geometry. */
  beginPivotDrag(
    part: DraggerPart,
    hit: GizmoHandleHit,
    gizmoRotation: DraggerMat3 = MAT3_IDENTITY,
  ): void {
    this.dragPart = { ...part };
    this.dragStartWorldPivot = getPartWorldPivot(part);
    this.dragStartPoint = { ...hit.hitPoint };
    this.dragLastWrappedAngle = null;
    this.dragAccumAngle = 0;

    if (hit.kind === 'axis') {
      this.dragKind = 'axis';
      this.dragAxisDir = normalize3(mat3MulVec(gizmoRotation, axisVector(hit.axis)), axisVector(hit.axis));
    } else if (hit.kind === 'plane') {
      this.dragKind = 'plane';
      const uBase = axisVector(hit.plane[0] as DraggerAxis);
      const vBase = axisVector(hit.plane[1] as DraggerAxis);
      const nBase = normalize3(cross3(uBase, vBase), vec3(0, 1, 0));
      this.dragPlaneU = normalize3(mat3MulVec(gizmoRotation, uBase), uBase);
      this.dragPlaneV = normalize3(mat3MulVec(gizmoRotation, vBase), vBase);
      this.dragPlaneNormal = normalize3(mat3MulVec(gizmoRotation, nBase), nBase);
    } else {
      this.dragKind = 'ring';
      this.dragAxisDir = normalize3(mat3MulVec(gizmoRotation, axisVector(hit.axis)), axisVector(hit.axis));
    }
  }

  /** Updates an active Edit Pivot ray drag, returning the new `pivotOffset` and `worldPivot`. */
  updatePivotFromRay(
    rayOrigin: DraggerVec3,
    rayDir: DraggerVec3,
    options?: {
      snapMoveStep?: number;
      snapRotateStepDeg?: number;
      modifiers?: DragModifierKeys;
      snapToGeometry?: boolean;
      snapDistance?: number;
    },
  ): { pivotOffset: DraggerCFrame; worldPivot: DraggerCFrame; snappedTarget: PivotSnapPoint | null } | null {
    if (this.dragKind === 'idle' || !this.dragPart || !this.dragStartWorldPivot || !this.dragStartPoint) {
      return null;
    }

    const part = this.dragPart;
    const altFree = Boolean(options?.modifiers?.alt);
    const shiftFine = Boolean(options?.modifiers?.shift);

    if (this.dragKind === 'axis' && this.dragAxisDir) {
      const proj = projectRayToAxis(rayOrigin, rayDir, this.dragStartPoint, this.dragAxisDir);
      if (!proj.valid) return null;
      const rawDist = dot3(sub3(proj.point, this.dragStartPoint), this.dragAxisDir);
      const step = options?.snapMoveStep ?? 0;
      const effStep = !altFree && step > 0 ? (shiftFine ? step * 0.2 : step) : 0;
      const dist = effStep > 0 ? snapScalarValue(rawDist, effStep) : cleanZero(rawDist);
      const worldDelta = scale3(this.dragAxisDir, dist);
      return this.translatePivot(part, worldDelta, {
        snapToGeometry: altFree ? false : (options?.snapToGeometry ?? this.snapToGeometry),
        snapDistance: options?.snapDistance ?? this.snapDistance,
      });
    }

    if (this.dragKind === 'plane' && this.dragPlaneU && this.dragPlaneV && this.dragPlaneNormal) {
      const hit = projectRayToPlane(rayOrigin, rayDir, this.dragStartPoint, this.dragPlaneNormal);
      if (!hit.valid) return null;
      const rel = sub3(hit.point, this.dragStartPoint);
      const step = options?.snapMoveStep ?? 0;
      const effStep = !altFree && step > 0 ? (shiftFine ? step * 0.2 : step) : 0;
      const rawU = dot3(rel, this.dragPlaneU);
      const rawV = dot3(rel, this.dragPlaneV);
      const u = effStep > 0 ? snapScalarValue(rawU, effStep) : cleanZero(rawU);
      const v = effStep > 0 ? snapScalarValue(rawV, effStep) : cleanZero(rawV);
      const worldDelta = add3(scale3(this.dragPlaneU, u), scale3(this.dragPlaneV, v));
      return this.translatePivot(part, worldDelta, {
        snapToGeometry: altFree ? false : (options?.snapToGeometry ?? this.snapToGeometry),
        snapDistance: options?.snapDistance ?? this.snapDistance,
      });
    }

    if (this.dragKind === 'ring' && this.dragAxisDir) {
      const ang = computeRayAngleOnPlane(rayOrigin, rayDir, this.dragStartWorldPivot.position, this.dragAxisDir);
      if (!ang.valid) return null;
      if (this.dragLastWrappedAngle === null) {
        this.dragLastWrappedAngle = ang.angleRad;
        this.dragAccumAngle = 0;
      } else {
        this.dragAccumAngle += unwrapAngleDelta(this.dragLastWrappedAngle, ang.angleRad);
        this.dragLastWrappedAngle = ang.angleRad;
      }
      const stepDeg = options?.snapRotateStepDeg ?? 0;
      const effDeg = !altFree && stepDeg > 0 ? (shiftFine ? stepDeg * 0.2 : stepDeg) : 0;
      const angleRad = effDeg > 0
        ? cleanZero(Math.round(this.dragAccumAngle / (effDeg * DEG_TO_RAD)) * (effDeg * DEG_TO_RAD))
        : cleanZero(this.dragAccumAngle);
      const res = this.rotatePivot(part, this.dragAxisDir, angleRad);
      return { ...res, snappedTarget: null };
    }

    return null;
  }

  endPivotDrag(): void {
    this.dragKind = 'idle';
    this.dragPart = null;
    this.dragStartWorldPivot = null;
    this.dragAxisDir = null;
    this.dragPlaneU = null;
    this.dragPlaneV = null;
    this.dragPlaneNormal = null;
    this.dragStartPoint = null;
    this.dragLastWrappedAngle = null;
    this.dragAccumAngle = 0;
  }

  /**
   * Moves a part's PivotOffset by a world-space delta without moving the part's geometry.
   * Returns the new local-space `pivotOffset` CFrame and resulting world pivot.
   */
  translatePivot(
    part: DraggerPart,
    worldDelta: DraggerVec3,
    options?: { snapToGeometry?: boolean; snapDistance?: number },
  ): { pivotOffset: DraggerCFrame; worldPivot: DraggerCFrame; snappedTarget: PivotSnapPoint | null } {
    const partCf = cframeFromPart(part);
    const curWorld = getPartWorldPivot(part);
    let nextWorldPos = add3(curWorld.position, worldDelta);
    let snappedTarget: PivotSnapPoint | null = null;

    const doSnap = options?.snapToGeometry ?? this.snapToGeometry;
    if (doSnap) {
      const res = snapWorldPointToPartPivot(part, nextWorldPos, options?.snapDistance ?? this.snapDistance);
      if (res.snapped) {
        nextWorldPos = res.worldPosition;
        snappedTarget = res.target;
      }
    }

    const nextWorld: DraggerCFrame = { position: nextWorldPos, rotation: curWorld.rotation };
    const pivotOffset = cframeMul(cframeInverse(partCf), nextWorld);
    return {
      pivotOffset: { position: pivotOffset.position, rotation: mat3Orthonormalize(pivotOffset.rotation) },
      worldPivot: nextWorld,
      snappedTarget,
    };
  }

  /**
   * Rotates a part's PivotOffset around a world-space axis through its current pivot
   * without rotating the part's geometry.
   */
  rotatePivot(
    part: DraggerPart,
    worldAxis: DraggerVec3,
    angleRad: number,
  ): { pivotOffset: DraggerCFrame; worldPivot: DraggerCFrame } {
    const partCf = cframeFromPart(part);
    const curWorld = getPartWorldPivot(part);
    const deltaRot = mat3FromAxisAngle(worldAxis, angleRad);
    const nextWorld: DraggerCFrame = {
      position: curWorld.position,
      rotation: mat3Orthonormalize(mat3Mul(deltaRot, curWorld.rotation)),
    };
    const pivotOffset = cframeMul(cframeInverse(partCf), nextWorld);
    return {
      pivotOffset: { position: pivotOffset.position, rotation: mat3Orthonormalize(pivotOffset.rotation) },
      worldPivot: nextWorld,
    };
  }

  /** Sets a part's PivotOffset so its world pivot matches `targetWorldPivot` without moving geometry. */
  setPivotWorld(part: DraggerPart, targetWorldPivot: DraggerCFrame): DraggerCFrame {
    const partCf = cframeFromPart(part);
    const offset = cframeMul(cframeInverse(partCf), targetWorldPivot);
    return { position: offset.position, rotation: mat3Orthonormalize(offset.rotation) };
  }

  /** Resets a part's PivotOffset to identity (`CFrame.new()`), matching Studio's "Reset Pivot" action. */
  resetPivot(): DraggerCFrame {
    return cframeIdentity();
  }

  /** Resets PivotOffset to identity for every part in `parts`, returning `{ id, pivotOffset }[]`. */
  resetPivots(parts: readonly DraggerPart[]): Array<{ id: number; pivotOffset: DraggerCFrame }> {
    return parts.map((p) => ({ id: p.id, pivotOffset: cframeIdentity() }));
  }

  /**
   * Aligns a part's pivot orientation to World axes while keeping its world pivot position
   * unchanged (useful when editing a rotated part's pivot).
   */
  alignPivotToWorld(part: DraggerPart): { pivotOffset: DraggerCFrame; worldPivot: DraggerCFrame } {
    const curWorld = getPartWorldPivot(part);
    const worldPivot: DraggerCFrame = { position: { ...curWorld.position }, rotation: MAT3_IDENTITY };
    const pivotOffset = this.setPivotWorld(part, worldPivot);
    return { pivotOffset, worldPivot };
  }
}

// ---------------------------------------------------------------------------
// 2c. Quick Rotate (Ctrl+R) & Quick Tilt (Ctrl+T) - Studio 0.751 Hotkeys
// ---------------------------------------------------------------------------

export interface QuickRotateOptions {
  /** Rotation increment in degrees (default 90; negated when reverse/Shift is true). */
  stepDeg?: number;
  /** Reverse direction (Shift+Ctrl+R / Shift+Ctrl+T). */
  reverse?: boolean;
  /** Use local-space orientation of active part instead of world axes. */
  useLocalSpace?: boolean;
  activePartId?: number | null;
  /** Optional surface normal when dragging on a surface (Ctrl+R rotates around surface normal). */
  surfaceNormal?: DraggerVec3;
  /** Camera look vector used by Ctrl+T to pick the nearest horizontal tilt axis. */
  cameraLookVector?: DraggerVec3;
}

export interface QuickTransformResult {
  axis: DraggerVec3;
  angleRad: number;
  pivotWorld: DraggerVec3;
  parts: TransformPartUpdate[];
}

function rotateSelectionAboutAxis(
  parts: readonly DraggerPart[],
  axis: DraggerVec3,
  angleRad: number,
  pivotWorld: DraggerVec3,
): QuickTransformResult {
  const normAxis = normalize3(axis, vec3(0, 1, 0));
  const deltaRot = mat3FromAxisAngle(normAxis, angleRad);
  const updated: TransformPartUpdate[] = parts.map((p) => {
    const cf = cframeFromPart(p);
    const rotation = mat3Orthonormalize(mat3Mul(deltaRot, cf.rotation));
    const arm = sub3(cf.position, pivotWorld);
    const position = add3(pivotWorld, mat3MulVec(deltaRot, arm));
    return {
      id: p.id,
      position,
      rotation,
      euler: mat3ToEulerXYZ(rotation),
      size: vec3(p.sx, p.sy, p.sz),
    };
  });
  return {
    axis: normAxis,
    angleRad,
    pivotWorld: { ...pivotWorld },
    parts: updated,
  };
}

/**
 * Roblox Studio 0.751 `Ctrl+R` (Rotate 90 deg):
 * Rotates selected part(s) around Y (or `surfaceNormal`, or local Y when `useLocalSpace`)
 * about the selection pivot.
 */
export function applyQuickRotate(
  parts: readonly DraggerPart[],
  options?: QuickRotateOptions,
): QuickTransformResult | null {
  if (parts.length === 0) return null;
  const bounds = computeSelectionBoundingBox(parts, {
    useLocalSpace: options?.useLocalSpace,
    activePartId: options?.activePartId,
  });
  if (!bounds) return null;

  let axis = vec3(0, 1, 0);
  if (options?.surfaceNormal && len3(options.surfaceNormal) > 1e-6) {
    axis = normalize3(options.surfaceNormal, vec3(0, 1, 0));
  } else if (options?.useLocalSpace) {
    axis = normalize3(mat3MulVec(bounds.cframe.rotation, vec3(0, 1, 0)), vec3(0, 1, 0));
  }

  const deg = (options?.stepDeg ?? 90) * (options?.reverse ? -1 : 1);
  return rotateSelectionAboutAxis(parts, axis, deg * DEG_TO_RAD, bounds.pivot.position);
}

/**
 * Roblox Studio 0.751 `Ctrl+T` (Tilt 90 deg):
 * Tilts selected part(s) 90 deg around the horizontal cardinal axis perpendicular to the
 * camera look direction (or local X/Z in Local Space) about the selection pivot.
 */
export function applyQuickTilt(
  parts: readonly DraggerPart[],
  options?: QuickRotateOptions,
): QuickTransformResult | null {
  if (parts.length === 0) return null;
  const bounds = computeSelectionBoundingBox(parts, {
    useLocalSpace: options?.useLocalSpace,
    activePartId: options?.activePartId,
  });
  if (!bounds) return null;

  let axis = vec3(1, 0, 0);
  if (options?.useLocalSpace) {
    axis = normalize3(mat3MulVec(bounds.cframe.rotation, vec3(1, 0, 0)), vec3(1, 0, 0));
  } else if (options?.cameraLookVector && len3(options.cameraLookVector) > 1e-6) {
    // Pick the cardinal horizontal axis most aligned with camera right (cross(look, up))
    const right = cross3(options.cameraLookVector, vec3(0, 1, 0));
    if (len3(right) > 1e-6) {
      if (Math.abs(right.x) >= Math.abs(right.z)) {
        axis = vec3(right.x >= 0 ? 1 : -1, 0, 0);
      } else {
        axis = vec3(0, 0, right.z >= 0 ? 1 : -1);
      }
    }
  }

  const deg = (options?.stepDeg ?? 90) * (options?.reverse ? -1 : 1);
  return rotateSelectionAboutAxis(parts, axis, deg * DEG_TO_RAD, bounds.pivot.position);
}

/**
 * Lifts a selection along `planeNormal` if any rotated corner penetrates below the
 * supporting surface plane `(planePoint, planeNormal)` - matching Studio 0.751's
 * behavior when pressing `Ctrl+R` or `Ctrl+T` on a part resting on a floor/ramp.
 */
export function liftSelectionAbovePlane(
  parts: readonly DraggerPart[],
  planePoint: DraggerVec3,
  planeNormal: DraggerVec3,
): { liftDistance: number; parts: DraggerPart[] } {
  if (parts.length === 0) return { liftDistance: 0, parts: [] };
  const n = normalize3(planeNormal, vec3(0, 1, 0));
  let minSignedDist = Infinity;
  for (const p of parts) {
    const obb = buildPartObb(p);
    const centerDist = dot3(sub3(obb.center, planePoint), n);
    const half = projectObbHalfExtent(obb, n);
    const bottom = centerDist - half;
    if (bottom < minSignedDist) minSignedDist = bottom;
  }
  if (!Number.isFinite(minSignedDist) || minSignedDist >= -1e-6) {
    return { liftDistance: 0, parts: parts.map((p) => ({ ...p })) };
  }
  const liftDistance = -minSignedDist;
  const lift = scale3(n, liftDistance);
  return {
    liftDistance,
    parts: translatePartsBy(parts, lift),
  };
}

// ---------------------------------------------------------------------------
// 2d. Collisions (15-Axis SAT OBB), Geometric vs Physical Dragger, Join Surfaces
// ---------------------------------------------------------------------------

export type DraggerMode = 'Geometric' | 'Physical';

export interface ObbCollisionResult {
  collided: boolean;
  /** Positive overlap depth along `normal` when collided, 0 otherwise. */
  penetration: number;
  /** Unit normal pointing from B toward A (direction to push A out of B). */
  normal: DraggerVec3;
  /** Minimum Translation Vector to separate A from B (`normal * penetration`). */
  mtv: DraggerVec3;
}

interface PartObb {
  center: DraggerVec3;
  axes: readonly [DraggerVec3, DraggerVec3, DraggerVec3];
  half: readonly [number, number, number];
}

function buildPartObb(part: DraggerPart): PartObb {
  const m = mat3FromEulerXYZ(
    Number.isFinite(part.rx ?? 0) ? (part.rx ?? 0) : 0,
    Number.isFinite(part.ry ?? 0) ? (part.ry ?? 0) : 0,
    Number.isFinite(part.rz ?? 0) ? (part.rz ?? 0) : 0,
  );
  return {
    center: vec3(
      Number.isFinite(part.x) ? part.x : 0,
      Number.isFinite(part.y) ? part.y : 0,
      Number.isFinite(part.z) ? part.z : 0,
    ),
    axes: [
      vec3(m[0], m[3], m[6]),
      vec3(m[1], m[4], m[7]),
      vec3(m[2], m[5], m[8]),
    ],
    half: [
      Number.isFinite(part.sx) ? Math.abs(part.sx) * 0.5 : 0,
      Number.isFinite(part.sy) ? Math.abs(part.sy) * 0.5 : 0,
      Number.isFinite(part.sz) ? Math.abs(part.sz) * 0.5 : 0,
    ],
  };
}

function projectObbHalfExtent(obb: PartObb, unitAxis: DraggerVec3): number {
  return (
    Math.abs(dot3(obb.axes[0], unitAxis)) * obb.half[0]
    + Math.abs(dot3(obb.axes[1], unitAxis)) * obb.half[1]
    + Math.abs(dot3(obb.axes[2], unitAxis)) * obb.half[2]
  );
}

/**
 * Exact 15-axis Separating Axis Theorem (SAT) OBB-vs-OBB intersection test.
 * Returns MTV pushing `partA` out of `partB`. `clearance` shrinks boxes slightly
 * (default 1e-4) so flush touching faces are NOT falsely reported as penetrating.
 */
export function testObbCollision(
  partA: DraggerPart,
  partB: DraggerPart,
  clearance = 1e-4,
): ObbCollisionResult {
  const a = buildPartObb(partA);
  const b = buildPartObb(partB);
  const delta = sub3(a.center, b.center);

  let minPenetration = Infinity;
  let bestAxis = vec3(0, 1, 0);

  const testAxis = (rawAxis: DraggerVec3): boolean => {
    const l = len3(rawAxis);
    if (l <= 1e-7) return true; // Parallel edges; skip degenerate cross product
    const axis = scale3(rawAxis, 1 / l);
    const rSum = projectObbHalfExtent(a, axis) + projectObbHalfExtent(b, axis);
    const effClearance = Math.min(clearance, rSum * 0.25);
    const dist = Math.abs(dot3(delta, axis));
    const overlap = rSum - dist - effClearance;
    if (overlap <= 0) return false; // Separating axis found
    if (overlap < minPenetration) {
      minPenetration = overlap;
      bestAxis = dot3(delta, axis) >= 0 ? axis : scale3(axis, -1);
    }
    return true;
  };

  for (let i = 0; i < 3; i++) {
    if (!testAxis(a.axes[i])) {
      return { collided: false, penetration: 0, normal: vec3(0, 0, 0), mtv: vec3(0, 0, 0) };
    }
  }
  for (let j = 0; j < 3; j++) {
    if (!testAxis(b.axes[j])) {
      return { collided: false, penetration: 0, normal: vec3(0, 0, 0), mtv: vec3(0, 0, 0) };
    }
  }
  for (let i = 0; i < 3; i++) {
    for (let j = 0; j < 3; j++) {
      if (!testAxis(cross3(a.axes[i], b.axes[j]))) {
        return { collided: false, penetration: 0, normal: vec3(0, 0, 0), mtv: vec3(0, 0, 0) };
      }
    }
  }

  return {
    collided: true,
    penetration: minPenetration,
    normal: bestAxis,
    mtv: scale3(bestAxis, minPenetration),
  };
}

export interface SweptObbCollisionResult {
  collided: boolean;
  /** Exact Time of Impact in [0, 1] along `delta` (1 if no collision). */
  toi: number;
  /** Unit normal pointing from B toward A at impact. */
  normal: DraggerVec3;
  /** True if A and B were already overlapping at t = 0. */
  startedOverlapping: boolean;
}

/**
 * Exact analytical 15-axis SAT swept OBB-vs-OBB Time of Impact (TOI) for linear
 * translation `delta` of `partA` against static `partB`. Zero tunneling even for
 * arbitrarily thin walls and large drag deltas.
 */
export function sweepObbCollision(
  partA: DraggerPart,
  delta: DraggerVec3,
  partB: DraggerPart,
  clearance = 1e-4,
): SweptObbCollisionResult {
  const a = buildPartObb(partA);
  const b = buildPartObb(partB);
  const d0Vec = sub3(a.center, b.center);

  let tEnter = -Infinity;
  let tExit = Infinity;
  let hitNormal = vec3(0, 1, 0);

  const testSweptAxis = (rawAxis: DraggerVec3): boolean => {
    const l = len3(rawAxis);
    if (l <= 1e-7) return true;
    const axis = scale3(rawAxis, 1 / l);
    const rSum = projectObbHalfExtent(a, axis) + projectObbHalfExtent(b, axis);
    const effClearance = Math.min(clearance, rSum * 0.25);
    const r = rSum - effClearance;
    if (r <= 0) return false;
    const d0 = dot3(d0Vec, axis);
    const dv = dot3(delta, axis);

    if (Math.abs(dv) <= 1e-9) {
      if (Math.abs(d0) > r) return false;
      return true;
    }

    let t1 = (-r - d0) / dv;
    let t2 = (r - d0) / dv;
    let enterNormal = dv < 0 ? axis : scale3(axis, -1);
    if (t1 > t2) {
      const tmp = t1;
      t1 = t2;
      t2 = tmp;
    }

    if (t1 > tEnter) {
      tEnter = t1;
      hitNormal = enterNormal;
    }
    if (t2 < tExit) {
      tExit = t2;
    }
    return tEnter <= tExit;
  };

  for (let i = 0; i < 3; i++) {
    if (!testSweptAxis(a.axes[i])) {
      return { collided: false, toi: 1, normal: vec3(0, 0, 0), startedOverlapping: false };
    }
  }
  for (let j = 0; j < 3; j++) {
    if (!testSweptAxis(b.axes[j])) {
      return { collided: false, toi: 1, normal: vec3(0, 0, 0), startedOverlapping: false };
    }
  }
  for (let i = 0; i < 3; i++) {
    for (let j = 0; j < 3; j++) {
      if (!testSweptAxis(cross3(a.axes[i], b.axes[j]))) {
        return { collided: false, toi: 1, normal: vec3(0, 0, 0), startedOverlapping: false };
      }
    }
  }

  if (tExit < 0 || tEnter > 1) {
    return { collided: false, toi: 1, normal: vec3(0, 0, 0), startedOverlapping: false };
  }

  if (tEnter < 0) {
    // Already overlapping at t = 0
    const staticCol = testObbCollision(partA, partB, clearance);
    if (!staticCol.collided) {
      return { collided: false, toi: 1, normal: vec3(0, 0, 0), startedOverlapping: false };
    }
    // Allow moving out of overlap, or grazing tangential slide within 2*clearance without snagging
    const vn = dot3(delta, staticCol.normal);
    if (vn > 1e-6 || (vn >= -1e-6 && staticCol.penetration <= clearance * 2)) {
      return { collided: false, toi: 1, normal: staticCol.normal, startedOverlapping: true };
    }
    return { collided: true, toi: 0, normal: staticCol.normal, startedOverlapping: true };
  }

  return {
    collided: true,
    toi: clamp(tEnter, 0, 1),
    normal: hitNormal,
    startedOverlapping: false,
  };
}

export interface GeometricDragOptions {
  collisionsEnabled?: boolean;
  /** Respect part.canCollide === false on obstacles (default true). */
  respectCanCollide?: boolean;
  /** Binary-search sweep precision iterations (default 18). */
  sweepIterations?: number;
  /** Flush clearance epsilon (default 1e-4). */
  clearance?: number;
}

export interface GeometricDragResult {
  appliedDelta: DraggerVec3;
  fraction: number;
  collided: boolean;
  hitObstacleId: number | null;
  hitNormal: DraggerVec3 | null;
  parts: DraggerPart[];
}

function translatePartsBy(parts: readonly DraggerPart[], delta: DraggerVec3): DraggerPart[] {
  return parts.map((p) => ({
    ...p,
    x: p.x + delta.x,
    y: p.y + delta.y,
    z: p.z + delta.z,
  }));
}

/**
 * Roblox Studio 0.751 Geometric Dragger resolver:
 * - When `collisionsEnabled` is false: applies `desiredDelta` directly.
 * - When `collisionsEnabled` is true: sweeps along `desiredDelta` and stops cleanly flush
 *   against the first colliding obstacle without tunneling or interpenetration.
 */
export function resolveGeometricDrag(
  movingParts: readonly DraggerPart[],
  desiredDelta: DraggerVec3,
  obstacles: readonly DraggerPart[],
  options?: GeometricDragOptions,
): GeometricDragResult {
  const collisionsEnabled = options?.collisionsEnabled ?? true;
  if (!collisionsEnabled || movingParts.length === 0 || len3(desiredDelta) <= 1e-9) {
    return {
      appliedDelta: { ...desiredDelta },
      fraction: 1,
      collided: false,
      hitObstacleId: null,
      hitNormal: null,
      parts: translatePartsBy(movingParts, desiredDelta),
    };
  }

  const movingIds = new Set(movingParts.map((p) => p.id));
  const respectCanCollide = options?.respectCanCollide ?? true;
  const clearance = options?.clearance ?? 1e-4;
  const deltaLenSq = dot3(desiredDelta, desiredDelta);

  // Exact analytical 15-axis SAT swept TOI across all (moving, obstacle) pairs
  let earliestToi = 1;
  let hitObstacleId: number | null = null;
  let hitNormal: DraggerVec3 | null = null;
  let collided = false;

  for (const mp of movingParts) {
    const mx = Number.isFinite(mp.x) ? mp.x : 0;
    const my = Number.isFinite(mp.y) ? mp.y : 0;
    const mz = Number.isFinite(mp.z) ? mp.z : 0;
    const mr = Math.hypot(
      Number.isFinite(mp.sx) ? Math.abs(mp.sx) : 0,
      Number.isFinite(mp.sy) ? Math.abs(mp.sy) : 0,
      Number.isFinite(mp.sz) ? Math.abs(mp.sz) : 0,
    ) * 0.5;
    for (const obs of obstacles) {
      if (movingIds.has(obs.id) || (respectCanCollide && obs.canCollide === false)) continue;
      // O(1) swept bounding-sphere early-reject: closest point on [0, earliestToi] segment to obstacle center
      const ox = Number.isFinite(obs.x) ? obs.x : 0;
      const oy = Number.isFinite(obs.y) ? obs.y : 0;
      const oz = Number.isFinite(obs.z) ? obs.z : 0;
      const or = Math.hypot(
        Number.isFinite(obs.sx) ? Math.abs(obs.sx) : 0,
        Number.isFinite(obs.sy) ? Math.abs(obs.sy) : 0,
        Number.isFinite(obs.sz) ? Math.abs(obs.sz) : 0,
      ) * 0.5;
      const wx = ox - mx;
      const wy = oy - my;
      const wz = oz - mz;
      const tClosest = deltaLenSq > 1e-12
        ? clamp((wx * desiredDelta.x + wy * desiredDelta.y + wz * desiredDelta.z) / deltaLenSq, 0, earliestToi)
        : 0;
      const rx = wx - desiredDelta.x * tClosest;
      const ry = wy - desiredDelta.y * tClosest;
      const rz = wz - desiredDelta.z * tClosest;
      const sumR = mr + or;
      if (rx * rx + ry * ry + rz * rz > sumR * sumR) continue;

      const res = sweepObbCollision(mp, desiredDelta, obs, clearance);
      if (res.collided && res.toi < earliestToi) {
        earliestToi = res.toi;
        hitObstacleId = obs.id;
        hitNormal = res.normal;
        collided = true;
      }
    }
  }

  if (!collided) {
    return {
      appliedDelta: { ...desiredDelta },
      fraction: 1,
      collided: false,
      hitObstacleId: null,
      hitNormal: null,
      parts: translatePartsBy(movingParts, desiredDelta),
    };
  }

  const appliedDelta = scale3(desiredDelta, earliestToi);
  return {
    appliedDelta,
    fraction: earliestToi,
    collided: true,
    hitObstacleId,
    hitNormal,
    parts: translatePartsBy(movingParts, appliedDelta),
  };
}

export interface GeometricScaleOptions extends GeometricDragOptions {
  /** Symmetric resize from center (Alt held). */
  symmetric?: boolean;
  /** Minimum part dimension (default 0.001). */
  minPartSize?: number;
  /** Maximum part dimension (default 2048). */
  maxPartSize?: number;
}

export interface GeometricScaleResult {
  appliedGrowDistance: number;
  collided: boolean;
  hitObstacleId: number | null;
  part: DraggerPart;
}

function applySinglePartScale(
  part: DraggerPart,
  axis: DraggerAxis,
  sign: 1 | -1,
  growDist: number,
  symmetric: boolean,
  minSize: number,
  maxSize: number,
): DraggerPart {
  const cf = cframeFromPart(part);
  const axisDir = normalize3(cframeVectorToWorld(cf, axisVector(axis)), axisVector(axis));
  const curDim = axis === 'X' ? part.sx : axis === 'Y' ? part.sy : part.sz;
  const deltaDim = symmetric ? growDist * 2 : growDist;
  const nextDim = clamp(curDim + deltaDim, minSize, maxSize);
  const actualDelta = nextDim - curDim;
  const shift = symmetric ? 0 : sign * actualDelta * 0.5;
  const nextPos = add3(cf.position, scale3(axisDir, shift));
  return {
    ...part,
    x: nextPos.x,
    y: nextPos.y,
    z: nextPos.z,
    sx: axis === 'X' ? nextDim : part.sx,
    sy: axis === 'Y' ? nextDim : part.sy,
    sz: axis === 'Z' ? nextDim : part.sz,
  };
}

/**
 * Roblox Studio 0.751 Collision-Aware Scale resolver:
 * When `collisionsEnabled` is true and growing a part (`desiredGrowDistance > 0`),
 * stops the growing face cleanly flush against the nearest colliding obstacle
 * (works for rotated parts, rotated obstacles, and `Alt` symmetric scaling).
 */
export function resolveGeometricScale(
  startPart: DraggerPart,
  axis: DraggerAxis,
  sign: 1 | -1,
  desiredGrowDistance: number,
  obstacles: readonly DraggerPart[],
  options?: GeometricScaleOptions,
): GeometricScaleResult {
  const symmetric = Boolean(options?.symmetric);
  const minSize = Math.max(1e-4, options?.minPartSize ?? 0.001);
  const maxSize = Math.max(minSize, options?.maxPartSize ?? 2048);
  const collisionsEnabled = options?.collisionsEnabled ?? true;

  const fullPart = applySinglePartScale(startPart, axis, sign, desiredGrowDistance, symmetric, minSize, maxSize);
  if (!collisionsEnabled || desiredGrowDistance <= 1e-9) {
    return {
      appliedGrowDistance: desiredGrowDistance,
      collided: false,
      hitObstacleId: null,
      part: fullPart,
    };
  }

  const respectCanCollide = options?.respectCanCollide ?? true;
  const clearance = options?.clearance ?? 1e-4;
  const fullCx = Number.isFinite(fullPart.x) ? fullPart.x : 0;
  const fullCy = Number.isFinite(fullPart.y) ? fullPart.y : 0;
  const fullCz = Number.isFinite(fullPart.z) ? fullPart.z : 0;
  const fullR = Math.hypot(
    Number.isFinite(fullPart.sx) ? Math.abs(fullPart.sx) : 0,
    Number.isFinite(fullPart.sy) ? Math.abs(fullPart.sy) : 0,
    Number.isFinite(fullPart.sz) ? Math.abs(fullPart.sz) : 0,
  ) * 0.5;
  const activeObstacles = obstacles.filter((o) => {
    if (o.id === startPart.id || (respectCanCollide && o.canCollide === false)) return false;
    const ox = Number.isFinite(o.x) ? o.x : 0;
    const oy = Number.isFinite(o.y) ? o.y : 0;
    const oz = Number.isFinite(o.z) ? o.z : 0;
    const or = Math.hypot(
      Number.isFinite(o.sx) ? Math.abs(o.sx) : 0,
      Number.isFinite(o.sy) ? Math.abs(o.sy) : 0,
      Number.isFinite(o.sz) ? Math.abs(o.sz) : 0,
    ) * 0.5;
    const maxR = fullR + or + clearance;
    const dx = ox - fullCx;
    const dy = oy - fullCy;
    const dz = oz - fullCz;
    return dx * dx + dy * dy + dz * dz <= maxR * maxR;
  });

  const findHit = (candidate: DraggerPart): number | null => {
    for (const obs of activeObstacles) {
      if (testObbCollision(candidate, obs, clearance).collided) return obs.id;
    }
    return null;
  };

  // Check if already colliding at d = 0
  const startHit = findHit(startPart);
  if (startHit !== null) {
    return {
      appliedGrowDistance: 0,
      collided: true,
      hitObstacleId: startHit,
      part: { ...startPart },
    };
  }

  // Sweep thin probe slab(s) of the moving face(s) to prevent tunneling through thin walls
  const cf = cframeFromPart(startPart);
  const axisDir = normalize3(cframeVectorToWorld(cf, axisVector(axis)), axisVector(axis));
  let upperBound = desiredGrowDistance;
  let hitObstacleId: number | null = findHit(fullPart);

  const curDim = axis === 'X' ? startPart.sx : axis === 'Y' ? startPart.sy : startPart.sz;
  const slabThickness = Math.min(0.05, Math.max(1e-3, curDim * 0.1));
  const sweepSigns: readonly (1 | -1)[] = symmetric ? [sign, (sign === 1 ? -1 : 1) as 1 | -1] : [sign];
  for (const s of sweepSigns) {
    const faceDelta = scale3(axisDir, s * desiredGrowDistance);
    const faceOffset = scale3(axisDir, s * (curDim * 0.5 - slabThickness * 0.5));
    const slabPos = add3(cf.position, faceOffset);
    const faceSlab: DraggerPart = {
      ...startPart,
      x: slabPos.x,
      y: slabPos.y,
      z: slabPos.z,
      sx: axis === 'X' ? slabThickness : startPart.sx,
      sy: axis === 'Y' ? slabThickness : startPart.sy,
      sz: axis === 'Z' ? slabThickness : startPart.sz,
    };
    for (const obs of activeObstacles) {
      const sw = sweepObbCollision(faceSlab, faceDelta, obs, clearance);
      if (sw.collided) {
        const distToHit = sw.toi * desiredGrowDistance;
        if (distToHit < upperBound) {
          upperBound = Math.min(desiredGrowDistance, distToHit + slabThickness);
          hitObstacleId = obs.id;
        }
      }
    }
  }

  if (hitObstacleId === null) {
    return {
      appliedGrowDistance: desiredGrowDistance,
      collided: false,
      hitObstacleId: null,
      part: fullPart,
    };
  }

  let lo = 0;
  let hi = upperBound;
  const iterations = clamp(Math.round(options?.sweepIterations ?? 20), 8, 32);
  for (let i = 0; i < iterations; i++) {
    const mid = (lo + hi) * 0.5;
    const cand = applySinglePartScale(startPart, axis, sign, mid, symmetric, minSize, maxSize);
    const hit = findHit(cand);
    if (hit !== null) {
      hi = mid;
      hitObstacleId = hit;
    } else {
      lo = mid;
    }
  }

  return {
    appliedGrowDistance: lo,
    collided: true,
    hitObstacleId,
    part: applySinglePartScale(startPart, axis, sign, lo, symmetric, minSize, maxSize),
  };
}

export interface GeometricRotateResult {
  appliedAngleRad: number;
  fraction: number;
  collided: boolean;
  hitObstacleId: number | null;
  parts: DraggerPart[];
}

function rotatePartsByAngle(
  parts: readonly DraggerPart[],
  pivotWorld: DraggerVec3,
  unitAxis: DraggerVec3,
  angleRad: number,
): DraggerPart[] {
  const deltaRot = mat3FromAxisAngle(unitAxis, angleRad);
  return parts.map((p) => {
    const cf = cframeFromPart(p);
    const rot = mat3Orthonormalize(mat3Mul(deltaRot, cf.rotation));
    const euler = mat3ToEulerXYZ(rot);
    const arm = sub3(cf.position, pivotWorld);
    const pos = add3(pivotWorld, mat3MulVec(deltaRot, arm));
    return {
      ...p,
      x: pos.x,
      y: pos.y,
      z: pos.z,
      rx: euler.x,
      ry: euler.y,
      rz: euler.z,
    };
  });
}

/**
 * Roblox Studio 0.751 Collision-Aware Geometric Rotate resolver:
 * Sweeps rotation around `(pivotWorld, axis)` by `desiredAngleRad` with fine angular
 * substeps (to catch thin walls) and binary-searches the exact flush contact angle.
 */
export function resolveGeometricRotate(
  movingParts: readonly DraggerPart[],
  pivotWorld: DraggerVec3,
  axis: DraggerVec3,
  desiredAngleRad: number,
  obstacles: readonly DraggerPart[],
  options?: GeometricDragOptions,
): GeometricRotateResult {
  const unitAxis = normalize3(axis, vec3(0, 1, 0));
  const collisionsEnabled = options?.collisionsEnabled ?? true;
  if (!collisionsEnabled || movingParts.length === 0 || Math.abs(desiredAngleRad) <= 1e-8) {
    return {
      appliedAngleRad: desiredAngleRad,
      fraction: 1,
      collided: false,
      hitObstacleId: null,
      parts: rotatePartsByAngle(movingParts, pivotWorld, unitAxis, desiredAngleRad),
    };
  }

  const movingIds = new Set(movingParts.map((p) => p.id));
  const respectCanCollide = options?.respectCanCollide ?? true;
  const clearance = options?.clearance ?? 1e-4;
  let maxSwingR = 0;
  for (const mp of movingParts) {
    const mx = Number.isFinite(mp.x) ? mp.x : 0;
    const my = Number.isFinite(mp.y) ? mp.y : 0;
    const mz = Number.isFinite(mp.z) ? mp.z : 0;
    const mr = Math.hypot(
      Number.isFinite(mp.sx) ? Math.abs(mp.sx) : 0,
      Number.isFinite(mp.sy) ? Math.abs(mp.sy) : 0,
      Number.isFinite(mp.sz) ? Math.abs(mp.sz) : 0,
    ) * 0.5;
    const d = Math.hypot(mx - pivotWorld.x, my - pivotWorld.y, mz - pivotWorld.z) + mr;
    if (d > maxSwingR) maxSwingR = d;
  }
  const activeObstacles = obstacles.filter((o) => {
    if (movingIds.has(o.id) || (respectCanCollide && o.canCollide === false)) return false;
    const ox = Number.isFinite(o.x) ? o.x : 0;
    const oy = Number.isFinite(o.y) ? o.y : 0;
    const oz = Number.isFinite(o.z) ? o.z : 0;
    const or = Math.hypot(
      Number.isFinite(o.sx) ? Math.abs(o.sx) : 0,
      Number.isFinite(o.sy) ? Math.abs(o.sy) : 0,
      Number.isFinite(o.sz) ? Math.abs(o.sz) : 0,
    ) * 0.5;
    const maxR = maxSwingR + or + clearance;
    const dx = ox - pivotWorld.x;
    const dy = oy - pivotWorld.y;
    const dz = oz - pivotWorld.z;
    return dx * dx + dy * dy + dz * dz <= maxR * maxR;
  });

  const findHit = (cand: readonly DraggerPart[]): number | null => {
    for (const mp of cand) {
      for (const obs of activeObstacles) {
        if (testObbCollision(mp, obs, clearance).collided) return obs.id;
      }
    }
    return null;
  };

  const startHit = findHit(movingParts);
  if (startHit !== null) {
    return {
      appliedAngleRad: 0,
      fraction: 0,
      collided: true,
      hitObstacleId: startHit,
      parts: movingParts.map((p) => ({ ...p })),
    };
  }

  // Coarse angular sweep (~3 deg per step, min 4 steps, max 64) to avoid skipping thin walls
  const substeps = clamp(Math.ceil(Math.abs(desiredAngleRad) / (3 * DEG_TO_RAD)), 4, 64);
  let loFrac = 0;
  let hiFrac = 1;
  let hitObstacleId: number | null = null;

  for (let s = 1; s <= substeps; s++) {
    const frac = s / substeps;
    const cand = rotatePartsByAngle(movingParts, pivotWorld, unitAxis, desiredAngleRad * frac);
    const hit = findHit(cand);
    if (hit !== null) {
      hiFrac = frac;
      loFrac = (s - 1) / substeps;
      hitObstacleId = hit;
      break;
    }
  }

  if (hitObstacleId === null) {
    return {
      appliedAngleRad: desiredAngleRad,
      fraction: 1,
      collided: false,
      hitObstacleId: null,
      parts: rotatePartsByAngle(movingParts, pivotWorld, unitAxis, desiredAngleRad),
    };
  }

  const iterations = clamp(Math.round(options?.sweepIterations ?? 18), 8, 32);
  for (let i = 0; i < iterations; i++) {
    const mid = (loFrac + hiFrac) * 0.5;
    const cand = rotatePartsByAngle(movingParts, pivotWorld, unitAxis, desiredAngleRad * mid);
    const hit = findHit(cand);
    if (hit !== null) {
      hiFrac = mid;
      hitObstacleId = hit;
    } else {
      loFrac = mid;
    }
  }

  const appliedAngleRad = desiredAngleRad * loFrac;
  return {
    appliedAngleRad,
    fraction: loFrac,
    collided: true,
    hitObstacleId,
    parts: rotatePartsByAngle(movingParts, pivotWorld, unitAxis, appliedAngleRad),
  };
}

/**
 * Generates WebGL2 `gl.LINES` wireframe geometry for a Studio 0.751 selection bounding box
 * (12 OBB edges in Studio selection blue `#00A2FF`) plus optional 3-axis pivot tripod.
 */
export function buildSelectionBoxAdornments(
  box: SelectionBoundingBox,
  options?: {
    color?: readonly [number, number, number];
    showPivotTripod?: boolean;
    pivotSize?: number;
  },
): ConstraintAdornmentBatch {
  const color = options?.color ?? [0, 0.635, 1.0];
  const c = box.corners;
  // Corner order from computeSelectionBoundingBox:
  // 0:(-,-,-) 1:(-,-,+) 2:(-,+,-) 3:(-,+,+) 4:(+,-,-) 5:(+,-,+) 6:(+,+,-) 7:(+,+,+)
  const edgePairs: readonly [number, number][] = [
    [0, 1], [1, 3], [3, 2], [2, 0], // -X face
    [4, 5], [5, 7], [7, 6], [6, 4], // +X face
    [0, 4], [1, 5], [2, 6], [3, 7], // connecting X edges
  ];

  const segments: ConstraintAdornmentSegment[] = edgePairs.map(([i, j]) => ({
    a: c[i],
    b: c[j],
    color,
    alpha: 1,
    alwaysOnTop: false,
    kind: 'line',
  }));

  if (options?.showPivotTripod !== false) {
    const rawPivotSize = options?.pivotSize ?? 0.6;
    const size = Number.isFinite(rawPivotSize) ? Math.max(0.1, rawPivotSize) : 0.6;
    const p = box.pivot.position;
    const m = box.pivot.rotation;
    const rx = vec3(m[0], m[3], m[6]);
    const ry = vec3(m[1], m[4], m[7]);
    const rz = vec3(m[2], m[5], m[8]);
    segments.push({ a: p, b: add3(p, scale3(rx, size)), color: [0.95, 0.25, 0.25], alpha: 1, alwaysOnTop: true, kind: 'attachment' });
    segments.push({ a: p, b: add3(p, scale3(ry, size)), color: [0.25, 0.92, 0.35], alpha: 1, alwaysOnTop: true, kind: 'attachment' });
    segments.push({ a: p, b: add3(p, scale3(rz, size)), color: [0.25, 0.55, 0.98], alpha: 1, alwaysOnTop: true, kind: 'attachment' });
  }

  const vertexCount = segments.length * 2;
  const vertices = new Float32Array(vertexCount * 3);
  const colors = new Float32Array(vertexCount * 3);
  let ptr = 0;
  for (const s of segments) {
    vertices[ptr] = s.a.x; vertices[ptr + 1] = s.a.y; vertices[ptr + 2] = s.a.z;
    colors[ptr] = s.color[0]; colors[ptr + 1] = s.color[1]; colors[ptr + 2] = s.color[2];
    ptr += 3;
    vertices[ptr] = s.b.x; vertices[ptr + 1] = s.b.y; vertices[ptr + 2] = s.b.z;
    colors[ptr] = s.color[0]; colors[ptr + 1] = s.color[1]; colors[ptr + 2] = s.color[2];
    ptr += 3;
  }
  return { segments, vertices, colors, vertexCount };
}

export type GizmoHandleHit =
  | { kind: 'axis'; axis: DraggerAxis; sign: 1 | -1; distance: number; hitPoint: DraggerVec3 }
  | { kind: 'plane'; plane: DraggerPlane; distance: number; hitPoint: DraggerVec3 }
  | { kind: 'ring'; axis: DraggerAxis; distance: number; hitPoint: DraggerVec3; angleRad: number };

function raySegmentDistance(
  rayOrigin: DraggerVec3,
  rayDir: DraggerVec3,
  segA: DraggerVec3,
  segB: DraggerVec3,
): { dist: number; tRay: number; segPoint: DraggerVec3 } {
  const u = normalize3(rayDir, vec3(0, 0, -1));
  const v = sub3(segB, segA);
  const segLenSq = dot3(v, v);
  if (segLenSq <= 1e-12) {
    const t = Math.max(0, dot3(sub3(segA, rayOrigin), u));
    const pt = add3(rayOrigin, scale3(u, t));
    return { dist: dist3(pt, segA), tRay: t, segPoint: segA };
  }
  const w0 = sub3(rayOrigin, segA);
  const b = dot3(u, v);
  const d = dot3(u, w0);
  const e = dot3(v, w0);
  const denom = segLenSq - b * b;
  let tRay = 0;
  let tSeg = 0;
  if (denom > 1e-8) {
    tSeg = clamp((e - b * d) / denom, 0, 1);
    tRay = Math.max(0, b * tSeg - d);
  } else {
    tSeg = clamp(e / segLenSq, 0, 1);
    tRay = Math.max(0, dot3(sub3(add3(segA, scale3(v, tSeg)), rayOrigin), u));
  }
  const pRay = add3(rayOrigin, scale3(u, tRay));
  const pSeg = add3(segA, scale3(v, tSeg));
  return { dist: dist3(pRay, pSeg), tRay, segPoint: pSeg };
}

/**
 * Pure 3D ray hit-tester for Roblox Studio 0.751 Move, Scale, Rotate, and Transform gizmos.
 * Tests planar squares, 3-axis arrows / +/-6 scale orbs, and 3-axis rotation rings in world space
 * using perspective-scaled `gizmoScale`.
 */
export function hitTestTransformGizmo(
  rayOrigin: DraggerVec3,
  rayDir: DraggerVec3,
  tool: StudioDraggerTool,
  gizmoCf: DraggerCFrame,
  gizmoScale = 1,
  boxSize?: DraggerVec3,
): GizmoHandleHit | null {
  if (tool === 'Select') return null;
  const dir = normalize3(rayDir, vec3(0, 0, -1));
  const scale = Number.isFinite(gizmoScale) ? Math.max(0.05, gizmoScale) : 1;
  const center = gizmoCf.position;
  const rot = gizmoCf.rotation;
  const axes: readonly DraggerAxis[] = ['X', 'Y', 'Z'];
  const axisDirs: Record<DraggerAxis, DraggerVec3> = {
    X: normalize3(mat3MulVec(rot, vec3(1, 0, 0)), vec3(1, 0, 0)),
    Y: normalize3(mat3MulVec(rot, vec3(0, 1, 0)), vec3(0, 1, 0)),
    Z: normalize3(mat3MulVec(rot, vec3(0, 0, 1)), vec3(0, 0, 1)),
  };

  let best: GizmoHandleHit | null = null;
  const consider = (hit: GizmoHandleHit) => {
    if (!best || hit.distance < best.distance) best = hit;
  };

  // 1. Planar squares (Move & Transform)
  if (tool === 'Move' || tool === 'Transform') {
    const planes: readonly [DraggerPlane, DraggerAxis, DraggerAxis, DraggerAxis][] = [
      ['XY', 'X', 'Y', 'Z'],
      ['YZ', 'Y', 'Z', 'X'],
      ['XZ', 'X', 'Z', 'Y'],
    ];
    const lo = scale * 0.18;
    const hi = scale * 0.45;
    for (const [plane, uAx, vAx, nAx] of planes) {
      const hit = projectRayToPlane(rayOrigin, dir, center, axisDirs[nAx]);
      if (!hit.valid) continue;
      const rel = sub3(hit.point, center);
      const u = dot3(rel, axisDirs[uAx]);
      const v = dot3(rel, axisDirs[vAx]);
      if (u >= lo && u <= hi && v >= lo && v <= hi) {
        consider({ kind: 'plane', plane, distance: hit.tRay, hitPoint: hit.point });
      }
    }
  }

  // 2. Axis arrows (Move & Transform) or +/-6 scale handle orbs (Scale)
  if (tool === 'Move' || tool === 'Transform' || tool === 'Scale') {
    const hitTol = scale * 0.14;
    const signs: readonly (1 | -1)[] = tool === 'Scale' ? [1, -1] : [1];
    for (const ax of axes) {
      const halfBox = boxSize
        ? Math.abs(ax === 'X' ? boxSize.x : ax === 'Y' ? boxSize.y : boxSize.z) * 0.5
        : 0;
      const startOff = tool === 'Scale' && boxSize ? halfBox : scale * 0.15;
      const endOff = tool === 'Scale' && boxSize ? halfBox + scale * 0.45 : scale * 1.1;
      for (const sign of signs) {
        const start = add3(center, scale3(axisDirs[ax], sign * startOff));
        const end = add3(center, scale3(axisDirs[ax], sign * endOff));
        const res = raySegmentDistance(rayOrigin, dir, start, end);
        if (res.tRay > 0 && res.dist <= hitTol) {
          consider({ kind: 'axis', axis: ax, sign, distance: res.tRay, hitPoint: res.segPoint });
        }
      }
    }
  }

  // 3. Rotation rings (Rotate & Transform)
  if (tool === 'Rotate' || tool === 'Transform') {
    const ringRadius = scale * 0.95;
    const ringTol = scale * 0.12;
    for (const ax of axes) {
      const ang = computeRayAngleOnPlane(rayOrigin, dir, center, axisDirs[ax]);
      if (!ang.valid) continue;
      const r = dist3(ang.hitPoint, center);
      if (Math.abs(r - ringRadius) <= ringTol) {
        const tRay = dist3(ang.hitPoint, rayOrigin);
        consider({ kind: 'ring', axis: ax, distance: tRay, hitPoint: ang.hitPoint, angleRad: ang.angleRad });
      }
    }
  }

  return best;
}

/**
 * Generates packed WebGL2 `gl.LINES` geometry for Studio 0.751 Move/Scale/Rotate/Transform
 * gizmos (RGB axis arrows, planar drag squares, and 3-axis rotation rings).
 */
export function buildTransformGizmoAdornments(
  tool: StudioDraggerTool,
  gizmoCf: DraggerCFrame,
  gizmoScale = 1,
  highlightAxis?: DraggerAxis | null,
  boxSize?: DraggerVec3,
  highlightPlane?: DraggerPlane | null,
): ConstraintAdornmentBatch {
  const segments: ConstraintAdornmentSegment[] = [];
  if (tool === 'Select') {
    return { segments, vertices: new Float32Array(0), colors: new Float32Array(0), vertexCount: 0 };
  }
  const scale = Number.isFinite(gizmoScale) ? Math.max(0.05, gizmoScale) : 1;
  const center = gizmoCf.position;
  const rot = gizmoCf.rotation;
  const axisColors: Record<DraggerAxis, readonly [number, number, number]> = {
    X: [0.95, 0.25, 0.25],
    Y: [0.25, 0.92, 0.35],
    Z: [0.25, 0.55, 0.98],
  };
  const highlightColor: readonly [number, number, number] = [1.0, 0.92, 0.25];
  const axisDirs: Record<DraggerAxis, DraggerVec3> = {
    X: normalize3(mat3MulVec(rot, vec3(1, 0, 0)), vec3(1, 0, 0)),
    Y: normalize3(mat3MulVec(rot, vec3(0, 1, 0)), vec3(0, 1, 0)),
    Z: normalize3(mat3MulVec(rot, vec3(0, 0, 1)), vec3(0, 0, 1)),
  };

  if (tool === 'Move' || tool === 'Transform' || tool === 'Scale') {
    const signs: readonly (1 | -1)[] = tool === 'Scale' ? [1, -1] : [1];
    for (const ax of ['X', 'Y', 'Z'] as const) {
      const col = highlightAxis === ax ? highlightColor : axisColors[ax];
      const halfBox = boxSize
        ? Math.abs(ax === 'X' ? boxSize.x : ax === 'Y' ? boxSize.y : boxSize.z) * 0.5
        : 0;
      const startOff = tool === 'Scale' && boxSize ? halfBox : 0;
      const tipOff = tool === 'Scale' && boxSize ? halfBox + scale * 0.45 : scale * 1.1;
      for (const sign of signs) {
        const dir = scale3(axisDirs[ax], sign);
        const base = add3(center, scale3(dir, startOff));
        const tip = add3(center, scale3(dir, tipOff));
        segments.push({ a: base, b: tip, color: col, alpha: 1, alwaysOnTop: true, kind: 'line' });
        if (tool === 'Scale') {
          pushRing(segments, tip, dir, scale * 0.1, 10, col, 'ring');
        } else {
          pushArrowHead(segments, tip, dir, scale * 0.22, col);
        }
      }
    }
  }

  if (tool === 'Move' || tool === 'Transform') {
    const lo = scale * 0.18;
    const hi = scale * 0.45;
    const planes: readonly [DraggerPlane, DraggerAxis, DraggerAxis, readonly [number, number, number]][] = [
      ['XY', 'X', 'Y', axisColors.Z],
      ['YZ', 'Y', 'Z', axisColors.X],
      ['XZ', 'X', 'Z', axisColors.Y],
    ];
    for (const [planeName, uAx, vAx, baseCol] of planes) {
      const col = highlightPlane === planeName ? highlightColor : baseCol;
      const u = axisDirs[uAx];
      const v = axisDirs[vAx];
      const p0 = add3(center, add3(scale3(u, lo), scale3(v, lo)));
      const p1 = add3(center, add3(scale3(u, hi), scale3(v, lo)));
      const p2 = add3(center, add3(scale3(u, hi), scale3(v, hi)));
      const p3 = add3(center, add3(scale3(u, lo), scale3(v, hi)));
      segments.push({ a: p0, b: p1, color: col, alpha: 0.9, alwaysOnTop: true, kind: 'line' });
      segments.push({ a: p1, b: p2, color: col, alpha: 0.9, alwaysOnTop: true, kind: 'line' });
      segments.push({ a: p2, b: p3, color: col, alpha: 0.9, alwaysOnTop: true, kind: 'line' });
      segments.push({ a: p3, b: p0, color: col, alpha: 0.9, alwaysOnTop: true, kind: 'line' });
    }
  }

  if (tool === 'Rotate' || tool === 'Transform') {
    for (const ax of ['X', 'Y', 'Z'] as const) {
      const col = highlightAxis === ax ? highlightColor : axisColors[ax];
      pushRing(segments, center, axisDirs[ax], scale * 0.95, 32, col, 'ring');
    }
  }

  const vertexCount = segments.length * 2;
  const vertices = new Float32Array(vertexCount * 3);
  const colors = new Float32Array(vertexCount * 3);
  let ptr = 0;
  for (const s of segments) {
    vertices[ptr] = s.a.x; vertices[ptr + 1] = s.a.y; vertices[ptr + 2] = s.a.z;
    colors[ptr] = s.color[0]; colors[ptr + 1] = s.color[1]; colors[ptr + 2] = s.color[2];
    ptr += 3;
    vertices[ptr] = s.b.x; vertices[ptr + 1] = s.b.y; vertices[ptr + 2] = s.b.z;
    colors[ptr] = s.color[0]; colors[ptr + 1] = s.color[1]; colors[ptr + 2] = s.color[2];
    ptr += 3;
  }
  return { segments, vertices, colors, vertexCount };
}

export interface PhysicalDraggerOptions {
  /** Spring stiffness (higher = tighter tracking of pointer target, default 180). */
  stiffness?: number;
  /** Velocity damping factor (default 22). */
  damping?: number;
  /** Max linear speed in studs/sec (default 120). */
  maxSpeed?: number;
  /** Max SAT depenetration iterations per step (default 6). */
  solverIterations?: number;
  /** Respect part.canCollide === false on obstacles (default true). */
  respectCanCollide?: boolean;
  /** Flush clearance epsilon (default 1e-4). */
  clearance?: number;
}

export interface PhysicalDragStepResult {
  appliedDelta: DraggerVec3;
  velocity: DraggerVec3;
  collided: boolean;
  contactNormals: DraggerVec3[];
  parts: DraggerPart[];
}

/**
 * Roblox Studio 0.751 Physical Dragger solver:
 * Tracks a target offset with a damped spring and resolves OBB contacts iteratively
 * while allowing tangential surface sliding along obstacles.
 */
export class PhysicalDraggerSolver {
  stiffness: number;
  damping: number;
  maxSpeed: number;
  solverIterations: number;
  respectCanCollide: boolean;
  clearance: number;

  private velocity: DraggerVec3 = vec3(0, 0, 0);

  constructor(options?: PhysicalDraggerOptions) {
    this.stiffness = Math.max(1, options?.stiffness ?? 180);
    this.damping = Math.max(0.1, options?.damping ?? 22);
    this.maxSpeed = Math.max(1, options?.maxSpeed ?? 120);
    this.solverIterations = clamp(Math.round(options?.solverIterations ?? 6), 1, 16);
    this.respectCanCollide = options?.respectCanCollide ?? true;
    this.clearance = options?.clearance ?? 1e-4;
  }

  reset(): void {
    this.velocity = vec3(0, 0, 0);
  }

  getVelocity(): DraggerVec3 {
    return { ...this.velocity };
  }

  step(
    currentParts: readonly DraggerPart[],
    targetDeltaFromCurrent: DraggerVec3,
    obstacles: readonly DraggerPart[],
    dtSec = 1 / 60,
  ): PhysicalDragStepResult {
    if (currentParts.length === 0) {
      return {
        appliedDelta: vec3(0, 0, 0),
        velocity: vec3(0, 0, 0),
        collided: false,
        contactNormals: [],
        parts: [],
      };
    }

    const dt = Number.isFinite(dtSec) ? clamp(dtSec, 1e-4, 0.1) : 1 / 60;
    const tx = Number.isFinite(targetDeltaFromCurrent.x) ? targetDeltaFromCurrent.x : 0;
    const ty = Number.isFinite(targetDeltaFromCurrent.y) ? targetDeltaFromCurrent.y : 0;
    const tz = Number.isFinite(targetDeltaFromCurrent.z) ? targetDeltaFromCurrent.z : 0;
    const accel = sub3(scale3(vec3(tx, ty, tz), this.stiffness), scale3(this.velocity, this.damping));
    let vel = add3(this.velocity, scale3(accel, dt));
    const speed = len3(vel);
    if (speed > this.maxSpeed) {
      vel = scale3(vel, this.maxSpeed / speed);
    }

    let totalDelta = scale3(vel, dt);
    const movePad = len3(totalDelta) * 2 + this.clearance + 1;
    const movingIds = new Set(currentParts.map((p) => p.id));
    const curBounds = computeCombinedBounds(currentParts);
    const curR = Math.hypot(
      curBounds.max.x - curBounds.min.x,
      curBounds.max.y - curBounds.min.y,
      curBounds.max.z - curBounds.min.z,
    ) * 0.5;
    const activeObstacles = obstacles.filter((o) => {
      if (movingIds.has(o.id) || (this.respectCanCollide && o.canCollide === false)) return false;
      const ox = Number.isFinite(o.x) ? o.x : 0;
      const oy = Number.isFinite(o.y) ? o.y : 0;
      const oz = Number.isFinite(o.z) ? o.z : 0;
      const or = Math.hypot(
        Number.isFinite(o.sx) ? Math.abs(o.sx) : 0,
        Number.isFinite(o.sy) ? Math.abs(o.sy) : 0,
        Number.isFinite(o.sz) ? Math.abs(o.sz) : 0,
      ) * 0.5;
      const maxR = curR + or + movePad;
      const dx = ox - curBounds.center.x;
      const dy = oy - curBounds.center.y;
      const dz = oz - curBounds.center.z;
      return dx * dx + dy * dy + dz * dz <= maxR * maxR;
    });

    let collided = false;
    const contactNormals: DraggerVec3[] = [];

    // Pre-sweep against obstacles so high-speed steps cannot tunnel through thin walls,
    // then slide tangentially with the remaining frame delta.
    let earliestToi = 1;
    let sweepNormal: DraggerVec3 | null = null;
    for (const mp of currentParts) {
      for (const obs of activeObstacles) {
        const sw = sweepObbCollision(mp, totalDelta, obs, this.clearance);
        if (sw.collided && sw.toi < earliestToi) {
          earliestToi = sw.toi;
          sweepNormal = sw.normal;
        }
      }
    }
    if (sweepNormal && earliestToi < 1) {
      collided = true;
      contactNormals.push(sweepNormal);
      const hitDelta = scale3(totalDelta, earliestToi);
      const remDelta = scale3(totalDelta, 1 - earliestToi);
      const vnRem = dot3(remDelta, sweepNormal);
      const slideDelta = vnRem < 0 ? sub3(remDelta, scale3(sweepNormal, vnRem)) : remDelta;
      totalDelta = add3(hitDelta, slideDelta);
      const vnVel = dot3(vel, sweepNormal);
      if (vnVel < 0) {
        vel = sub3(vel, scale3(sweepNormal, vnVel));
      }
    }

    let candidate = translatePartsBy(currentParts, totalDelta);

    for (let iter = 0; iter < this.solverIterations; iter++) {
      let maxPen = 0;
      let bestMtv = vec3(0, 0, 0);
      let bestNormal = vec3(0, 0, 0);
      for (const mp of candidate) {
        for (const obs of activeObstacles) {
          const res = testObbCollision(mp, obs, this.clearance);
          if (res.collided && res.penetration > maxPen) {
            maxPen = res.penetration;
            bestMtv = res.mtv;
            bestNormal = res.normal;
          }
        }
      }
      if (maxPen <= 0) break;
      collided = true;
      contactNormals.push(bestNormal);
      totalDelta = add3(totalDelta, bestMtv);
      candidate = translatePartsBy(currentParts, totalDelta);

      // Remove inward normal velocity component to allow smooth tangential sliding
      const vn = dot3(vel, bestNormal);
      if (vn < 0) {
        vel = sub3(vel, scale3(bestNormal, vn));
      }
    }

    this.velocity = vel;
    return {
      appliedDelta: totalDelta,
      velocity: { ...vel },
      collided,
      contactNormals,
      parts: candidate,
    };
  }
}

// ---------------------------------------------------------------------------
// Join Surfaces Detector (Coplanar Opposite-Face Overlap -> WeldConstraint)
// ---------------------------------------------------------------------------

export interface JoinSurfaceContact {
  part0Id: number;
  part1Id: number;
  /** World-space centroid of the overlapping face region. */
  contactPoint: DraggerVec3;
  /** Unit normal pointing out of part0's touching face. */
  normal: DraggerVec3;
  /** Overlap area in square studs. */
  overlapArea: number;
}

export interface JoinSurfacesOptions {
  /** Max gap between touching face planes in studs (default 0.05). */
  distanceTolerance?: number;
  /** Min -dot(nA, nB) for anti-parallel normals (default 0.999 ~= 2.5 deg). */
  normalDotThreshold?: number;
  /** Minimum overlap area in sq studs to qualify as a surface join (default 1e-4). */
  minOverlapArea?: number;
  /** Existing welded pairs ("minId:maxId") to skip duplicating. */
  existingWeldPairs?: ReadonlySet<string>;
}

interface PartFace {
  center: DraggerVec3;
  normal: DraggerVec3;
  uAxis: DraggerVec3;
  vAxis: DraggerVec3;
  uHalf: number;
  vHalf: number;
}

function getPartFaces(part: DraggerPart): PartFace[] {
  const obb = buildPartObb(part);
  const faces: PartFace[] = [];
  const configs: readonly [number, number, number, 1 | -1][] = [
    [0, 1, 2, 1],
    [0, 1, 2, -1],
    [1, 0, 2, 1],
    [1, 0, 2, -1],
    [2, 0, 1, 1],
    [2, 0, 1, -1],
  ];
  for (const [nIdx, uIdx, vIdx, sign] of configs) {
    const normal = scale3(obb.axes[nIdx], sign);
    const center = add3(obb.center, scale3(normal, obb.half[nIdx]));
    faces.push({
      center,
      normal,
      uAxis: obb.axes[uIdx],
      vAxis: obb.axes[vIdx],
      uHalf: obb.half[uIdx],
      vHalf: obb.half[vIdx],
    });
  }
  return faces;
}

interface Vec2 {
  x: number;
  y: number;
}

function clipPolygonAxis(poly: Vec2[], axis: 'x' | 'y', limit: number, keepLess: boolean): Vec2[] {
  if (poly.length === 0) return [];
  const out: Vec2[] = [];
  const inside = (p: Vec2) => (keepLess ? p[axis] <= limit : p[axis] >= limit);
  const intersect = (a: Vec2, b: Vec2): Vec2 => {
    const da = a[axis] - limit;
    const db = b[axis] - limit;
    const denom = da - db;
    const t = Math.abs(denom) > 1e-12 ? da / denom : 0;
    return { x: a.x + (b.x - a.x) * t, y: a.y + (b.y - a.y) * t };
  };

  let prev = poly[poly.length - 1];
  let prevIn = inside(prev);
  for (const curr of poly) {
    const currIn = inside(curr);
    if (currIn) {
      if (!prevIn) out.push(intersect(prev, curr));
      out.push(curr);
    } else if (prevIn) {
      out.push(intersect(prev, curr));
    }
    prev = curr;
    prevIn = currIn;
  }
  return out;
}

function computeFaceOverlap2D(faceA: PartFace, faceB: PartFace): { area: number; centroid2D: Vec2 } {
  // Project faceB's 4 corners onto faceA's (uAxis, vAxis) 2D frame
  const bCorners3D: DraggerVec3[] = [
    add3(faceB.center, add3(scale3(faceB.uAxis, -faceB.uHalf), scale3(faceB.vAxis, -faceB.vHalf))),
    add3(faceB.center, add3(scale3(faceB.uAxis, faceB.uHalf), scale3(faceB.vAxis, -faceB.vHalf))),
    add3(faceB.center, add3(scale3(faceB.uAxis, faceB.uHalf), scale3(faceB.vAxis, faceB.vHalf))),
    add3(faceB.center, add3(scale3(faceB.uAxis, -faceB.uHalf), scale3(faceB.vAxis, faceB.vHalf))),
  ];
  let poly: Vec2[] = bCorners3D.map((pt) => {
    const rel = sub3(pt, faceA.center);
    return { x: dot3(rel, faceA.uAxis), y: dot3(rel, faceA.vAxis) };
  });

  // Sutherland-Hodgman clip against faceA's rectangle [-uHalf, uHalf] x [-vHalf, vHalf]
  poly = clipPolygonAxis(poly, 'x', -faceA.uHalf, false);
  poly = clipPolygonAxis(poly, 'x', faceA.uHalf, true);
  poly = clipPolygonAxis(poly, 'y', -faceA.vHalf, false);
  poly = clipPolygonAxis(poly, 'y', faceA.vHalf, true);

  if (poly.length < 3) return { area: 0, centroid2D: { x: 0, y: 0 } };

  let signedArea2 = 0;
  let cx = 0;
  let cy = 0;
  for (let i = 0; i < poly.length; i++) {
    const p0 = poly[i];
    const p1 = poly[(i + 1) % poly.length];
    const cross = p0.x * p1.y - p1.x * p0.y;
    signedArea2 += cross;
    cx += (p0.x + p1.x) * cross;
    cy += (p0.y + p1.y) * cross;
  }
  const area = Math.abs(signedArea2) * 0.5;
  if (area <= 1e-12) return { area: 0, centroid2D: { x: 0, y: 0 } };
  return {
    area,
    centroid2D: { x: cx / (3 * signedArea2), y: cy / (3 * signedArea2) },
  };
}

/**
 * Detects touching opposite faces between `movingParts` and `staticParts`
 * (exact 2D polygon-clipped overlap, works for arbitrarily rotated parts).
 */
export function detectJoinSurfaceContacts(
  movingParts: readonly DraggerPart[],
  staticParts: readonly DraggerPart[],
  options?: JoinSurfacesOptions,
): JoinSurfaceContact[] {
  const rawDistTol = options?.distanceTolerance ?? 0.05;
  const distTol = Number.isFinite(rawDistTol) ? Math.max(0, rawDistTol) : 0.05;
  const normalDot = options?.normalDotThreshold ?? 0.999;
  const rawMinArea = options?.minOverlapArea ?? 1e-4;
  const minArea = Number.isFinite(rawMinArea) ? Math.max(0, rawMinArea) : 1e-4;
  const movingIds = new Set(movingParts.map((p) => p.id));
  const seenPairs = new Set<string>(options?.existingWeldPairs ?? []);
  const contacts: JoinSurfaceContact[] = [];

  for (const mp of movingParts) {
    const mx = Number.isFinite(mp.x) ? mp.x : 0;
    const my = Number.isFinite(mp.y) ? mp.y : 0;
    const mz = Number.isFinite(mp.z) ? mp.z : 0;
    const mr = Math.hypot(
      Number.isFinite(mp.sx) ? Math.abs(mp.sx) : 0,
      Number.isFinite(mp.sy) ? Math.abs(mp.sy) : 0,
      Number.isFinite(mp.sz) ? Math.abs(mp.sz) : 0,
    ) * 0.5;
    let facesA: PartFace[] | null = null;
    for (const sp of staticParts) {
      if (movingIds.has(sp.id)) continue;
      const pairKey = mp.id < sp.id ? `${mp.id}:${sp.id}` : `${sp.id}:${mp.id}`;
      if (seenPairs.has(pairKey)) continue;

      const sx = Number.isFinite(sp.x) ? sp.x : 0;
      const sy = Number.isFinite(sp.y) ? sp.y : 0;
      const sz = Number.isFinite(sp.z) ? sp.z : 0;
      const sr = Math.hypot(
        Number.isFinite(sp.sx) ? Math.abs(sp.sx) : 0,
        Number.isFinite(sp.sy) ? Math.abs(sp.sy) : 0,
        Number.isFinite(sp.sz) ? Math.abs(sp.sz) : 0,
      ) * 0.5;
      const dx = sx - mx;
      const dy = sy - my;
      const dz = sz - mz;
      const maxReach = mr + sr + distTol;
      if (dx * dx + dy * dy + dz * dz > maxReach * maxReach) continue;

      if (!facesA) facesA = getPartFaces(mp);
      const facesB = getPartFaces(sp);
      let bestContact: JoinSurfaceContact | null = null;

      for (const fa of facesA) {
        for (const fb of facesB) {
          if (dot3(fa.normal, fb.normal) > -normalDot) continue;
          const planeDist = Math.abs(dot3(sub3(fb.center, fa.center), fa.normal));
          if (planeDist > distTol) continue;

          const { area, centroid2D } = computeFaceOverlap2D(fa, fb);
          if (area < minArea) continue;
          if (!bestContact || area > bestContact.overlapArea) {
            const contactPoint = add3(
              fa.center,
              add3(scale3(fa.uAxis, centroid2D.x), scale3(fa.vAxis, centroid2D.y)),
            );
            bestContact = {
              part0Id: mp.id,
              part1Id: sp.id,
              contactPoint,
              normal: fa.normal,
              overlapArea: area,
            };
          }
        }
      }

      if (bestContact) {
        seenPairs.add(pairKey);
        contacts.push(bestContact);
      }
    }
  }

  return contacts;
}

/**
 * Converts Join Surface contacts into Roblox `WeldConstraint` descriptors
 * ready to insert into the scene or render with `buildConstraintAdornments`.
 */
export function buildJoinSurfaceWelds(
  contacts: readonly JoinSurfaceContact[],
  idPrefix = 'join_weld',
): ConstraintDescriptor[] {
  const color = CONSTRAINT_METADATA.WeldConstraint.color;
  return contacts.map((c, idx) => ({
    id: `${idPrefix}_${c.part0Id}_${c.part1Id}_${idx + 1}`,
    name: 'WeldConstraint',
    className: 'WeldConstraint',
    attachment0Id: null,
    attachment1Id: null,
    part0Id: c.part0Id,
    part1Id: c.part1Id,
    worldStart: { ...c.contactPoint },
    worldEnd: { ...c.contactPoint },
    restLength: 0,
    enabled: true,
    color,
    properties: {
      JoinSurfaceArea: c.overlapArea,
    },
  }));
}

// ---------------------------------------------------------------------------
// 2e. Surface Placement (Free-Drag onto Sloped/Rotated Surfaces) & Smart Snap
// ---------------------------------------------------------------------------

export interface SurfacePlacementOptions {
  /** Align selection +Y axis to the target surface normal via shortest-arc rotation (default false). */
  alignToSurface?: boolean;
  /** Optional grid snap step along the surface tangent plane (0 or omitted = no grid snap). */
  snapStep?: number;
  /** Optional active part ID for Local-space pivot calculation. */
  activePartId?: number | null;
}

export interface SurfacePlacementResult {
  surfaceNormal: DraggerVec3;
  placementPoint: DraggerVec3;
  supportOffset: number;
  parts: TransformPartUpdate[];
}

/**
 * Computes exact flush placement of 1 or more (possibly rotated) parts onto a surface
 * defined by `(hitPoint, hitNormal)` - matching Roblox Studio 0.751 free-drag & Toolbox
 * surface drop behavior with zero interpenetration and zero floating gap.
 */
export function computeSurfacePlacement(
  parts: readonly DraggerPart[],
  hitPoint: DraggerVec3,
  hitNormal: DraggerVec3,
  options?: SurfacePlacementOptions,
): SurfacePlacementResult | null {
  if (parts.length === 0) return null;
  const normal = normalize3(hitNormal, vec3(0, 1, 0));
  const bounds = computeSelectionBoundingBox(parts, {
    useLocalSpace: false,
    activePartId: options?.activePartId,
  });
  if (!bounds) return null;

  let snappedHit = { ...hitPoint };
  const snapStep = options?.snapStep ?? 0;
  if (snapStep > 0) {
    const basis = buildOrthonormalBasis(normal);
    const u = snapScalarValue(dot3(hitPoint, basis.secondaryAxis), snapStep);
    const v = snapScalarValue(dot3(hitPoint, basis.tertiaryAxis), snapStep);
    const n = dot3(hitPoint, normal);
    snappedHit = add3(
      scale3(normal, n),
      add3(scale3(basis.secondaryAxis, u), scale3(basis.tertiaryAxis, v)),
    );
  }

  const alignRot: DraggerMat3 = options?.alignToSurface
    ? quatToMat3(quatFromTo(vec3(0, 1, 0), normal))
    : MAT3_IDENTITY;

  const pivot = bounds.center;

  // Apply alignment rotation around selection center first, then measure exact min projection onto `normal`
  const rotatedParts: Array<{ part: DraggerPart; pos: DraggerVec3; rot: DraggerMat3 }> = parts.map((p) => {
    const cf = cframeFromPart(p);
    const rot = mat3Orthonormalize(mat3Mul(alignRot, cf.rotation));
    const arm = sub3(cf.position, pivot);
    const pos = add3(snappedHit, mat3MulVec(alignRot, arm));
    return { part: p, pos, rot };
  });

  let minProj = Infinity;
  for (const rp of rotatedParts) {
    const m = rp.rot;
    const obb: PartObb = {
      center: rp.pos,
      axes: [
        vec3(m[0], m[3], m[6]),
        vec3(m[1], m[4], m[7]),
        vec3(m[2], m[5], m[8]),
      ],
      half: [
        Math.abs(rp.part.sx) * 0.5,
        Math.abs(rp.part.sy) * 0.5,
        Math.abs(rp.part.sz) * 0.5,
      ],
    };
    const centerProj = dot3(sub3(obb.center, snappedHit), normal);
    const half = projectObbHalfExtent(obb, normal);
    const bottom = centerProj - half;
    if (bottom < minProj) minProj = bottom;
  }

  const supportOffset = Number.isFinite(minProj) ? -minProj : 0;
  const lift = scale3(normal, supportOffset);

  const updates: TransformPartUpdate[] = rotatedParts.map((rp) => {
    const position = add3(rp.pos, lift);
    return {
      id: rp.part.id,
      position,
      rotation: rp.rot,
      euler: mat3ToEulerXYZ(rp.rot),
      size: vec3(rp.part.sx, rp.part.sy, rp.part.sz),
    };
  });

  return {
    surfaceNormal: normal,
    placementPoint: snappedHit,
    supportOffset,
    parts: updates,
  };
}

export interface SmartSnapResult {
  snapped: boolean;
  delta: DraggerVec3;
  sourcePoint: DraggerVec3 | null;
  targetPoint: DraggerVec3 | null;
  targetPartId: number | null;
  targetKind: PivotSnapKind | null;
  distance: number;
}

/**
 * Studio 0.751 Smart Snap-to-Part: finds the closest vertex/edge/face/center snap
 * between `movingParts`'s corners/center and nearby `obstacles`'s 27 snap targets
 * within `snapRadius`.
 */
export function computeSmartSnapDelta(
  movingParts: readonly DraggerPart[],
  obstacles: readonly DraggerPart[],
  snapRadius = 0.35,
): SmartSnapResult {
  if (movingParts.length === 0 || obstacles.length === 0 || !Number.isFinite(snapRadius) || snapRadius <= 0) {
    return {
      snapped: false,
      delta: vec3(0, 0, 0),
      sourcePoint: null,
      targetPoint: null,
      targetPartId: null,
      targetKind: null,
      distance: Infinity,
    };
  }

  const movingIds = new Set(movingParts.map((p) => p.id));
  const srcPoints: DraggerVec3[] = [];
  const srcBounds = computeCombinedBounds(movingParts);
  const srcRadius = Math.hypot(
    srcBounds.max.x - srcBounds.min.x,
    srcBounds.max.y - srcBounds.min.y,
    srcBounds.max.z - srcBounds.min.z,
  ) * 0.5;
  for (const mp of movingParts) {
    if (Number.isFinite(mp.x) && Number.isFinite(mp.y) && Number.isFinite(mp.z)) {
      srcPoints.push(vec3(mp.x, mp.y, mp.z));
    }
    for (const c of getPartWorldCorners(mp)) srcPoints.push(c);
  }

  let bestDist = snapRadius;
  let bestDelta = vec3(0, 0, 0);
  let bestSrc: DraggerVec3 | null = null;
  let bestTarget: PivotSnapPoint | null = null;
  let bestPartId: number | null = null;

  for (const obs of obstacles) {
    if (movingIds.has(obs.id)) continue;
    const ox = Number.isFinite(obs.x) ? obs.x : 0;
    const oy = Number.isFinite(obs.y) ? obs.y : 0;
    const oz = Number.isFinite(obs.z) ? obs.z : 0;
    const osx = Number.isFinite(obs.sx) ? Math.abs(obs.sx) : 0;
    const osy = Number.isFinite(obs.sy) ? Math.abs(obs.sy) : 0;
    const osz = Number.isFinite(obs.sz) ? Math.abs(obs.sz) : 0;
    const obsRadius = Math.hypot(osx, osy, osz) * 0.5;
    if (Math.hypot(ox - srcBounds.center.x, oy - srcBounds.center.y, oz - srcBounds.center.z)
        > srcRadius + obsRadius + bestDist) {
      continue;
    }
    const obsTargets = computePartPivotSnapPoints(obs);
    for (const sp of srcPoints) {
      for (const tp of obsTargets) {
        const d = dist3(sp, tp.worldPosition);
        if (d <= bestDist) {
          bestDist = d;
          bestDelta = sub3(tp.worldPosition, sp);
          bestSrc = sp;
          bestTarget = tp;
          bestPartId = obs.id;
        }
      }
    }
  }

  if (!bestTarget || !bestSrc) {
    return {
      snapped: false,
      delta: vec3(0, 0, 0),
      sourcePoint: null,
      targetPoint: null,
      targetPartId: null,
      targetKind: null,
      distance: Infinity,
    };
  }

  return {
    snapped: true,
    delta: bestDelta,
    sourcePoint: { ...bestSrc },
    targetPoint: { ...bestTarget.worldPosition },
    targetPartId: bestPartId,
    targetKind: bestTarget.kind,
    distance: bestDist,
  };
}

// ---------------------------------------------------------------------------
// 3. AlignToolEngine (Interactive Alignment Deltas + Preview Plane)
// ---------------------------------------------------------------------------

export type AlignMode = 'Min' | 'Center' | 'Max';
export type AlignReference = 'Selection' | 'Active';
export type AlignSpaceMode = 'World' | 'Local';
export type DistributeMode = 'Center' | 'Gap';

export interface PartWorldBounds {
  min: DraggerVec3;
  max: DraggerVec3;
  center: DraggerVec3;
}

export interface AlignOptions {
  reference?: AlignReference;
  activePartId?: number | null;
  padding?: number;
  /** World (default) or Local space relative to active/primary part orientation. */
  space?: AlignSpaceMode;
}

export interface AlignPartDelta {
  id: number;
  delta: DraggerVec3;
  newPosition: DraggerVec3;
}

export interface AlignResult {
  axis: DraggerAxis;
  mode: AlignMode;
  targetValue: number;
  deltas: AlignPartDelta[];
  bounds: PartWorldBounds;
}

export interface DistributeResult {
  axis: DraggerAxis;
  mode: DistributeMode;
  space: AlignSpaceMode;
  deltas: AlignPartDelta[];
}

export interface AlignPreviewPlane {
  axis: DraggerAxis;
  mode: AlignMode;
  coord: number;
  center: DraggerVec3;
  normal: DraggerVec3;
  halfExtents: readonly [number, number];
  corners: readonly [DraggerVec3, DraggerVec3, DraggerVec3, DraggerVec3];
  color: readonly [number, number, number];
}

function getAxisCoord(v: DraggerVec3, axis: DraggerAxis): number {
  if (axis === 'X') return v.x;
  if (axis === 'Y') return v.y;
  return v.z;
}

function withAxisDelta(axis: DraggerAxis, amount: number): DraggerVec3 {
  if (axis === 'X') return vec3(amount, 0, 0);
  if (axis === 'Y') return vec3(0, amount, 0);
  return vec3(0, 0, amount);
}

/** Computes exact world-axis AABB around a possibly rotated part. */
export function computePartWorldBounds(part: DraggerPart): PartWorldBounds {
  const px = Number.isFinite(part.x) ? part.x : 0;
  const py = Number.isFinite(part.y) ? part.y : 0;
  const pz = Number.isFinite(part.z) ? part.z : 0;
  const hx = Number.isFinite(part.sx) ? Math.abs(part.sx) * 0.5 : 0;
  const hy = Number.isFinite(part.sy) ? Math.abs(part.sy) * 0.5 : 0;
  const hz = Number.isFinite(part.sz) ? Math.abs(part.sz) * 0.5 : 0;
  const m = mat3FromEulerXYZ(
    Number.isFinite(part.rx ?? 0) ? (part.rx ?? 0) : 0,
    Number.isFinite(part.ry ?? 0) ? (part.ry ?? 0) : 0,
    Number.isFinite(part.rz ?? 0) ? (part.rz ?? 0) : 0,
  );

  const ex = Math.abs(m[0]) * hx + Math.abs(m[1]) * hy + Math.abs(m[2]) * hz;
  const ey = Math.abs(m[3]) * hx + Math.abs(m[4]) * hy + Math.abs(m[5]) * hz;
  const ez = Math.abs(m[6]) * hx + Math.abs(m[7]) * hy + Math.abs(m[8]) * hz;

  return {
    min: vec3(px - ex, py - ey, pz - ez),
    max: vec3(px + ex, py + ey, pz + ez),
    center: vec3(px, py, pz),
  };
}

export function computeCombinedBounds(parts: readonly DraggerPart[]): PartWorldBounds {
  if (parts.length === 0) {
    return { min: vec3(0, 0, 0), max: vec3(0, 0, 0), center: vec3(0, 0, 0) };
  }
  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;

  for (const p of parts) {
    const b = computePartWorldBounds(p);
    if (b.min.x < minX) minX = b.min.x;
    if (b.min.y < minY) minY = b.min.y;
    if (b.min.z < minZ) minZ = b.min.z;
    if (b.max.x > maxX) maxX = b.max.x;
    if (b.max.y > maxY) maxY = b.max.y;
    if (b.max.z > maxZ) maxZ = b.max.z;
  }

  return {
    min: vec3(minX, minY, minZ),
    max: vec3(maxX, maxY, maxZ),
    center: vec3((minX + maxX) * 0.5, (minY + maxY) * 0.5, (minZ + maxZ) * 0.5),
  };
}

export interface SelectionBoundingBox {
  /** World-space CFrame at the center of the bounding box (identity rotation in World space, basis rotation in Local space). */
  cframe: DraggerCFrame;
  /** Extents along the box's local X, Y, Z axes. */
  size: DraggerVec3;
  /** Min corner in the box's basis frame (relative to basis origin). */
  localMin: DraggerVec3;
  /** Max corner in the box's basis frame (relative to basis origin). */
  localMax: DraggerVec3;
  /** World-space center of the bounding box. */
  center: DraggerVec3;
  /** World-space pivot used for transforms (active part pivot if single/active, else bounding box center). */
  pivot: DraggerCFrame;
  /** 8 world-space corner vertices of the bounding box. */
  corners: DraggerVec3[];
  useLocalSpace: boolean;
}

export interface SelectionBoundsOptions {
  useLocalSpace?: boolean;
  /** Active/Primary part ID whose orientation defines the local-space frame (defaults to last selected part, matching Studio). */
  activePartId?: number | null;
  /** Explicit override basis rotation when useLocalSpace is true. */
  basisRotation?: DraggerMat3;
}

/**
 * Computes the Roblox Studio 0.751 selection bounding box for 1 or more parts.
 * - World space (`useLocalSpace = false`): world-axis AABB around all selected parts' OBB corners.
 * - Local space (`useLocalSpace = true`): tight OBB aligned to the primary/active part's pivot orientation.
 */
export function computeSelectionBoundingBox(
  parts: readonly DraggerPart[],
  options?: SelectionBoundsOptions,
): SelectionBoundingBox | null {
  if (parts.length === 0) return null;

  const useLocalSpace = Boolean(options?.useLocalSpace);
  const activePart = (options?.activePartId != null
    ? parts.find((p) => p.id === options.activePartId)
    : undefined) ?? parts[parts.length - 1];

  const basisRot: DraggerMat3 = useLocalSpace
    ? mat3Orthonormalize(options?.basisRotation ?? getPartWorldPivot(activePart).rotation)
    : MAT3_IDENTITY;

  const basisOrigin = vec3(
    Number.isFinite(activePart.x) ? activePart.x : 0,
    Number.isFinite(activePart.y) ? activePart.y : 0,
    Number.isFinite(activePart.z) ? activePart.z : 0,
  );
  const basisCf: DraggerCFrame = { position: basisOrigin, rotation: basisRot };

  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;

  // Analytical OBB projection onto basis axes: exact tight bounds with zero per-corner allocations.
  const b0x = basisRot[0], b0y = basisRot[3], b0z = basisRot[6];
  const b1x = basisRot[1], b1y = basisRot[4], b1z = basisRot[7];
  const b2x = basisRot[2], b2y = basisRot[5], b2z = basisRot[8];

  for (const part of parts) {
    const px = Number.isFinite(part.x) ? part.x : 0;
    const py = Number.isFinite(part.y) ? part.y : 0;
    const pz = Number.isFinite(part.z) ? part.z : 0;
    const hx = Number.isFinite(part.sx) ? Math.abs(part.sx) * 0.5 : 0;
    const hy = Number.isFinite(part.sy) ? Math.abs(part.sy) * 0.5 : 0;
    const hz = Number.isFinite(part.sz) ? Math.abs(part.sz) * 0.5 : 0;
    const dx = px - basisOrigin.x;
    const dy = py - basisOrigin.y;
    const dz = pz - basisOrigin.z;
    const cx = b0x * dx + b0y * dy + b0z * dz;
    const cy = b1x * dx + b1y * dy + b1z * dz;
    const cz = b2x * dx + b2y * dy + b2z * dz;

    const m = mat3FromEulerXYZ(
      Number.isFinite(part.rx ?? 0) ? (part.rx ?? 0) : 0,
      Number.isFinite(part.ry ?? 0) ? (part.ry ?? 0) : 0,
      Number.isFinite(part.rz ?? 0) ? (part.rz ?? 0) : 0,
    );
    const ex = Math.abs(b0x * m[0] + b0y * m[3] + b0z * m[6]) * hx
      + Math.abs(b0x * m[1] + b0y * m[4] + b0z * m[7]) * hy
      + Math.abs(b0x * m[2] + b0y * m[5] + b0z * m[8]) * hz;
    const ey = Math.abs(b1x * m[0] + b1y * m[3] + b1z * m[6]) * hx
      + Math.abs(b1x * m[1] + b1y * m[4] + b1z * m[7]) * hy
      + Math.abs(b1x * m[2] + b1y * m[5] + b1z * m[8]) * hz;
    const ez = Math.abs(b2x * m[0] + b2y * m[3] + b2z * m[6]) * hx
      + Math.abs(b2x * m[1] + b2y * m[4] + b2z * m[7]) * hy
      + Math.abs(b2x * m[2] + b2y * m[5] + b2z * m[8]) * hz;

    if (cx - ex < minX) minX = cx - ex;
    if (cy - ey < minY) minY = cy - ey;
    if (cz - ez < minZ) minZ = cz - ez;
    if (cx + ex > maxX) maxX = cx + ex;
    if (cy + ey > maxY) maxY = cy + ey;
    if (cz + ez > maxZ) maxZ = cz + ez;
  }

  if (!Number.isFinite(minX)) {
    minX = 0; maxX = 0;
    minY = 0; maxY = 0;
    minZ = 0; maxZ = 0;
  }

  const localMin = vec3(minX, minY, minZ);
  const localMax = vec3(maxX, maxY, maxZ);
  const localCenter = vec3((minX + maxX) * 0.5, (minY + maxY) * 0.5, (minZ + maxZ) * 0.5);
  const size = vec3(maxX - minX, maxY - minY, maxZ - minZ);
  const worldCenter = cframePointToWorld(basisCf, localCenter);
  const boxCf: DraggerCFrame = { position: worldCenter, rotation: basisRot };

  const hx = size.x * 0.5;
  const hy = size.y * 0.5;
  const hz = size.z * 0.5;
  const corners: DraggerVec3[] = [];
  for (const sx of [-hx, hx]) {
    for (const sy of [-hy, hy]) {
      for (const sz of [-hz, hz]) {
        corners.push(cframePointToWorld(boxCf, vec3(sx, sy, sz)));
      }
    }
  }

  const pivot: DraggerCFrame = parts.length === 1
    ? getPartWorldPivot(parts[0])
    : { position: worldCenter, rotation: basisRot };

  return {
    cframe: boxCf,
    size,
    localMin,
    localMax,
    center: worldCenter,
    pivot,
    corners,
    useLocalSpace,
  };
}

function pickModeCoord(b: PartWorldBounds, axis: DraggerAxis, mode: AlignMode): number {
  if (mode === 'Min') return getAxisCoord(b.min, axis);
  if (mode === 'Max') return getAxisCoord(b.max, axis);
  return getAxisCoord(b.center, axis);
}

function projectPartIntervalOnAxis(
  part: DraggerPart,
  origin: DraggerVec3,
  unitAxis: DraggerVec3,
): { min: number; max: number; center: number } {
  const obb = buildPartObb(part);
  const centerProj = dot3(sub3(obb.center, origin), unitAxis);
  const half = projectObbHalfExtent(obb, unitAxis);
  return { min: centerProj - half, max: centerProj + half, center: centerProj };
}

function resolveAlignBasis(
  parts: readonly DraggerPart[],
  options?: AlignOptions,
): { origin: DraggerVec3; rotation: DraggerMat3; activePart: DraggerPart; space: AlignSpaceMode } {
  const activePart = (options?.activePartId != null
    ? parts.find((p) => p.id === options.activePartId)
    : undefined) ?? parts[parts.length - 1];
  const space: AlignSpaceMode = options?.space === 'Local' ? 'Local' : 'World';
  if (space === 'Local') {
    const pivot = getPartWorldPivot(activePart);
    return { origin: pivot.position, rotation: mat3Orthonormalize(pivot.rotation), activePart, space };
  }
  return { origin: vec3(0, 0, 0), rotation: MAT3_IDENTITY, activePart, space };
}

function pickIntervalCoord(iv: { min: number; max: number; center: number }, mode: AlignMode): number {
  if (mode === 'Min') return iv.min;
  if (mode === 'Max') return iv.max;
  return iv.center;
}

export function computeAlignmentDeltas(
  parts: readonly DraggerPart[],
  axis: DraggerAxis,
  mode: AlignMode,
  options?: AlignOptions,
): AlignResult {
  if (parts.length === 0) {
    const empty = { min: vec3(0, 0, 0), max: vec3(0, 0, 0), center: vec3(0, 0, 0) };
    return { axis, mode, targetValue: 0, deltas: [], bounds: empty };
  }

  const selectionBounds = computeCombinedBounds(parts);
  if (options?.space !== 'Local') {
    let refBounds = selectionBounds;
    if (options?.reference === 'Active' && options.activePartId != null) {
      const activePart = parts.find((p) => p.id === options.activePartId);
      if (activePart) refBounds = computePartWorldBounds(activePart);
    }

    const targetValue = pickModeCoord(refBounds, axis, mode);
    const deltas: AlignPartDelta[] = parts.map((p) => {
      const pb = computePartWorldBounds(p);
      const current = pickModeCoord(pb, axis, mode);
      const shift = targetValue - current;
      const delta = withAxisDelta(axis, shift);
      return {
        id: p.id,
        delta,
        newPosition: add3(vec3(p.x, p.y, p.z), delta),
      };
    });

    return { axis, mode, targetValue, deltas, bounds: selectionBounds };
  }

  // Local-space alignment along active/primary part's rotated axis
  const basis = resolveAlignBasis(parts, options);
  const axisDir = normalize3(mat3MulVec(basis.rotation, axisVector(axis)), axisVector(axis));
  const intervals = parts.map((p) => projectPartIntervalOnAxis(p, basis.origin, axisDir));

  let refInterval: { min: number; max: number; center: number };
  if (options?.reference === 'Active') {
    refInterval = projectPartIntervalOnAxis(basis.activePart, basis.origin, axisDir);
  } else {
    let lo = Infinity;
    let hi = -Infinity;
    for (const iv of intervals) {
      if (iv.min < lo) lo = iv.min;
      if (iv.max > hi) hi = iv.max;
    }
    refInterval = { min: lo, max: hi, center: (lo + hi) * 0.5 };
  }

  const targetValue = pickIntervalCoord(refInterval, mode);
  const deltas: AlignPartDelta[] = parts.map((p, i) => {
    const shift = targetValue - pickIntervalCoord(intervals[i], mode);
    const delta = scale3(axisDir, shift);
    return {
      id: p.id,
      delta,
      newPosition: add3(vec3(p.x, p.y, p.z), delta),
    };
  });

  return { axis, mode, targetValue, deltas, bounds: selectionBounds };
}

/**
 * Aligns selected parts across multiple axes simultaneously (e.g. X + Z) and
 * returns the summed per-part deltas.
 */
export function computeMultiAxisAlignment(
  parts: readonly DraggerPart[],
  axes: readonly DraggerAxis[],
  mode: AlignMode,
  options?: AlignOptions,
): { deltas: AlignPartDelta[]; perAxis: AlignResult[] } {
  const uniqueAxes = Array.from(new Set(axes));
  const perAxis = uniqueAxes.map((ax) => computeAlignmentDeltas(parts, ax, mode, options));
  const deltas: AlignPartDelta[] = parts.map((p, idx) => {
    let total = vec3(0, 0, 0);
    for (const r of perAxis) {
      total = add3(total, r.deltas[idx].delta);
    }
    return {
      id: p.id,
      delta: total,
      newPosition: add3(vec3(p.x, p.y, p.z), total),
    };
  });
  return { deltas, perAxis };
}

/**
 * Distributes 3+ selected parts evenly along `axis` (World or Local space):
 * - `'Center'`: equal center-to-center spacing between first and last part.
 * - `'Gap'`: equal edge-to-edge gap between adjacent parts' projected extents.
 */
export function computeDistributionDeltas(
  parts: readonly DraggerPart[],
  axis: DraggerAxis,
  mode: DistributeMode = 'Gap',
  options?: AlignOptions,
): DistributeResult {
  const space: AlignSpaceMode = options?.space === 'Local' ? 'Local' : 'World';
  if (parts.length <= 2) {
    return {
      axis,
      mode,
      space,
      deltas: parts.map((p) => ({
        id: p.id,
        delta: vec3(0, 0, 0),
        newPosition: vec3(p.x, p.y, p.z),
      })),
    };
  }

  const basis = resolveAlignBasis(parts, options);
  const axisDir = normalize3(mat3MulVec(basis.rotation, axisVector(axis)), axisVector(axis));

  const entries = parts.map((part, index) => {
    const iv = projectPartIntervalOnAxis(part, basis.origin, axisDir);
    return { part, index, iv, extent: iv.max - iv.min };
  });
  entries.sort((a, b) => a.iv.center - b.iv.center);

  const shifts = new Array<number>(parts.length).fill(0);
  const first = entries[0];
  const last = entries[entries.length - 1];

  if (mode === 'Center') {
    const span = last.iv.center - first.iv.center;
    const step = span / (entries.length - 1);
    for (let i = 1; i < entries.length - 1; i++) {
      const targetCenter = first.iv.center + step * i;
      shifts[entries[i].index] = targetCenter - entries[i].iv.center;
    }
  } else {
    const totalSpan = last.iv.max - first.iv.min;
    let sumExtents = 0;
    for (const e of entries) sumExtents += e.extent;
    const gap = (totalSpan - sumExtents) / (entries.length - 1);
    let cursor = first.iv.max + gap;
    for (let i = 1; i < entries.length - 1; i++) {
      const targetMin = cursor;
      shifts[entries[i].index] = targetMin - entries[i].iv.min;
      cursor = targetMin + entries[i].extent + gap;
    }
  }

  const deltas: AlignPartDelta[] = parts.map((p, idx) => {
    const delta = scale3(axisDir, shifts[idx]);
    return {
      id: p.id,
      delta,
      newPosition: add3(vec3(p.x, p.y, p.z), delta),
    };
  });

  return { axis, mode, space, deltas };
}

export function buildAlignPreviewPlane(
  parts: readonly DraggerPart[],
  axis: DraggerAxis,
  mode: AlignMode,
  options?: AlignOptions,
): AlignPreviewPlane | null {
  if (parts.length === 0) return null;
  const rawPad = options?.padding ?? 1.5;
  const padding = Number.isFinite(rawPad) ? Math.max(0, rawPad) : 1.5;
  const result = computeAlignmentDeltas(parts, axis, mode, options);
  const coord = result.targetValue;

  const color: readonly [number, number, number] = axis === 'X'
    ? [0.95, 0.28, 0.28]
    : axis === 'Y'
      ? [0.28, 0.88, 0.36]
      : [0.28, 0.56, 0.98];

  if (options?.space === 'Local') {
    const basis = resolveAlignBasis(parts, options);
    const obox = computeSelectionBoundingBox(parts, {
      useLocalSpace: true,
      activePartId: options.activePartId,
    });
    if (!obox) return null;
    const normal = normalize3(mat3MulVec(basis.rotation, axisVector(axis)), axisVector(axis));
    const uAxisName: DraggerAxis = axis === 'X' ? 'Y' : 'X';
    const vAxisName: DraggerAxis = axis === 'Z' ? 'Y' : 'Z';
    const uAxis = normalize3(mat3MulVec(basis.rotation, axisVector(uAxisName)), axisVector(uAxisName));
    const vAxis = normalize3(mat3MulVec(basis.rotation, axisVector(vAxisName)), axisVector(vAxisName));
    const hu = (uAxisName === 'X' ? obox.size.x : uAxisName === 'Y' ? obox.size.y : obox.size.z) * 0.5 + padding;
    const hv = (vAxisName === 'X' ? obox.size.x : vAxisName === 'Y' ? obox.size.y : obox.size.z) * 0.5 + padding;
    const relCenter = sub3(obox.center, basis.origin);
    const curOnNormal = dot3(relCenter, normal);
    const center = add3(obox.center, scale3(normal, coord - curOnNormal));
    return {
      axis,
      mode,
      coord,
      center,
      normal,
      halfExtents: [hu, hv],
      corners: [
        add3(center, add3(scale3(uAxis, -hu), scale3(vAxis, -hv))),
        add3(center, add3(scale3(uAxis, hu), scale3(vAxis, -hv))),
        add3(center, add3(scale3(uAxis, hu), scale3(vAxis, hv))),
        add3(center, add3(scale3(uAxis, -hu), scale3(vAxis, hv))),
      ],
      color,
    };
  }

  const b = result.bounds;

  if (axis === 'X') {
    const cy = b.center.y;
    const cz = b.center.z;
    const hy = (b.max.y - b.min.y) * 0.5 + padding;
    const hz = (b.max.z - b.min.z) * 0.5 + padding;
    return {
      axis,
      mode,
      coord,
      center: vec3(coord, cy, cz),
      normal: vec3(1, 0, 0),
      halfExtents: [hy, hz],
      corners: [
        vec3(coord, cy - hy, cz - hz),
        vec3(coord, cy + hy, cz - hz),
        vec3(coord, cy + hy, cz + hz),
        vec3(coord, cy - hy, cz + hz),
      ],
      color,
    };
  }

  if (axis === 'Y') {
    const cx = b.center.x;
    const cz = b.center.z;
    const hx = (b.max.x - b.min.x) * 0.5 + padding;
    const hz = (b.max.z - b.min.z) * 0.5 + padding;
    return {
      axis,
      mode,
      coord,
      center: vec3(cx, coord, cz),
      normal: vec3(0, 1, 0),
      halfExtents: [hx, hz],
      corners: [
        vec3(cx - hx, coord, cz - hz),
        vec3(cx + hx, coord, cz - hz),
        vec3(cx + hx, coord, cz + hz),
        vec3(cx - hx, coord, cz + hz),
      ],
      color,
    };
  }

  const cx = b.center.x;
  const cy = b.center.y;
  const hx = (b.max.x - b.min.x) * 0.5 + padding;
  const hy = (b.max.y - b.min.y) * 0.5 + padding;
  return {
    axis,
    mode,
    coord,
    center: vec3(cx, cy, coord),
    normal: vec3(0, 0, 1),
    halfExtents: [hx, hy],
    corners: [
      vec3(cx - hx, cy - hy, coord),
      vec3(cx + hx, cy - hy, coord),
      vec3(cx + hx, cy + hy, coord),
      vec3(cx - hx, cy + hy, coord),
    ],
    color,
  };
}

export const AlignToolEngine = {
  computePartWorldBounds,
  computeAlignmentDeltas,
  computeMultiAxisAlignment,
  computeDistributionDeltas,
  buildAlignPreviewPlane,
};

// ---------------------------------------------------------------------------
// 3b. StudioDraggerSession (Unified Studio 0.751 Dragger QoL Orchestrator)
// ---------------------------------------------------------------------------

export type StudioDraggerTool = 'Select' | 'Move' | 'Scale' | 'Rotate' | 'Transform';

/** Canonical Roblox Studio 0.751 Move grid snap increments (studs). */
export const STUDIO_MOVE_SNAP_PRESETS: readonly number[] = Object.freeze([
  0.01, 0.05, 0.1, 0.2, 0.25, 0.5, 1, 2, 4, 8, 16,
]);

/** Canonical Roblox Studio 0.751 Rotate snap increments (degrees). */
export const STUDIO_ROTATE_SNAP_PRESETS: readonly number[] = Object.freeze([
  1, 5, 15, 30, 45, 90,
]);

function cyclePreset(presets: readonly number[], current: number, direction: 1 | -1): number {
  if (presets.length === 0) return current;
  if (direction > 0) {
    for (const p of presets) {
      if (p > current + 1e-6) return p;
    }
    return presets[presets.length - 1];
  }
  for (let i = presets.length - 1; i >= 0; i--) {
    if (presets[i] < current - 1e-6) return presets[i];
  }
  return presets[0];
}

/** Steps up (+1) or down (-1) through canonical Studio 0.751 Move snap presets. */
export function cycleMoveSnapStep(currentStep: number, direction: 1 | -1): number {
  return cyclePreset(STUDIO_MOVE_SNAP_PRESETS, currentStep, direction);
}

/** Steps up (+1) or down (-1) through canonical Studio 0.751 Rotate snap presets (degrees). */
export function cycleRotateSnapStep(currentStepDeg: number, direction: 1 | -1): number {
  return cyclePreset(STUDIO_ROTATE_SNAP_PRESETS, currentStepDeg, direction);
}

/**
 * Computes Roblox Studio 0.751 `Ctrl+D` Duplicate placement for `parts`:
 * - When `collisionsEnabled` is false: duplicates in place (zero offset).
 * - When `collisionsEnabled` is true: stacks vertically (+Y) above the selection's
 *   world bounding height until collision-free against `obstacles` (including originals).
 */
export function computeDuplicatePlacement(
  parts: readonly DraggerPart[],
  obstacles: readonly DraggerPart[],
  options?: { collisionsEnabled?: boolean; maxStackSteps?: number; respectCanCollide?: boolean },
): { offset: DraggerVec3; stackSteps: number; parts: DraggerPart[] } {
  if (parts.length === 0) {
    return { offset: vec3(0, 0, 0), stackSteps: 0, parts: [] };
  }
  const collisionsEnabled = options?.collisionsEnabled ?? true;
  if (!collisionsEnabled) {
    return { offset: vec3(0, 0, 0), stackSteps: 0, parts: parts.map((p) => ({ ...p })) };
  }

  const bounds = computeCombinedBounds(parts);
  const stepY = Math.max(0.01, bounds.max.y - bounds.min.y);
  const respectCanCollide = options?.respectCanCollide ?? true;
  const checkObstacles = obstacles.filter((o) => !respectCanCollide || o.canCollide !== false);
  const maxSteps = clamp(Math.round(options?.maxStackSteps ?? 32), 1, 128);

  for (let step = 1; step <= maxSteps; step++) {
    const offset = vec3(0, stepY * step, 0);
    const candidate = translatePartsBy(parts, offset);
    let anyHit = false;
    for (const cp of candidate) {
      for (const obs of checkObstacles) {
        if (testObbCollision(cp, obs, 1e-4).collided) {
          anyHit = true;
          break;
        }
      }
      if (anyHit) break;
    }
    if (!anyHit) {
      return { offset, stackSteps: step, parts: candidate };
    }
  }

  const fallbackOffset = vec3(0, stepY, 0);
  return { offset: fallbackOffset, stackSteps: 1, parts: translatePartsBy(parts, fallbackOffset) };
}

export interface StudioDraggerSessionOptions extends TransformDraggerOptions {
  tool?: StudioDraggerTool;
  draggerMode?: DraggerMode;
  collisionsEnabled?: boolean;
  joinSurfacesEnabled?: boolean;
}

export interface StudioDraggerShortcutResult {
  handled: boolean;
  action?: 'toggle_local_space' | 'quick_rotate' | 'quick_tilt' | 'select_tool' | 'duplicate' | 'cancel';
  tool?: StudioDraggerTool;
  useLocalSpace?: boolean;
  transform?: QuickTransformResult | null;
  duplicated?: { offset: DraggerVec3; stackSteps: number; parts: DraggerPart[] };
}

export interface StudioDragMoveOutput {
  mode: DraggerMode;
  appliedDelta: DraggerVec3;
  collided: boolean;
  parts: DraggerPart[];
  joinContacts: JoinSurfaceContact[];
  joinWelds: ConstraintDescriptor[];
}

export interface StudioDraggerSessionSnapshot {
  tool: StudioDraggerTool;
  draggerMode: DraggerMode;
  useLocalSpace: boolean;
  collisionsEnabled: boolean;
  joinSurfacesEnabled: boolean;
  editPivotActive: boolean;
  snapMoveEnabled: boolean;
  snapMoveStep: number;
  snapRotateEnabled: boolean;
  snapRotateStepDeg: number;
}

export type StudioRayDragUpdate =
  | { kind: 'pivot'; result: { pivotOffset: DraggerCFrame; worldPivot: DraggerCFrame; snappedTarget: PivotSnapPoint | null } }
  | { kind: 'translate'; result: TransformSelectionTranslateResult }
  | { kind: 'translate_plane'; result: TransformSelectionPlaneTranslateResult }
  | { kind: 'scale'; result: TransformSelectionScaleResult }
  | { kind: 'rotate'; result: TransformSelectionRotateResult };

/**
 * Unified Roblox Studio 0.751 Dragger QoL state machine combining:
 * - Active tool (Select / Move / Scale / Rotate / Transform)
 * - Geometric vs Physical dragger mode
 * - Collisions & Join Surfaces toggles
 * - Local vs World space (Ctrl+L)
 * - Edit Pivot / Reset Pivot
 * - Ctrl+R Rotate / Ctrl+T Tilt & Ctrl+1..4 tool hotkeys
 */
export class StudioDraggerSession {
  tool: StudioDraggerTool;
  draggerMode: DraggerMode;
  collisionsEnabled: boolean;
  joinSurfacesEnabled: boolean;
  readonly transform: TransformDraggerState;
  readonly editPivot: EditPivotController;
  readonly physical: PhysicalDraggerSolver;

  constructor(options?: StudioDraggerSessionOptions) {
    this.tool = options?.tool ?? 'Select';
    this.draggerMode = options?.draggerMode ?? 'Geometric';
    this.collisionsEnabled = options?.collisionsEnabled ?? true;
    this.joinSurfacesEnabled = options?.joinSurfacesEnabled ?? true;
    this.transform = new TransformDraggerState(options);
    this.editPivot = new EditPivotController();
    this.physical = new PhysicalDraggerSolver();
  }

  get useLocalSpace(): boolean {
    return this.transform.useLocalSpace;
  }

  setUseLocalSpace(value: boolean): void {
    this.transform.setUseLocalSpace(value);
  }

  toggleLocalSpace(): boolean {
    return this.transform.toggleLocalSpace();
  }

  toggleCollisions(): boolean {
    this.collisionsEnabled = !this.collisionsEnabled;
    return this.collisionsEnabled;
  }

  toggleJoinSurfaces(): boolean {
    this.joinSurfacesEnabled = !this.joinSurfacesEnabled;
    return this.joinSurfacesEnabled;
  }

  setDraggerMode(mode: DraggerMode): void {
    this.draggerMode = mode;
    this.physical.reset();
  }

  toggleDraggerMode(): DraggerMode {
    this.setDraggerMode(this.draggerMode === 'Geometric' ? 'Physical' : 'Geometric');
    return this.draggerMode;
  }

  /**
   * Returns the world-space gizmo CFrame (position & basis rotation) for `selectedParts`
   * respecting `useLocalSpace` and `editPivot` mode.
   */
  getGizmoCFrame(selectedParts: readonly DraggerPart[], activePartId?: number | null): DraggerCFrame | null {
    if (selectedParts.length === 0) return null;
    const box = computeSelectionBoundingBox(selectedParts, {
      useLocalSpace: this.transform.useLocalSpace,
      activePartId,
    });
    if (!box) return null;
    return {
      position: { ...box.pivot.position },
      rotation: this.transform.useLocalSpace ? box.pivot.rotation : MAT3_IDENTITY,
    };
  }

  /**
   * Starts the appropriate `EditPivotController` or `TransformDraggerState` drag
   * directly from a `hitTestTransformGizmo` hit.
   */
  beginDragFromGizmoHit(
    hit: GizmoHandleHit,
    selectedParts: readonly DraggerPart[],
    options?: { activePartId?: number | null },
  ): boolean {
    if (selectedParts.length === 0) return false;
    if (this.editPivot.isActive()) {
      const activePart = (options?.activePartId != null
        ? selectedParts.find((p) => p.id === options.activePartId)
        : undefined) ?? selectedParts[selectedParts.length - 1];
      const gizmoCf = this.getGizmoCFrame(selectedParts, options?.activePartId);
      this.editPivot.beginPivotDrag(activePart, hit, gizmoCf?.rotation ?? MAT3_IDENTITY);
      return true;
    }
    if (hit.kind === 'plane') {
      this.transform.beginTranslatePlaneSelection(selectedParts, hit.plane, hit.hitPoint, options?.activePartId);
      return true;
    }
    if (hit.kind === 'ring') {
      this.transform.beginRotateSelection(selectedParts, hit.axis, hit.angleRad, options?.activePartId);
      return true;
    }
    if (this.tool === 'Scale') {
      this.transform.beginScaleSelection(selectedParts, hit.axis, hit.sign, hit.hitPoint, options?.activePartId);
      return true;
    }
    this.transform.beginTranslateSelection(selectedParts, hit.axis, hit.hitPoint, options?.activePartId);
    return true;
  }

  /**
   * Unified 3D ray drag update dispatching automatically to the active Edit Pivot,
   * Translate, Planar Translate, Scale, or Rotate drag.
   */
  updateDragFromRay(
    rayOrigin: DraggerVec3,
    rayDir: DraggerVec3,
    modifiers?: DragModifierKeys,
  ): StudioRayDragUpdate | null {
    if (this.editPivot.isDragging()) {
      const result = this.editPivot.updatePivotFromRay(rayOrigin, rayDir, {
        snapMoveStep: this.transform.snapMoveEnabled ? this.transform.snapMoveStep : 0,
        snapRotateStepDeg: this.transform.snapRotateEnabled ? this.transform.snapRotateStepDeg : 0,
        modifiers,
      });
      return result ? { kind: 'pivot', result } : null;
    }
    const mode = this.transform.getMode();
    if (mode === 'translate') {
      const result = this.transform.updateTranslateFromRay(rayOrigin, rayDir, modifiers);
      return result ? { kind: 'translate', result } : null;
    }
    if (mode === 'translate_plane') {
      const result = this.transform.updateTranslatePlaneFromRay(rayOrigin, rayDir, modifiers);
      return result ? { kind: 'translate_plane', result } : null;
    }
    if (mode === 'scale') {
      const result = this.transform.updateScaleFromRay(rayOrigin, rayDir, modifiers);
      return result ? { kind: 'scale', result } : null;
    }
    if (mode === 'rotate') {
      const result = this.transform.updateRotateFromRay(rayOrigin, rayDir, modifiers);
      return result ? { kind: 'rotate', result } : null;
    }
    return null;
  }

  /** Ends any active geometry or Edit Pivot drag and resets physical dragger velocity. */
  endDrag(): void {
    this.transform.endDrag();
    this.editPivot.endPivotDrag();
    this.physical.reset();
  }

  /**
   * Studio 0.751 `Ctrl+R` with optional `supportPlane`: when `collisionsEnabled` is true,
   * lifts rotated parts flush above `supportPlane` so they never sink into floors/ramps.
   */
  quickRotateSelection(
    selectedParts: readonly DraggerPart[],
    options?: QuickRotateOptions & { supportPlane?: { point: DraggerVec3; normal: DraggerVec3 } },
  ): QuickTransformResult | null {
    const res = applyQuickRotate(selectedParts, {
      ...options,
      useLocalSpace: options?.useLocalSpace ?? this.transform.useLocalSpace,
    });
    if (!res || !this.collisionsEnabled || !options?.supportPlane) return res;
    const rotatedDraggerParts: DraggerPart[] = selectedParts.map((p, i) => ({
      ...p,
      x: res.parts[i].position.x,
      y: res.parts[i].position.y,
      z: res.parts[i].position.z,
      rx: res.parts[i].euler.x,
      ry: res.parts[i].euler.y,
      rz: res.parts[i].euler.z,
    }));
    const lifted = liftSelectionAbovePlane(
      rotatedDraggerParts,
      options.supportPlane.point,
      options.supportPlane.normal,
    );
    if (lifted.liftDistance <= 1e-6) return res;
    return {
      ...res,
      parts: res.parts.map((u, i) => ({
        ...u,
        position: vec3(lifted.parts[i].x, lifted.parts[i].y, lifted.parts[i].z),
      })),
    };
  }

  /**
   * Studio 0.751 `Ctrl+T` with optional `supportPlane`: when `collisionsEnabled` is true,
   * lifts tilted parts flush above `supportPlane` so they never sink into floors/ramps.
   */
  quickTiltSelection(
    selectedParts: readonly DraggerPart[],
    options?: QuickRotateOptions & { supportPlane?: { point: DraggerVec3; normal: DraggerVec3 } },
  ): QuickTransformResult | null {
    const res = applyQuickTilt(selectedParts, {
      ...options,
      useLocalSpace: options?.useLocalSpace ?? this.transform.useLocalSpace,
    });
    if (!res || !this.collisionsEnabled || !options?.supportPlane) return res;
    const tiltedDraggerParts: DraggerPart[] = selectedParts.map((p, i) => ({
      ...p,
      x: res.parts[i].position.x,
      y: res.parts[i].position.y,
      z: res.parts[i].position.z,
      rx: res.parts[i].euler.x,
      ry: res.parts[i].euler.y,
      rz: res.parts[i].euler.z,
    }));
    const lifted = liftSelectionAbovePlane(
      tiltedDraggerParts,
      options.supportPlane.point,
      options.supportPlane.normal,
    );
    if (lifted.liftDistance <= 1e-6) return res;
    return {
      ...res,
      parts: res.parts.map((u, i) => ({
        ...u,
        position: vec3(lifted.parts[i].x, lifted.parts[i].y, lifted.parts[i].z),
      })),
    };
  }

  /**
   * Handles Roblox Studio 0.751 dragger hotkeys:
   * - `Ctrl+L`: Toggle Local / World space
   * - `Ctrl+R` (or `Ctrl+Shift+R`): Quick Rotate +/-90 deg
   * - `Ctrl+T` (or `Ctrl+Shift+T`): Quick Tilt +/-90 deg
   * - `Ctrl+D`: Duplicate selected parts (with collision-aware vertical stacking)
   * - `Ctrl+1/2/3/4/5`: Select / Move / Scale / Rotate / Transform tool
   * - `Escape`: Cancel active drag or exit Edit Pivot mode
   */
  handleShortcut(
    key: string,
    modifiers: DragModifierKeys,
    selectedParts: readonly DraggerPart[],
    context?: {
      activePartId?: number | null;
      cameraLookVector?: DraggerVec3;
      surfaceNormal?: DraggerVec3;
      obstacles?: readonly DraggerPart[];
    },
  ): StudioDraggerShortcutResult {
    if (!key) return { handled: false };
    const k = key.toLowerCase();

    if (k === 'escape') {
      const wasDragging = this.transform.isDragging();
      const wasEditPivot = this.editPivot.isActive();
      if (wasDragging) this.transform.endDrag();
      if (wasEditPivot) this.editPivot.exit();
      return { handled: wasDragging || wasEditPivot, action: 'cancel' };
    }

    if (!modifiers.ctrl) return { handled: false };

    if (k === 'l') {
      const useLocalSpace = this.toggleLocalSpace();
      return { handled: true, action: 'toggle_local_space', useLocalSpace };
    }
    if (k === 'r') {
      const transform = applyQuickRotate(selectedParts, {
        reverse: Boolean(modifiers.shift),
        useLocalSpace: this.transform.useLocalSpace,
        activePartId: context?.activePartId,
        surfaceNormal: context?.surfaceNormal,
      });
      return { handled: true, action: 'quick_rotate', transform };
    }
    if (k === 't') {
      const transform = applyQuickTilt(selectedParts, {
        reverse: Boolean(modifiers.shift),
        useLocalSpace: this.transform.useLocalSpace,
        activePartId: context?.activePartId,
        cameraLookVector: context?.cameraLookVector,
      });
      return { handled: true, action: 'quick_tilt', transform };
    }
    if (k === 'd') {
      const duplicated = computeDuplicatePlacement(
        selectedParts,
        context?.obstacles ?? selectedParts,
        { collisionsEnabled: this.collisionsEnabled },
      );
      return { handled: true, action: 'duplicate', duplicated };
    }
    if (k === '1' || k === '2' || k === '3' || k === '4' || k === '5') {
      const map: Record<string, StudioDraggerTool> = {
        '1': 'Select',
        '2': 'Move',
        '3': 'Scale',
        '4': 'Rotate',
        '5': 'Transform',
      };
      this.tool = map[k];
      return { handled: true, action: 'select_tool', tool: this.tool };
    }

    return { handled: false };
  }

  /**
   * Moves `movingParts` by `desiredDelta` using the active DraggerMode (Geometric vs Physical)
   * and `collisionsEnabled` setting, and optionally computes Join Surface welds on `commit`.
   */
  dragMoveSelection(
    movingParts: readonly DraggerPart[],
    desiredDelta: DraggerVec3,
    obstacles: readonly DraggerPart[],
    options?: { dtSec?: number; commit?: boolean; existingWeldPairs?: ReadonlySet<string> },
  ): StudioDragMoveOutput {
    let appliedDelta: DraggerVec3;
    let collided: boolean;
    let parts: DraggerPart[];

    if (this.draggerMode === 'Physical' && this.collisionsEnabled) {
      const step = this.physical.step(movingParts, desiredDelta, obstacles, options?.dtSec ?? 1 / 60);
      appliedDelta = step.appliedDelta;
      collided = step.collided;
      parts = step.parts;
    } else {
      const res = resolveGeometricDrag(movingParts, desiredDelta, obstacles, {
        collisionsEnabled: this.collisionsEnabled,
      });
      appliedDelta = res.appliedDelta;
      collided = res.collided;
      parts = res.parts;
    }

    let joinContacts: JoinSurfaceContact[] = [];
    let joinWelds: ConstraintDescriptor[] = [];
    if (options?.commit && this.joinSurfacesEnabled) {
      joinContacts = detectJoinSurfaceContacts(parts, obstacles, {
        existingWeldPairs: options.existingWeldPairs,
      });
      joinWelds = buildJoinSurfaceWelds(joinContacts);
    }

    return {
      mode: this.draggerMode,
      appliedDelta,
      collided,
      parts,
      joinContacts,
      joinWelds,
    };
  }

  /**
   * Scales a single part with collision-aware flush stopping and optional Join Surfaces welds on commit.
   */
  dragScalePart(
    startPart: DraggerPart,
    axis: DraggerAxis,
    sign: 1 | -1,
    desiredGrowDistance: number,
    obstacles: readonly DraggerPart[],
    options?: { symmetric?: boolean; commit?: boolean; existingWeldPairs?: ReadonlySet<string> },
  ): GeometricScaleResult & { joinContacts: JoinSurfaceContact[]; joinWelds: ConstraintDescriptor[] } {
    const res = resolveGeometricScale(startPart, axis, sign, desiredGrowDistance, obstacles, {
      collisionsEnabled: this.collisionsEnabled,
      symmetric: options?.symmetric,
      minPartSize: this.transform.minPartSize,
      maxPartSize: this.transform.maxPartSize,
    });
    let joinContacts: JoinSurfaceContact[] = [];
    let joinWelds: ConstraintDescriptor[] = [];
    if (options?.commit && this.joinSurfacesEnabled) {
      joinContacts = detectJoinSurfaceContacts([res.part], obstacles, {
        existingWeldPairs: options.existingWeldPairs,
      });
      joinWelds = buildJoinSurfaceWelds(joinContacts);
    }
    return { ...res, joinContacts, joinWelds };
  }

  /**
   * Rotates `movingParts` around `(pivotWorld, axis)` with collision-aware flush stopping
   * and optional Join Surfaces welds on commit.
   */
  dragRotateSelection(
    movingParts: readonly DraggerPart[],
    pivotWorld: DraggerVec3,
    axis: DraggerVec3,
    desiredAngleRad: number,
    obstacles: readonly DraggerPart[],
    options?: { commit?: boolean; existingWeldPairs?: ReadonlySet<string> },
  ): GeometricRotateResult & { joinContacts: JoinSurfaceContact[]; joinWelds: ConstraintDescriptor[] } {
    const res = resolveGeometricRotate(movingParts, pivotWorld, axis, desiredAngleRad, obstacles, {
      collisionsEnabled: this.collisionsEnabled,
    });
    let joinContacts: JoinSurfaceContact[] = [];
    let joinWelds: ConstraintDescriptor[] = [];
    if (options?.commit && this.joinSurfacesEnabled) {
      joinContacts = detectJoinSurfaceContacts(res.parts, obstacles, {
        existingWeldPairs: options.existingWeldPairs,
      });
      joinWelds = buildJoinSurfaceWelds(joinContacts);
    }
    return { ...res, joinContacts, joinWelds };
  }

  cycleMoveSnap(direction: 1 | -1): number {
    this.transform.snapMoveStep = cycleMoveSnapStep(this.transform.snapMoveStep, direction);
    return this.transform.snapMoveStep;
  }

  cycleRotateSnap(direction: 1 | -1): number {
    this.transform.snapRotateStepDeg = cycleRotateSnapStep(this.transform.snapRotateStepDeg, direction);
    return this.transform.snapRotateStepDeg;
  }

  getStateSnapshot(): StudioDraggerSessionSnapshot {
    return {
      tool: this.tool,
      draggerMode: this.draggerMode,
      useLocalSpace: this.transform.useLocalSpace,
      collisionsEnabled: this.collisionsEnabled,
      joinSurfacesEnabled: this.joinSurfacesEnabled,
      editPivotActive: this.editPivot.isActive(),
      snapMoveEnabled: this.transform.snapMoveEnabled,
      snapMoveStep: this.transform.snapMoveStep,
      snapRotateEnabled: this.transform.snapRotateEnabled,
      snapRotateStepDeg: this.transform.snapRotateStepDeg,
    };
  }

  applyStateSnapshot(patch: Partial<StudioDraggerSessionSnapshot>): StudioDraggerSessionSnapshot {
    if (patch.tool !== undefined) this.tool = patch.tool;
    if (patch.draggerMode !== undefined) this.setDraggerMode(patch.draggerMode);
    if (patch.useLocalSpace !== undefined) this.transform.setUseLocalSpace(patch.useLocalSpace);
    if (patch.collisionsEnabled !== undefined) this.collisionsEnabled = Boolean(patch.collisionsEnabled);
    if (patch.joinSurfacesEnabled !== undefined) this.joinSurfacesEnabled = Boolean(patch.joinSurfacesEnabled);
    if (patch.editPivotActive !== undefined) {
      if (patch.editPivotActive) this.editPivot.enter();
      else this.editPivot.exit();
    }
    if (patch.snapMoveEnabled !== undefined || patch.snapMoveStep !== undefined) {
      this.transform.setSnapMove(
        patch.snapMoveEnabled ?? this.transform.snapMoveEnabled,
        patch.snapMoveStep,
      );
    }
    if (patch.snapRotateEnabled !== undefined || patch.snapRotateStepDeg !== undefined) {
      this.transform.setSnapRotate(
        patch.snapRotateEnabled ?? this.transform.snapRotateEnabled,
        patch.snapRotateStepDeg,
      );
    }
    return this.getStateSnapshot();
  }
}

/**
 * Formats a concise Roblox Studio 0.751 viewport HUD readout string for an active
 * ray drag update (e.g. `X: +3.00 studs`, `XZ: +2.00, -1.00 studs`, `Y: 45°`, `Pivot (Face)`).
 */
export function formatDraggerHudLabel(update: StudioRayDragUpdate, decimals = 2): string {
  const fmt = (n: number) => {
    const c = cleanZero(n);
    const s = c.toFixed(decimals);
    return c >= 0 ? `+${s}` : s;
  };

  switch (update.kind) {
    case 'translate':
      return `${update.result.axis}: ${fmt(update.result.snappedDistance)} studs`;
    case 'translate_plane':
      return `${update.result.plane}: ${fmt(update.result.snappedU)}, ${fmt(update.result.snappedV)} studs`;
    case 'rotate': {
      const deg = cleanZero(update.result.snappedAngleRad * RAD_TO_DEG);
      const degStr = Math.abs(deg - Math.round(deg)) < 0.05 ? String(Math.round(deg)) : deg.toFixed(1);
      return `${update.result.axis}: ${deg >= 0 ? `+${degStr}` : degStr}°`;
    }
    case 'scale': {
      const first = update.result.parts[0];
      if (!first) return 'Scale';
      const s = first.size;
      return `${s.x.toFixed(decimals)} x ${s.y.toFixed(decimals)} x ${s.z.toFixed(decimals)}`;
    }
    case 'pivot': {
      const p = update.result.worldPivot.position;
      const snapTag = update.result.snappedTarget ? ` (${update.result.snappedTarget.kind})` : '';
      return `Pivot${snapTag}: ${p.x.toFixed(decimals)}, ${p.y.toFixed(decimals)}, ${p.z.toFixed(decimals)}`;
    }
  }
}

export interface DraggerTransformSnapshotEntry {
  readonly id: number;
  readonly x: number;
  readonly y: number;
  readonly z: number;
  readonly sx: number;
  readonly sy: number;
  readonly sz: number;
  readonly rx: number;
  readonly ry: number;
  readonly rz: number;
  readonly pivotOffset?: DraggerCFrame;
}

/** Captures an immutable transform + PivotOffset snapshot for atomic ChangeHistoryService Undo/Redo. */
export function captureTransformSnapshot(parts: readonly DraggerPart[]): DraggerTransformSnapshotEntry[] {
  return parts.map((p) => {
    const entry: DraggerTransformSnapshotEntry = {
      id: p.id,
      x: p.x,
      y: p.y,
      z: p.z,
      sx: p.sx,
      sy: p.sy,
      sz: p.sz,
      rx: p.rx ?? 0,
      ry: p.ry ?? 0,
      rz: p.rz ?? 0,
    };
    if (p.pivotOffset) {
      return {
        ...entry,
        pivotOffset: {
          position: { ...p.pivotOffset.position },
          rotation: [...p.pivotOffset.rotation] as unknown as DraggerMat3,
        },
      };
    }
    return entry;
  });
}

/** Restores a `DraggerTransformSnapshotEntry[]` onto `parts` immutably without losing non-transform fields. */
export function applyTransformSnapshot(
  parts: readonly DraggerPart[],
  snapshot: readonly DraggerTransformSnapshotEntry[],
): DraggerPart[] {
  if (snapshot.length === 0) return parts.map((p) => ({ ...p }));
  const map = new Map<number, DraggerTransformSnapshotEntry>();
  for (const s of snapshot) map.set(s.id, s);
  return parts.map((p) => {
    const s = map.get(p.id);
    if (!s) return { ...p };
    const next: DraggerPart = {
      ...p,
      x: s.x,
      y: s.y,
      z: s.z,
      sx: s.sx,
      sy: s.sy,
      sz: s.sz,
      rx: s.rx,
      ry: s.ry,
      rz: s.rz,
    };
    if (s.pivotOffset) {
      next.pivotOffset = {
        position: { ...s.pivotOffset.position },
        rotation: [...s.pivotOffset.rotation] as unknown as DraggerMat3,
      };
    } else {
      delete next.pivotOffset;
    }
    return next;
  });
}

/** Merges `TransformPartUpdate[]` back onto `parts` immutably in O(N). */
export function applyTransformUpdates(
  parts: readonly DraggerPart[],
  updates: readonly TransformPartUpdate[],
): DraggerPart[] {
  if (updates.length === 0) return parts.map((p) => ({ ...p }));
  const map = new Map<number, TransformPartUpdate>();
  for (const u of updates) map.set(u.id, u);
  return parts.map((p) => {
    const u = map.get(p.id);
    if (!u) return { ...p };
    const next: DraggerPart = {
      ...p,
      x: u.position.x,
      y: u.position.y,
      z: u.position.z,
      sx: u.size.x,
      sy: u.size.y,
      sz: u.size.z,
      rx: u.euler.x,
      ry: u.euler.y,
      rz: u.euler.z,
    };
    if (u.pivotOffset) {
      next.pivotOffset = {
        position: { ...u.pivotOffset.position },
        rotation: [...u.pivotOffset.rotation] as unknown as DraggerMat3,
      };
    }
    return next;
  });
}

/** Snaps a world-space point to a World or Local/rotated grid frame with clean zero/decimal rounding. */
export function snapWorldPointToGrid(
  point: DraggerVec3,
  step: number,
  frame?: DraggerCFrame,
): DraggerVec3 {
  if (!Number.isFinite(step) || step <= 0) return { ...point };
  if (!frame) {
    return vec3(
      snapScalarValue(point.x, step),
      snapScalarValue(point.y, step),
      snapScalarValue(point.z, step),
    );
  }
  const local = cframePointToObject(frame, point);
  const snappedLocal = vec3(
    snapScalarValue(local.x, step),
    snapScalarValue(local.y, step),
    snapScalarValue(local.z, step),
  );
  return cframePointToWorld(frame, snappedLocal);
}

// ---------------------------------------------------------------------------
// 4. DragDetectorPreview (Interactive DragDetector Style State Machine)
// ---------------------------------------------------------------------------

export type DragDetectorStyle =
  | 'TranslateLine'
  | 'TranslatePlane'
  | 'TranslatePlaneOrLine'
  | 'TranslateLineOrPlane'
  | 'TranslateViewPlane'
  | 'RotateAxis'
  | 'RotateTrackball'
  | 'BestForDevice';

export interface DragDetectorConfig {
  style: DragDetectorStyle;
  axis?: DraggerVec3;
  /** Optional reference rotation matrix (transforms `axis` from reference frame to world space). */
  referenceRotation?: DraggerMat3;
  minDragTranslation?: number;
  maxDragTranslation?: number;
  minDragAngleRad?: number;
  maxDragAngleRad?: number;
  isTouchDevice?: boolean;
}

export interface DragDetectorBeginInput {
  startPosition: DraggerVec3;
  startRotation?: DraggerMat3;
  startWorldPoint: DraggerVec3;
  startAngleRad?: number;
  viewRight?: DraggerVec3;
  viewUp?: DraggerVec3;
}

export interface DragDetectorUpdateInput {
  currentWorldPoint: DraggerVec3;
  currentAngleRad?: number;
  trackballDelta?: { dx: number; dy: number };
  /** When true, switches TranslatePlaneOrLine -> TranslateLine and TranslateLineOrPlane -> TranslatePlane. */
  useSecondaryMode?: boolean;
}

export interface DragDetectorPreviewSnapshot {
  active: boolean;
  style: DragDetectorStyle;
  resolvedStyle: 'TranslateLine' | 'TranslatePlane' | 'TranslateViewPlane' | 'RotateAxis' | 'RotateTrackball';
  position: DraggerVec3;
  rotation: DraggerMat3;
  euler: DraggerVec3;
  /** Relative CFrame from drag start to current transform (matches Roblox DragDetector.DragFrame). */
  dragFrame: DraggerCFrame;
  translationDistance: number;
  dragAngleRad: number;
  clamped: boolean;
}

export class DragDetectorPreview {
  private style: DragDetectorStyle;
  private axis: DraggerVec3;
  private minDragTranslation: number;
  private maxDragTranslation: number;
  private minDragAngleRad: number;
  private maxDragAngleRad: number;
  private isTouchDevice: boolean;
  private secondaryModeActive = false;

  private active = false;
  private startPosition = vec3(0, 0, 0);
  private startRotation: DraggerMat3 = MAT3_IDENTITY;
  private startWorldPoint = vec3(0, 0, 0);
  private startAngleRad = 0;
  private viewRight = vec3(1, 0, 0);
  private viewUp = vec3(0, 1, 0);

  private currentPosition = vec3(0, 0, 0);
  private currentRotation: DraggerMat3 = MAT3_IDENTITY;
  private translationDistance = 0;
  private dragAngleRad = 0;
  private clamped = false;

  constructor(config: DragDetectorConfig) {
    this.style = config.style;
    const rawAxis = config.axis ?? vec3(0, 1, 0);
    this.axis = config.referenceRotation
      ? normalize3(mat3MulVec(config.referenceRotation, rawAxis))
      : normalize3(rawAxis);
    this.minDragTranslation = config.minDragTranslation ?? -Infinity;
    this.maxDragTranslation = config.maxDragTranslation ?? Infinity;
    this.minDragAngleRad = config.minDragAngleRad ?? -Infinity;
    this.maxDragAngleRad = config.maxDragAngleRad ?? Infinity;
    this.isTouchDevice = Boolean(config.isTouchDevice);
  }

  private resolveStyle(): 'TranslateLine' | 'TranslatePlane' | 'TranslateViewPlane' | 'RotateAxis' | 'RotateTrackball' {
    if (this.style === 'BestForDevice') {
      return this.isTouchDevice ? 'TranslateViewPlane' : 'TranslatePlane';
    }
    if (this.style === 'TranslatePlaneOrLine') {
      return this.secondaryModeActive ? 'TranslateLine' : 'TranslatePlane';
    }
    if (this.style === 'TranslateLineOrPlane') {
      return this.secondaryModeActive ? 'TranslatePlane' : 'TranslateLine';
    }
    return this.style;
  }

  begin(input: DragDetectorBeginInput): DragDetectorPreviewSnapshot {
    this.active = true;
    this.secondaryModeActive = false;
    this.startPosition = { ...input.startPosition };
    this.currentPosition = { ...input.startPosition };
    this.startRotation = input.startRotation ? [...input.startRotation] as DraggerMat3 : MAT3_IDENTITY;
    this.currentRotation = this.startRotation;
    this.startWorldPoint = { ...input.startWorldPoint };
    this.startAngleRad = input.startAngleRad ?? 0;
    this.viewRight = normalize3(input.viewRight ?? vec3(1, 0, 0), vec3(1, 0, 0));
    const rawUp = normalize3(input.viewUp ?? vec3(0, 1, 0), vec3(0, 1, 0));
    const orthoUp = sub3(rawUp, scale3(this.viewRight, dot3(rawUp, this.viewRight)));
    this.viewUp = len3(orthoUp) > 1e-6
      ? normalize3(orthoUp, vec3(0, 1, 0))
      : buildOrthonormalBasis(this.viewRight).secondaryAxis;
    this.translationDistance = 0;
    this.dragAngleRad = 0;
    this.clamped = false;
    return this.getSnapshot();
  }

  update(input: DragDetectorUpdateInput): DragDetectorPreviewSnapshot {
    if (!this.active) return this.getSnapshot();
    this.secondaryModeActive = Boolean(input.useSecondaryMode);
    const resolved = this.resolveStyle();
    const rawDelta = sub3(input.currentWorldPoint, this.startWorldPoint);
    this.clamped = false;

    if (resolved === 'TranslateLine') {
      const rawDist = dot3(rawDelta, this.axis);
      const dist = clamp(rawDist, this.minDragTranslation, this.maxDragTranslation);
      this.clamped = dist !== rawDist;
      this.translationDistance = dist;
      this.currentPosition = add3(this.startPosition, scale3(this.axis, dist));
      this.currentRotation = this.startRotation;
      return this.getSnapshot();
    }

    if (resolved === 'TranslatePlane') {
      const normalComponent = dot3(rawDelta, this.axis);
      const planar = sub3(rawDelta, scale3(this.axis, normalComponent));
      const rawDist = len3(planar);
      let applied = planar;
      if (Number.isFinite(this.maxDragTranslation) && this.maxDragTranslation >= 0 && rawDist > this.maxDragTranslation) {
        applied = scale3(normalize3(planar), this.maxDragTranslation);
        this.clamped = true;
      } else if (Number.isFinite(this.minDragTranslation) && this.minDragTranslation > 0 && rawDist < this.minDragTranslation) {
        applied = rawDist > 1e-6 ? scale3(normalize3(planar), this.minDragTranslation) : vec3(0, 0, 0);
        this.clamped = true;
      }
      this.translationDistance = len3(applied);
      this.currentPosition = add3(this.startPosition, applied);
      this.currentRotation = this.startRotation;
      return this.getSnapshot();
    }

    if (resolved === 'TranslateViewPlane') {
      const u = dot3(rawDelta, this.viewRight);
      const v = dot3(rawDelta, this.viewUp);
      const planar = add3(scale3(this.viewRight, u), scale3(this.viewUp, v));
      const rawDist = len3(planar);
      let applied = planar;
      if (Number.isFinite(this.maxDragTranslation) && this.maxDragTranslation >= 0 && rawDist > this.maxDragTranslation) {
        applied = scale3(normalize3(planar), this.maxDragTranslation);
        this.clamped = true;
      } else if (Number.isFinite(this.minDragTranslation) && this.minDragTranslation > 0 && rawDist < this.minDragTranslation) {
        applied = rawDist > 1e-6 ? scale3(normalize3(planar), this.minDragTranslation) : vec3(0, 0, 0);
        this.clamped = true;
      }
      this.translationDistance = len3(applied);
      this.currentPosition = add3(this.startPosition, applied);
      this.currentRotation = this.startRotation;
      return this.getSnapshot();
    }

    if (resolved === 'RotateAxis') {
      const rawAngle = (input.currentAngleRad ?? 0) - this.startAngleRad;
      const angle = clamp(rawAngle, this.minDragAngleRad, this.maxDragAngleRad);
      this.clamped = angle !== rawAngle;
      this.dragAngleRad = angle;
      const deltaRot = mat3FromAxisAngle(this.axis, angle);
      this.currentRotation = mat3Orthonormalize(mat3Mul(deltaRot, this.startRotation));
      this.currentPosition = { ...this.startPosition };
      return this.getSnapshot();
    }

    // RotateTrackball
    const dx = Number.isFinite(input.trackballDelta?.dx) ? input.trackballDelta!.dx : dot3(rawDelta, this.viewRight);
    const dy = Number.isFinite(input.trackballDelta?.dy) ? input.trackballDelta!.dy : dot3(rawDelta, this.viewUp);
    const dragVec = add3(scale3(this.viewRight, dx), scale3(this.viewUp, dy));
    const viewForward = normalize3(cross3(this.viewRight, this.viewUp), vec3(0, 0, 1));
    const rotAxis = cross3(viewForward, dragVec);
    const rawAngle = len3(dragVec);
    const angle = Number.isFinite(rawAngle) ? clamp(rawAngle, this.minDragAngleRad, this.maxDragAngleRad) : 0;
    this.clamped = Number.isFinite(rawAngle) && angle !== rawAngle;
    this.dragAngleRad = angle;
    if (len3(rotAxis) > 1e-6 && Math.abs(angle) > 1e-8) {
      const deltaRot = mat3FromAxisAngle(rotAxis, angle);
      this.currentRotation = mat3Orthonormalize(mat3Mul(deltaRot, this.startRotation));
    } else {
      this.currentRotation = this.startRotation;
    }
    this.currentPosition = { ...this.startPosition };
    return this.getSnapshot();
  }

  end(): DragDetectorPreviewSnapshot {
    const snap = this.getSnapshot();
    this.active = false;
    return snap;
  }

  reset(): void {
    this.active = false;
    this.translationDistance = 0;
    this.dragAngleRad = 0;
    this.clamped = false;
    this.currentPosition = { ...this.startPosition };
    this.currentRotation = this.startRotation;
  }

  getSnapshot(): DragDetectorPreviewSnapshot {
    const startCf: DraggerCFrame = { position: this.startPosition, rotation: this.startRotation };
    const curCf: DraggerCFrame = { position: this.currentPosition, rotation: this.currentRotation };
    const dragFrame = cframeMul(cframeInverse(startCf), curCf);
    return {
      active: this.active,
      style: this.style,
      resolvedStyle: this.resolveStyle(),
      position: { ...this.currentPosition },
      rotation: this.currentRotation,
      euler: mat3ToEulerXYZ(this.currentRotation),
      dragFrame,
      translationDistance: this.translationDistance,
      dragAngleRad: this.dragAngleRad,
      clamped: this.clamped,
    };
  }
}
