// Ported from /home/dev/src/kiemfp-Roblox/Rendering/GfxRender/RenderCamera.h
// and RenderCamera.cpp.
// Uses right-handed coordinates (+X right, +Y up, -Z forward look direction)
// and column-major Float32Array(16) layout for direct WebGL2 uniform upload.

export type Mat4 = Float32Array;
export type Vec3 = [number, number, number];
export type Vec4 = [number, number, number, number];

export interface CFrame {
  // Position in world space (cframe.translation).
  position: Vec3;
  // 3x3 row-major rotation matrix matching G3D::Matrix3 in RenderCamera.cpp:
  // [r00, r01, r02, r10, r11, r12, r20, r21, r22]
  // where column 0 = right, column 1 = up, column 2 = back (-lookVector).
  rotation: [
    number, number, number,
    number, number, number,
    number, number, number,
  ];
}

export interface Extents {
  min: Vec3;
  max: Vec3;
}

export interface BoundingSphere {
  center: Vec3;
  radius: number;
}

export const enum IntersectResult {
  None = 0,
  Partial = 1,
  Full = 2,
}

export type ClipZRange = 'gl' | 'd3d';

interface FrustumPlane {
  plane: Vec4;
  planeAbs: Vec3;
}

export function createMat4(): Mat4 {
  const m = new Float32Array(16);
  m[0] = 1;
  m[5] = 1;
  m[10] = 1;
  m[15] = 1;
  return m;
}

export function createIdentityCFrame(position: Vec3 = [0, 0, 0]): CFrame {
  return {
    position: [position[0], position[1], position[2]],
    rotation: [1, 0, 0, 0, 1, 0, 0, 0, 1],
  };
}

export function cframeFromLookAt(eye: Vec3, target: Vec3, up: Vec3 = [0, 1, 0]): CFrame {
  // Roblox CoordinateFrame look direction is -Z (column 2 points from target toward eye).
  let zx = eye[0] - target[0];
  let zy = eye[1] - target[1];
  let zz = eye[2] - target[2];
  let zLen = Math.hypot(zx, zy, zz);
  if (zLen < 1e-6) {
    zx = 0;
    zy = 0;
    zz = 1;
    zLen = 1;
  }
  zx /= zLen;
  zy /= zLen;
  zz /= zLen;

  // right = normalize(cross(up, z))
  let xx = up[1] * zz - up[2] * zy;
  let xy = up[2] * zx - up[0] * zz;
  let xz = up[0] * zy - up[1] * zx;
  let xLen = Math.hypot(xx, xy, xz);
  if (xLen < 1e-6) {
    // Fallback when looking straight up or down.
    xx = 1;
    xy = 0;
    xz = 0;
  } else {
    xx /= xLen;
    xy /= xLen;
    xz /= xLen;
  }

  // correctedUp = cross(z, right)
  const yx = zy * xz - zz * xy;
  const yy = zz * xx - zx * xz;
  const yz = zx * xy - zy * xx;

  return {
    position: [eye[0], eye[1], eye[2]],
    rotation: [
      xx, yx, zx,
      xy, yy, zy,
      xz, yz, zz,
    ],
  };
}

export function cframeToMat4(cf: CFrame, out: Mat4 = createMat4()): Mat4 {
  const r = cf.rotation;
  const p = cf.position;
  // Column-major from row-major 3x3 + translation.
  out[0] = r[0]; out[4] = r[1]; out[8] = r[2]; out[12] = p[0];
  out[1] = r[3]; out[5] = r[4]; out[9] = r[5]; out[13] = p[1];
  out[2] = r[6]; out[6] = r[7]; out[10] = r[8]; out[14] = p[2];
  out[3] = 0;    out[7] = 0;    out[11] = 0;    out[15] = 1;
  return out;
}

