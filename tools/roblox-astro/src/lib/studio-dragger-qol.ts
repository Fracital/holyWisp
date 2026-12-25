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

export interface DraggerCFrame {
  position: DraggerVec3;
  rotation: DraggerMat3;
}

export type DraggerAxis = 'X' | 'Y' | 'Z';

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
      x: Math.atan2(-m[5], m[8]),
      y: ry,
      z: Math.atan2(-m[1], m[0]),
    };
  }
  return {
    x: Math.atan2(m[7], m[4]),
    y: ry,
    z: 0,
  };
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
    position: vec3(part.x, part.y, part.z),
    rotation: mat3FromEulerXYZ(part.rx ?? 0, part.ry ?? 0, part.rz ?? 0),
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

export function axisVector(axis: DraggerAxis): DraggerVec3 {
  if (axis === 'X') return vec3(1, 0, 0);
  if (axis === 'Y') return vec3(0, 1, 0);
  return vec3(0, 0, 1);
}

// ---------------------------------------------------------------------------
// 1. ConstraintToolController + 3D Adornment Geometry Generator
// ---------------------------------------------------------------------------

export const CONSTRAINT_CLASSES = Object.freeze([
  'WeldConstraint',
  'HingeConstraint',
  'SpringConstraint',
  'RopeConstraint',
  'RodConstraint',
  'PrismaticConstraint',
  'CylindricalConstraint',
  'BallSocketConstraint',
  'UniversalConstraint',
  'AlignPosition',
  'AlignOrientation',
  'LinearVelocity',
  'AngularVelocity',
  'Beam',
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
  HingeConstraint: Object.freeze({ className: 'HingeConstraint', usesAttachments: true, singleAttachmentAllowed: false, color: [0.22, 0.85, 0.98] }),
  SpringConstraint: Object.freeze({ className: 'SpringConstraint', usesAttachments: true, singleAttachmentAllowed: false, color: [0.98, 0.82, 0.22] }),
  RopeConstraint: Object.freeze({ className: 'RopeConstraint', usesAttachments: true, singleAttachmentAllowed: false, color: [0.95, 0.56, 0.2] }),
  RodConstraint: Object.freeze({ className: 'RodConstraint', usesAttachments: true, singleAttachmentAllowed: false, color: [0.76, 0.62, 0.38] }),
  PrismaticConstraint: Object.freeze({ className: 'PrismaticConstraint', usesAttachments: true, singleAttachmentAllowed: false, color: [0.32, 0.62, 0.98] }),
  CylindricalConstraint: Object.freeze({ className: 'CylindricalConstraint', usesAttachments: true, singleAttachmentAllowed: false, color: [0.38, 0.72, 0.96] }),
  BallSocketConstraint: Object.freeze({ className: 'BallSocketConstraint', usesAttachments: true, singleAttachmentAllowed: false, color: [0.92, 0.42, 0.88] }),
  UniversalConstraint: Object.freeze({ className: 'UniversalConstraint', usesAttachments: true, singleAttachmentAllowed: false, color: [0.28, 0.88, 0.78] }),
  AlignPosition: Object.freeze({ className: 'AlignPosition', usesAttachments: true, singleAttachmentAllowed: false, color: [0.98, 0.68, 0.18] }),
  AlignOrientation: Object.freeze({ className: 'AlignOrientation', usesAttachments: true, singleAttachmentAllowed: false, color: [0.96, 0.52, 0.32] }),
  LinearVelocity: Object.freeze({ className: 'LinearVelocity', usesAttachments: true, singleAttachmentAllowed: true, color: [0.96, 0.32, 0.32] }),
  AngularVelocity: Object.freeze({ className: 'AngularVelocity', usesAttachments: true, singleAttachmentAllowed: true, color: [0.92, 0.28, 0.56] }),
  Beam: Object.freeze({ className: 'Beam', usesAttachments: true, singleAttachmentAllowed: false, color: [0.95, 0.95, 0.98] }),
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
        const coils = Math.max(2, Number(c.properties.Coils ?? 6));
        const radius = Math.max(0.05, Number(c.properties.Radius ?? 0.4));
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
        const targetLen = Number(c.properties.Length ?? c.restLength);
        const slack = Math.max(0, targetLen - length);
        const sag = Math.min(slack * 0.6, 6);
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

      case 'AngularVelocity': {
        pushRing(segments, start, axis, 0.85, 20, color, 'ring');
        const arrowEnd = add3(start, scale3(axis, 1.4));
        segments.push({ a: start, b: arrowEnd, color, alpha: 1, alwaysOnTop: true, kind: 'line' });
        pushArrowHead(segments, arrowEnd, axis, 0.35, color);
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
      case 'LinearVelocity': {
        const arrowEnd = c.className === 'LinearVelocity' && length < 0.05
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
        const curve0 = Number(c.properties.CurveSize0 ?? 0);
        const curve1 = Number(c.properties.CurveSize1 ?? 0);
        const steps = clamp(Math.round(Number(c.properties.Segments ?? 12)), 4, 48);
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
  pivotOffset?: DraggerVec3;
}

export interface TransformTranslateResult {
  axis: DraggerAxis;
  axisDirection: DraggerVec3;
  rawDistance: number;
  snappedDistance: number;
  delta: DraggerVec3;
  position: DraggerVec3;
}

export interface TransformRotateResult {
  axis: DraggerAxis;
  axisDirection: DraggerVec3;
  rawAngleRad: number;
  snappedAngleRad: number;
  rotation: DraggerMat3;
  euler: DraggerVec3;
  position: DraggerVec3;
}

export class TransformDraggerState {
  useLocalSpace: boolean;
  snapMoveEnabled: boolean;
  snapMoveStep: number;
  snapRotateEnabled: boolean;
  snapRotateStepDeg: number;
  pivotOffset: DraggerVec3;

  private mode: 'idle' | 'translate' | 'rotate' = 'idle';
  private activeAxis: DraggerAxis | null = null;
  private startPart: DraggerPart | null = null;
  private startCf: DraggerCFrame | null = null;
  private startPivotWorld: DraggerVec3 | null = null;
  private startAxisDir: DraggerVec3 | null = null;
  private startPoint: DraggerVec3 | null = null;
  private startAngleRad = 0;

  constructor(options?: TransformDraggerOptions) {
    this.useLocalSpace = options?.useLocalSpace ?? false;
    this.snapMoveEnabled = options?.snapMoveEnabled ?? true;
    this.snapMoveStep = Math.max(1e-4, options?.snapMoveStep ?? 1);
    this.snapRotateEnabled = options?.snapRotateEnabled ?? true;
    this.snapRotateStepDeg = Math.max(0.1, options?.snapRotateStepDeg ?? 15);
    this.pivotOffset = options?.pivotOffset ? { ...options.pivotOffset } : vec3(0, 0, 0);
  }

  isDragging(): boolean {
    return this.mode !== 'idle';
  }

  getMode(): 'idle' | 'translate' | 'rotate' {
    return this.mode;
  }

  setUseLocalSpace(useLocal: boolean): void {
    this.useLocalSpace = useLocal;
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

  getPivotWorld(part: DraggerPart): DraggerVec3 {
    const cf = cframeFromPart(part);
    return cframePointToWorld(cf, this.pivotOffset);
  }

  getAxisDirection(part: DraggerPart, axis: DraggerAxis): DraggerVec3 {
    const base = axisVector(axis);
    if (!this.useLocalSpace) return base;
    const cf = cframeFromPart(part);
    return normalize3(cframeVectorToWorld(cf, base), base);
  }

  snapScalar(value: number, step = this.snapMoveStep, enabled = this.snapMoveEnabled): number {
    if (!enabled || step <= 0) return value;
    return Math.round(value / step) * step;
  }

  snapAngleRad(angleRad: number, stepDeg = this.snapRotateStepDeg, enabled = this.snapRotateEnabled): number {
    if (!enabled || stepDeg <= 0) return angleRad;
    const stepRad = (stepDeg * Math.PI) / 180;
    return Math.round(angleRad / stepRad) * stepRad;
  }

  beginTranslate(part: DraggerPart, axis: DraggerAxis, startPoint: DraggerVec3): void {
    this.mode = 'translate';
    this.activeAxis = axis;
    this.startPart = { ...part };
    this.startCf = cframeFromPart(part);
    this.startPivotWorld = cframePointToWorld(this.startCf, this.pivotOffset);
    this.startAxisDir = this.getAxisDirection(part, axis);
    this.startPoint = { ...startPoint };
  }

  updateTranslate(currentPoint: DraggerVec3): TransformTranslateResult | null {
    if (this.mode !== 'translate' || !this.activeAxis || !this.startCf || !this.startAxisDir || !this.startPoint) {
      return null;
    }
    const rawDelta = sub3(currentPoint, this.startPoint);
    const rawDistance = dot3(rawDelta, this.startAxisDir);
    const snappedDistance = this.snapScalar(rawDistance);
    const delta = scale3(this.startAxisDir, snappedDistance);
    const position = add3(this.startCf.position, delta);
    return {
      axis: this.activeAxis,
      axisDirection: { ...this.startAxisDir },
      rawDistance,
      snappedDistance,
      delta,
      position,
    };
  }

  beginRotate(part: DraggerPart, axis: DraggerAxis, startAngleRad = 0): void {
    this.mode = 'rotate';
    this.activeAxis = axis;
    this.startPart = { ...part };
    this.startCf = cframeFromPart(part);
    this.startPivotWorld = cframePointToWorld(this.startCf, this.pivotOffset);
    this.startAxisDir = this.getAxisDirection(part, axis);
    this.startAngleRad = startAngleRad;
  }

  updateRotate(currentAngleRad: number): TransformRotateResult | null {
    if (this.mode !== 'rotate' || !this.activeAxis || !this.startCf || !this.startPivotWorld || !this.startAxisDir) {
      return null;
    }
    const rawAngleRad = currentAngleRad - this.startAngleRad;
    const snappedAngleRad = this.snapAngleRad(rawAngleRad);
    const deltaRot = mat3FromAxisAngle(this.startAxisDir, snappedAngleRad);
    const rotation = mat3Mul(deltaRot, this.startCf.rotation);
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
    };
  }

  endDrag(): void {
    this.mode = 'idle';
    this.activeAxis = null;
    this.startPart = null;
    this.startCf = null;
    this.startPivotWorld = null;
    this.startAxisDir = null;
    this.startPoint = null;
    this.startAngleRad = 0;
  }

  getStartPart(): DraggerPart | null {
    return this.startPart;
  }
}

// ---------------------------------------------------------------------------
// 3. AlignToolEngine (Interactive Alignment Deltas + Preview Plane)
// ---------------------------------------------------------------------------

export type AlignMode = 'Min' | 'Center' | 'Max';
export type AlignReference = 'Selection' | 'Active';

export interface PartWorldBounds {
  min: DraggerVec3;
  max: DraggerVec3;
  center: DraggerVec3;
}

export interface AlignOptions {
  reference?: AlignReference;
  activePartId?: number | null;
  padding?: number;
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
  const cf = cframeFromPart(part);
  const hx = Math.abs(part.sx) * 0.5;
  const hy = Math.abs(part.sy) * 0.5;
  const hz = Math.abs(part.sz) * 0.5;
  const m = cf.rotation;

  const ex = Math.abs(m[0]) * hx + Math.abs(m[1]) * hy + Math.abs(m[2]) * hz;
  const ey = Math.abs(m[3]) * hx + Math.abs(m[4]) * hy + Math.abs(m[5]) * hz;
  const ez = Math.abs(m[6]) * hx + Math.abs(m[7]) * hy + Math.abs(m[8]) * hz;

  return {
    min: vec3(part.x - ex, part.y - ey, part.z - ez),
    max: vec3(part.x + ex, part.y + ey, part.z + ez),
    center: vec3(part.x, part.y, part.z),
  };
}

function computeCombinedBounds(parts: readonly DraggerPart[]): PartWorldBounds {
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

function pickModeCoord(b: PartWorldBounds, axis: DraggerAxis, mode: AlignMode): number {
  if (mode === 'Min') return getAxisCoord(b.min, axis);
  if (mode === 'Max') return getAxisCoord(b.max, axis);
  return getAxisCoord(b.center, axis);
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

export function buildAlignPreviewPlane(
  parts: readonly DraggerPart[],
  axis: DraggerAxis,
  mode: AlignMode,
  options?: AlignOptions,
): AlignPreviewPlane | null {
  if (parts.length === 0) return null;
  const padding = Math.max(0, options?.padding ?? 1.5);
  const result = computeAlignmentDeltas(parts, axis, mode, options);
  const b = result.bounds;
  const coord = result.targetValue;

  const color: readonly [number, number, number] = axis === 'X'
    ? [0.95, 0.28, 0.28]
    : axis === 'Y'
      ? [0.28, 0.88, 0.36]
      : [0.28, 0.56, 0.98];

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
  buildAlignPreviewPlane,
};

// ---------------------------------------------------------------------------
// 4. DragDetectorPreview (Interactive DragDetector Style State Machine)
// ---------------------------------------------------------------------------

export type DragDetectorStyle =
  | 'TranslateLine'
  | 'TranslatePlane'
  | 'TranslateViewPlane'
  | 'RotateAxis'
  | 'RotateTrackball'
  | 'BestForDevice';

export interface DragDetectorConfig {
  style: DragDetectorStyle;
  axis?: DraggerVec3;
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
  viewRight?: DraggerVec3;
  viewUp?: DraggerVec3;
}

export interface DragDetectorUpdateInput {
  currentWorldPoint: DraggerVec3;
  currentAngleRad?: number;
  trackballDelta?: { dx: number; dy: number };
}

export interface DragDetectorPreviewSnapshot {
  active: boolean;
  style: DragDetectorStyle;
  resolvedStyle: Exclude<DragDetectorStyle, 'BestForDevice'>;
  position: DraggerVec3;
  rotation: DraggerMat3;
  euler: DraggerVec3;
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

  private active = false;
  private startPosition = vec3(0, 0, 0);
  private startRotation: DraggerMat3 = MAT3_IDENTITY;
  private startWorldPoint = vec3(0, 0, 0);
  private viewRight = vec3(1, 0, 0);
  private viewUp = vec3(0, 1, 0);

  private currentPosition = vec3(0, 0, 0);
  private currentRotation: DraggerMat3 = MAT3_IDENTITY;
  private translationDistance = 0;
  private dragAngleRad = 0;
  private clamped = false;

  constructor(config: DragDetectorConfig) {
    this.style = config.style;
    this.axis = normalize3(config.axis ?? vec3(0, 1, 0));
    this.minDragTranslation = config.minDragTranslation ?? -Infinity;
    this.maxDragTranslation = config.maxDragTranslation ?? Infinity;
    this.minDragAngleRad = config.minDragAngleRad ?? -Infinity;
    this.maxDragAngleRad = config.maxDragAngleRad ?? Infinity;
    this.isTouchDevice = Boolean(config.isTouchDevice);
  }

  private resolveStyle(): Exclude<DragDetectorStyle, 'BestForDevice'> {
    if (this.style !== 'BestForDevice') return this.style;
    return this.isTouchDevice ? 'TranslateViewPlane' : 'TranslatePlane';
  }

  begin(input: DragDetectorBeginInput): DragDetectorPreviewSnapshot {
    this.active = true;
    this.startPosition = { ...input.startPosition };
    this.currentPosition = { ...input.startPosition };
    this.startRotation = input.startRotation ? [...input.startRotation] as DraggerMat3 : MAT3_IDENTITY;
    this.currentRotation = this.startRotation;
    this.startWorldPoint = { ...input.startWorldPoint };
    this.viewRight = normalize3(input.viewRight ?? vec3(1, 0, 0), vec3(1, 0, 0));
    this.viewUp = normalize3(input.viewUp ?? vec3(0, 1, 0), vec3(0, 1, 0));
    this.translationDistance = 0;
    this.dragAngleRad = 0;
    this.clamped = false;
    return this.getSnapshot();
  }

  update(input: DragDetectorUpdateInput): DragDetectorPreviewSnapshot {
    if (!this.active) return this.getSnapshot();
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
      const rawAngle = input.currentAngleRad ?? 0;
      const angle = clamp(rawAngle, this.minDragAngleRad, this.maxDragAngleRad);
      this.clamped = angle !== rawAngle;
      this.dragAngleRad = angle;
      const deltaRot = mat3FromAxisAngle(this.axis, angle);
      this.currentRotation = mat3Mul(deltaRot, this.startRotation);
      this.currentPosition = { ...this.startPosition };
      return this.getSnapshot();
    }

    // RotateTrackball
    const dx = input.trackballDelta?.dx ?? dot3(rawDelta, this.viewRight);
    const dy = input.trackballDelta?.dy ?? dot3(rawDelta, this.viewUp);
    const dragVec = add3(scale3(this.viewRight, dx), scale3(this.viewUp, dy));
    const viewForward = normalize3(cross3(this.viewRight, this.viewUp), vec3(0, 0, 1));
    const rotAxis = cross3(viewForward, dragVec);
    const rawAngle = len3(dragVec);
    const angle = clamp(rawAngle, this.minDragAngleRad, this.maxDragAngleRad);
    this.clamped = angle !== rawAngle;
    this.dragAngleRad = angle;
    if (len3(rotAxis) > 1e-6 && Math.abs(angle) > 1e-8) {
      const deltaRot = mat3FromAxisAngle(rotAxis, angle);
      this.currentRotation = mat3Mul(deltaRot, this.startRotation);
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
    return {
      active: this.active,
      style: this.style,
      resolvedStyle: this.resolveStyle(),
      position: { ...this.currentPosition },
      rotation: this.currentRotation,
      euler: mat3ToEulerXYZ(this.currentRotation),
      translationDistance: this.translationDistance,
      dragAngleRad: this.dragAngleRad,
      clamped: this.clamped,
    };
  }
}