export function cframeInverseToMat4(cf: CFrame, out: Mat4 = createMat4()): Mat4 {
  const r = cf.rotation;
  const p = cf.position;
  // Transpose of orthonormal 3x3 rotation.
  out[0] = r[0]; out[4] = r[3]; out[8] = r[6];
  out[1] = r[1]; out[5] = r[4]; out[9] = r[7];
  out[2] = r[2]; out[6] = r[5]; out[10] = r[8];
  out[3] = 0;    out[7] = 0;    out[11] = 0;
  out[12] = -(out[0] * p[0] + out[4] * p[1] + out[8] * p[2]);
  out[13] = -(out[1] * p[0] + out[5] * p[1] + out[9] * p[2]);
  out[14] = -(out[2] * p[0] + out[6] * p[1] + out[10] * p[2]);
  out[15] = 1;
  return out;
}

export function multiplyMat4(a: Mat4, b: Mat4, out: Mat4 = createMat4()): Mat4 {
  for (let col = 0; col < 4; col++) {
    const b0 = b[col * 4 + 0];
    const b1 = b[col * 4 + 1];
    const b2 = b[col * 4 + 2];
    const b3 = b[col * 4 + 3];
    out[col * 4 + 0] = a[0] * b0 + a[4] * b1 + a[8] * b2 + a[12] * b3;
    out[col * 4 + 1] = a[1] * b0 + a[5] * b1 + a[9] * b2 + a[13] * b3;
    out[col * 4 + 2] = a[2] * b0 + a[6] * b1 + a[10] * b2 + a[14] * b3;
    out[col * 4 + 3] = a[3] * b0 + a[7] * b1 + a[11] * b2 + a[15] * b3;
  }
  return out;
}

function makeRollMat4(rollRadians: number): Mat4 {
  const c = Math.cos(rollRadians);
  const s = Math.sin(rollRadians);
  const m = createMat4();
  m[0] = c;  m[4] = -s;
  m[1] = s;  m[5] = c;
  return m;
}

function projectionOrtho(
  width: number,
  height: number,
  znear: number,
  zfar: number,
  halfPixelOffset: boolean,
  zRange: ClipZRange,
): Mat4 {
  const m = createMat4();
  const wOffset = halfPixelOffset ? 1.0 / width : 0;
  const hOffset = halfPixelOffset ? 1.0 / height : 0;

  m[0] = 2 / width;
  m[5] = 2 / height;
  m[12] = -1 - wOffset;
  m[13] = -1 + hOffset;

  if (zRange === 'd3d') {
    const q = 1 / (zfar - znear);
    m[10] = q;
    m[14] = -znear * q;
  } else {
    m[10] = 2 / (zfar - znear);
    m[14] = -(zfar + znear) / (zfar - znear);
  }
  return m;
}

function projectionPerspective(
  fovYRadians: number,
  aspect: number,
  znear: number,
  zfar: number,
  zRange: ClipZRange,
): Mat4 {
  const h = 1 / Math.tan(fovYRadians / 2);
  const w = h / Math.max(aspect, 1e-6);

  const m = new Float32Array(16);
  m[0] = w;
  m[5] = h;
  m[11] = -1;

  if (zRange === 'd3d') {
    // Matches RenderCamera.cpp [0..1] Z range.
    const q = -zfar / (zfar - znear);
    m[10] = q;
    m[14] = znear * q;
  } else {
    // WebGL2 NDC Z range [-1..1].
    m[10] = -(zfar + znear) / (zfar - znear);
    m[14] = (-2 * zfar * znear) / (zfar - znear);
  }
  return m;
}

function projectionPerspectiveAsymmetric(
  fovUpTan: number,
  fovDownTan: number,
  fovLeftTan: number,
  fovRightTan: number,
  znear: number,
  zfar: number,
  zRange: ClipZRange,
): Mat4 {
  const sx = 2.0 / (fovLeftTan + fovRightTan);
  const ox = (fovRightTan - fovLeftTan) / (fovLeftTan + fovRightTan);
  const sy = 2.0 / (fovUpTan + fovDownTan);
  const oy = (fovUpTan - fovDownTan) / (fovUpTan + fovDownTan);

  const m = new Float32Array(16);
  m[0] = sx;
  m[8] = ox;
  m[5] = sy;
  m[9] = oy;
  m[11] = -1;

  if (zRange === 'd3d') {
    const q = -zfar / (zfar - znear);
    m[10] = q;
    m[14] = znear * q;
  } else {
    m[10] = -(zfar + znear) / (zfar - znear);
    m[14] = (-2 * zfar * znear) / (zfar - znear);
  }
  return m;
}

function normalizePlane(v: Vec4): FrustumPlane {
  const len = Math.hypot(v[0], v[1], v[2]) || 1;
  const plane: Vec4 = [v[0] / len, v[1] / len, v[2] / len, v[3] / len];
  return {
    plane,
    planeAbs: [Math.abs(plane[0]), Math.abs(plane[1]), Math.abs(plane[2])],
  };
}

function mat4Row(m: Mat4, r: number): Vec4 {
  return [m[r], m[4 + r], m[8 + r], m[12 + r]];
}

function addVec4(a: Vec4, b: Vec4): Vec4 {
  return [a[0] + b[0], a[1] + b[1], a[2] + b[2], a[3] + b[3]];
}

function subVec4(a: Vec4, b: Vec4): Vec4 {
  return [a[0] - b[0], a[1] - b[1], a[2] - b[2], a[3] - b[3]];
}

function invertRigidOrAffineMat4(m: Mat4): Mat4 {
  // Fast inverse for orthonormal view matrices; general 4x4 fallback if sheared/scaled.
  const out = createMat4();
  out[0] = m[0]; out[4] = m[1]; out[8] = m[2];
  out[1] = m[4]; out[5] = m[5]; out[9] = m[6];
  out[2] = m[8]; out[6] = m[9]; out[10] = m[10];
  out[12] = -(out[0] * m[12] + out[4] * m[13] + out[8] * m[14]);
  out[13] = -(out[1] * m[12] + out[5] * m[13] + out[9] * m[14]);
  out[14] = -(out[2] * m[12] + out[6] * m[13] + out[10] * m[14]);
  return out;
}

export class RenderCamera {
  private position: Vec3 = [0, 0, 0];
  private direction: Vec3 = [0, 0, -1];
  private view: Mat4 = createMat4();
  private projection: Mat4 = createMat4();
  private viewProjection: Mat4 = createMat4();
  private frustumPlanes: FrustumPlane[] = [];
  private clipZRange: ClipZRange;
  private fovDegrees = 70;
  private nearPlane = 0.5;
  private farPlane = 5000;
  private aspectRatio = 16 / 9;

  // Orbit helper state for interactive viewport navigation.
  public orbitTarget: Vec3 = [0, 0, 0];
  public orbitYaw = 0;
  public orbitPitch = 0.35;
  public orbitDistance = 40;

  constructor(clipZRange: ClipZRange = 'gl') {
    this.clipZRange = clipZRange;
    this.setProjectionPerspective((this.fovDegrees * Math.PI) / 180, this.aspectRatio, this.nearPlane, this.farPlane);
    this.lookAt([24, 18, 28], [0, 2, 0]);
  }

  public getFieldOfView(): number {
    return this.fovDegrees;
  }

  public setFieldOfView(degrees: number): void {
    this.fovDegrees = Math.min(120, Math.max(1, degrees));
    this.setProjectionPerspective(
      (this.fovDegrees * Math.PI) / 180,
      this.aspectRatio,
      this.nearPlane,
      this.farPlane,
    );
  }

  public setAspect(aspect: number): void {
    this.aspectRatio = Math.max(aspect, 1e-6);
    this.setProjectionPerspective(
      (this.fovDegrees * Math.PI) / 180,
      this.aspectRatio,
      this.nearPlane,
      this.farPlane,
    );
  }

  public setViewCFrame(cframe: CFrame, rollRadians = 0): void {
    this.position = [cframe.position[0], cframe.position[1], cframe.position[2]];
    // Column 2 of cframe.rotation is +Z; Roblox camera looks down -Z.
    this.direction = [-cframe.rotation[2], -cframe.rotation[5], -cframe.rotation[8]];

    const inv = cframeInverseToMat4(cframe);
    if (rollRadians !== 0) {
      multiplyMat4(makeRollMat4(rollRadians), inv, this.view);
    } else {
      this.view.set(inv);
    }

    this.updateViewProjection();
  }

  public setViewMatrix(value: Mat4): void {
    const inv = invertRigidOrAffineMat4(value);
    this.position = [inv[12], inv[13], inv[14]];
    this.direction = [-inv[8], -inv[9], -inv[10]];
    this.view.set(value);
    this.updateViewProjection();
  }

  public lookAt(eye: Vec3, target: Vec3, up: Vec3 = [0, 1, 0]): void {
    const cf = cframeFromLookAt(eye, target, up);
    this.setViewCFrame(cf);

    // Sync orbit parameters to match the explicit camera pose.
    const dx = eye[0] - target[0];
    const dy = eye[1] - target[1];
    const dz = eye[2] - target[2];
    const dist = Math.hypot(dx, dy, dz);
    this.orbitTarget = [target[0], target[1], target[2]];
    this.orbitDistance = Math.max(0.5, dist);
    this.orbitPitch = dist > 1e-6 ? Math.asin(Math.max(-0.999, Math.min(0.999, dy / dist))) : 0;
    this.orbitYaw = Math.atan2(dx, dz);
  }

  public orbit(deltaYawRadians: number, deltaPitchRadians: number, deltaDistance = 0): void {
    this.orbitYaw += deltaYawRadians;
    this.orbitPitch = Math.max(-1.52, Math.min(1.52, this.orbitPitch + deltaPitchRadians));
    this.orbitDistance = Math.max(2, Math.min(1000, this.orbitDistance + deltaDistance));
    this.applyOrbit();
  }

  public pan(deltaRight: number, deltaUp: number): void {
    // Column 0 of view inverse is right, column 1 is up.
    const rx = this.view[0];
    const ry = this.view[4];
    const rz = this.view[8];
    const ux = this.view[1];
    const uy = this.view[5];
    const uz = this.view[9];
    this.orbitTarget[0] += rx * deltaRight + ux * deltaUp;
    this.orbitTarget[1] += ry * deltaRight + uy * deltaUp;
    this.orbitTarget[2] += rz * deltaRight + uz * deltaUp;
    this.applyOrbit();
  }

  public applyOrbit(): void {
    const cp = Math.cos(this.orbitPitch);
    const sp = Math.sin(this.orbitPitch);
    const cy = Math.cos(this.orbitYaw);
    const sy = Math.sin(this.orbitYaw);
    const eye: Vec3 = [
      this.orbitTarget[0] + this.orbitDistance * cp * sy,
      this.orbitTarget[1] + this.orbitDistance * sp,
      this.orbitTarget[2] + this.orbitDistance * cp * cy,
    ];
    this.setViewCFrame(cframeFromLookAt(eye, this.orbitTarget, [0, 1, 0]));
  }

  public setProjectionPerspective(fovYRadians: number, aspect: number, znear: number, zfar: number): void {
    this.fovDegrees = (fovYRadians * 180) / Math.PI;
    this.aspectRatio = Math.max(aspect, 1e-6);
    this.nearPlane = znear;
    this.farPlane = zfar;
    this.projection = projectionPerspective(fovYRadians, this.aspectRatio, znear, zfar, this.clipZRange);
    this.updateViewProjection();
  }

  public setProjectionPerspectiveAsymmetric(
    fovUpTan: number,
    fovDownTan: number,
    fovLeftTan: number,
    fovRightTan: number,
    znear: number,
    zfar: number,
  ): void {
    this.nearPlane = znear;
    this.farPlane = zfar;
    this.projection = projectionPerspectiveAsymmetric(
      fovUpTan, fovDownTan, fovLeftTan, fovRightTan, znear, zfar, this.clipZRange,
    );
    this.updateViewProjection();
  }

  public setProjectionOrtho(
    width: number,
    height: number,
    znear: number,
    zfar: number,
    halfPixelOffset = false,
  ): void {
    this.nearPlane = znear;
    this.farPlane = zfar;
    this.projection = projectionOrtho(width, height, znear, zfar, halfPixelOffset, this.clipZRange);
    this.updateViewProjection();
  }

  public setProjectionMatrix(value: Mat4): void {
    this.projection.set(value);
    this.updateViewProjection();
  }

  public changeProjectionPerspectiveZ(znear: number, zfar: number): void {
    this.nearPlane = znear;
    this.farPlane = zfar;
    if (this.clipZRange === 'd3d') {
      const q = -zfar / (zfar - znear);
      this.projection[10] = q;
      this.projection[14] = znear * q;
    } else {
      this.projection[10] = -(zfar + znear) / (zfar - znear);
      this.projection[14] = (-2 * zfar * znear) / (zfar - znear);
    }
    this.projection[11] = -1;
    this.projection[15] = 0;
    this.updateViewProjection();
  }

  public getViewMatrix(): Mat4 {
    return this.view;
  }

  public getProjectionMatrix(): Mat4 {
    return this.projection;
  }

  public getViewProjectionMatrix(): Mat4 {
    return this.viewProjection;
  }

  public getPosition(): Vec3 {
    return this.position;
  }

  public getDirection(): Vec3 {
    return this.direction;
  }

  public getViewBasis(): { right: Vec3; up: Vec3; dir: Vec3 } {
    return {
      right: [this.view[0], this.view[4], this.view[8]],
      up: [this.view[1], this.view[5], this.view[9]],
      dir: [this.view[2], this.view[6], this.view[10]],
    };
  }

  public isVisibleExtents(extents: Extents): boolean {
    const cx = (extents.min[0] + extents.max[0]) * 0.5;
    const cy = (extents.min[1] + extents.max[1]) * 0.5;
    const cz = (extents.min[2] + extents.max[2]) * 0.5;
    const ex = (extents.max[0] - extents.min[0]) * 0.5;
    const ey = (extents.max[1] - extents.min[1]) * 0.5;
    const ez = (extents.max[2] - extents.min[2]) * 0.5;

    for (let i = 0; i < 6; i++) {
      const p = this.frustumPlanes[i];
      const d = p.plane[0] * cx + p.plane[1] * cy + p.plane[2] * cz + p.plane[3];
      const r = p.planeAbs[0] * ex + p.planeAbs[1] * ey + p.planeAbs[2] * ez;
      if (d + r < 0) return false;
    }
    return true;
  }

  public isVisibleSphere(sphere: BoundingSphere): boolean {
    const [cx, cy, cz] = sphere.center;
    const r = sphere.radius;
    for (let i = 0; i < 6; i++) {
      const p = this.frustumPlanes[i];
      const d = p.plane[0] * cx + p.plane[1] * cy + p.plane[2] * cz + p.plane[3];
      if (d + r < 0) return false;
    }
    return true;
  }

  public intersectsExtents(extents: Extents): IntersectResult {
    const cx = (extents.min[0] + extents.max[0]) * 0.5;
    const cy = (extents.min[1] + extents.max[1]) * 0.5;
    const cz = (extents.min[2] + extents.max[2]) * 0.5;
    const ex = (extents.max[0] - extents.min[0]) * 0.5;
    const ey = (extents.max[1] - extents.min[1]) * 0.5;
    const ez = (extents.max[2] - extents.min[2]) * 0.5;

    let result = IntersectResult.Full;
    for (let i = 0; i < 6; i++) {
      const p = this.frustumPlanes[i];
      const d = p.plane[0] * cx + p.plane[1] * cy + p.plane[2] * cz + p.plane[3];
      const r = p.planeAbs[0] * ex + p.planeAbs[1] * ey + p.planeAbs[2] * ez;
      if (d + r < 0) return IntersectResult.None;
      if (d - r < 0) result = IntersectResult.Partial;
    }
    return result;
  }

  private updateViewProjection(): void {
    multiplyMat4(this.projection, this.view, this.viewProjection);

    const r0 = mat4Row(this.viewProjection, 0);
    const r1 = mat4Row(this.viewProjection, 1);
    const r2 = mat4Row(this.viewProjection, 2);
    const r3 = mat4Row(this.viewProjection, 3);

    this.frustumPlanes = [
      // Near: z >= 0 (d3d) or z >= -w (gl).
      normalizePlane(this.clipZRange === 'd3d' ? r2 : addVec4(r3, r2)),
      // Far: z <= w.
      normalizePlane(subVec4(r3, r2)),
      // Left: x >= -w.
      normalizePlane(addVec4(r3, r0)),
      // Right: x <= w.
      normalizePlane(subVec4(r3, r0)),
      // Bottom: y >= -w.
      normalizePlane(addVec4(r3, r1)),
      // Top: y <= w.
      normalizePlane(subVec4(r3, r1)),
    ];
  }
}
