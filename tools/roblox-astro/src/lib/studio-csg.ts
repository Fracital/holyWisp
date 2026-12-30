// Pure TypeScript 3D BSP-tree CSG v3 solid modeling engine for Roblox Studio (/studio).
// Implements classic Naylor/evanw boolean mesh operations (Union, Subtract/Negate,
// Intersect, Separate) with zero external dependencies and WebGL2-ready buffers.

export const CSG_EPSILON = 1e-5;
export const CSG_DEFAULT_MAX_POLYGONS = 24_000;
export const CSG_DEFAULT_MAX_BSP_DEPTH = 512;

export interface CsgVec3 {
  x: number;
  y: number;
  z: number;
}

export interface CsgVertex {
  pos: CsgVec3;
  normal: CsgVec3;
  color?: [number, number, number];
}

export interface CsgPlane {
  normal: CsgVec3;
  w: number;
}

export interface CsgPolygonShared {
  color?: [number, number, number];
}

export interface CsgPolygon {
  vertices: CsgVertex[];
  plane: CsgPlane;
  shared?: CsgPolygonShared;
}

export interface CsgBounds {
  min: CsgVec3;
  max: CsgVec3;
  center: CsgVec3;
  size: CsgVec3;
}

export type CsgCollisionFidelity =
  | 'Default'
  | 'Hull'
  | 'Box'
  | 'PreciseConvexDecomposition';

export type CsgRenderFidelity = 'Automatic' | 'Precise' | 'Performance';

export type CsgFluidFidelity = 'UseCollisionGeometry' | 'Automatic' | 'Precise';

export type CsgPartOperationClass =
  | 'UnionOperation'
  | 'NegateOperation'
  | 'IntersectOperation';

export interface CsgPartOperationProperties {
  className: CsgPartOperationClass;
  name?: string;
  parentId?: number;
  usePartColor: boolean;
  smoothingAngle: number;
  collisionFidelity: CsgCollisionFidelity;
  renderFidelity: CsgRenderFidelity;
  fluidFidelity: CsgFluidFidelity;
  color: [number, number, number];
  material?: string;
  transparency?: number;
  reflectance?: number;
  anchored?: boolean;
  canCollide?: boolean;
  canTouch?: boolean;
  canQuery?: boolean;
  castShadow?: boolean;
  locked?: boolean;
  massless?: boolean;
  archivable?: boolean;
  collisionGroup?: string;
}

export interface CsgMesh {
  polygons: CsgPolygon[];
  bounds: CsgBounds;
  triangleCount: number;
  volume: number;
  color: [number, number, number];
  usePartColor: boolean;
  smoothingAngle?: number;
  collisionFidelity?: CsgCollisionFidelity;
  renderFidelity?: CsgRenderFidelity;
  fluidFidelity?: CsgFluidFidelity;
  origin?: CsgVec3;
  rotation?: CsgVec3;
  truncated?: boolean;
}

export interface CsgGlBuffers {
  positions: Float32Array;
  normals: Float32Array;
  colors: Float32Array;
  vertexCount: number;
  triangleCount: number;
}

export interface CsgIndexedGlBuffers extends CsgGlBuffers {
  indices: Uint32Array;
  indexCount: number;
}

export type CsgPartShape = 'Block' | 'Ball' | 'Cylinder' | 'Wedge' | 'CornerWedge' | 'Capsule';

export interface CsgPartInput {
  id: number;
  parentId?: number;
  name?: string;
  className: string;
  shape?: CsgPartShape;
  x: number;
  y: number;
  z: number;
  sx: number;
  sy: number;
  sz: number;
  rx?: number;
  ry?: number;
  rz?: number;
  r: number;
  g: number;
  b: number;
  material?: string;
  transparency?: number;
  reflectance?: number;
  anchored?: boolean;
  canCollide?: boolean;
  canTouch?: boolean;
  canQuery?: boolean;
  castShadow?: boolean;
  locked?: boolean;
  massless?: boolean;
  archivable?: boolean;
  collisionGroup?: string;
  usePartColor?: boolean;
  smoothingAngle?: number;
  collisionFidelity?: CsgCollisionFidelity;
  renderFidelity?: CsgRenderFidelity;
  fluidFidelity?: CsgFluidFidelity;
  negated?: boolean;
}

export type CsgOperationKind = 'union' | 'subtract' | 'intersect' | 'negate';

export interface CsgOperationRecord {
  opId: number;
  resultId: number;
  kind: CsgOperationKind;
  sources: CsgPartInput[];
  usePartColor: boolean;
  smoothingAngle: number;
  collisionFidelity: CsgCollisionFidelity;
  renderFidelity: CsgRenderFidelity;
  fluidFidelity: CsgFluidFidelity;
  color: [number, number, number];
  properties: CsgPartOperationProperties;
  createdAt: number;
}

export interface CsgLimits {
  maxPolygons?: number;
  maxBspDepth?: number;
}

export interface CsgOperationResult {
  mesh: CsgMesh;
  record: CsgOperationRecord;
}

export interface CsgBuildPartOptions {
  sphereSegments?: number;
  sphereStacks?: number;
  cylinderSegments?: number;
  cylinderAxis?: 'x' | 'y' | 'z';
}

// ---------------------------------------------------------------------------
// Vector math helpers
// ---------------------------------------------------------------------------

export function vec3(x: number, y: number, z: number): CsgVec3 {
  return { x, y, z };
}

export function vec3Clone(v: CsgVec3): CsgVec3 {
  return { x: v.x, y: v.y, z: v.z };
}

export function vec3Add(a: CsgVec3, b: CsgVec3): CsgVec3 {
  return { x: a.x + b.x, y: a.y + b.y, z: a.z + b.z };
}

export function vec3Sub(a: CsgVec3, b: CsgVec3): CsgVec3 {
  return { x: a.x - b.x, y: a.y - b.y, z: a.z - b.z };
}

export function vec3Scale(v: CsgVec3, s: number): CsgVec3 {
  return { x: v.x * s, y: v.y * s, z: v.z * s };
}

export function vec3Negate(v: CsgVec3): CsgVec3 {
  return { x: -v.x, y: -v.y, z: -v.z };
}

export function vec3Dot(a: CsgVec3, b: CsgVec3): number {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}

export function vec3Cross(a: CsgVec3, b: CsgVec3): CsgVec3 {
  return {
    x: a.y * b.z - a.z * b.y,
    y: a.z * b.x - a.x * b.z,
    z: a.x * b.y - a.y * b.x,
  };
}

export function vec3Length(v: CsgVec3): number {
  return Math.sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

export function vec3Normalize(v: CsgVec3): CsgVec3 {
  const len = vec3Length(v);
  if (len <= 1e-12) return { x: 0, y: 1, z: 0 };
  const inv = 1 / len;
  return { x: v.x * inv, y: v.y * inv, z: v.z * inv };
}

export function vec3Lerp(a: CsgVec3, b: CsgVec3, t: number): CsgVec3 {
  return {
    x: a.x + (b.x - a.x) * t,
    y: a.y + (b.y - a.y) * t,
    z: a.z + (b.z - a.z) * t,
  };
}

function lerpColor(
  a: [number, number, number] | undefined,
  b: [number, number, number] | undefined,
  t: number,
): [number, number, number] | undefined {
  if (!a || !b) return a ? [...a] : b ? [...b] : undefined;
  return [
    a[0] + (b[0] - a[0]) * t,
    a[1] + (b[1] - a[1]) * t,
    a[2] + (b[2] - a[2]) * t,
  ];
}

// Rotate a vector by Euler angles (rx = pitch, ry = yaw, rz = roll) in YXZ order.
function rotateVec3YXZ(v: CsgVec3, rx: number, ry: number, rz: number): CsgVec3 {
  let x = v.x;
  let y = v.y;
  let z = v.z;

  if (rz !== 0) {
    const cz = Math.cos(rz);
    const sz = Math.sin(rz);
    const nx = x * cz - y * sz;
    const ny = x * sz + y * cz;
    x = nx;
    y = ny;
  }
  if (rx !== 0) {
    const cx = Math.cos(rx);
    const sx = Math.sin(rx);
    const ny = y * cx - z * sx;
    const nz = y * sx + z * cx;
    y = ny;
    z = nz;
  }
  if (ry !== 0) {
    const cy = Math.cos(ry);
    const sy = Math.sin(ry);
    const nx = x * cy + z * sy;
    const nz = -x * sy + z * cy;
    x = nx;
    z = nz;
  }
  return { x, y, z };
}

// Inverse of rotateVec3YXZ: applies Ry(-ry), then Rx(-rx), then Rz(-rz).
function inverseRotateVec3YXZ(v: CsgVec3, rx: number, ry: number, rz: number): CsgVec3 {
  let x = v.x;
  let y = v.y;
  let z = v.z;

  if (ry !== 0) {
    const cy = Math.cos(-ry);
    const sy = Math.sin(-ry);
    const nx = x * cy + z * sy;
    const nz = -x * sy + z * cy;
    x = nx;
    z = nz;
  }
  if (rx !== 0) {
    const cx = Math.cos(-rx);
    const sx = Math.sin(-rx);
    const ny = y * cx - z * sx;
    const nz = y * sx + z * cx;
    y = ny;
    z = nz;
  }
  if (rz !== 0) {
    const cz = Math.cos(-rz);
    const sz = Math.sin(-rz);
    const nx = x * cz - y * sz;
    const ny = x * sz + y * cz;
    x = nx;
    y = ny;
  }
  return { x, y, z };
}

function cloneColor(color?: [number, number, number]): [number, number, number] | undefined {
  return color ? [color[0], color[1], color[2]] : undefined;
}

// ---------------------------------------------------------------------------
// Vertex, Plane, and Polygon primitives
// ---------------------------------------------------------------------------

export function cloneVertex(v: CsgVertex): CsgVertex {
  return {
    pos: vec3Clone(v.pos),
    normal: vec3Clone(v.normal),
    color: cloneColor(v.color),
  };
}

function flipVertex(v: CsgVertex): void {
  v.normal = vec3Negate(v.normal);
}

function interpolateVertex(a: CsgVertex, b: CsgVertex, t: number, fallbackNormal?: CsgVec3): CsgVertex {
  const lerpedN = vec3Lerp(a.normal, b.normal, t);
  const nLen = vec3Length(lerpedN);
  const normal =
    nLen > 1e-8
      ? vec3Scale(lerpedN, 1 / nLen)
      : fallbackNormal
        ? vec3Clone(fallbackNormal)
        : vec3Normalize(a.normal);
  return {
    pos: vec3Lerp(a.pos, b.pos, t),
    normal,
    color: lerpColor(a.color, b.color, t),
  };
}

export function planeFromPoints(a: CsgVec3, b: CsgVec3, c: CsgVec3): CsgPlane | null {
  const cross = vec3Cross(vec3Sub(b, a), vec3Sub(c, a));
  const len = vec3Length(cross);
  if (len <= 1e-10) return null;
  const normal = vec3Scale(cross, 1 / len);
  return { normal, w: vec3Dot(normal, a) };
}

function clonePlane(p: CsgPlane): CsgPlane {
  return { normal: vec3Clone(p.normal), w: p.w };
}

function flipPlane(p: CsgPlane): void {
  p.normal = vec3Negate(p.normal);
  p.w = -p.w;
}

function vec3DistSq(a: CsgVec3, b: CsgVec3): number {
  const dx = a.x - b.x;
  const dy = a.y - b.y;
  const dz = a.z - b.z;
  return dx * dx + dy * dy + dz * dz;
}

function dedupePolygonVertices(vertices: CsgVertex[]): CsgVertex[] {
  const n = vertices.length;
  if (n < 3) return [];
  const epsSq = CSG_EPSILON * CSG_EPSILON;
  const out: CsgVertex[] = [];
  for (let i = 0; i < n; i++) {
    const v = vertices[i];
    if (out.length === 0 || vec3DistSq(out[out.length - 1].pos, v.pos) > epsSq) {
      out.push(v);
    }
  }
  while (out.length > 1 && vec3DistSq(out[0].pos, out[out.length - 1].pos) <= epsSq) {
    out.pop();
  }
  return out;
}

function computePolygonArea2(vertices: CsgVertex[]): number {
  if (vertices.length < 3) return 0;
  let nx = 0;
  let ny = 0;
  let nz = 0;
  const v0 = vertices[0].pos;
  for (let i = 1; i < vertices.length - 1; i++) {
    const v1 = vertices[i].pos;
    const v2 = vertices[i + 1].pos;
    const ax = v1.x - v0.x;
    const ay = v1.y - v0.y;
    const az = v1.z - v0.z;
    const bx = v2.x - v0.x;
    const by = v2.y - v0.y;
    const bz = v2.z - v0.z;
    nx += ay * bz - az * by;
    ny += az * bx - ax * bz;
    nz += ax * by - ay * bx;
  }
  return Math.sqrt(nx * nx + ny * ny + nz * nz);
}

export function makePolygon(
  vertices: CsgVertex[],
  shared?: CsgPolygonShared,
  knownPlane?: CsgPlane,
): CsgPolygon | null {
  const cleaned = dedupePolygonVertices(vertices);
  if (cleaned.length < 3) return null;

  if (knownPlane) {
    if (computePolygonArea2(cleaned) <= 1e-10) return null;
    return {
      vertices: cleaned,
      plane: clonePlane(knownPlane),
      shared: shared ? { color: cloneColor(shared.color) } : undefined,
    };
  }

  // Newell's method gives a robust plane normal even when individual edge triples are nearly collinear.
  let nx = 0;
  let ny = 0;
  let nz = 0;
  let cx = 0;
  let cy = 0;
  let cz = 0;
  const n = cleaned.length;
  for (let i = 0; i < n; i++) {
    const cur = cleaned[i].pos;
    const nxt = cleaned[(i + 1) % n].pos;
    nx += (cur.y - nxt.y) * (cur.z + nxt.z);
    ny += (cur.z - nxt.z) * (cur.x + nxt.x);
    nz += (cur.x - nxt.x) * (cur.y + nxt.y);
    cx += cur.x;
    cy += cur.y;
    cz += cur.z;
  }
  const len = Math.sqrt(nx * nx + ny * ny + nz * nz);
  if (len <= 1e-10) return null;
  const inv = 1 / len;
  const normal = vec3(nx * inv, ny * inv, nz * inv);
  const w = (normal.x * cx + normal.y * cy + normal.z * cz) / n;
  return {
    vertices: cleaned,
    plane: { normal, w },
    shared: shared ? { color: cloneColor(shared.color) } : undefined,
  };
}

export function clonePolygon(poly: CsgPolygon): CsgPolygon {
  return {
    vertices: poly.vertices.map(cloneVertex),
    plane: clonePlane(poly.plane),
    shared: poly.shared ? { color: cloneColor(poly.shared.color) } : undefined,
  };
}

function flipPolygon(poly: CsgPolygon): void {
  poly.vertices.reverse();
  for (let i = 0; i < poly.vertices.length; i++) {
    flipVertex(poly.vertices[i]);
  }
  flipPlane(poly.plane);
}

const COPLANAR = 0;
const FRONT = 1;
const BACK = 2;
const SPANNING = 3;

// Reusable scratch buffer for vertex classifications in non-reentrant splitPolygon().
let splitTypesScratch = new Uint8Array(64);
let splitDistScratch = new Float64Array(64);

function ensureSplitScratch(n: number): void {
  if (n > splitTypesScratch.length) {
    const nextCap = Math.max(n, splitTypesScratch.length * 2);
    splitTypesScratch = new Uint8Array(nextCap);
    splitDistScratch = new Float64Array(nextCap);
  }
}

function splitPolygon(
  plane: CsgPlane,
  polygon: CsgPolygon,
  coplanarFront: CsgPolygon[],
  coplanarBack: CsgPolygon[],
  front: CsgPolygon[],
  back: CsgPolygon[],
): void {
  const verts = polygon.vertices;
  const n = verts.length;
  const pn = plane.normal;
  const pnx = pn.x;
  const pny = pn.y;
  const pnz = pn.z;
  const pw = plane.w;

  ensureSplitScratch(n);
  const types = splitTypesScratch;
  const dists = splitDistScratch;
  let polygonType = 0;

  for (let i = 0; i < n; i++) {
    const p = verts[i].pos;
    const t = pnx * p.x + pny * p.y + pnz * p.z - pw;
    dists[i] = t;
    const type = t < -CSG_EPSILON ? BACK : t > CSG_EPSILON ? FRONT : COPLANAR;
    polygonType |= type;
    types[i] = type;
  }

  switch (polygonType) {
    case COPLANAR: {
      const fn = polygon.plane.normal;
      if (pnx * fn.x + pny * fn.y + pnz * fn.z > 0) {
        coplanarFront.push(polygon);
      } else {
        coplanarBack.push(polygon);
      }
      break;
    }
    case FRONT:
      front.push(polygon);
      break;
    case BACK:
      back.push(polygon);
      break;
    case SPANNING: {
      const f: CsgVertex[] = [];
      const b: CsgVertex[] = [];
      for (let i = 0; i < n; i++) {
        const j = (i + 1) % n;
        const ti = types[i];
        const tj = types[j];
        const vi = verts[i];
        const vj = verts[j];
        if (ti !== BACK) f.push(vi);
        if (ti !== FRONT) b.push(ti !== BACK ? cloneVertex(vi) : vi);
        if ((ti | tj) === SPANNING) {
          const di = dists[i];
          const dj = dists[j];
          const denom = dj - di;
          if (Math.abs(denom) > 1e-12) {
            const t = -di / denom;
            const v = interpolateVertex(vi, vj, t < 0 ? 0 : t > 1 ? 1 : t, polygon.plane.normal);
            f.push(v);
            b.push(cloneVertex(v));
          }
        }
      }
      if (f.length >= 3) {
        const fp = makePolygon(f, polygon.shared, polygon.plane);
        if (fp) front.push(fp);
      }
      if (b.length >= 3) {
        const bp = makePolygon(b, polygon.shared, polygon.plane);
        if (bp) back.push(bp);
      }
      break;
    }
  }
}

// ---------------------------------------------------------------------------
// BSP Tree with polygon budget and depth guard
// ---------------------------------------------------------------------------

interface BspBudget {
  maxPolygons: number;
  maxDepth: number;
  polygonCount: number;
  truncated: boolean;
}

function classifyPolygonAgainstPlane(plane: CsgPlane, polygon: CsgPolygon): number {
  let polygonType = 0;
  const pn = plane.normal;
  const pnx = pn.x;
  const pny = pn.y;
  const pnz = pn.z;
  const pw = plane.w;
  const verts = polygon.vertices;
  for (let i = 0; i < verts.length; i++) {
    const p = verts[i].pos;
    const t = pnx * p.x + pny * p.y + pnz * p.z - pw;
    if (t < -CSG_EPSILON) polygonType |= BACK;
    else if (t > CSG_EPSILON) polygonType |= FRONT;
    if (polygonType === SPANNING) return SPANNING;
  }
  return polygonType;
}

function chooseSplittingPlane(polygons: CsgPolygon[]): CsgPlane {
  const n = polygons.length;
  if (n <= 4) return clonePlane(polygons[0].plane);

  const maxCandidates = Math.min(n, 12);
  const step = Math.max(1, Math.floor(n / maxCandidates));
  const evalStep = n > 64 ? Math.max(1, Math.floor(n / 64)) : 1;

  let bestPlane = polygons[0].plane;
  let bestScore = Infinity;

  for (let c = 0; c < n; c += step) {
    const candidate = polygons[c].plane;
    let frontCount = 0;
    let backCount = 0;
    let splitCount = 0;
    for (let i = 0; i < n; i += evalStep) {
      const cls = classifyPolygonAgainstPlane(candidate, polygons[i]);
      if (cls === FRONT) frontCount++;
      else if (cls === BACK) backCount++;
      else if (cls === SPANNING) splitCount++;
    }
    const score = splitCount * 3 + Math.abs(frontCount - backCount);
    if (score < bestScore) {
      bestScore = score;
      bestPlane = candidate;
      if (score === 0) break;
    }
  }

  return clonePlane(bestPlane);
}

class CsgNode {
  plane: CsgPlane | null = null;
  front: CsgNode | null = null;
  back: CsgNode | null = null;
  polygons: CsgPolygon[] = [];

  constructor(polygons?: CsgPolygon[], budget?: BspBudget, depth = 0) {
    if (polygons && polygons.length > 0) {
      this.build(polygons, budget, depth);
    }
  }

  clone(): CsgNode {
    const root = new CsgNode();
    const stack: Array<[CsgNode, CsgNode]> = [[this, root]];
    while (stack.length > 0) {
      const [src, dst] = stack.pop()!;
      dst.plane = src.plane ? clonePlane(src.plane) : null;
      dst.polygons = src.polygons.map(clonePolygon);
      if (src.back) {
        dst.back = new CsgNode();
        stack.push([src.back, dst.back]);
      }
      if (src.front) {
        dst.front = new CsgNode();
        stack.push([src.front, dst.front]);
      }
    }
    return root;
  }

  invert(): void {
    const stack: CsgNode[] = [this];
    while (stack.length > 0) {
      const node = stack.pop()!;
      for (let i = 0; i < node.polygons.length; i++) {
        flipPolygon(node.polygons[i]);
      }
      if (node.plane) flipPlane(node.plane);
      const tmp = node.front;
      node.front = node.back;
      node.back = tmp;
      if (node.back) stack.push(node.back);
      if (node.front) stack.push(node.front);
    }
  }

  clipPolygons(polygons: CsgPolygon[], budget?: BspBudget): CsgPolygon[] {
    if (!this.plane || polygons.length === 0) return polygons.slice();
    const out: CsgPolygon[] = [];
    const stack: Array<[CsgNode, CsgPolygon[]]> = [[this, polygons]];
    const clipLimit = budget ? budget.maxPolygons * 2 : Infinity;
    while (stack.length > 0) {
      const [node, polys] = stack.pop()!;
      if (!node.plane || polys.length === 0) {
        for (let i = 0; i < polys.length; i++) out.push(polys[i]);
        continue;
      }
      // Single-polygon fast path avoids allocating front/back arrays for leaf traversals.
      if (polys.length === 1 && !node.front && !node.back) {
        const backDrop: CsgPolygon[] = [];
        splitPolygon(node.plane, polys[0], out, backDrop, out, backDrop);
        if (budget && out.length > clipLimit) {
          budget.truncated = true;
          break;
        }
        continue;
      }
      const front: CsgPolygon[] = [];
      const back: CsgPolygon[] = [];
      let hitLimit = false;
      for (let i = 0; i < polys.length; i++) {
        splitPolygon(node.plane, polys[i], front, back, front, back);
        if (budget && out.length + front.length + back.length > clipLimit) {
          budget.truncated = true;
          hitLimit = true;
          break;
        }
      }
      if (node.back && back.length > 0 && !hitLimit) {
        stack.push([node.back, back]);
      }
      if (front.length > 0) {
        if (node.front && !hitLimit) {
          stack.push([node.front, front]);
        } else {
          for (let i = 0; i < front.length; i++) out.push(front[i]);
        }
      }
      if (hitLimit) break;
    }
    return out;
  }

  clipTo(bsp: CsgNode, budget?: BspBudget): void {
    const stack: CsgNode[] = [this];
    while (stack.length > 0) {
      const node = stack.pop()!;
      node.polygons = bsp.clipPolygons(node.polygons, budget);
      if (node.back) stack.push(node.back);
      if (node.front) stack.push(node.front);
    }
  }

  allPolygons(): CsgPolygon[] {
    const out: CsgPolygon[] = [];
    const stack: CsgNode[] = [this];
    while (stack.length > 0) {
      const node = stack.pop()!;
      for (let i = 0; i < node.polygons.length; i++) {
        out.push(node.polygons[i]);
      }
      if (node.back) stack.push(node.back);
      if (node.front) stack.push(node.front);
    }
    return out;
  }

  build(polygons: CsgPolygon[], budget?: BspBudget, initialDepth = 0): void {
    if (polygons.length === 0) return;
    const stack: Array<[CsgNode, CsgPolygon[], number]> = [[this, polygons, initialDepth]];
    while (stack.length > 0) {
      const [node, polys, depth] = stack.pop()!;
      if (polys.length === 0) continue;
      if (budget) {
        if (depth >= budget.maxDepth || budget.polygonCount >= budget.maxPolygons) {
          budget.truncated = true;
          const room = Math.max(0, budget.maxPolygons - budget.polygonCount);
          for (let i = 0; i < Math.min(room, polys.length); i++) {
            node.polygons.push(polys[i]);
            budget.polygonCount++;
          }
          continue;
        }
      }

      if (!node.plane) {
        node.plane = chooseSplittingPlane(polys);
      }
      const front: CsgPolygon[] = [];
      const back: CsgPolygon[] = [];
      const prevCount = node.polygons.length;
      for (let i = 0; i < polys.length; i++) {
        if (budget && budget.polygonCount + (node.polygons.length - prevCount) >= budget.maxPolygons) {
          budget.truncated = true;
          break;
        }
        splitPolygon(node.plane, polys[i], node.polygons, node.polygons, front, back);
      }
      if (budget) {
        budget.polygonCount += node.polygons.length - prevCount;
      }
      if (back.length > 0) {
        if (!node.back) node.back = new CsgNode();
        stack.push([node.back, back, depth + 1]);
      }
      if (front.length > 0) {
        if (!node.front) node.front = new CsgNode();
        stack.push([node.front, front, depth + 1]);
      }
    }
  }
}

function makeBudget(limits?: CsgLimits): BspBudget {
  return {
    maxPolygons: Math.max(64, limits?.maxPolygons ?? CSG_DEFAULT_MAX_POLYGONS),
    maxDepth: Math.max(8, limits?.maxBspDepth ?? CSG_DEFAULT_MAX_BSP_DEPTH),
    polygonCount: 0,
    truncated: false,
  };
}

// ---------------------------------------------------------------------------
// Mesh metrics and WebGL2 buffer builder
// ---------------------------------------------------------------------------

export function computeMeshBounds(polygons: CsgPolygon[]): CsgBounds {
  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;

  for (let i = 0; i < polygons.length; i++) {
    const verts = polygons[i].vertices;
    for (let j = 0; j < verts.length; j++) {
      const p = verts[j].pos;
      if (!Number.isFinite(p.x) || !Number.isFinite(p.y) || !Number.isFinite(p.z)) continue;
      if (p.x < minX) minX = p.x;
      if (p.y < minY) minY = p.y;
      if (p.z < minZ) minZ = p.z;
      if (p.x > maxX) maxX = p.x;
      if (p.y > maxY) maxY = p.y;
      if (p.z > maxZ) maxZ = p.z;
    }
  }

  if (!Number.isFinite(minX)) {
    const zero = vec3(0, 0, 0);
    return { min: zero, max: vec3Clone(zero), center: vec3Clone(zero), size: vec3Clone(zero) };
  }

  return {
    min: vec3(minX, minY, minZ),
    max: vec3(maxX, maxY, maxZ),
    center: vec3((minX + maxX) * 0.5, (minY + maxY) * 0.5, (minZ + maxZ) * 0.5),
    size: vec3(maxX - minX, maxY - minY, maxZ - minZ),
  };
}

export function countMeshTriangles(polygons: CsgPolygon[]): number {
  let total = 0;
  for (let i = 0; i < polygons.length; i++) {
    const n = polygons[i].vertices.length;
    if (n >= 3) total += n - 2;
  }
  return total;
}

// Signed volume via divergence theorem: sum of v0 . (v1 x v2) / 6 over fan triangles.
export function computeMeshVolume(polygons: CsgPolygon[]): number {
  let sum6 = 0;
  for (let i = 0; i < polygons.length; i++) {
    const verts = polygons[i].vertices;
    if (verts.length < 3) continue;
    const v0 = verts[0].pos;
    for (let j = 1; j < verts.length - 1; j++) {
      const v1 = verts[j].pos;
      const v2 = verts[j + 1].pos;
      sum6 += vec3Dot(v0, vec3Cross(v1, v2));
    }
  }
  return sum6 / 6;
}

// Total exterior surface area over all fan triangles.
export function computeMeshSurfaceArea(polygons: CsgPolygon[]): number {
  let area2 = 0;
  for (let i = 0; i < polygons.length; i++) {
    area2 += computePolygonArea2(polygons[i].vertices);
  }
  return area2 * 0.5;
}

// Exact volumetric center of mass via signed tetrahedron decomposition.
// Falls back to bounding-box center when volume is near zero.
export function computeMeshCenterOfMass(polygons: CsgPolygon[]): CsgVec3 {
  let sumVol6 = 0;
  let cx = 0;
  let cy = 0;
  let cz = 0;
  for (let i = 0; i < polygons.length; i++) {
    const verts = polygons[i].vertices;
    if (verts.length < 3) continue;
    const v0 = verts[0].pos;
    for (let j = 1; j < verts.length - 1; j++) {
      const v1 = verts[j].pos;
      const v2 = verts[j + 1].pos;
      const v6 = vec3Dot(v0, vec3Cross(v1, v2));
      sumVol6 += v6;
      cx += v6 * (v0.x + v1.x + v2.x);
      cy += v6 * (v0.y + v1.y + v2.y);
      cz += v6 * (v0.z + v1.z + v2.z);
    }
  }
  if (Math.abs(sumVol6) <= 1e-10) {
    return computeMeshBounds(polygons).center;
  }
  const inv = 1 / (4 * sumVol6);
  return vec3(cx * inv, cy * inv, cz * inv);
}

export interface CsgInertiaTensor {
  mass: number;
  centerOfMass: CsgVec3;
  // Symmetric 3x3 inertia tensor about centerOfMass: [Ixx, Iyy, Izz, Ixy, Ixz, Iyz]
  ixx: number;
  iyy: number;
  izz: number;
  ixy: number;
  ixz: number;
  iyz: number;
}

// Exact inertia tensor about center of mass for a uniform-density closed CSG solid
// via signed tetrahedron integration (Tonon 2004). Matches Roblox BasePart physical properties.
export function computeMeshInertiaTensor(
  polygons: CsgPolygon[],
  density = 1,
): CsgInertiaTensor {
  const safeDensity = Math.max(0, finiteOr(density, 1));
  const com = computeMeshCenterOfMass(polygons);
  let volume = 0;
  let intXX = 0;
  let intYY = 0;
  let intZZ = 0;
  let intXY = 0;
  let intXZ = 0;
  let intYZ = 0;

  for (let i = 0; i < polygons.length; i++) {
    const verts = polygons[i].vertices;
    if (verts.length < 3) continue;
    const x1 = verts[0].pos.x - com.x;
    const y1 = verts[0].pos.y - com.y;
    const z1 = verts[0].pos.z - com.z;
    for (let j = 1; j < verts.length - 1; j++) {
      const x2 = verts[j].pos.x - com.x;
      const y2 = verts[j].pos.y - com.y;
      const z2 = verts[j].pos.z - com.z;
      const x3 = verts[j + 1].pos.x - com.x;
      const y3 = verts[j + 1].pos.y - com.y;
      const z3 = verts[j + 1].pos.z - com.z;

      // Signed determinant = 6 * signed volume of tetrahedron (0, v1, v2, v3)
      const detJ =
        x1 * (y2 * z3 - y3 * z2) -
        y1 * (x2 * z3 - x3 * z2) +
        z1 * (x2 * y3 - x3 * y2);
      volume += detJ / 6;

      intXX += detJ * (x1 * x1 + x2 * x2 + x3 * x3 + x1 * x2 + x1 * x3 + x2 * x3);
      intYY += detJ * (y1 * y1 + y2 * y2 + y3 * y3 + y1 * y2 + y1 * y3 + y2 * y3);
      intZZ += detJ * (z1 * z1 + z2 * z2 + z3 * z3 + z1 * z2 + z1 * z3 + z2 * z3);
      intXY += detJ * (
        2 * x1 * y1 + 2 * x2 * y2 + 2 * x3 * y3 +
        x1 * y2 + x2 * y1 + x1 * y3 + x3 * y1 + x2 * y3 + x3 * y2
      );
      intXZ += detJ * (
        2 * x1 * z1 + 2 * x2 * z2 + 2 * x3 * z3 +
        x1 * z2 + x2 * z1 + x1 * z3 + x3 * z1 + x2 * z3 + x3 * z2
      );
      intYZ += detJ * (
        2 * y1 * z1 + 2 * y2 * z2 + 2 * y3 * z3 +
        y1 * z2 + y2 * z1 + y1 * z3 + y3 * z1 + y2 * z3 + y3 * z2
      );
    }
  }

  const inv60 = safeDensity / 60;
  const inv120 = safeDensity / 120;
  const xx = intXX * inv60;
  const yy = intYY * inv60;
  const zz = intZZ * inv60;
  return {
    mass: Math.max(0, volume) * safeDensity,
    centerOfMass: com,
    ixx: yy + zz,
    iyy: xx + zz,
    izz: xx + yy,
    ixy: -intXY * inv120,
    ixz: -intXZ * inv120,
    iyz: -intYZ * inv120,
  };
}

export interface CsgRaycastHit {
  distance: number;
  point: CsgVec3;
  normal: CsgVec3;
  polygonIndex: number;
}

function rayIntersectsBounds(
  origin: CsgVec3,
  dir: CsgVec3,
  bounds: CsgBounds,
  maxDistance: number,
): boolean {
  let tmin = 0;
  let tmax = maxDistance;
  const axes: Array<[number, number, number, number]> = [
    [origin.x, dir.x, bounds.min.x - CSG_EPSILON, bounds.max.x + CSG_EPSILON],
    [origin.y, dir.y, bounds.min.y - CSG_EPSILON, bounds.max.y + CSG_EPSILON],
    [origin.z, dir.z, bounds.min.z - CSG_EPSILON, bounds.max.z + CSG_EPSILON],
  ];
  for (let i = 0; i < 3; i++) {
    const [o, d, bmin, bmax] = axes[i];
    if (Math.abs(d) <= 1e-12) {
      if (o < bmin || o > bmax) return false;
    } else {
      const invD = 1 / d;
      let t1 = (bmin - o) * invD;
      let t2 = (bmax - o) * invD;
      if (t1 > t2) {
        const tmp = t1;
        t1 = t2;
        t2 = tmp;
      }
      if (t1 > tmin) tmin = t1;
      if (t2 < tmax) tmax = t2;
      if (tmin > tmax) return false;
    }
  }
  return true;
}

// Moller-Trumbore ray-triangle intersection against a CSG mesh (respects holes & concavities).
export function raycastCsgMesh(
  mesh: CsgMesh,
  origin: CsgVec3,
  direction: CsgVec3,
  maxDistanceOrOptions: number | { maxDistance?: number; backfaceCull?: boolean } = Infinity,
): CsgRaycastHit | null {
  if (mesh.polygons.length === 0) return null;
  const maxDistance =
    typeof maxDistanceOrOptions === 'number'
      ? maxDistanceOrOptions
      : (maxDistanceOrOptions?.maxDistance ?? Infinity);
  const backfaceCull =
    typeof maxDistanceOrOptions === 'object' && Boolean(maxDistanceOrOptions?.backfaceCull);
  const dirLen = vec3Length(direction);
  if (dirLen <= 1e-12) return null;
  const dir = vec3Scale(direction, 1 / dirLen);
  if (!rayIntersectsBounds(origin, dir, mesh.bounds, maxDistance)) return null;

  let bestT = maxDistance;
  let bestPolyIdx = -1;
  let bestNormal: CsgVec3 | null = null;

  for (let i = 0; i < mesh.polygons.length; i++) {
    const poly = mesh.polygons[i];
    const verts = poly.vertices;
    if (verts.length < 3) continue;
    const p0 = verts[0].pos;
    for (let j = 1; j < verts.length - 1; j++) {
      const p1 = verts[j].pos;
      const p2 = verts[j + 1].pos;

      const e1x = p1.x - p0.x;
      const e1y = p1.y - p0.y;
      const e1z = p1.z - p0.z;
      const e2x = p2.x - p0.x;
      const e2y = p2.y - p0.y;
      const e2z = p2.z - p0.z;

      const hx = dir.y * e2z - dir.z * e2y;
      const hy = dir.z * e2x - dir.x * e2z;
      const hz = dir.x * e2y - dir.y * e2x;
      const det = e1x * hx + e1y * hy + e1z * hz;
      if (backfaceCull ? det <= 1e-10 : Math.abs(det) <= 1e-10) continue;

      const invDet = 1 / det;
      const sx = origin.x - p0.x;
      const sy = origin.y - p0.y;
      const sz = origin.z - p0.z;
      const u = (sx * hx + sy * hy + sz * hz) * invDet;
      if (u < -1e-6 || u > 1 + 1e-6) continue;

      const qx = sy * e1z - sz * e1y;
      const qy = sz * e1x - sx * e1z;
      const qz = sx * e1y - sy * e1x;
      const v = (dir.x * qx + dir.y * qy + dir.z * qz) * invDet;
      if (v < -1e-6 || u + v > 1 + 1e-6) continue;

      const t = (e2x * qx + e2y * qy + e2z * qz) * invDet;
      if (t >= 1e-6 && t < bestT) {
        bestT = t;
        bestPolyIdx = i;
        bestNormal = det > 0 ? vec3Clone(poly.plane.normal) : vec3Negate(poly.plane.normal);
      }
    }
  }

  if (bestPolyIdx < 0 || !bestNormal) return null;
  return {
    distance: bestT,
    point: vec3(
      origin.x + dir.x * bestT,
      origin.y + dir.y * bestT,
      origin.z + dir.z * bestT,
    ),
    normal: bestNormal,
    polygonIndex: bestPolyIdx,
  };
}

// Point-in-solid test for closed CSG meshes using an irrational-slope ray parity check.
export function pointInCsgMesh(mesh: CsgMesh, point: CsgVec3): boolean {
  if (mesh.polygons.length === 0) return false;
  const b = mesh.bounds;
  if (
    point.x < b.min.x - CSG_EPSILON || point.x > b.max.x + CSG_EPSILON ||
    point.y < b.min.y - CSG_EPSILON || point.y > b.max.y + CSG_EPSILON ||
    point.z < b.min.z - CSG_EPSILON || point.z > b.max.z + CSG_EPSILON
  ) {
    return false;
  }
  // Irrational-ratio direction avoids hitting axis-aligned edges/vertices.
  const dir = vec3Normalize(vec3(1, 0.37192837, 0.19283746));
  let hits = 0;
  for (let i = 0; i < mesh.polygons.length; i++) {
    const verts = mesh.polygons[i].vertices;
    if (verts.length < 3) continue;
    const p0 = verts[0].pos;
    for (let j = 1; j < verts.length - 1; j++) {
      const p1 = verts[j].pos;
      const p2 = verts[j + 1].pos;
      const e1x = p1.x - p0.x;
      const e1y = p1.y - p0.y;
      const e1z = p1.z - p0.z;
      const e2x = p2.x - p0.x;
      const e2y = p2.y - p0.y;
      const e2z = p2.z - p0.z;
      const hx = dir.y * e2z - dir.z * e2y;
      const hy = dir.z * e2x - dir.x * e2z;
      const hz = dir.x * e2y - dir.y * e2x;
      const det = e1x * hx + e1y * hy + e1z * hz;
      if (Math.abs(det) <= 1e-10) continue;
      const invDet = 1 / det;
      const sx = point.x - p0.x;
      const sy = point.y - p0.y;
      const sz = point.z - p0.z;
      const u = (sx * hx + sy * hy + sz * hz) * invDet;
      if (u < 0 || u > 1) continue;
      const qx = sy * e1z - sz * e1y;
      const qy = sz * e1x - sx * e1z;
      const qz = sx * e1y - sy * e1x;
      const v = (dir.x * qx + dir.y * qy + dir.z * qz) * invDet;
      if (v < 0 || u + v > 1) continue;
      const t = (e2x * qx + e2y * qy + e2z * qz) * invDet;
      if (t > 1e-6) hits++;
    }
  }
  return (hits & 1) === 1;
}

export function clampSmoothingAngle(angleDeg: number | undefined): number {
  if (typeof angleDeg !== 'number' || !Number.isFinite(angleDeg)) return 0;
  return Math.max(0, Math.min(180, angleDeg));
}

export interface CsgMeshMetadata {
  smoothingAngle?: number;
  collisionFidelity?: CsgCollisionFidelity;
  renderFidelity?: CsgRenderFidelity;
  fluidFidelity?: CsgFluidFidelity;
  origin?: CsgVec3;
  rotation?: CsgVec3;
}

export function createCsgMesh(
  polygons: CsgPolygon[],
  color: [number, number, number] = [163 / 255, 162 / 255, 165 / 255],
  usePartColor = false,
  truncated = false,
  metadata?: CsgMeshMetadata,
): CsgMesh {
  return {
    polygons,
    bounds: computeMeshBounds(polygons),
    triangleCount: countMeshTriangles(polygons),
    volume: computeMeshVolume(polygons),
    color: [color[0], color[1], color[2]],
    usePartColor,
    smoothingAngle: metadata?.smoothingAngle !== undefined ? clampSmoothingAngle(metadata.smoothingAngle) : 0,
    collisionFidelity: metadata?.collisionFidelity ?? 'Default',
    renderFidelity: metadata?.renderFidelity ?? 'Automatic',
    fluidFidelity: metadata?.fluidFidelity ?? 'UseCollisionGeometry',
    origin: metadata?.origin ? vec3Clone(metadata.origin) : undefined,
    rotation: metadata?.rotation ? vec3Clone(metadata.rotation) : undefined,
    truncated: truncated || undefined,
  };
}

function quantizePosKey(p: CsgVec3): string {
  const qx = Math.round(p.x * 1e4);
  const qy = Math.round(p.y * 1e4);
  const qz = Math.round(p.z * 1e4);
  return `${qx},${qy},${qz}`;
}

// Recompute vertex normals using Roblox Studio PartOperation.SmoothingAngle (degrees 0..180).
// Adjacent triangles sharing a vertex position are smoothed together when their face normal
// dihedral angle is <= smoothingAngleDeg; hard edges above the threshold stay crisp.
export function applySmoothingAngle(mesh: CsgMesh, smoothingAngleDeg: number): CsgMesh {
  const clamped = clampSmoothingAngle(smoothingAngleDeg);
  const cosThreshold = Math.cos((clamped * Math.PI) / 180) - 1e-6;
  const polys = mesh.polygons.map(clonePolygon);

  interface FaceRef {
    normal: CsgVec3;
    weight: number;
  }

  const byPos = new Map<string, FaceRef[]>();
  const polyKeys: string[][] = new Array(polys.length);
  for (let i = 0; i < polys.length; i++) {
    const poly = polys[i];
    const weight = Math.max(1e-8, computePolygonArea2(poly.vertices) * 0.5);
    const ref: FaceRef = { normal: poly.plane.normal, weight };
    const keys = new Array<string>(poly.vertices.length);
    for (let j = 0; j < poly.vertices.length; j++) {
      const key = quantizePosKey(poly.vertices[j].pos);
      keys[j] = key;
      let list = byPos.get(key);
      if (!list) {
        list = [];
        byPos.set(key, list);
      }
      list.push(ref);
    }
    polyKeys[i] = keys;
  }

  for (let i = 0; i < polys.length; i++) {
    const poly = polys[i];
    const fn = poly.plane.normal;
    const keys = polyKeys[i];
    for (let j = 0; j < poly.vertices.length; j++) {
      const v = poly.vertices[j];
      if (clamped <= 0) {
        v.normal = vec3Clone(fn);
        continue;
      }
      const list = byPos.get(keys[j]);
      if (!list || list.length <= 1) {
        v.normal = vec3Clone(fn);
        continue;
      }
      let sx = 0;
      let sy = 0;
      let sz = 0;
      for (let k = 0; k < list.length; k++) {
        const ref = list[k];
        if (vec3Dot(fn, ref.normal) >= cosThreshold) {
          sx += ref.normal.x * ref.weight;
          sy += ref.normal.y * ref.weight;
          sz += ref.normal.z * ref.weight;
        }
      }
      const len = Math.sqrt(sx * sx + sy * sy + sz * sz);
      v.normal = len > 1e-10 ? vec3(sx / len, sy / len, sz / len) : vec3Clone(fn);
    }
  }

  return createCsgMesh(polys, mesh.color, mesh.usePartColor, Boolean(mesh.truncated), {
    smoothingAngle: clamped,
    collisionFidelity: mesh.collisionFidelity,
    renderFidelity: mesh.renderFidelity,
    fluidFidelity: mesh.fluidFidelity,
  });
}

// Build flat Float32Array position, normal, and RGB color buffers for direct WebGL2 VBO upload.
// Pre-allocates typed arrays directly with zero per-triangle object allocations.
export function buildGlBuffers(mesh: CsgMesh): CsgGlBuffers {
  const sourceMesh =
    typeof mesh.smoothingAngle === 'number' && mesh.smoothingAngle > 0
      ? applySmoothingAngle(mesh, mesh.smoothingAngle)
      : mesh;
  const maxTris = countMeshTriangles(sourceMesh.polygons);
  if (maxTris === 0) {
    return {
      positions: new Float32Array(0),
      normals: new Float32Array(0),
      colors: new Float32Array(0),
      vertexCount: 0,
      triangleCount: 0,
    };
  }

  const positions = new Float32Array(maxTris * 9);
  const normals = new Float32Array(maxTris * 9);
  const colors = new Float32Array(maxTris * 9);
  let outIdx = 0;

  const fallbackColor = sourceMesh.color;
  const forceColor = sourceMesh.usePartColor;

  for (let i = 0; i < sourceMesh.polygons.length; i++) {
    const poly = sourceMesh.polygons[i];
    const verts = poly.vertices;
    const vLen = verts.length;
    if (vLen < 3) continue;
    const sharedColor = poly.shared?.color;
    const v0 = verts[0];
    const p0 = v0.pos;
    for (let j = 1; j < vLen - 1; j++) {
      const v1 = verts[j];
      const v2 = verts[j + 1];
      const p1 = v1.pos;
      const p2 = v2.pos;

      // Scalar cross product magnitude check to skip degenerate zero-area triangles.
      const ax = p1.x - p0.x;
      const ay = p1.y - p0.y;
      const az = p1.z - p0.z;
      const bx = p2.x - p0.x;
      const by = p2.y - p0.y;
      const bz = p2.z - p0.z;
      const cx = ay * bz - az * by;
      const cy = az * bx - ax * bz;
      const cz = ax * by - ay * bx;
      if (cx * cx + cy * cy + cz * cz <= 1e-20) continue;

      const c0 = forceColor ? fallbackColor : v0.color ?? sharedColor ?? fallbackColor;
      const c1 = forceColor ? fallbackColor : v1.color ?? sharedColor ?? fallbackColor;
      const c2 = forceColor ? fallbackColor : v2.color ?? sharedColor ?? fallbackColor;

      positions[outIdx] = p0.x;
      positions[outIdx + 1] = p0.y;
      positions[outIdx + 2] = p0.z;
      normals[outIdx] = v0.normal.x;
      normals[outIdx + 1] = v0.normal.y;
      normals[outIdx + 2] = v0.normal.z;
      colors[outIdx] = c0[0];
      colors[outIdx + 1] = c0[1];
      colors[outIdx + 2] = c0[2];

      positions[outIdx + 3] = p1.x;
      positions[outIdx + 4] = p1.y;
      positions[outIdx + 5] = p1.z;
      normals[outIdx + 3] = v1.normal.x;
      normals[outIdx + 4] = v1.normal.y;
      normals[outIdx + 5] = v1.normal.z;
      colors[outIdx + 3] = c1[0];
      colors[outIdx + 4] = c1[1];
      colors[outIdx + 5] = c1[2];

      positions[outIdx + 6] = p2.x;
      positions[outIdx + 7] = p2.y;
      positions[outIdx + 8] = p2.z;
      normals[outIdx + 6] = v2.normal.x;
      normals[outIdx + 7] = v2.normal.y;
      normals[outIdx + 8] = v2.normal.z;
      colors[outIdx + 6] = c2[0];
      colors[outIdx + 7] = c2[1];
      colors[outIdx + 8] = c2[2];

      outIdx += 9;
    }
  }

  const vertexCount = outIdx / 3;
  const triangleCount = outIdx / 9;
  if (outIdx === maxTris * 9) {
    return { positions, normals, colors, vertexCount, triangleCount };
  }
  return {
    positions: positions.slice(0, outIdx),
    normals: normals.slice(0, outIdx),
    colors: colors.slice(0, outIdx),
    vertexCount,
    triangleCount,
  };
}

// Build indexed WebGL2 buffers deduplicating vertices by quantized (pos, normal, color).
export function buildIndexedGlBuffers(mesh: CsgMesh): CsgIndexedGlBuffers {
  const flat = buildGlBuffers(mesh);
  if (flat.vertexCount === 0) {
    return {
      positions: new Float32Array(0),
      normals: new Float32Array(0),
      colors: new Float32Array(0),
      indices: new Uint32Array(0),
      vertexCount: 0,
      indexCount: 0,
      triangleCount: 0,
    };
  }

  const indices = new Uint32Array(flat.vertexCount);
  const posOut: number[] = [];
  const normOut: number[] = [];
  const colOut: number[] = [];
  const vertMap = new Map<string, number>();
  let uniqueCount = 0;

  for (let i = 0; i < flat.vertexCount; i++) {
    const o = i * 3;
    const px = flat.positions[o];
    const py = flat.positions[o + 1];
    const pz = flat.positions[o + 2];
    const nx = flat.normals[o];
    const ny = flat.normals[o + 1];
    const nz = flat.normals[o + 2];
    const cr = flat.colors[o];
    const cg = flat.colors[o + 1];
    const cb = flat.colors[o + 2];
    const key =
      `${Math.round(px * 1e4)},${Math.round(py * 1e4)},${Math.round(pz * 1e4)}|` +
      `${Math.round(nx * 1e3)},${Math.round(ny * 1e3)},${Math.round(nz * 1e3)}|` +
      `${Math.round(cr * 255)},${Math.round(cg * 255)},${Math.round(cb * 255)}`;
    let idx = vertMap.get(key);
    if (idx === undefined) {
      idx = uniqueCount++;
      vertMap.set(key, idx);
      posOut.push(px, py, pz);
      normOut.push(nx, ny, nz);
      colOut.push(cr, cg, cb);
    }
    indices[i] = idx;
  }

  return {
    positions: new Float32Array(posOut),
    normals: new Float32Array(normOut),
    colors: new Float32Array(colOut),
    indices,
    vertexCount: uniqueCount,
    indexCount: flat.vertexCount,
    triangleCount: flat.triangleCount,
  };
}

// Export a CSG mesh to Wavefront OBJ format (Roblox Studio Export Selection parity).
export function exportMeshToObj(mesh: CsgMesh, objectName = 'UnionOperation'): string {
  const indexed = buildIndexedGlBuffers(mesh);
  const safeName = (objectName || 'UnionOperation').replace(/[^A-Za-z0-9_.-]/g, '_');
  const lines: string[] = [
    '# Exported by Roblox Studio CSG v3',
    `o ${safeName}`,
  ];
  for (let i = 0; i < indexed.vertexCount; i++) {
    const o = i * 3;
    lines.push(
      `v ${indexed.positions[o].toFixed(6)} ${indexed.positions[o + 1].toFixed(6)} ${indexed.positions[o + 2].toFixed(6)}`,
    );
  }
  for (let i = 0; i < indexed.vertexCount; i++) {
    const o = i * 3;
    lines.push(
      `vn ${indexed.normals[o].toFixed(6)} ${indexed.normals[o + 1].toFixed(6)} ${indexed.normals[o + 2].toFixed(6)}`,
    );
  }
  for (let i = 0; i + 2 < indexed.indexCount; i += 3) {
    const a = indexed.indices[i] + 1;
    const b = indexed.indices[i + 1] + 1;
    const c = indexed.indices[i + 2] + 1;
    lines.push(`f ${a}//${a} ${b}//${b} ${c}//${c}`);
  }
  return lines.join('\n') + '\n';
}

// Build a GL_LINES Float32Array of wireframe edges for a CSG mesh.
// When `featureAngleDeg > 0`, internal coplanar/smooth edges whose dihedral angle is below
// `featureAngleDeg` are omitted (producing clean Roblox Studio wireframe / selection outlines).
export function buildMeshWireframeEdges(
  mesh: CsgMesh,
  featureAngleDeg = 15,
): { positions: Float32Array; segmentCount: number } {
  if (mesh.polygons.length === 0) {
    return { positions: new Float32Array(0), segmentCount: 0 };
  }
  const cosLimit =
    featureAngleDeg > 0
      ? Math.cos((Math.min(180, Math.max(0, featureAngleDeg)) * Math.PI) / 180)
      : 2;

  interface EdgeEntry {
    a: CsgVec3;
    b: CsgVec3;
    normals: CsgVec3[];
  }
  const edges = new Map<string, EdgeEntry>();

  for (let i = 0; i < mesh.polygons.length; i++) {
    const poly = mesh.polygons[i];
    const verts = poly.vertices;
    const n = verts.length;
    if (n < 3) continue;
    const fn = poly.plane.normal;
    for (let j = 0; j < n; j++) {
      const va = verts[j].pos;
      const vb = verts[(j + 1) % n].pos;
      const ka = quantizePosKey(va);
      const kb = quantizePosKey(vb);
      if (ka === kb) continue;
      const key = ka < kb ? `${ka}|${kb}` : `${kb}|${ka}`;
      let entry = edges.get(key);
      if (!entry) {
        entry = { a: va, b: vb, normals: [fn] };
        edges.set(key, entry);
      } else {
        entry.normals.push(fn);
      }
    }
  }

  const out: number[] = [];
  for (const e of edges.values()) {
    let keep = false;
    if (e.normals.length !== 2 || featureAngleDeg <= 0) {
      keep = true; // boundary, non-manifold, or all-edges mode
    } else if (vec3Dot(e.normals[0], e.normals[1]) < cosLimit) {
      keep = true; // crease / feature edge
    }
    if (keep) {
      out.push(e.a.x, e.a.y, e.a.z, e.b.x, e.b.y, e.b.z);
    }
  }

  return {
    positions: new Float32Array(out),
    segmentCount: out.length / 6,
  };
}

// Export a CSG mesh to ASCII STL format (triangle soup with unit facet normals).
export function exportMeshToStl(mesh: CsgMesh, solidName = 'UnionOperation'): string {
  const safeName = (solidName || 'UnionOperation').replace(/[^A-Za-z0-9_.-]/g, '_');
  const lines: string[] = [`solid ${safeName}`];
  for (let i = 0; i < mesh.polygons.length; i++) {
    const poly = mesh.polygons[i];
    const verts = poly.vertices;
    if (verts.length < 3) continue;
    const fn = poly.plane.normal;
    const v0 = verts[0].pos;
    for (let j = 1; j < verts.length - 1; j++) {
      const v1 = verts[j].pos;
      const v2 = verts[j + 1].pos;
      const area2 = vec3Length(vec3Cross(vec3Sub(v1, v0), vec3Sub(v2, v0)));
      if (area2 <= 1e-10) continue;
      lines.push(`  facet normal ${fn.x.toFixed(6)} ${fn.y.toFixed(6)} ${fn.z.toFixed(6)}`);
      lines.push('    outer loop');
      lines.push(`      vertex ${v0.x.toFixed(6)} ${v0.y.toFixed(6)} ${v0.z.toFixed(6)}`);
      lines.push(`      vertex ${v1.x.toFixed(6)} ${v1.y.toFixed(6)} ${v1.z.toFixed(6)}`);
      lines.push(`      vertex ${v2.x.toFixed(6)} ${v2.y.toFixed(6)} ${v2.z.toFixed(6)}`);
      lines.push('    endloop');
      lines.push('  endfacet');
    }
  }
  lines.push(`endsolid ${safeName}`);
  return lines.join('\n') + '\n';
}

// Export a CSG mesh to binary STL format (80-byte header + uint32 triangle count + 50 bytes/tri).
export function exportMeshToStlBinary(mesh: CsgMesh, solidName = 'UnionOperation'): Uint8Array {
  const flat = buildGlBuffers(mesh);
  const triCount = flat.triangleCount;
  const buf = new ArrayBuffer(84 + triCount * 50);
  const view = new DataView(buf);
  const bytes = new Uint8Array(buf);
  const header = `Roblox Studio CSG v3: ${(solidName || 'UnionOperation').slice(0, 56)}`;
  for (let i = 0; i < Math.min(80, header.length); i++) {
    bytes[i] = header.charCodeAt(i) & 0x7f;
  }
  view.setUint32(80, triCount, true);
  let off = 84;
  for (let t = 0; t < triCount; t++) {
    const o = t * 9;
    const x0 = flat.positions[o], y0 = flat.positions[o + 1], z0 = flat.positions[o + 2];
    const x1 = flat.positions[o + 3], y1 = flat.positions[o + 4], z1 = flat.positions[o + 5];
    const x2 = flat.positions[o + 6], y2 = flat.positions[o + 7], z2 = flat.positions[o + 8];
    const ax = x1 - x0, ay = y1 - y0, az = z1 - z0;
    const bx = x2 - x0, by = y2 - y0, bz = z2 - z0;
    let nx = ay * bz - az * by;
    let ny = az * bx - ax * bz;
    let nz = ax * by - ay * bx;
    const len = Math.sqrt(nx * nx + ny * ny + nz * nz);
    if (len > 1e-12) {
      const inv = 1 / len;
      nx *= inv;
      ny *= inv;
      nz *= inv;
    } else {
      nx = 0;
      ny = 1;
      nz = 0;
    }
    view.setFloat32(off, nx, true);
    view.setFloat32(off + 4, ny, true);
    view.setFloat32(off + 8, nz, true);
    view.setFloat32(off + 12, x0, true);
    view.setFloat32(off + 16, y0, true);
    view.setFloat32(off + 20, z0, true);
    view.setFloat32(off + 24, x1, true);
    view.setFloat32(off + 28, y1, true);
    view.setFloat32(off + 32, z1, true);
    view.setFloat32(off + 36, x2, true);
    view.setFloat32(off + 40, y2, true);
    view.setFloat32(off + 44, z2, true);
    view.setUint16(off + 48, 0, true);
    off += 50;
  }
  return bytes;
}

// Parse a binary STL buffer (80-byte header + uint32 triangle count + 50 bytes/triangle)
// into a CsgMesh for round-trip import workflows.
export function importStlBinaryToCsgMesh(
  data: Uint8Array | ArrayBuffer,
  options?: {
    color?: [number, number, number];
    usePartColor?: boolean;
    metadata?: CsgMeshMetadata;
  },
): CsgMesh {
  const bytes = data instanceof Uint8Array ? data : new Uint8Array(data);
  const baseColor: [number, number, number] = options?.color
    ? [
        clampColorChannel(options.color[0], DEFAULT_PART_COLOR[0]),
        clampColorChannel(options.color[1], DEFAULT_PART_COLOR[1]),
        clampColorChannel(options.color[2], DEFAULT_PART_COLOR[2]),
      ]
    : [...DEFAULT_PART_COLOR];
  if (bytes.byteLength < 84) {
    return createCsgMesh([], baseColor, Boolean(options?.usePartColor), false, options?.metadata);
  }
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const declaredTris = view.getUint32(80, true);
  const maxTris = Math.floor((bytes.byteLength - 84) / 50);
  const triCount = Math.min(declaredTris, maxTris);
  const polys: CsgPolygon[] = [];
  let off = 84;
  for (let i = 0; i < triCount; i++) {
    const p0 = vec3(
      finiteOr(view.getFloat32(off + 12, true), 0),
      finiteOr(view.getFloat32(off + 16, true), 0),
      finiteOr(view.getFloat32(off + 20, true), 0),
    );
    const p1 = vec3(
      finiteOr(view.getFloat32(off + 24, true), 0),
      finiteOr(view.getFloat32(off + 28, true), 0),
      finiteOr(view.getFloat32(off + 32, true), 0),
    );
    const p2 = vec3(
      finiteOr(view.getFloat32(off + 36, true), 0),
      finiteOr(view.getFloat32(off + 40, true), 0),
      finiteOr(view.getFloat32(off + 44, true), 0),
    );
    off += 50;
    const plane = planeFromPoints(p0, p1, p2);
    if (!plane) continue;
    const verts: CsgVertex[] = [p0, p1, p2].map((p) => ({
      pos: p,
      normal: vec3Clone(plane.normal),
      color: [baseColor[0], baseColor[1], baseColor[2]],
    }));
    const poly = makePolygon(verts, { color: [baseColor[0], baseColor[1], baseColor[2]] }, plane);
    if (poly) polys.push(poly);
  }
  return createCsgMesh(polys, baseColor, Boolean(options?.usePartColor), false, options?.metadata);
}

// Compute a tight bounding sphere (starting from AABB center) for viewport frustum culling.
export function computeMeshBoundingSphere(polygons: CsgPolygon[]): { center: CsgVec3; radius: number } {
  const bounds = computeMeshBounds(polygons);
  const center = vec3Clone(bounds.center);
  let maxDistSq = 0;
  for (let i = 0; i < polygons.length; i++) {
    const verts = polygons[i].vertices;
    for (let j = 0; j < verts.length; j++) {
      const p = verts[j].pos;
      if (!Number.isFinite(p.x) || !Number.isFinite(p.y) || !Number.isFinite(p.z)) continue;
      const d2 = vec3DistSq(center, p);
      if (d2 > maxDistSq) maxDistSq = d2;
    }
  }
  return { center, radius: Math.sqrt(maxDistSq) };
}

// Parse a Wavefront OBJ string (v, vn, f with v / v/vt / v//vn / v/vt/vn, negative indices, N-gons)
// into a CsgMesh for round-trip export/import and Asset Importer workflows.
export function importObjToCsgMesh(
  objText: string,
  options?: {
    color?: [number, number, number];
    usePartColor?: boolean;
    metadata?: CsgMeshMetadata;
  },
): CsgMesh {
  const baseColor: [number, number, number] = options?.color
    ? [
        clampColorChannel(options.color[0], DEFAULT_PART_COLOR[0]),
        clampColorChannel(options.color[1], DEFAULT_PART_COLOR[1]),
        clampColorChannel(options.color[2], DEFAULT_PART_COLOR[2]),
      ]
    : [...DEFAULT_PART_COLOR];
  const positions: CsgVec3[] = [];
  const normals: CsgVec3[] = [];
  const polys: CsgPolygon[] = [];

  const resolveIndex = (raw: string | undefined, len: number): number => {
    if (!raw) return -1;
    const n = parseInt(raw, 10);
    if (!Number.isFinite(n) || n === 0) return -1;
    const idx = n > 0 ? n - 1 : len + n;
    return idx >= 0 && idx < len ? idx : -1;
  };

  const lines = objText.split(/\r?\n/);
  for (let i = 0; i < lines.length; i++) {
    const line = lines[i].trim();
    if (!line || line.charCodeAt(0) === 35) continue; // '#'
    const parts = line.split(/\s+/);
    const tag = parts[0];
    if (tag === 'v' && parts.length >= 4) {
      const x = parseFloat(parts[1]);
      const y = parseFloat(parts[2]);
      const z = parseFloat(parts[3]);
      if (Number.isFinite(x) && Number.isFinite(y) && Number.isFinite(z)) {
        positions.push(vec3(x, y, z));
      }
    } else if (tag === 'vn' && parts.length >= 4) {
      const x = parseFloat(parts[1]);
      const y = parseFloat(parts[2]);
      const z = parseFloat(parts[3]);
      if (Number.isFinite(x) && Number.isFinite(y) && Number.isFinite(z)) {
        normals.push(vec3Normalize(vec3(x, y, z)));
      }
    } else if (tag === 'f' && parts.length >= 4) {
      const faceVerts: Array<{ pos: CsgVec3; norm?: CsgVec3 }> = [];
      for (let k = 1; k < parts.length; k++) {
        const segs = parts[k].split('/');
        const vi = resolveIndex(segs[0], positions.length);
        if (vi < 0) continue;
        const ni = segs.length >= 3 ? resolveIndex(segs[2], normals.length) : -1;
        faceVerts.push({
          pos: positions[vi],
          norm: ni >= 0 ? normals[ni] : undefined,
        });
      }
      if (faceVerts.length < 3) continue;
      // Fan-triangulate N-gons so non-planar quads/N-gons remain valid.
      const v0 = faceVerts[0];
      for (let k = 1; k < faceVerts.length - 1; k++) {
        const v1 = faceVerts[k];
        const v2 = faceVerts[k + 1];
        const plane = planeFromPoints(v0.pos, v1.pos, v2.pos);
        if (!plane) continue;
        const verts: CsgVertex[] = [v0, v1, v2].map((fv) => ({
          pos: vec3Clone(fv.pos),
          normal: fv.norm ? vec3Clone(fv.norm) : vec3Clone(plane.normal),
          color: [baseColor[0], baseColor[1], baseColor[2]],
        }));
        const poly = makePolygon(verts, { color: [baseColor[0], baseColor[1], baseColor[2]] }, plane);
        if (poly) polys.push(poly);
      }
    }
  }

  return createCsgMesh(polys, baseColor, Boolean(options?.usePartColor), false, options?.metadata);
}

// ---------------------------------------------------------------------------
// Primitive mesh generators (Roblox BasePart shapes)
// ---------------------------------------------------------------------------

const DEFAULT_PART_COLOR: [number, number, number] = [163 / 255, 162 / 255, 165 / 255];

function makeFace(points: CsgVec3[], color: [number, number, number]): CsgPolygon | null {
  if (points.length < 3) return null;
  const plane = planeFromPoints(points[0], points[1], points[2]);
  if (!plane) return null;
  const verts: CsgVertex[] = points.map((p) => ({
    pos: vec3Clone(p),
    normal: vec3Clone(plane.normal),
    color: [color[0], color[1], color[2]],
  }));
  return {
    vertices: verts,
    plane,
    shared: { color: [color[0], color[1], color[2]] },
  };
}

function pushFace(out: CsgPolygon[], points: CsgVec3[], color: [number, number, number]): void {
  const poly = makeFace(points, color);
  if (poly) out.push(poly);
}

// Box centered at origin with full dimensions (sx, sy, sz).
export function buildBoxMesh(
  size: CsgVec3,
  color: [number, number, number] = DEFAULT_PART_COLOR,
): CsgMesh {
  const hx = Math.abs(size.x) * 0.5;
  const hy = Math.abs(size.y) * 0.5;
  const hz = Math.abs(size.z) * 0.5;

  const p000 = vec3(-hx, -hy, -hz);
  const p001 = vec3(-hx, -hy, hz);
  const p010 = vec3(-hx, hy, -hz);
  const p011 = vec3(-hx, hy, hz);
  const p100 = vec3(hx, -hy, -hz);
  const p101 = vec3(hx, -hy, hz);
  const p110 = vec3(hx, hy, -hz);
  const p111 = vec3(hx, hy, hz);

  const polys: CsgPolygon[] = [];
  // Outward CCW winding in right-handed Y-up space.
  pushFace(polys, [p001, p101, p111, p011], color); // +Z front
  pushFace(polys, [p100, p000, p010, p110], color); // -Z back
  pushFace(polys, [p101, p100, p110, p111], color); // +X right
  pushFace(polys, [p000, p001, p011, p010], color); // -X left
  pushFace(polys, [p011, p111, p110, p010], color); // +Y top
  pushFace(polys, [p000, p100, p101, p001], color); // -Y bottom

  return createCsgMesh(polys, color, false);
}

// Roblox WedgePart: flat bottom, vertical back (+Z), slope descending toward -Z.
export function buildWedgeMesh(
  size: CsgVec3,
  color: [number, number, number] = DEFAULT_PART_COLOR,
): CsgMesh {
  const hx = Math.abs(size.x) * 0.5;
  const hy = Math.abs(size.y) * 0.5;
  const hz = Math.abs(size.z) * 0.5;

  const b00 = vec3(-hx, -hy, -hz); // bottom front-left
  const b10 = vec3(hx, -hy, -hz); // bottom front-right
  const b11 = vec3(hx, -hy, hz); // bottom back-right
  const b01 = vec3(-hx, -hy, hz); // bottom back-left
  const t01 = vec3(-hx, hy, hz); // top back-left
  const t11 = vec3(hx, hy, hz); // top back-right

  const polys: CsgPolygon[] = [];
  pushFace(polys, [b00, b10, b11, b01], color); // -Y bottom
  pushFace(polys, [b01, b11, t11, t01], color); // +Z back
  pushFace(polys, [b00, t01, t11, b10], color); // slope
  pushFace(polys, [b10, t11, b11], color); // +X right triangle
  pushFace(polys, [b00, b01, t01], color); // -X left triangle

  return createCsgMesh(polys, color, false);
}

// Roblox CornerWedgePart: flat bottom, peak at (+hx, +hy, +hz).
export function buildCornerWedgeMesh(
  size: CsgVec3,
  color: [number, number, number] = DEFAULT_PART_COLOR,
): CsgMesh {
  const hx = Math.abs(size.x) * 0.5;
  const hy = Math.abs(size.y) * 0.5;
  const hz = Math.abs(size.z) * 0.5;

  const b00 = vec3(-hx, -hy, -hz);
  const b10 = vec3(hx, -hy, -hz);
  const b11 = vec3(hx, -hy, hz);
  const b01 = vec3(-hx, -hy, hz);
  const peak = vec3(hx, hy, hz);

  const polys: CsgPolygon[] = [];
  pushFace(polys, [b00, b10, b11, b01], color); // -Y bottom
  pushFace(polys, [b01, b11, peak], color); // +Z vertical triangle
  pushFace(polys, [b11, b10, peak], color); // +X vertical triangle
  pushFace(polys, [b00, b01, peak], color); // -X slope
  pushFace(polys, [b10, b00, peak], color); // -Z slope

  return createCsgMesh(polys, color, false);
}

// Ellipsoid / Ball centered at origin scaled to (sx, sy, sz).
export function buildSphereMesh(
  size: CsgVec3,
  segments = 16,
  stacks = 10,
  color: [number, number, number] = DEFAULT_PART_COLOR,
): CsgMesh {
  const rx = Math.abs(size.x) * 0.5;
  const ry = Math.abs(size.y) * 0.5;
  const rz = Math.abs(size.z) * 0.5;
  const segs = Math.max(6, Math.floor(finiteOr(segments, 16)));
  const stks = Math.max(4, Math.floor(finiteOr(stacks, 10)));

  const vertex = (theta: number, phi: number): CsgVertex => {
    const sinP = Math.sin(phi);
    const cosP = Math.cos(phi);
    const cosT = Math.cos(theta);
    const sinT = Math.sin(theta);
    const dx = sinP * cosT;
    const dy = cosP;
    const dz = sinP * sinT;
    const pos = vec3(dx * rx, dy * ry, dz * rz);
    const normal = vec3Normalize(
      vec3(
        rx > 1e-8 ? dx / rx : 0,
        ry > 1e-8 ? dy / ry : 0,
        rz > 1e-8 ? dz / rz : 0,
      ),
    );
    return { pos, normal, color: [color[0], color[1], color[2]] };
  };

  const polys: CsgPolygon[] = [];
  for (let i = 0; i < segs; i++) {
    const t0 = (i / segs) * Math.PI * 2;
    const t1 = ((i + 1) / segs) * Math.PI * 2;
    for (let j = 0; j < stks; j++) {
      const p0 = (j / stks) * Math.PI;
      const p1 = ((j + 1) / stks) * Math.PI;
      const verts: CsgVertex[] = [];
      verts.push(vertex(t0, p0));
      if (j > 0) verts.push(vertex(t1, p0));
      if (j < stks - 1) verts.push(vertex(t1, p1));
      verts.push(vertex(t0, p1));
      const poly = makePolygon(verts, { color: [color[0], color[1], color[2]] });
      if (poly) polys.push(poly);
    }
  }

  return createCsgMesh(polys, color, false);
}

// Cylinder centered at origin. Roblox cylinders align along the X axis by default.
export function buildCylinderMesh(
  size: CsgVec3,
  segments = 20,
  color: [number, number, number] = DEFAULT_PART_COLOR,
  axis: 'x' | 'y' | 'z' = 'x',
): CsgMesh {
  const segs = Math.max(6, Math.floor(finiteOr(segments, 20)));
  const halfLen =
    axis === 'x'
      ? Math.abs(size.x) * 0.5
      : axis === 'y'
        ? Math.abs(size.y) * 0.5
        : Math.abs(size.z) * 0.5;
  const rA =
    axis === 'x'
      ? Math.abs(size.y) * 0.5
      : axis === 'y'
        ? Math.abs(size.x) * 0.5
        : Math.abs(size.x) * 0.5;
  const rB =
    axis === 'x'
      ? Math.abs(size.z) * 0.5
      : axis === 'y'
        ? Math.abs(size.z) * 0.5
        : Math.abs(size.y) * 0.5;

  const toWorld = (axial: number, a: number, b: number): CsgVec3 => {
    if (axis === 'x') return vec3(axial, a, b);
    if (axis === 'y') return vec3(a, axial, b);
    return vec3(a, b, axial);
  };

  const polys: CsgPolygon[] = [];
  const capStart: CsgVec3[] = [];
  const capEnd: CsgVec3[] = [];

  for (let i = 0; i < segs; i++) {
    const a0 = (i / segs) * Math.PI * 2;
    const a1 = ((i + 1) / segs) * Math.PI * 2;
    const c0 = Math.cos(a0);
    const s0 = Math.sin(a0);
    const c1 = Math.cos(a1);
    const s1 = Math.sin(a1);

    const p00 = toWorld(-halfLen, c0 * rA, s0 * rB);
    const p01 = toWorld(-halfLen, c1 * rA, s1 * rB);
    const p11 = toWorld(halfLen, c1 * rA, s1 * rB);
    const p10 = toWorld(halfLen, c0 * rA, s0 * rB);

    const n0 = vec3Normalize(toWorld(0, rA > 1e-8 ? c0 / rA : 0, rB > 1e-8 ? s0 / rB : 0));
    const n1 = vec3Normalize(toWorld(0, rA > 1e-8 ? c1 / rA : 0, rB > 1e-8 ? s1 / rB : 0));

    const sideVerts: CsgVertex[] =
      axis === 'y'
        ? [
            { pos: p00, normal: n0, color: [...color] },
            { pos: p10, normal: n0, color: [...color] },
            { pos: p11, normal: n1, color: [...color] },
            { pos: p01, normal: n1, color: [...color] },
          ]
        : [
            { pos: p00, normal: n0, color: [...color] },
            { pos: p01, normal: n1, color: [...color] },
            { pos: p11, normal: n1, color: [...color] },
            { pos: p10, normal: n0, color: [...color] },
          ];
    const sidePoly = makePolygon(sideVerts, { color: [...color] });
    if (sidePoly) polys.push(sidePoly);

    capStart.push(p00);
    capEnd.push(p10);
  }

  if (axis === 'y') {
    pushFace(polys, capStart, color);
    pushFace(polys, capEnd.slice().reverse(), color);
  } else {
    pushFace(polys, capStart.slice().reverse(), color);
    pushFace(polys, capEnd, color);
  }

  return createCsgMesh(polys, color, false);
}

// Capsule centered at origin (Roblox Studio 0.751 Enum.PartType.Capsule).
// Aligns along X axis by default (matching Roblox Cylinder/Capsule orientation).
export function buildCapsuleMesh(
  size: CsgVec3,
  segments = 16,
  hemisphereStacks = 5,
  color: [number, number, number] = DEFAULT_PART_COLOR,
  axis: 'x' | 'y' | 'z' = 'x',
): CsgMesh {
  const segs = Math.max(6, Math.floor(finiteOr(segments, 16)));
  const hStacks = Math.max(2, Math.floor(finiteOr(hemisphereStacks, 5)));
  const totalLen =
    axis === 'x' ? Math.abs(size.x) : axis === 'y' ? Math.abs(size.y) : Math.abs(size.z);
  const diamA =
    axis === 'x' ? Math.abs(size.y) : Math.abs(size.x);
  const diamB =
    axis === 'z' ? Math.abs(size.y) : Math.abs(size.z);
  const rA = diamA * 0.5;
  const rB = diamB * 0.5;
  const capRadius = Math.min(Math.min(rA, rB), totalLen * 0.5);
  const halfBody = Math.max(0, totalLen * 0.5 - capRadius);

  if (halfBody <= 1e-6) {
    return buildSphereMesh(size, segs, hStacks * 2, color);
  }

  // Build latitude rings from +pole to -pole along the capsule axis.
  interface Ring {
    axial: number;
    radScale: number;
    axialNorm: number;
    radNorm: number;
  }
  const rings: Ring[] = [];
  // +axis hemisphere: phi from 0 (+pole) to pi/2 (equator at +halfBody)
  for (let j = 0; j <= hStacks; j++) {
    const phi = (j / hStacks) * (Math.PI * 0.5);
    rings.push({
      axial: halfBody + Math.cos(phi) * capRadius,
      radScale: Math.sin(phi),
      axialNorm: Math.cos(phi),
      radNorm: Math.sin(phi),
    });
  }
  // -axis hemisphere: phi from pi/2 (equator at -halfBody) to pi (-pole)
  for (let j = 0; j <= hStacks; j++) {
    const phi = Math.PI * 0.5 + (j / hStacks) * (Math.PI * 0.5);
    rings.push({
      axial: -halfBody + Math.cos(phi) * capRadius,
      radScale: Math.sin(phi),
      axialNorm: Math.cos(phi),
      radNorm: Math.sin(phi),
    });
  }

  const toWorld = (axial: number, a: number, b: number): CsgVec3 => {
    if (axis === 'x') return vec3(axial, a, b);
    if (axis === 'y') return vec3(a, axial, b);
    return vec3(a, b, axial);
  };

  const makeVert = (ring: Ring, theta: number): CsgVertex => {
    const ct = Math.cos(theta);
    const st = Math.sin(theta);
    const pos = toWorld(ring.axial, ring.radScale * ct * rA, ring.radScale * st * rB);
    const nAxial = capRadius > 1e-8 ? ring.axialNorm / capRadius : ring.axialNorm;
    const nA = rA > 1e-8 ? (ring.radNorm * ct) / rA : 0;
    const nB = rB > 1e-8 ? (ring.radNorm * st) / rB : 0;
    const normal = vec3Normalize(toWorld(nAxial, nA, nB));
    return { pos, normal, color: [color[0], color[1], color[2]] };
  };

  const polys: CsgPolygon[] = [];
  for (let r = 0; r < rings.length - 1; r++) {
    const r0 = rings[r];
    const r1 = rings[r + 1];
    const isTopCap = r === 0;
    const isBotCap = r === rings.length - 2;
    for (let i = 0; i < segs; i++) {
      const t0 = (i / segs) * Math.PI * 2;
      const t1 = ((i + 1) / segs) * Math.PI * 2;
      const verts: CsgVertex[] = [];
      if (axis === 'y') {
        verts.push(makeVert(r0, t0));
        if (!isTopCap) verts.push(makeVert(r0, t1));
        if (!isBotCap) verts.push(makeVert(r1, t1));
        verts.push(makeVert(r1, t0));
      } else {
        verts.push(makeVert(r0, t0));
        verts.push(makeVert(r1, t0));
        if (!isBotCap) verts.push(makeVert(r1, t1));
        if (!isTopCap) verts.push(makeVert(r0, t1));
      }
      const poly = makePolygon(verts, { color: [color[0], color[1], color[2]] });
      if (poly) polys.push(poly);
    }
  }

  return createCsgMesh(polys, color, false);
}

export function inferPartShape(part: CsgPartInput): CsgPartShape {
  if (part.shape) {
    const s = String(part.shape).toLowerCase();
    if (s === 'ball' || s === 'sphere') return 'Ball';
    if (s === 'cylinder') return 'Cylinder';
    if (s === 'wedge') return 'Wedge';
    if (s === 'cornerwedge') return 'CornerWedge';
    if (s === 'capsule') return 'Capsule';
    return 'Block';
  }
  const cls = (part.className || '').toLowerCase();
  if (cls === 'cornerwedgepart') return 'CornerWedge';
  if (cls === 'wedgepart') return 'Wedge';
  return 'Block';
}

export function transformMesh(
  mesh: CsgMesh,
  pos: CsgVec3,
  rx = 0,
  ry = 0,
  rz = 0,
): CsgMesh {
  const polys: CsgPolygon[] = [];
  for (let i = 0; i < mesh.polygons.length; i++) {
    const src = mesh.polygons[i];
    const verts: CsgVertex[] = src.vertices.map((v) => {
      const rp = rotateVec3YXZ(v.pos, rx, ry, rz);
      const rn = vec3Normalize(rotateVec3YXZ(v.normal, rx, ry, rz));
      return {
        pos: vec3(rp.x + pos.x, rp.y + pos.y, rp.z + pos.z),
        normal: rn,
        color: cloneColor(v.color),
      };
    });
    const poly = makePolygon(verts, src.shared);
    if (poly) polys.push(poly);
  }
  return createCsgMesh(polys, mesh.color, mesh.usePartColor, Boolean(mesh.truncated), {
    smoothingAngle: mesh.smoothingAngle,
    collisionFidelity: mesh.collisionFidelity,
    renderFidelity: mesh.renderFidelity,
    fluidFidelity: mesh.fluidFidelity,
    origin: mesh.origin ? vec3Add(rotateVec3YXZ(mesh.origin, rx, ry, rz), pos) : undefined,
    rotation: mesh.rotation,
  });
}

// Non-uniformly scale a CSG mesh around `pivot` (defaults to mesh.origin ?? mesh.bounds.center),
// transforming vertex normals by the inverse-transpose scale factors so lighting stays exact.
export function scaleCsgMesh(
  mesh: CsgMesh,
  scale: CsgVec3,
  pivot?: CsgVec3,
): CsgMesh {
  const sx = Math.max(1e-4, Math.abs(finiteOr(scale.x, 1)));
  const sy = Math.max(1e-4, Math.abs(finiteOr(scale.y, 1)));
  const sz = Math.max(1e-4, Math.abs(finiteOr(scale.z, 1)));
  const invSx = 1 / sx;
  const invSy = 1 / sy;
  const invSz = 1 / sz;
  const center = pivot ? vec3Clone(pivot) : vec3Clone(mesh.origin ?? mesh.bounds.center);

  const polys: CsgPolygon[] = [];
  for (let i = 0; i < mesh.polygons.length; i++) {
    const src = mesh.polygons[i];
    const verts: CsgVertex[] = src.vertices.map((v) => {
      const lx = v.pos.x - center.x;
      const ly = v.pos.y - center.y;
      const lz = v.pos.z - center.z;
      const normal = vec3Normalize(
        vec3(v.normal.x * invSx, v.normal.y * invSy, v.normal.z * invSz),
      );
      return {
        pos: vec3(center.x + lx * sx, center.y + ly * sy, center.z + lz * sz),
        normal,
        color: cloneColor(v.color),
      };
    });
    const poly = makePolygon(verts, src.shared);
    if (poly) polys.push(poly);
  }
  return createCsgMesh(polys, mesh.color, mesh.usePartColor, Boolean(mesh.truncated), {
    smoothingAngle: mesh.smoothingAngle,
    collisionFidelity: mesh.collisionFidelity,
    renderFidelity: mesh.renderFidelity,
    fluidFidelity: mesh.fluidFidelity,
    origin: mesh.origin
      ? vec3(
          center.x + (mesh.origin.x - center.x) * sx,
          center.y + (mesh.origin.y - center.y) * sy,
          center.z + (mesh.origin.z - center.z) * sz,
        )
      : undefined,
    rotation: mesh.rotation,
  });
}

function finiteOr(value: number | undefined, fallback: number): number {
  return typeof value === 'number' && Number.isFinite(value) ? value : fallback;
}

function clampColorChannel(value: number | undefined, fallback: number): number {
  const n = finiteOr(value, fallback);
  return Math.max(0, Math.min(1, n));
}

export function getRenderFidelityBuildOptions(
  fidelity: CsgRenderFidelity = 'Automatic',
  overrides?: CsgBuildPartOptions,
): CsgBuildPartOptions {
  const preset: CsgBuildPartOptions =
    fidelity === 'Performance'
      ? { sphereSegments: 10, sphereStacks: 6, cylinderSegments: 12 }
      : fidelity === 'Precise'
        ? { sphereSegments: 24, sphereStacks: 14, cylinderSegments: 28 }
        : { sphereSegments: 16, sphereStacks: 10, cylinderSegments: 20 };
  return {
    sphereSegments: overrides?.sphereSegments ?? preset.sphereSegments,
    sphereStacks: overrides?.sphereStacks ?? preset.sphereStacks,
    cylinderSegments: overrides?.cylinderSegments ?? preset.cylinderSegments,
    cylinderAxis: overrides?.cylinderAxis ?? 'x',
  };
}

// Remove redundant collinear vertices along polygon edges (reduces T-junction / split clutter).
export function simplifyCollinearVertices(mesh: CsgMesh, eps = 1e-6): CsgMesh {
  const outPolys: CsgPolygon[] = [];
  const epsSq = eps * eps;
  for (let i = 0; i < mesh.polygons.length; i++) {
    const poly = mesh.polygons[i];
    const verts = poly.vertices;
    if (verts.length <= 3) {
      outPolys.push(clonePolygon(poly));
      continue;
    }
    const kept: CsgVertex[] = [];
    const n = verts.length;
    for (let j = 0; j < n; j++) {
      const prev = verts[(j + n - 1) % n];
      const curr = verts[j];
      const next = verts[(j + 1) % n];
      const e1 = vec3Sub(curr.pos, prev.pos);
      const e2 = vec3Sub(next.pos, curr.pos);
      const l1 = vec3Length(e1);
      const l2 = vec3Length(e2);
      if (l1 <= CSG_EPSILON || l2 <= CSG_EPSILON) continue;
      const cross = vec3Cross(e1, e2);
      const sinSq = vec3Dot(cross, cross) / (l1 * l1 * l2 * l2);
      const dot = vec3Dot(e1, e2);
      // Drop curr only if prev -> curr -> next is strictly collinear in the same direction
      // and normals agree (don't collapse curved/smooth normal transitions).
      const normAgree = vec3Dot(prev.normal, curr.normal) > 1 - 1e-4 &&
        vec3Dot(curr.normal, next.normal) > 1 - 1e-4;
      if (sinSq <= epsSq && dot > 0 && normAgree) {
        continue;
      }
      kept.push(cloneVertex(curr));
    }
    if (kept.length >= 3) {
      const rebuilt = makePolygon(kept, poly.shared, poly.plane);
      if (rebuilt) outPolys.push(rebuilt);
    }
  }
  return createCsgMesh(outPolys, mesh.color, mesh.usePartColor, Boolean(mesh.truncated), {
    smoothingAngle: mesh.smoothingAngle,
    collisionFidelity: mesh.collisionFidelity,
    renderFidelity: mesh.renderFidelity,
    fluidFidelity: mesh.fluidFidelity,
    origin: mesh.origin,
    rotation: mesh.rotation,
  });
}

// Merge adjacent coplanar convex polygons that share a reversed directed edge
// and have matching normals and colors (reduces BSP fragmentation on flat faces).
function isConvexPolygon(verts: CsgVertex[], planeNormal: CsgVec3): boolean {
  const n = verts.length;
  if (n < 3) return false;
  for (let i = 0; i < n; i++) {
    const a = verts[i].pos;
    const b = verts[(i + 1) % n].pos;
    const c = verts[(i + 2) % n].pos;
    const cross = vec3Cross(vec3Sub(b, a), vec3Sub(c, b));
    if (vec3Dot(cross, planeNormal) < -1e-6) return false;
  }
  return true;
}

function colorsMatch(
  a: [number, number, number] | undefined,
  b: [number, number, number] | undefined,
): boolean {
  if (!a && !b) return true;
  if (!a || !b) return false;
  return (
    Math.abs(a[0] - b[0]) <= 1e-4 &&
    Math.abs(a[1] - b[1]) <= 1e-4 &&
    Math.abs(a[2] - b[2]) <= 1e-4
  );
}

export function mergeCoplanarPolygons(mesh: CsgMesh): CsgMesh {
  if (mesh.polygons.length <= 1) return cloneMeshSnapshot(mesh);

  // Group polygons by quantized plane (normal + w) so we only attempt merges within the same plane.
  const planeKey = (p: CsgPlane): string =>
    `${Math.round(p.normal.x * 1e3)},${Math.round(p.normal.y * 1e3)},${Math.round(p.normal.z * 1e3)},${Math.round(p.w * 1e3)}`;

  const groups = new Map<string, CsgPolygon[]>();
  for (let i = 0; i < mesh.polygons.length; i++) {
    const poly = clonePolygon(mesh.polygons[i]);
    const key = planeKey(poly.plane);
    let list = groups.get(key);
    if (!list) {
      list = [];
      groups.set(key, list);
    }
    list.push(poly);
  }

  const outPolys: CsgPolygon[] = [];
  for (const group of groups.values()) {
    if (group.length === 1 || group.length > 64) {
      for (let i = 0; i < group.length; i++) outPolys.push(group[i]);
      continue;
    }
    // Iteratively merge pairs sharing a reversed directed edge when the union is convex.
    let active = group;
    let mergedAny = true;
    let passes = 0;
    while (mergedAny && passes < 8) {
      mergedAny = false;
      passes++;
      const consumed = new Uint8Array(active.length);
      const next: CsgPolygon[] = [];
      for (let i = 0; i < active.length; i++) {
        if (consumed[i]) continue;
        let cur = active[i];
        let curChanged = true;
        while (curChanged) {
          curChanged = false;
          for (let j = i + 1; j < active.length; j++) {
            if (consumed[j]) continue;
            const other = active[j];
            if (vec3Dot(cur.plane.normal, other.plane.normal) < 1 - 1e-4) continue;
            if (!colorsMatch(cur.shared?.color, other.shared?.color)) continue;

            // Find a shared reversed edge: cur[a]->cur[a+1] == other[b+1]->other[b]
            const nA = cur.vertices.length;
            const nB = other.vertices.length;
            let matchA = -1;
            let matchB = -1;
            const epsSq = CSG_EPSILON * CSG_EPSILON * 4;
            outer: for (let a = 0; a < nA; a++) {
              const a0 = cur.vertices[a].pos;
              const a1 = cur.vertices[(a + 1) % nA].pos;
              for (let b = 0; b < nB; b++) {
                const b0 = other.vertices[b].pos;
                const b1 = other.vertices[(b + 1) % nB].pos;
                if (vec3DistSq(a0, b1) <= epsSq && vec3DistSq(a1, b0) <= epsSq) {
                  matchA = a;
                  matchB = b;
                  break outer;
                }
              }
            }
            if (matchA < 0) continue;

            // Splice vertex loops removing the shared interior edge.
            const combined: CsgVertex[] = [];
            for (let k = 0; k <= matchA; k++) combined.push(cloneVertex(cur.vertices[k]));
            for (let k = 2; k < nB; k++) {
              combined.push(cloneVertex(other.vertices[(matchB + k) % nB]));
            }
            for (let k = matchA + 1; k < nA; k++) combined.push(cloneVertex(cur.vertices[k]));

            const deduped = dedupePolygonVertices(combined);
            if (deduped.length >= 3 && isConvexPolygon(deduped, cur.plane.normal)) {
              const rebuilt = makePolygon(deduped, cur.shared, cur.plane);
              if (rebuilt) {
                cur = rebuilt;
                consumed[j] = 1;
                curChanged = true;
                mergedAny = true;
              }
            }
          }
        }
        next.push(cur);
      }
      active = next;
    }
    for (let i = 0; i < active.length; i++) outPolys.push(active[i]);
  }

  return simplifyCollinearVertices(
    createCsgMesh(outPolys, mesh.color, mesh.usePartColor, Boolean(mesh.truncated), {
      smoothingAngle: mesh.smoothingAngle,
      collisionFidelity: mesh.collisionFidelity,
      renderFidelity: mesh.renderFidelity,
      fluidFidelity: mesh.fluidFidelity,
      origin: mesh.origin,
      rotation: mesh.rotation,
    }),
  );
}

// Balanced pairwise BSP union over a non-empty list of overlapping meshes.
function unionMeshCluster(meshes: CsgMesh[], limits?: CsgLimits): CsgMesh {
  let layer = meshes.slice();
  while (layer.length > 1) {
    const next: CsgMesh[] = [];
    for (let i = 0; i < layer.length; i += 2) {
      if (i + 1 < layer.length) {
        next.push(csgUnion(layer[i], layer[i + 1], limits));
      } else {
        next.push(layer[i]);
      }
    }
    layer = next;
  }
  return layer[0];
}

export function buildPartMesh(part: CsgPartInput, options?: CsgBuildPartOptions): CsgMesh {
  const size = vec3(
    Math.max(1e-4, Math.abs(finiteOr(part.sx, 1))),
    Math.max(1e-4, Math.abs(finiteOr(part.sy, 1))),
    Math.max(1e-4, Math.abs(finiteOr(part.sz, 1))),
  );
  const color: [number, number, number] = [
    clampColorChannel(part.r, DEFAULT_PART_COLOR[0]),
    clampColorChannel(part.g, DEFAULT_PART_COLOR[1]),
    clampColorChannel(part.b, DEFAULT_PART_COLOR[2]),
  ];
  const shape = inferPartShape(part);
  const resolvedOpts = getRenderFidelityBuildOptions(part.renderFidelity, options);

  let local: CsgMesh;
  switch (shape) {
    case 'Ball':
      local = buildSphereMesh(
        size,
        resolvedOpts.sphereSegments ?? 16,
        resolvedOpts.sphereStacks ?? 10,
        color,
      );
      break;
    case 'Cylinder':
      local = buildCylinderMesh(
        size,
        resolvedOpts.cylinderSegments ?? 20,
        color,
        resolvedOpts.cylinderAxis ?? 'x',
      );
      break;
    case 'Wedge':
      local = buildWedgeMesh(size, color);
      break;
    case 'CornerWedge':
      local = buildCornerWedgeMesh(size, color);
      break;
    case 'Capsule':
      local = buildCapsuleMesh(
        size,
        resolvedOpts.sphereSegments ?? 16,
        Math.max(3, Math.floor((resolvedOpts.sphereStacks ?? 10) * 0.5)),
        color,
        resolvedOpts.cylinderAxis ?? 'x',
      );
      break;
    default:
      local = buildBoxMesh(size, color);
      break;
  }

  return transformMesh(
    local,
    vec3(finiteOr(part.x, 0), finiteOr(part.y, 0), finiteOr(part.z, 0)),
    finiteOr(part.rx, 0),
    finiteOr(part.ry, 0),
    finiteOr(part.rz, 0),
  );
}

// ---------------------------------------------------------------------------
// Core BSP boolean operations
// ---------------------------------------------------------------------------

export function boundsOverlap(a: CsgBounds, b: CsgBounds, eps = CSG_EPSILON): boolean {
  return (
    a.min.x <= b.max.x + eps &&
    a.max.x >= b.min.x - eps &&
    a.min.y <= b.max.y + eps &&
    a.max.y >= b.min.y - eps &&
    a.min.z <= b.max.z + eps &&
    a.max.z >= b.min.z - eps
  );
}

export function csgUnion(
  meshA: CsgMesh,
  meshB: CsgMesh,
  limits?: CsgLimits,
): CsgMesh {
  if (meshA.polygons.length === 0) {
    return createCsgMesh(meshB.polygons.map(clonePolygon), meshA.color, meshA.usePartColor, meshB.truncated);
  }
  if (meshB.polygons.length === 0) {
    return createCsgMesh(meshA.polygons.map(clonePolygon), meshA.color, meshA.usePartColor, meshA.truncated);
  }
  if (!boundsOverlap(meshA.bounds, meshB.bounds, CSG_EPSILON)) {
    const combined = meshA.polygons.map(clonePolygon).concat(meshB.polygons.map(clonePolygon));
    return createCsgMesh(combined, meshA.color, meshA.usePartColor, Boolean(meshA.truncated || meshB.truncated));
  }
  const budget = makeBudget(limits);
  const a = new CsgNode(meshA.polygons.map(clonePolygon), budget);
  const b = new CsgNode(meshB.polygons.map(clonePolygon), budget);
  a.clipTo(b, budget);
  b.clipTo(a, budget);
  b.invert();
  b.clipTo(a, budget);
  b.invert();
  a.build(b.allPolygons(), budget);
  return createCsgMesh(a.allPolygons(), meshA.color, meshA.usePartColor, budget.truncated);
}

export function csgSubtract(
  meshA: CsgMesh,
  meshB: CsgMesh,
  limits?: CsgLimits,
): CsgMesh {
  if (meshA.polygons.length === 0) {
    return createCsgMesh([], meshA.color, meshA.usePartColor, false);
  }
  if (meshB.polygons.length === 0 || !boundsOverlap(meshA.bounds, meshB.bounds, CSG_EPSILON)) {
    return createCsgMesh(meshA.polygons.map(clonePolygon), meshA.color, meshA.usePartColor, meshA.truncated);
  }
  const budget = makeBudget(limits);
  const a = new CsgNode(meshA.polygons.map(clonePolygon), budget);
  const b = new CsgNode(meshB.polygons.map(clonePolygon), budget);
  a.invert();
  a.clipTo(b, budget);
  b.clipTo(a, budget);
  b.invert();
  b.clipTo(a, budget);
  b.invert();
  a.build(b.allPolygons(), budget);
  a.invert();
  return createCsgMesh(a.allPolygons(), meshA.color, meshA.usePartColor, budget.truncated);
}

export function csgIntersect(
  meshA: CsgMesh,
  meshB: CsgMesh,
  limits?: CsgLimits,
): CsgMesh {
  if (
    meshA.polygons.length === 0 ||
    meshB.polygons.length === 0 ||
    !boundsOverlap(meshA.bounds, meshB.bounds, CSG_EPSILON)
  ) {
    return createCsgMesh([], meshA.color, meshA.usePartColor, false);
  }
  const budget = makeBudget(limits);
  const a = new CsgNode(meshA.polygons.map(clonePolygon), budget);
  const b = new CsgNode(meshB.polygons.map(clonePolygon), budget);
  a.invert();
  b.clipTo(a, budget);
  b.invert();
  a.clipTo(b, budget);
  b.clipTo(a, budget);
  a.build(b.allPolygons(), budget);
  a.invert();
  return createCsgMesh(a.allPolygons(), meshA.color, meshA.usePartColor, budget.truncated);
}

// Translate a mesh's vertices so its bounding-box center sits at (0,0,0) in local space,
// returning both the local-space mesh and the world-space center offset (Roblox PartOperation CFrame).
// Test whether two closed CSG meshes actually intersect in volume (not just AABB overlap).
export function meshesIntersect(
  meshA: CsgMesh,
  meshB: CsgMesh,
  limits?: CsgLimits,
): boolean {
  if (
    meshA.polygons.length === 0 ||
    meshB.polygons.length === 0 ||
    !boundsOverlap(meshA.bounds, meshB.bounds, CSG_EPSILON)
  ) {
    return false;
  }
  const inter = csgIntersect(meshA, meshB, limits);
  return inter.volume > CSG_EPSILON;
}

// Symmetric difference (XOR): (A \ B) U (B \ A).
export function csgSymmetricDifference(
  meshA: CsgMesh,
  meshB: CsgMesh,
  limits?: CsgLimits,
): CsgMesh {
  if (meshA.polygons.length === 0) return cloneMeshSnapshot(meshB);
  if (meshB.polygons.length === 0) return cloneMeshSnapshot(meshA);
  if (!boundsOverlap(meshA.bounds, meshB.bounds, CSG_EPSILON)) {
    return csgUnion(meshA, meshB, limits);
  }
  const aMinusB = csgSubtract(meshA, meshB, limits);
  const bMinusA = csgSubtract(meshB, meshA, limits);
  return csgUnion(aMinusB, bMinusA, limits);
}

// Closest point on triangle (a, b, c) to query point p (Ericson, Real-Time Collision Detection §5.1.5).
function closestPointOnTriangle(p: CsgVec3, a: CsgVec3, b: CsgVec3, c: CsgVec3): CsgVec3 {
  const ab = vec3Sub(b, a);
  const ac = vec3Sub(c, a);
  const ap = vec3Sub(p, a);
  const d1 = vec3Dot(ab, ap);
  const d2 = vec3Dot(ac, ap);
  if (d1 <= 0 && d2 <= 0) return vec3Clone(a);

  const bp = vec3Sub(p, b);
  const d3 = vec3Dot(ab, bp);
  const d4 = vec3Dot(ac, bp);
  if (d3 >= 0 && d4 <= d3) return vec3Clone(b);

  const vc = d1 * d4 - d3 * d2;
  if (vc <= 0 && d1 >= 0 && d3 <= 0) {
    const v = d1 / (d1 - d3);
    return vec3Add(a, vec3Scale(ab, v));
  }

  const cp = vec3Sub(p, c);
  const d5 = vec3Dot(ab, cp);
  const d6 = vec3Dot(ac, cp);
  if (d6 >= 0 && d5 <= d6) return vec3Clone(c);

  const vb = d5 * d2 - d1 * d6;
  if (vb <= 0 && d2 >= 0 && d6 <= 0) {
    const w = d2 / (d2 - d6);
    return vec3Add(a, vec3Scale(ac, w));
  }

  const va = d3 * d6 - d5 * d4;
  if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0) {
    const w = (d4 - d3) / (d4 - d3 + (d5 - d6));
    return vec3Add(b, vec3Scale(vec3Sub(c, b), w));
  }

  const denom = 1 / (va + vb + vc);
  const v = vb * denom;
  const w = vc * denom;
  return vec3Add(a, vec3Add(vec3Scale(ab, v), vec3Scale(ac, w)));
}

// Compute the closest surface point, distance, and face normal on a CSG mesh to a query point.
export function closestPointOnCsgMesh(
  mesh: CsgMesh,
  point: CsgVec3,
): { point: CsgVec3; distance: number; normal: CsgVec3; polygonIndex: number } | null {
  if (mesh.polygons.length === 0) return null;
  let bestDistSq = Infinity;
  let bestPt: CsgVec3 | null = null;
  let bestNorm: CsgVec3 | null = null;
  let bestPoly = -1;

  for (let i = 0; i < mesh.polygons.length; i++) {
    const poly = mesh.polygons[i];
    const verts = poly.vertices;
    if (verts.length < 3) continue;
    const p0 = verts[0].pos;
    for (let j = 1; j < verts.length - 1; j++) {
      const candidate = closestPointOnTriangle(point, p0, verts[j].pos, verts[j + 1].pos);
      const d2 = vec3DistSq(point, candidate);
      if (d2 < bestDistSq) {
        bestDistSq = d2;
        bestPt = candidate;
        bestNorm = vec3Clone(poly.plane.normal);
        bestPoly = i;
      }
    }
  }
  if (!bestPt || !bestNorm || bestPoly < 0) return null;
  return {
    point: bestPt,
    distance: Math.sqrt(bestDistSq),
    normal: bestNorm,
    polygonIndex: bestPoly,
  };
}

export function recenterMeshToOrigin(mesh: CsgMesh): { localMesh: CsgMesh; worldCenter: CsgVec3 } {
  const center = vec3Clone(mesh.bounds.center);
  if (
    Math.abs(center.x) <= CSG_EPSILON &&
    Math.abs(center.y) <= CSG_EPSILON &&
    Math.abs(center.z) <= CSG_EPSILON
  ) {
    return {
      localMesh: cloneMeshSnapshot(mesh),
      worldCenter: vec3(0, 0, 0),
    };
  }
  const polys = mesh.polygons.map((src) => {
    const p = clonePolygon(src);
    for (let i = 0; i < p.vertices.length; i++) {
      p.vertices[i].pos.x -= center.x;
      p.vertices[i].pos.y -= center.y;
      p.vertices[i].pos.z -= center.z;
    }
    p.plane.w -= p.plane.normal.x * center.x + p.plane.normal.y * center.y + p.plane.normal.z * center.z;
    return p;
  });
  const localMesh = createCsgMesh(polys, mesh.color, mesh.usePartColor, Boolean(mesh.truncated), {
    smoothingAngle: mesh.smoothingAngle,
    collisionFidelity: mesh.collisionFidelity,
    renderFidelity: mesh.renderFidelity,
    fluidFidelity: mesh.fluidFidelity,
    origin: vec3(0, 0, 0),
    rotation: mesh.rotation,
  });
  return { localMesh, worldCenter: center };
}

// ---------------------------------------------------------------------------
// High-level part operations and operation registry
// ---------------------------------------------------------------------------

function clonePartSnapshot(part: CsgPartInput): CsgPartInput {
  return { ...part };
}

function cloneOperationProperties(props: CsgPartOperationProperties): CsgPartOperationProperties {
  return {
    ...props,
    color: [props.color[0], props.color[1], props.color[2]],
  };
}

function cloneOperationRecord(rec: CsgOperationRecord): CsgOperationRecord {
  return {
    ...rec,
    sources: rec.sources.map(clonePartSnapshot),
    color: [rec.color[0], rec.color[1], rec.color[2]],
    properties: cloneOperationProperties(rec.properties),
  };
}

function isNegatedPart(part: CsgPartInput): boolean {
  return Boolean(part.negated) || part.className === 'NegateOperation';
}

function isPartOperationClass(className: string | undefined): boolean {
  return (
    className === 'UnionOperation' ||
    className === 'NegateOperation' ||
    className === 'IntersectOperation' ||
    className === 'PartOperation'
  );
}

const CSG_ELIGIBLE_CLASSES = new Set([
  'Part',
  'WedgePart',
  'CornerWedgePart',
  'Seat',
  'VehicleSeat',
  'SpawnLocation',
  'UnionOperation',
  'NegateOperation',
  'IntersectOperation',
  'PartOperation',
]);

export function isCsgEligiblePart(part: Pick<CsgPartInput, 'className'> | null | undefined): boolean {
  return Boolean(part && CSG_ELIGIBLE_CLASSES.has(part.className));
}

function resolvePartMesh(
  part: CsgPartInput,
  registry?: CsgRegistry,
  buildOptions?: CsgBuildPartOptions,
): CsgMesh {
  if (registry && isPartOperationClass(part.className)) {
    const existing = registry.getMesh(part.id);
    if (existing && existing.polygons.length > 0) {
      const oldOrigin = existing.origin ?? existing.bounds.center;
      const oldRot = existing.rotation ?? vec3(0, 0, 0);
      const newOrigin = vec3(part.x, part.y, part.z);
      const newRot = vec3(part.rx ?? 0, part.ry ?? 0, part.rz ?? 0);

      const moved =
        Math.abs(newOrigin.x - oldOrigin.x) > CSG_EPSILON ||
        Math.abs(newOrigin.y - oldOrigin.y) > CSG_EPSILON ||
        Math.abs(newOrigin.z - oldOrigin.z) > CSG_EPSILON;
      const rotated =
        Math.abs(newRot.x - oldRot.x) > CSG_EPSILON ||
        Math.abs(newRot.y - oldRot.y) > CSG_EPSILON ||
        Math.abs(newRot.z - oldRot.z) > CSG_EPSILON;

      let polys: CsgPolygon[];
      if (!moved && !rotated) {
        polys = existing.polygons.map(clonePolygon);
      } else {
        polys = [];
        const hasOldRot =
          Math.abs(oldRot.x) > CSG_EPSILON ||
          Math.abs(oldRot.y) > CSG_EPSILON ||
          Math.abs(oldRot.z) > CSG_EPSILON;
        const hasNewRot =
          Math.abs(newRot.x) > CSG_EPSILON ||
          Math.abs(newRot.y) > CSG_EPSILON ||
          Math.abs(newRot.z) > CSG_EPSILON;
        for (let i = 0; i < existing.polygons.length; i++) {
          const src = existing.polygons[i];
          const verts: CsgVertex[] = src.vertices.map((v) => {
            let p = vec3Sub(v.pos, oldOrigin);
            let n = vec3Clone(v.normal);
            if (rotated && hasOldRot) {
              p = inverseRotateVec3YXZ(p, oldRot.x, oldRot.y, oldRot.z);
              n = inverseRotateVec3YXZ(n, oldRot.x, oldRot.y, oldRot.z);
            }
            if (rotated && hasNewRot) {
              p = rotateVec3YXZ(p, newRot.x, newRot.y, newRot.z);
              n = rotateVec3YXZ(n, newRot.x, newRot.y, newRot.z);
            }
            return {
              pos: vec3Add(p, newOrigin),
              normal: vec3Normalize(n),
              color: cloneColor(v.color),
            };
          });
          const poly = makePolygon(verts, src.shared);
          if (poly) polys.push(poly);
        }
      }

      const partColor: [number, number, number] = [
        clampColorChannel(part.r, existing.color[0]),
        clampColorChannel(part.g, existing.color[1]),
        clampColorChannel(part.b, existing.color[2]),
      ];
      // Bake override color onto faces when UsePartColor is active on this PartOperation
      // (so painted NegateOperations and recolored UnionOperations propagate their color into nested CSG).
      if (part.usePartColor || existing.usePartColor) {
        for (let i = 0; i < polys.length; i++) {
          const poly = polys[i];
          poly.shared = { color: [partColor[0], partColor[1], partColor[2]] };
          for (let j = 0; j < poly.vertices.length; j++) {
            poly.vertices[j].color = [partColor[0], partColor[1], partColor[2]];
          }
        }
      }

      return createCsgMesh(
        polys,
        partColor,
        part.usePartColor ?? existing.usePartColor,
        Boolean(existing.truncated),
        {
          smoothingAngle: part.smoothingAngle ?? existing.smoothingAngle,
          collisionFidelity: part.collisionFidelity ?? existing.collisionFidelity,
          renderFidelity: part.renderFidelity ?? existing.renderFidelity,
          fluidFidelity: part.fluidFidelity ?? existing.fluidFidelity,
          origin: newOrigin,
          rotation: newRot,
        },
      );
    }
  }
  return buildPartMesh(part, buildOptions);
}

function buildPartOperationProperties(
  primary: CsgPartInput,
  className: CsgPartOperationClass,
  overrides: {
    usePartColor: boolean;
    smoothingAngle?: number;
    collisionFidelity?: CsgCollisionFidelity;
    renderFidelity?: CsgRenderFidelity;
    fluidFidelity?: CsgFluidFidelity;
    color?: [number, number, number];
  },
): CsgPartOperationProperties {
  const color: [number, number, number] = overrides.color
    ? [overrides.color[0], overrides.color[1], overrides.color[2]]
    : [primary.r, primary.g, primary.b];
  return {
    className,
    name: primary.name,
    parentId: primary.parentId,
    usePartColor: overrides.usePartColor,
    smoothingAngle: clampSmoothingAngle(overrides.smoothingAngle ?? primary.smoothingAngle ?? 0),
    collisionFidelity: overrides.collisionFidelity ?? primary.collisionFidelity ?? 'Default',
    renderFidelity: overrides.renderFidelity ?? primary.renderFidelity ?? 'Automatic',
    fluidFidelity: overrides.fluidFidelity ?? primary.fluidFidelity ?? 'UseCollisionGeometry',
    color,
    material: primary.material,
    transparency: className === 'NegateOperation' ? (primary.transparency ?? 0.5) : primary.transparency,
    reflectance: primary.reflectance,
    anchored: primary.anchored,
    canCollide: primary.canCollide,
    canTouch: primary.canTouch,
    canQuery: primary.canQuery,
    castShadow: primary.castShadow,
    locked: primary.locked,
    massless: primary.massless,
    archivable: primary.archivable,
    collisionGroup: primary.collisionGroup,
  };
}

export interface CsgPropertyPatch {
  usePartColor?: boolean;
  smoothingAngle?: number;
  collisionFidelity?: CsgCollisionFidelity;
  renderFidelity?: CsgRenderFidelity;
  fluidFidelity?: CsgFluidFidelity;
  color?: [number, number, number];
}

export type CsgHistoryAction = 'register' | 'separate' | 'updateProperties' | 'remove';

interface CsgRegistryEntrySnapshot {
  resultId: number;
  mesh: CsgMesh;
  record?: CsgOperationRecord;
}

interface CsgExtraSnapshot {
  resultId: number;
  before: CsgRegistryEntrySnapshot | null;
  after: CsgRegistryEntrySnapshot | null;
}

interface CsgHistoryEntry {
  action: CsgHistoryAction;
  resultId: number;
  opId?: number;
  before: CsgRegistryEntrySnapshot | null;
  after: CsgRegistryEntrySnapshot | null;
  extras?: CsgExtraSnapshot[];
  nestedUpdate?: {
    opId: number;
    before: CsgRegistryEntrySnapshot[];
    after: CsgRegistryEntrySnapshot[];
  };
}

export interface CsgHistoryResult {
  action: CsgHistoryAction;
  resultId: number;
  opId?: number;
  mesh?: CsgMesh;
  record?: CsgOperationRecord;
  restoredSources?: CsgPartInput[];
}

export interface CsgMeshDiagnostics {
  isValid: boolean;
  isWatertight: boolean;
  polygonCount: number;
  triangleCount: number;
  degenerateTriangles: number;
  openBoundaryEdges: number;
  nonManifoldEdges: number;
  hasNaN: boolean;
  signedVolume: number;
}

function cloneMeshSnapshot(mesh: CsgMesh): CsgMesh {
  return createCsgMesh(
    mesh.polygons.map(clonePolygon),
    mesh.color,
    mesh.usePartColor,
    Boolean(mesh.truncated),
    {
      smoothingAngle: mesh.smoothingAngle,
      collisionFidelity: mesh.collisionFidelity,
      renderFidelity: mesh.renderFidelity,
      fluidFidelity: mesh.fluidFidelity,
    },
  );
}

let nextOpId = 1;

export class CsgRegistry {
  private readonly meshes = new Map<number, CsgMesh>();
  private readonly glBuffers = new Map<number, CsgGlBuffers>();
  private readonly indexedGlBuffers = new Map<number, CsgIndexedGlBuffers>();
  private readonly collisionMeshes = new Map<number, { fidelity: CsgCollisionFidelity; mesh: CsgMesh }>();
  private readonly recordsByOpId = new Map<number, CsgOperationRecord>();
  private readonly opIdByResultId = new Map<number, number>();
  private readonly nestedChildrenByOpId = new Map<number, CsgRegistryEntrySnapshot[]>();
  private readonly undoStack: CsgHistoryEntry[] = [];
  private readonly redoStack: CsgHistoryEntry[] = [];
  private readonly maxHistory: number;

  constructor(maxHistory = 64) {
    this.maxHistory = Math.max(0, Math.floor(maxHistory));
  }

  private invalidateDerivedCaches(resultId: number): void {
    this.glBuffers.delete(resultId);
    this.indexedGlBuffers.delete(resultId);
    this.collisionMeshes.delete(resultId);
  }

  private captureEntry(resultId: number): CsgRegistryEntrySnapshot | null {
    const mesh = this.meshes.get(resultId);
    if (!mesh) return null;
    const opId = this.opIdByResultId.get(resultId);
    const rec = opId !== undefined ? this.recordsByOpId.get(opId) : undefined;
    return {
      resultId,
      mesh: cloneMeshSnapshot(mesh),
      record: rec ? cloneOperationRecord(rec) : undefined,
    };
  }

  private applySnapshot(resultId: number, snap: CsgRegistryEntrySnapshot | null): void {
    const prevOpId = this.opIdByResultId.get(resultId);
    if (prevOpId !== undefined) {
      this.recordsByOpId.delete(prevOpId);
      this.opIdByResultId.delete(resultId);
    }
    this.invalidateDerivedCaches(resultId);
    if (!snap) {
      this.meshes.delete(resultId);
      return;
    }
    this.meshes.set(resultId, cloneMeshSnapshot(snap.mesh));
    if (snap.record) {
      const rec = cloneOperationRecord(snap.record);
      this.recordsByOpId.set(rec.opId, rec);
      this.opIdByResultId.set(resultId, rec.opId);
    }
  }

  private pushHistory(entry: CsgHistoryEntry): void {
    if (this.maxHistory <= 0) return;
    this.undoStack.push(entry);
    if (this.undoStack.length > this.maxHistory) {
      this.undoStack.shift();
    }
    this.redoStack.length = 0;
  }

  register(resultId: number, mesh: CsgMesh, record?: CsgOperationRecord): void {
    const before = this.captureEntry(resultId);
    // Preserve nested child PartOperation snapshots before overwriting resultId so multi-level Separate works.
    if (record && record.sources.length > 0) {
      const nested: CsgRegistryEntrySnapshot[] = [];
      for (let i = 0; i < record.sources.length; i++) {
        const src = record.sources[i];
        if (isPartOperationClass(src.className)) {
          const childSnap = this.captureEntry(src.id);
          if (childSnap) nested.push(childSnap);
        }
      }
      if (nested.length > 0) {
        this.nestedChildrenByOpId.set(record.opId, nested);
      }
    }

    this.meshes.set(resultId, mesh);
    this.invalidateDerivedCaches(resultId);
    if (record) {
      const prevOpId = this.opIdByResultId.get(resultId);
      if (prevOpId !== undefined && prevOpId !== record.opId) {
        this.recordsByOpId.delete(prevOpId);
      }
      this.recordsByOpId.set(record.opId, cloneOperationRecord(record));
      this.opIdByResultId.set(resultId, record.opId);
    }
    const after = this.captureEntry(resultId);
    this.pushHistory({
      action: 'register',
      resultId,
      opId: record?.opId,
      before,
      after,
    });
  }

  getMesh(id: number): CsgMesh | undefined {
    return this.meshes.get(id);
  }

  hasMesh(id: number): boolean {
    return this.meshes.has(id);
  }

  updateProperties(resultId: number, patch: CsgPropertyPatch): CsgMesh | null {
    const mesh = this.meshes.get(resultId);
    if (!mesh) return null;
    const before = this.captureEntry(resultId);
    const nextColor: [number, number, number] = patch.color
      ? [patch.color[0], patch.color[1], patch.color[2]]
      : [mesh.color[0], mesh.color[1], mesh.color[2]];
    const nextUsePartColor = patch.usePartColor ?? mesh.usePartColor;
    const nextSmoothing =
      patch.smoothingAngle !== undefined
        ? clampSmoothingAngle(patch.smoothingAngle)
        : (mesh.smoothingAngle ?? 0);
    const nextCollision = patch.collisionFidelity ?? mesh.collisionFidelity ?? 'Default';
    const nextRender = patch.renderFidelity ?? mesh.renderFidelity ?? 'Automatic';
    const nextFluid = patch.fluidFidelity ?? mesh.fluidFidelity ?? 'UseCollisionGeometry';

    const updated: CsgMesh = {
      ...mesh,
      color: nextColor,
      usePartColor: nextUsePartColor,
      smoothingAngle: nextSmoothing,
      collisionFidelity: nextCollision,
      renderFidelity: nextRender,
      fluidFidelity: nextFluid,
    };
    this.meshes.set(resultId, updated);
    this.invalidateDerivedCaches(resultId);

    const opId = this.opIdByResultId.get(resultId);
    if (opId !== undefined) {
      const rec = this.recordsByOpId.get(opId);
      if (rec) {
        rec.usePartColor = nextUsePartColor;
        rec.smoothingAngle = nextSmoothing;
        rec.collisionFidelity = nextCollision;
        rec.renderFidelity = nextRender;
        rec.fluidFidelity = nextFluid;
        rec.color = [nextColor[0], nextColor[1], nextColor[2]];
        rec.properties = {
          ...rec.properties,
          usePartColor: nextUsePartColor,
          smoothingAngle: nextSmoothing,
          collisionFidelity: nextCollision,
          renderFidelity: nextRender,
          fluidFidelity: nextFluid,
          color: [nextColor[0], nextColor[1], nextColor[2]],
        };
      }
    }
    this.pushHistory({
      action: 'updateProperties',
      resultId,
      opId,
      before,
      after: this.captureEntry(resultId),
    });
    return updated;
  }

  getGlBuffers(id: number): CsgGlBuffers | undefined {
    const cached = this.glBuffers.get(id);
    if (cached) return cached;
    const mesh = this.meshes.get(id);
    if (!mesh) return undefined;
    const buffers = buildGlBuffers(mesh);
    this.glBuffers.set(id, buffers);
    return buffers;
  }

  getIndexedGlBuffers(id: number): CsgIndexedGlBuffers | undefined {
    const cached = this.indexedGlBuffers.get(id);
    if (cached) return cached;
    const mesh = this.meshes.get(id);
    if (!mesh) return undefined;
    const buffers = buildIndexedGlBuffers(mesh);
    this.indexedGlBuffers.set(id, buffers);
    return buffers;
  }

  getCollisionMesh(id: number, fidelity?: CsgCollisionFidelity): CsgMesh | undefined {
    const mesh = this.meshes.get(id);
    if (!mesh) return undefined;
    const targetFidelity = fidelity ?? mesh.collisionFidelity ?? 'Default';
    const cached = this.collisionMeshes.get(id);
    if (cached && cached.fidelity === targetFidelity) return cached.mesh;
    const built = buildCollisionMesh(mesh, targetFidelity);
    this.collisionMeshes.set(id, { fidelity: targetFidelity, mesh: built });
    return built;
  }

  getRecord(opId: number): CsgOperationRecord | undefined {
    const rec = this.recordsByOpId.get(opId);
    return rec ? cloneOperationRecord(rec) : undefined;
  }

  getRecordByResultId(resultId: number): CsgOperationRecord | undefined {
    const opId = this.opIdByResultId.get(resultId);
    if (opId === undefined) return undefined;
    return this.getRecord(opId);
  }

  separateOperation(opId: number): CsgPartInput[] | null {
    const rec = this.recordsByOpId.get(opId);
    if (!rec) return null;
    const before = this.captureEntry(rec.resultId);
    const restored = rec.sources.map(clonePartSnapshot);
    this.recordsByOpId.delete(opId);
    this.opIdByResultId.delete(rec.resultId);
    this.meshes.delete(rec.resultId);
    this.invalidateDerivedCaches(rec.resultId);
    // Restore any nested child PartOperation meshes/records so multi-level Separate works seamlessly.
    const nested = this.nestedChildrenByOpId.get(opId);
    const extras: CsgExtraSnapshot[] = [];
    if (nested && nested.length > 0) {
      for (let i = 0; i < nested.length; i++) {
        const child = nested[i];
        if (child.resultId !== rec.resultId) {
          const childBefore = this.captureEntry(child.resultId);
          this.applySnapshot(child.resultId, child);
          extras.push({
            resultId: child.resultId,
            before: childBefore,
            after: this.captureEntry(child.resultId),
          });
        } else {
          this.applySnapshot(child.resultId, child);
        }
      }
    }
    this.pushHistory({
      action: 'separate',
      resultId: rec.resultId,
      opId,
      before,
      after: this.captureEntry(rec.resultId),
      extras: extras.length > 0 ? extras : undefined,
    });
    return restored;
  }

  // Non-uniformly scale a registered CSG mesh in place with undo/redo support.
  // Also scales recorded source snapshots around the same pivot so Separate and
  // recomputeOperation preserve the scaled dimensions and positions.
  scaleEntry(resultId: number, scale: CsgVec3, pivot?: CsgVec3): CsgMesh | null {
    const mesh = this.meshes.get(resultId);
    if (!mesh) return null;
    const before = this.captureEntry(resultId);
    const sx = Math.max(1e-4, Math.abs(finiteOr(scale.x, 1)));
    const sy = Math.max(1e-4, Math.abs(finiteOr(scale.y, 1)));
    const sz = Math.max(1e-4, Math.abs(finiteOr(scale.z, 1)));
    const center = pivot ? vec3Clone(pivot) : vec3Clone(mesh.origin ?? mesh.bounds.center);
    const scaled = scaleCsgMesh(mesh, { x: sx, y: sy, z: sz }, center);
    this.meshes.set(resultId, scaled);
    this.invalidateDerivedCaches(resultId);
    const opId = this.opIdByResultId.get(resultId);
    let nestedUpdate: CsgHistoryEntry['nestedUpdate'];
    if (opId !== undefined) {
      const rec = this.recordsByOpId.get(opId);
      if (rec) {
        rec.sources = rec.sources.map((s) => ({
          ...s,
          x: center.x + (finiteOr(s.x, 0) - center.x) * sx,
          y: center.y + (finiteOr(s.y, 0) - center.y) * sy,
          z: center.z + (finiteOr(s.z, 0) - center.z) * sz,
          sx: Math.max(1e-4, Math.abs(finiteOr(s.sx, 1)) * sx),
          sy: Math.max(1e-4, Math.abs(finiteOr(s.sy, 1)) * sy),
          sz: Math.max(1e-4, Math.abs(finiteOr(s.sz, 1)) * sz),
        }));
      }
      const nested = this.nestedChildrenByOpId.get(opId);
      if (nested && nested.length > 0) {
        const nextNested: CsgRegistryEntrySnapshot[] = nested.map((snap) => ({
          resultId: snap.resultId,
          mesh: scaleCsgMesh(snap.mesh, { x: sx, y: sy, z: sz }, center),
          record: snap.record
            ? {
                ...cloneOperationRecord(snap.record),
                sources: snap.record.sources.map((s) => ({
                  ...s,
                  x: center.x + (finiteOr(s.x, 0) - center.x) * sx,
                  y: center.y + (finiteOr(s.y, 0) - center.y) * sy,
                  z: center.z + (finiteOr(s.z, 0) - center.z) * sz,
                  sx: Math.max(1e-4, Math.abs(finiteOr(s.sx, 1)) * sx),
                  sy: Math.max(1e-4, Math.abs(finiteOr(s.sy, 1)) * sy),
                  sz: Math.max(1e-4, Math.abs(finiteOr(s.sz, 1)) * sz),
                })),
              }
            : undefined,
        }));
        nestedUpdate = { opId, before: nested, after: nextNested };
        this.nestedChildrenByOpId.set(opId, nextNested);
      }
    }
    this.pushHistory({
      action: 'updateProperties',
      resultId,
      opId,
      before,
      after: this.captureEntry(resultId),
      nestedUpdate,
    });
    return scaled;
  }

  // Split a registered CSG entry into disconnected solid shells (GeometryService SplitApart parity).
  // Assigns the first shell to `resultId` and each additional shell to `allocateId(index)`,
  // recording a single atomic Undo/Redo history entry.
  splitApartEntry(
    resultId: number,
    allocateId: (shellIndex: number) => number,
  ): Array<{ resultId: number; mesh: CsgMesh }> | null {
    const mesh = this.meshes.get(resultId);
    if (!mesh) return null;
    const shells = splitDisconnectedShells(mesh);
    if (shells.length <= 1) {
      return [{ resultId, mesh }];
    }

    const before = this.captureEntry(resultId);
    const srcRec = this.getRecordByResultId(resultId);
    const extras: CsgExtraSnapshot[] = [];
    const results: Array<{ resultId: number; mesh: CsgMesh }> = [];

    // First shell replaces resultId in place.
    this.meshes.set(resultId, shells[0]);
    this.invalidateDerivedCaches(resultId);
    results.push({ resultId, mesh: shells[0] });

    for (let i = 1; i < shells.length; i++) {
      const nextId = allocateId(i);
      const childBefore = this.captureEntry(nextId);
      const shellMesh = shells[i];
      const opId = nextOpId++;
      this.meshes.set(nextId, shellMesh);
      this.invalidateDerivedCaches(nextId);
      if (srcRec) {
        const shellRec: CsgOperationRecord = {
          ...cloneOperationRecord(srcRec),
          opId,
          resultId: nextId,
          createdAt: Date.now(),
        };
        this.recordsByOpId.set(opId, shellRec);
        this.opIdByResultId.set(nextId, opId);
      }
      extras.push({
        resultId: nextId,
        before: childBefore,
        after: this.captureEntry(nextId),
      });
      results.push({ resultId: nextId, mesh: shellMesh });
    }

    this.pushHistory({
      action: 'updateProperties',
      resultId,
      opId: this.opIdByResultId.get(resultId),
      before,
      after: this.captureEntry(resultId),
      extras,
    });
    return results;
  }

  // Slice a registered CSG entry along a plane into front (`resultId`) and back (`backResultId`)
  // watertight halves under a single atomic Undo/Redo history entry.
  sliceEntry(
    resultId: number,
    backResultId: number,
    plane: CsgPlane,
    limits?: CsgLimits,
  ): { front: CsgMesh; back: CsgMesh } | null {
    const mesh = this.meshes.get(resultId);
    if (!mesh) return null;
    const { front, back } = sliceMeshByPlane(mesh, plane, limits);
    if (front.polygons.length === 0 || back.polygons.length === 0) {
      return { front, back };
    }
    const before = this.captureEntry(resultId);
    const backBefore = this.captureEntry(backResultId);
    const srcRec = this.getRecordByResultId(resultId);

    this.meshes.set(resultId, front);
    this.invalidateDerivedCaches(resultId);
    this.meshes.set(backResultId, back);
    this.invalidateDerivedCaches(backResultId);

    if (srcRec) {
      const backOpId = nextOpId++;
      this.recordsByOpId.set(backOpId, {
        ...cloneOperationRecord(srcRec),
        opId: backOpId,
        resultId: backResultId,
        createdAt: Date.now(),
      });
      this.opIdByResultId.set(backResultId, backOpId);
    }

    this.pushHistory({
      action: 'updateProperties',
      resultId,
      opId: this.opIdByResultId.get(resultId),
      before,
      after: this.captureEntry(resultId),
      extras: [
        {
          resultId: backResultId,
          before: backBefore,
          after: this.captureEntry(backResultId),
        },
      ],
    });
    return { front, back };
  }

  separateByResultId(resultId: number): CsgPartInput[] | null {
    const opId = this.opIdByResultId.get(resultId);
    if (opId === undefined) return null;
    return this.separateOperation(opId);
  }

  // Clone an existing registered CSG operation (e.g. Studio Ctrl+D Duplicate) to a new resultId,
  // optionally translating its mesh and recorded source snapshots by `offset`.
  cloneEntry(
    sourceResultId: number,
    targetResultId: number,
    offset?: CsgVec3,
  ): CsgOperationResult | null {
    const srcMesh = this.meshes.get(sourceResultId);
    if (!srcMesh) return null;
    const dx = finiteOr(offset?.x, 0);
    const dy = finiteOr(offset?.y, 0);
    const dz = finiteOr(offset?.z, 0);
    const hasOffset = Math.abs(dx) > CSG_EPSILON || Math.abs(dy) > CSG_EPSILON || Math.abs(dz) > CSG_EPSILON;

    const clonedPolys = srcMesh.polygons.map((poly) => {
      const cp = clonePolygon(poly);
      if (hasOffset) {
        for (let i = 0; i < cp.vertices.length; i++) {
          cp.vertices[i].pos.x += dx;
          cp.vertices[i].pos.y += dy;
          cp.vertices[i].pos.z += dz;
        }
        cp.plane.w += cp.plane.normal.x * dx + cp.plane.normal.y * dy + cp.plane.normal.z * dz;
      }
      return cp;
    });
    const newOrigin = srcMesh.origin
      ? vec3(srcMesh.origin.x + dx, srcMesh.origin.y + dy, srcMesh.origin.z + dz)
      : undefined;
    const newMesh = createCsgMesh(clonedPolys, srcMesh.color, srcMesh.usePartColor, Boolean(srcMesh.truncated), {
      smoothingAngle: srcMesh.smoothingAngle,
      collisionFidelity: srcMesh.collisionFidelity,
      renderFidelity: srcMesh.renderFidelity,
      fluidFidelity: srcMesh.fluidFidelity,
      origin: newOrigin,
      rotation: srcMesh.rotation ? vec3Clone(srcMesh.rotation) : undefined,
    });

    const srcRec = this.getRecordByResultId(sourceResultId);
    const opId = nextOpId++;
    const newRecord: CsgOperationRecord = srcRec
      ? {
          ...cloneOperationRecord(srcRec),
          opId,
          resultId: targetResultId,
          sources: srcRec.sources.map((s) => ({
            ...s,
            x: finiteOr(s.x, 0) + dx,
            y: finiteOr(s.y, 0) + dy,
            z: finiteOr(s.z, 0) + dz,
          })),
          createdAt: Date.now(),
        }
      : {
          opId,
          resultId: targetResultId,
          kind: 'union',
          sources: [],
          usePartColor: newMesh.usePartColor,
          smoothingAngle: newMesh.smoothingAngle ?? 0,
          collisionFidelity: newMesh.collisionFidelity ?? 'Default',
          renderFidelity: newMesh.renderFidelity ?? 'Automatic',
          fluidFidelity: newMesh.fluidFidelity ?? 'UseCollisionGeometry',
          color: [newMesh.color[0], newMesh.color[1], newMesh.color[2]],
          properties: {
            className: 'UnionOperation',
            usePartColor: newMesh.usePartColor,
            smoothingAngle: newMesh.smoothingAngle ?? 0,
            collisionFidelity: newMesh.collisionFidelity ?? 'Default',
            renderFidelity: newMesh.renderFidelity ?? 'Automatic',
            fluidFidelity: newMesh.fluidFidelity ?? 'UseCollisionGeometry',
            color: [newMesh.color[0], newMesh.color[1], newMesh.color[2]],
          },
          createdAt: Date.now(),
        };

    this.register(targetResultId, newMesh, newRecord);
    if (srcRec) {
      const srcNested = this.nestedChildrenByOpId.get(srcRec.opId);
      if (srcNested && srcNested.length > 0) {
        const clonedNested: CsgRegistryEntrySnapshot[] = srcNested.map((snap) => {
          const childMesh = hasOffset ? transformMesh(snap.mesh, vec3(dx, dy, dz)) : cloneMeshSnapshot(snap.mesh);
          const childRec = snap.record
            ? {
                ...cloneOperationRecord(snap.record),
                sources: snap.record.sources.map((s) => ({
                  ...s,
                  x: finiteOr(s.x, 0) + dx,
                  y: finiteOr(s.y, 0) + dy,
                  z: finiteOr(s.z, 0) + dz,
                })),
              }
            : undefined;
          return {
            resultId: snap.resultId,
            mesh: childMesh,
            record: childRec,
          };
        });
        this.nestedChildrenByOpId.set(opId, clonedNested);
      }
    }
    return { mesh: newMesh, record: newRecord };
  }

  // Rebuild an existing registered operation from its recorded source parts with updated options
  // (e.g. changing RenderFidelity from 'Performance' to 'Precise' or toggling mergeCoplanar).
  recomputeOperation(
    resultId: number,
    overrides?: Partial<CsgOperationOptions> & { usePartColor?: boolean },
  ): CsgOperationResult | null {
    const rec = this.getRecordByResultId(resultId);
    if (!rec || rec.sources.length === 0) return null;
    const opts: CsgOperationOptions = {
      resultId,
      registry: this,
      limits: overrides?.limits,
      buildOptions: overrides?.buildOptions,
      smoothingAngle: overrides?.smoothingAngle ?? rec.smoothingAngle,
      collisionFidelity: overrides?.collisionFidelity ?? rec.collisionFidelity,
      renderFidelity: overrides?.renderFidelity ?? rec.renderFidelity,
      fluidFidelity: overrides?.fluidFidelity ?? rec.fluidFidelity,
      mergeCoplanar: overrides?.mergeCoplanar,
    };
    const usePartColor = overrides?.usePartColor ?? rec.usePartColor;
    if (rec.kind === 'negate') {
      return negatePart(rec.sources[0], opts);
    }
    if (rec.kind === 'intersect') {
      return intersectParts(rec.sources, usePartColor, opts);
    }
    return unionParts(rec.sources, usePartColor, opts);
  }

  remove(id: number): boolean {
    const before = this.captureEntry(id);
    const hadMesh = this.meshes.delete(id);
    this.invalidateDerivedCaches(id);
    const opId = this.opIdByResultId.get(id);
    if (opId !== undefined) {
      this.opIdByResultId.delete(id);
      this.recordsByOpId.delete(opId);
    }
    if (hadMesh || opId !== undefined) {
      this.pushHistory({
        action: 'remove',
        resultId: id,
        opId,
        before,
        after: null,
      });
      return true;
    }
    return false;
  }

  get canUndo(): boolean {
    return this.undoStack.length > 0;
  }

  get canRedo(): boolean {
    return this.redoStack.length > 0;
  }

  get undoCount(): number {
    return this.undoStack.length;
  }

  get redoCount(): number {
    return this.redoStack.length;
  }

  undo(): CsgHistoryResult | null {
    const entry = this.undoStack.pop();
    if (!entry) return null;
    if (entry.extras) {
      for (let i = entry.extras.length - 1; i >= 0; i--) {
        this.applySnapshot(entry.extras[i].resultId, entry.extras[i].before);
      }
    }
    if (entry.nestedUpdate) {
      this.nestedChildrenByOpId.set(entry.nestedUpdate.opId, entry.nestedUpdate.before);
    }
    this.applySnapshot(entry.resultId, entry.before);
    this.redoStack.push(entry);
    const restoredSources =
      entry.action === 'register' && entry.after?.record
        ? entry.after.record.sources.map(clonePartSnapshot)
        : undefined;
    return {
      action: entry.action,
      resultId: entry.resultId,
      opId: entry.opId,
      mesh: this.meshes.get(entry.resultId),
      record: this.getRecordByResultId(entry.resultId),
      restoredSources,
    };
  }

  redo(): CsgHistoryResult | null {
    const entry = this.redoStack.pop();
    if (!entry) return null;
    if (entry.nestedUpdate) {
      this.nestedChildrenByOpId.set(entry.nestedUpdate.opId, entry.nestedUpdate.after);
    }
    this.applySnapshot(entry.resultId, entry.after);
    if (entry.extras) {
      for (let i = 0; i < entry.extras.length; i++) {
        this.applySnapshot(entry.extras[i].resultId, entry.extras[i].after);
      }
    }
    this.undoStack.push(entry);
    const restoredSources =
      entry.action === 'separate' && entry.before?.record
        ? entry.before.record.sources.map(clonePartSnapshot)
        : undefined;
    return {
      action: entry.action,
      resultId: entry.resultId,
      opId: entry.opId,
      mesh: this.meshes.get(entry.resultId),
      record: this.getRecordByResultId(entry.resultId),
      restoredSources,
    };
  }

  clearHistory(): void {
    this.undoStack.length = 0;
    this.redoStack.length = 0;
  }

  clear(): void {
    this.meshes.clear();
    this.glBuffers.clear();
    this.indexedGlBuffers.clear();
    this.collisionMeshes.clear();
    this.recordsByOpId.clear();
    this.opIdByResultId.clear();
    this.nestedChildrenByOpId.clear();
    this.undoStack.length = 0;
    this.redoStack.length = 0;
  }

  get size(): number {
    return this.meshes.size;
  }

  allIds(): number[] {
    return Array.from(this.meshes.keys());
  }

  allRecords(): CsgOperationRecord[] {
    return Array.from(this.recordsByOpId.values()).map(cloneOperationRecord);
  }

  // Raycast against all registered meshes and return the closest hit.
  raycastClosest(
    origin: CsgVec3,
    direction: CsgVec3,
    maxDistanceOrOptions: number | { maxDistance?: number; backfaceCull?: boolean } = Infinity,
  ): { resultId: number; hit: CsgRaycastHit } | null {
    const initialMax =
      typeof maxDistanceOrOptions === 'number'
        ? maxDistanceOrOptions
        : (maxDistanceOrOptions?.maxDistance ?? Infinity);
    const backfaceCull =
      typeof maxDistanceOrOptions === 'object' && Boolean(maxDistanceOrOptions?.backfaceCull);
    let bestDist = initialMax;
    let bestResult: { resultId: number; hit: CsgRaycastHit } | null = null;
    for (const [id, mesh] of this.meshes.entries()) {
      const hit = raycastCsgMesh(mesh, origin, direction, {
        maxDistance: bestDist,
        backfaceCull,
      });
      if (hit && hit.distance < bestDist) {
        bestDist = hit.distance;
        bestResult = { resultId: id, hit };
      }
    }
    return bestResult;
  }

  // Export all registered meshes, operation records, and nested child snapshots as JSON-safe data.
  exportSnapshot(): SerializedCsgRegistry {
    const entries: SerializedCsgRegistryEntry[] = [];
    for (const [resultId, mesh] of this.meshes.entries()) {
      const rec = this.getRecordByResultId(resultId);
      entries.push({
        resultId,
        mesh: serializeCsgMesh(mesh),
        record: rec ? cloneOperationRecord(rec) : undefined,
      });
    }
    const nestedChildren: Array<{ opId: number; children: SerializedCsgRegistryEntry[] }> = [];
    for (const [opId, list] of this.nestedChildrenByOpId.entries()) {
      if (!this.recordsByOpId.has(opId) || list.length === 0) continue;
      nestedChildren.push({
        opId,
        children: list.map((snap) => ({
          resultId: snap.resultId,
          mesh: serializeCsgMesh(snap.mesh),
          record: snap.record ? cloneOperationRecord(snap.record) : undefined,
        })),
      });
    }
    return {
      version: 1,
      entries,
      nestedChildren: nestedChildren.length > 0 ? nestedChildren : undefined,
    };
  }

  // Restore a previously exported snapshot (clears existing state and resets history).
  importSnapshot(snapshot: SerializedCsgRegistry): void {
    this.clear();
    if (!snapshot || !Array.isArray(snapshot.entries)) return;
    for (let i = 0; i < snapshot.entries.length; i++) {
      const item = snapshot.entries[i];
      if (!item || typeof item.resultId !== 'number' || !item.mesh) continue;
      const mesh = deserializeCsgMesh(item.mesh);
      this.meshes.set(item.resultId, mesh);
      if (item.record) {
        const rec = cloneOperationRecord(item.record);
        if (rec.opId >= nextOpId) nextOpId = rec.opId + 1;
        this.recordsByOpId.set(rec.opId, rec);
        this.opIdByResultId.set(item.resultId, rec.opId);
      }
    }
    if (Array.isArray(snapshot.nestedChildren)) {
      for (let i = 0; i < snapshot.nestedChildren.length; i++) {
        const group = snapshot.nestedChildren[i];
        if (!group || typeof group.opId !== 'number' || !Array.isArray(group.children)) continue;
        const restoredList: CsgRegistryEntrySnapshot[] = [];
        for (let j = 0; j < group.children.length; j++) {
          const ch = group.children[j];
          if (!ch || typeof ch.resultId !== 'number' || !ch.mesh) continue;
          const rec = ch.record ? cloneOperationRecord(ch.record) : undefined;
          if (rec && rec.opId >= nextOpId) nextOpId = rec.opId + 1;
          restoredList.push({
            resultId: ch.resultId,
            mesh: deserializeCsgMesh(ch.mesh),
            record: rec,
          });
        }
        if (restoredList.length > 0) {
          this.nestedChildrenByOpId.set(group.opId, restoredList);
        }
      }
    }
  }

  getStats(): CsgRegistryStats {
    let totalPolygons = 0;
    let totalTriangles = 0;
    let truncatedCount = 0;
    for (const mesh of this.meshes.values()) {
      totalPolygons += mesh.polygons.length;
      totalTriangles += mesh.triangleCount;
      if (mesh.truncated) truncatedCount++;
    }
    return {
      entryCount: this.meshes.size,
      recordCount: this.recordsByOpId.size,
      totalPolygons,
      totalTriangles,
      truncatedCount,
      cachedGlBuffers: this.glBuffers.size,
      cachedIndexedBuffers: this.indexedGlBuffers.size,
      cachedCollisionMeshes: this.collisionMeshes.size,
      undoCount: this.undoStack.length,
      redoCount: this.redoStack.length,
    };
  }

  // Return the CSG nesting depth for a registered resultId (0 if not a recorded operation,
  // 1 for a single-level Union/Intersect/Negate, >1 for nested PartOperations).
  getOperationDepth(resultId: number): number {
    const opId = this.opIdByResultId.get(resultId);
    if (opId === undefined) return 0;
    const seen = new Set<number>();
    const depthOfOp = (id: number): number => {
      if (seen.has(id)) return 1;
      seen.add(id);
      const children = this.nestedChildrenByOpId.get(id);
      if (!children || children.length === 0) return 1;
      let maxChild = 0;
      for (let i = 0; i < children.length; i++) {
        const childOpId = children[i].record?.opId;
        if (childOpId !== undefined) {
          const d = depthOfOp(childOpId);
          if (d > maxChild) maxChild = d;
        }
      }
      return 1 + maxChild;
    };
    return depthOfOp(opId);
  }

  // Inspect all primitive leaf source parts of a (possibly nested) PartOperation without mutating state.
  getLeafSources(resultId: number): CsgPartInput[] {
    const opId = this.opIdByResultId.get(resultId);
    if (opId === undefined) return [];
    const rec = this.recordsByOpId.get(opId);
    if (!rec) return [];
    const out: CsgPartInput[] = [];
    const seenOps = new Set<number>();

    const collect = (curRec: CsgOperationRecord): void => {
      if (seenOps.has(curRec.opId)) return;
      seenOps.add(curRec.opId);
      const children = this.nestedChildrenByOpId.get(curRec.opId);
      const childByResultId = new Map<number, CsgOperationRecord>();
      if (children) {
        for (let i = 0; i < children.length; i++) {
          if (children[i].record) {
            childByResultId.set(children[i].resultId, children[i].record!);
          }
        }
      }
      for (let i = 0; i < curRec.sources.length; i++) {
        const src = curRec.sources[i];
        const nestedRec = isPartOperationClass(src.className) ? childByResultId.get(src.id) : undefined;
        if (nestedRec) {
          collect(nestedRec);
        } else {
          out.push(clonePartSnapshot(src));
        }
      }
    };

    collect(rec);
    return out;
  }
}

export const defaultCsgRegistry = new CsgRegistry();

export interface CsgOperationOptions {
  resultId?: number;
  registry?: CsgRegistry;
  limits?: CsgLimits;
  buildOptions?: CsgBuildPartOptions;
  smoothingAngle?: number;
  collisionFidelity?: CsgCollisionFidelity;
  renderFidelity?: CsgRenderFidelity;
  fluidFidelity?: CsgFluidFidelity;
  mergeCoplanar?: boolean;
}

export function unionParts(
  parts: CsgPartInput[],
  usePartColor = false,
  options?: CsgOperationOptions,
): CsgOperationResult {
  if (parts.length === 0) {
    throw new Error('unionParts requires at least one part');
  }
  const positives: CsgPartInput[] = [];
  const negatives: CsgPartInput[] = [];
  for (let i = 0; i < parts.length; i++) {
    if (isNegatedPart(parts[i])) negatives.push(parts[i]);
    else positives.push(parts[i]);
  }
  if (positives.length === 0) {
    throw new Error('unionParts requires at least one non-negated part');
  }

  const primary = positives[0];
  const color: [number, number, number] = [
    clampColorChannel(primary.r, DEFAULT_PART_COLOR[0]),
    clampColorChannel(primary.g, DEFAULT_PART_COLOR[1]),
    clampColorChannel(primary.b, DEFAULT_PART_COLOR[2]),
  ];
  const buildOpts = options?.renderFidelity
    ? getRenderFidelityBuildOptions(options.renderFidelity, options.buildOptions)
    : options?.buildOptions;

  // Build all positive meshes and group them into AABB-overlapping connected components
  // so disjoint clusters avoid unnecessary BSP splits and overlapping clusters use balanced union.
  const posMeshes = positives.map((p) => resolvePartMesh(p, options?.registry, buildOpts));
  const visited = new Uint8Array(posMeshes.length);
  const components: CsgMesh[] = [];

  for (let i = 0; i < posMeshes.length; i++) {
    if (visited[i]) continue;
    const queue: number[] = [i];
    visited[i] = 1;
    const cluster: CsgMesh[] = [];
    while (queue.length > 0) {
      const curIdx = queue.pop()!;
      const curMesh = posMeshes[curIdx];
      cluster.push(curMesh);
      for (let j = 0; j < posMeshes.length; j++) {
        if (!visited[j] && boundsOverlap(curMesh.bounds, posMeshes[j].bounds, CSG_EPSILON)) {
          visited[j] = 1;
          queue.push(j);
        }
      }
    }
    components.push(unionMeshCluster(cluster, options?.limits));
  }

  // Subtract each negative cutter only from components whose bounds overlap it.
  if (negatives.length > 0) {
    const cutters = negatives.map((n) => resolvePartMesh(n, options?.registry, buildOpts));
    for (let c = 0; c < cutters.length; c++) {
      const cutter = cutters[c];
      for (let k = 0; k < components.length; k++) {
        if (components[k].polygons.length > 0 && boundsOverlap(components[k].bounds, cutter.bounds, CSG_EPSILON)) {
          components[k] = csgSubtract(components[k], cutter, options?.limits);
        }
      }
    }
  }

  let truncated = false;
  const combinedPolys: CsgPolygon[] = [];
  for (let k = 0; k < components.length; k++) {
    if (components[k].truncated) truncated = true;
    const polys = components[k].polygons;
    for (let p = 0; p < polys.length; p++) combinedPolys.push(polys[p]);
  }
  const acc = { polygons: combinedPolys, truncated };

  const properties = buildPartOperationProperties(primary, 'UnionOperation', {
    usePartColor,
    smoothingAngle: options?.smoothingAngle,
    collisionFidelity: options?.collisionFidelity,
    renderFidelity: options?.renderFidelity,
    fluidFidelity: options?.fluidFidelity,
    color,
  });

  const rawMesh = createCsgMesh(acc.polygons, color, usePartColor, Boolean(acc.truncated), {
    smoothingAngle: properties.smoothingAngle,
    collisionFidelity: properties.collisionFidelity,
    renderFidelity: properties.renderFidelity,
    fluidFidelity: properties.fluidFidelity,
    origin: vec3(finiteOr(primary.x, 0), finiteOr(primary.y, 0), finiteOr(primary.z, 0)),
    rotation: vec3(finiteOr(primary.rx, 0), finiteOr(primary.ry, 0), finiteOr(primary.rz, 0)),
  });
  const mesh = options?.mergeCoplanar ? mergeCoplanarPolygons(rawMesh) : rawMesh;
  const opId = nextOpId++;
  const resultId = options?.resultId ?? primary.id;
  const record: CsgOperationRecord = {
    opId,
    resultId,
    kind: negatives.length > 0 ? 'subtract' : 'union',
    sources: parts.map(clonePartSnapshot),
    usePartColor,
    smoothingAngle: properties.smoothingAngle,
    collisionFidelity: properties.collisionFidelity,
    renderFidelity: properties.renderFidelity,
    fluidFidelity: properties.fluidFidelity,
    color: [...color],
    properties,
    createdAt: Date.now(),
  };

  if (options?.registry) {
    options.registry.register(resultId, mesh, record);
  }
  return { mesh, record };
}

export function negatePart(
  part: CsgPartInput,
  options?: CsgOperationOptions,
): CsgOperationResult {
  const color: [number, number, number] = [
    clampColorChannel(part.r, DEFAULT_PART_COLOR[0]),
    clampColorChannel(part.g, DEFAULT_PART_COLOR[1]),
    clampColorChannel(part.b, DEFAULT_PART_COLOR[2]),
  ];
  const baseMesh = resolvePartMesh(
    { ...part, negated: false },
    options?.registry,
    options?.buildOptions,
  );
  const properties = buildPartOperationProperties(part, 'NegateOperation', {
    usePartColor: true,
    smoothingAngle: options?.smoothingAngle,
    collisionFidelity: options?.collisionFidelity,
    renderFidelity: options?.renderFidelity,
    fluidFidelity: options?.fluidFidelity,
    color,
  });
  const mesh = createCsgMesh(baseMesh.polygons, color, true, Boolean(baseMesh.truncated), {
    smoothingAngle: properties.smoothingAngle,
    collisionFidelity: properties.collisionFidelity,
    renderFidelity: properties.renderFidelity,
    fluidFidelity: properties.fluidFidelity,
    origin: vec3(finiteOr(part.x, 0), finiteOr(part.y, 0), finiteOr(part.z, 0)),
    rotation: vec3(finiteOr(part.rx, 0), finiteOr(part.ry, 0), finiteOr(part.rz, 0)),
  });
  const opId = nextOpId++;
  const resultId = options?.resultId ?? part.id;
  const record: CsgOperationRecord = {
    opId,
    resultId,
    kind: 'negate',
    sources: [clonePartSnapshot(part)],
    usePartColor: true,
    smoothingAngle: properties.smoothingAngle,
    collisionFidelity: properties.collisionFidelity,
    renderFidelity: properties.renderFidelity,
    fluidFidelity: properties.fluidFidelity,
    color: [...color],
    properties,
    createdAt: Date.now(),
  };

  if (options?.registry) {
    options.registry.register(resultId, mesh, record);
  }
  return { mesh, record };
}

export function intersectParts(
  parts: CsgPartInput[],
  usePartColor = false,
  options?: CsgOperationOptions,
): CsgOperationResult {
  if (parts.length < 2) {
    throw new Error('intersectParts requires at least two parts');
  }

  const primary = parts[0];
  const color: [number, number, number] = [
    clampColorChannel(primary.r, DEFAULT_PART_COLOR[0]),
    clampColorChannel(primary.g, DEFAULT_PART_COLOR[1]),
    clampColorChannel(primary.b, DEFAULT_PART_COLOR[2]),
  ];
  const buildOpts = options?.renderFidelity
    ? getRenderFidelityBuildOptions(options.renderFidelity, options.buildOptions)
    : options?.buildOptions;
  const meshes = parts.map((p) => resolvePartMesh(p, options?.registry, buildOpts));

  // Pairwise AABB early-out: if any two inputs are disjoint, the total intersection is empty.
  let anyDisjoint = false;
  outer: for (let i = 0; i < meshes.length; i++) {
    if (meshes[i].polygons.length === 0) {
      anyDisjoint = true;
      break;
    }
    for (let j = i + 1; j < meshes.length; j++) {
      if (!boundsOverlap(meshes[i].bounds, meshes[j].bounds, CSG_EPSILON)) {
        anyDisjoint = true;
        break outer;
      }
    }
  }

  let acc: CsgMesh;
  if (anyDisjoint) {
    acc = createCsgMesh([], color, usePartColor, false);
  } else {
    // Intersect smallest bounding-volume meshes first to minimize intermediate polygon count.
    const sorted = meshes.slice().sort((a, b) => {
      const va = a.bounds.size.x * a.bounds.size.y * a.bounds.size.z;
      const vb = b.bounds.size.x * b.bounds.size.y * b.bounds.size.z;
      return va - vb;
    });
    acc = sorted[0];
    for (let i = 1; i < sorted.length; i++) {
      acc = csgIntersect(acc, sorted[i], options?.limits);
      if (acc.polygons.length === 0) break;
    }
  }

  const properties = buildPartOperationProperties(primary, 'IntersectOperation', {
    usePartColor,
    smoothingAngle: options?.smoothingAngle,
    collisionFidelity: options?.collisionFidelity,
    renderFidelity: options?.renderFidelity,
    fluidFidelity: options?.fluidFidelity,
    color,
  });
  const rawMesh = createCsgMesh(acc.polygons, color, usePartColor, Boolean(acc.truncated), {
    smoothingAngle: properties.smoothingAngle,
    collisionFidelity: properties.collisionFidelity,
    renderFidelity: properties.renderFidelity,
    fluidFidelity: properties.fluidFidelity,
    origin: vec3(finiteOr(primary.x, 0), finiteOr(primary.y, 0), finiteOr(primary.z, 0)),
    rotation: vec3(finiteOr(primary.rx, 0), finiteOr(primary.ry, 0), finiteOr(primary.rz, 0)),
  });
  const mesh = options?.mergeCoplanar ? mergeCoplanarPolygons(rawMesh) : rawMesh;
  const opId = nextOpId++;
  const resultId = options?.resultId ?? primary.id;
  const record: CsgOperationRecord = {
    opId,
    resultId,
    kind: 'intersect',
    sources: parts.map(clonePartSnapshot),
    usePartColor,
    smoothingAngle: properties.smoothingAngle,
    collisionFidelity: properties.collisionFidelity,
    renderFidelity: properties.renderFidelity,
    fluidFidelity: properties.fluidFidelity,
    color: [...color],
    properties,
    createdAt: Date.now(),
  };

  if (options?.registry) {
    options.registry.register(resultId, mesh, record);
  }
  return { mesh, record };
}

export function separateOperation(
  opId: number,
  registry: CsgRegistry = defaultCsgRegistry,
): CsgPartInput[] | null {
  return registry.separateOperation(opId);
}

export function separateByResultId(
  resultId: number,
  registry: CsgRegistry = defaultCsgRegistry,
): CsgPartInput[] | null {
  return registry.separateByResultId(resultId);
}

// Subtract one or more cutter parts from a target part (mirrors BasePart:SubtractAsync).
export function subtractParts(
  target: CsgPartInput,
  cutters: CsgPartInput[],
  usePartColor = false,
  options?: CsgOperationOptions,
): CsgOperationResult {
  if (cutters.length === 0) {
    throw new Error('subtractParts requires at least one cutter part');
  }
  const taggedCutters = cutters.map((c) => ({ ...c, negated: true }));
  return unionParts([{ ...target, negated: false }, ...taggedCutters], usePartColor, options);
}

// Toggle negate on a part (Ctrl+Shift+N in Roblox Studio: Part <-> NegateOperation).
export function toggleNegatePart(
  part: CsgPartInput,
  options?: CsgOperationOptions,
): { negated: boolean; result?: CsgOperationResult; restored?: CsgPartInput[] } {
  const registry = options?.registry ?? defaultCsgRegistry;
  if (isNegatedPart(part)) {
    const restored = registry.separateByResultId(part.id);
    return {
      negated: false,
      restored: restored ?? [{ ...part, negated: false, className: part.className === 'NegateOperation' ? 'Part' : part.className }],
    };
  }
  const result = negatePart(part, { ...options, registry });
  return { negated: true, result };
}

// Negate multiple selected parts in one call.
export function negateParts(
  parts: CsgPartInput[],
  options?: CsgOperationOptions,
): CsgOperationResult[] {
  return parts.map((p) =>
    negatePart(p, {
      ...options,
      resultId: p.id,
    }),
  );
}

// Inspect a CSG mesh for NaN coordinates, degenerate triangles, open boundary edges,
// and non-manifold edges (edges shared by > 2 triangles).
export function validateCsgMesh(mesh: CsgMesh): CsgMeshDiagnostics {
  let triangleCount = 0;
  let degenerateTriangles = 0;
  let hasNaN = false;
  const undirectedEdgeCounts = new Map<string, number>();

  const keyFor = (p: CsgVec3): string =>
    `${Math.round(p.x * 1e4)},${Math.round(p.y * 1e4)},${Math.round(p.z * 1e4)}`;

  const recordEdge = (a: CsgVec3, b: CsgVec3): void => {
    const ka = keyFor(a);
    const kb = keyFor(b);
    if (ka === kb) return;
    const edgeKey = ka < kb ? `${ka}|${kb}` : `${kb}|${ka}`;
    undirectedEdgeCounts.set(edgeKey, (undirectedEdgeCounts.get(edgeKey) ?? 0) + 1);
  };

  for (let i = 0; i < mesh.polygons.length; i++) {
    const verts = mesh.polygons[i].vertices;
    for (let j = 0; j < verts.length; j++) {
      const p = verts[j].pos;
      const n = verts[j].normal;
      if (
        !Number.isFinite(p.x) || !Number.isFinite(p.y) || !Number.isFinite(p.z) ||
        !Number.isFinite(n.x) || !Number.isFinite(n.y) || !Number.isFinite(n.z)
      ) {
        hasNaN = true;
      }
    }
    if (verts.length < 3) continue;
    const v0 = verts[0].pos;
    for (let j = 1; j < verts.length - 1; j++) {
      triangleCount++;
      const v1 = verts[j].pos;
      const v2 = verts[j + 1].pos;
      const area2 = vec3Length(vec3Cross(vec3Sub(v1, v0), vec3Sub(v2, v0)));
      if (area2 <= 1e-10) {
        degenerateTriangles++;
        continue;
      }
      recordEdge(v0, v1);
      recordEdge(v1, v2);
      recordEdge(v2, v0);
    }
  }

  let openBoundaryEdges = 0;
  let nonManifoldEdges = 0;
  for (const count of undirectedEdgeCounts.values()) {
    if (count === 1) openBoundaryEdges++;
    else if (count > 2) nonManifoldEdges++;
  }

  const signedVolume = mesh.volume;
  const isWatertight =
    !hasNaN &&
    triangleCount > 0 &&
    degenerateTriangles === 0 &&
    openBoundaryEdges === 0 &&
    nonManifoldEdges === 0;

  return {
    isValid: !hasNaN && degenerateTriangles === 0 && signedVolume >= -CSG_EPSILON,
    isWatertight,
    polygonCount: mesh.polygons.length,
    triangleCount,
    degenerateTriangles,
    openBoundaryEdges,
    nonManifoldEdges,
    hasNaN,
    signedVolume,
  };
}

// ---------------------------------------------------------------------------
// CollisionFidelity geometry builder (Box / Hull / Default / PreciseConvexDecomposition)
// ---------------------------------------------------------------------------

// Incremental 3D convex hull over a point cloud (returns outward-wound triangular CsgMesh).
export function computeConvexHullMesh(
  points: CsgVec3[],
  color: [number, number, number] = DEFAULT_PART_COLOR,
): CsgMesh {
  // Deduplicate input points on a 1e-4 grid.
  const unique: CsgVec3[] = [];
  const seen = new Set<string>();
  for (let i = 0; i < points.length; i++) {
    const p = points[i];
    const k = quantizePosKey(p);
    if (!seen.has(k)) {
      seen.add(k);
      unique.push(p);
    }
  }
  if (unique.length < 4) {
    return createCsgMesh([], color, true);
  }

  // Pick initial tetrahedron from the 6 AABB extreme points for maximal initial volume
  // so interior vertices are rejected immediately in O(1).
  let minXi = 0, maxXi = 0, minYi = 0, maxYi = 0, minZi = 0, maxZi = 0;
  for (let i = 1; i < unique.length; i++) {
    const p = unique[i];
    if (p.x < unique[minXi].x) minXi = i;
    if (p.x > unique[maxXi].x) maxXi = i;
    if (p.y < unique[minYi].y) minYi = i;
    if (p.y > unique[maxYi].y) maxYi = i;
    if (p.z < unique[minZi].z) minZi = i;
    if (p.z > unique[maxZi].z) maxZi = i;
  }
  const extremes = Array.from(new Set([minXi, maxXi, minYi, maxYi, minZi, maxZi]));
  let i0 = extremes[0];
  let i1 = extremes.length > 1 ? extremes[1] : 1;
  let bestPairDistSq = -1;
  for (let a = 0; a < extremes.length; a++) {
    for (let b = a + 1; b < extremes.length; b++) {
      const d2 = vec3DistSq(unique[extremes[a]], unique[extremes[b]]);
      if (d2 > bestPairDistSq) {
        bestPairDistSq = d2;
        i0 = extremes[a];
        i1 = extremes[b];
      }
    }
  }

  const p0 = unique[i0];
  const p1 = unique[i1];
  const d01 = vec3Sub(p1, p0);
  let i2 = -1;
  let bestLineDistSq = 1e-10;
  for (let i = 0; i < unique.length; i++) {
    if (i === i0 || i === i1) continue;
    const cross = vec3Cross(d01, vec3Sub(unique[i], p0));
    const d2 = vec3Dot(cross, cross);
    if (d2 > bestLineDistSq) {
      bestLineDistSq = d2;
      i2 = i;
    }
  }
  if (i2 < 0) return createCsgMesh([], color, true);

  const basePlane = planeFromPoints(p0, p1, unique[i2]);
  if (!basePlane) return createCsgMesh([], color, true);

  let i3 = -1;
  let bestPlaneDist = 1e-6;
  for (let i = 0; i < unique.length; i++) {
    if (i === i0 || i === i1 || i === i2) continue;
    const dist = Math.abs(vec3Dot(basePlane.normal, unique[i]) - basePlane.w);
    if (dist > bestPlaneDist) {
      bestPlaneDist = dist;
      i3 = i;
    }
  }
  if (i3 < 0) return createCsgMesh([], color, true);

  interface HullFace {
    a: number;
    b: number;
    c: number;
    plane: CsgPlane;
  }

  const makeHullFace = (a: number, b: number, c: number, insidePt: CsgVec3): HullFace | null => {
    const plane = planeFromPoints(unique[a], unique[b], unique[c]);
    if (!plane) return null;
    if (vec3Dot(plane.normal, insidePt) - plane.w > 0) {
      flipPlane(plane);
      return { a, b: c, c: b, plane };
    }
    return { a, b, c, plane };
  };

  const centroid = vec3Scale(
    vec3Add(vec3Add(unique[i0], unique[i1]), vec3Add(unique[i2], unique[i3])),
    0.25,
  );
  let faces: HullFace[] = [];
  for (const [a, b, c] of [
    [i0, i1, i2],
    [i0, i1, i3],
    [i1, i2, i3],
    [i2, i0, i3],
  ]) {
    const f = makeHullFace(a, b, c, centroid);
    if (f) faces.push(f);
  }

  const used = new Set<number>([i0, i1, i2, i3]);
  for (let pi = 0; pi < unique.length; pi++) {
    if (used.has(pi)) continue;
    const pt = unique[pi];
    const visible: HullFace[] = [];
    const kept: HullFace[] = [];
    for (let fi = 0; fi < faces.length; fi++) {
      const f = faces[fi];
      if (vec3Dot(f.plane.normal, pt) - f.plane.w > CSG_EPSILON) {
        visible.push(f);
      } else {
        kept.push(f);
      }
    }
    if (visible.length === 0) continue;

    // Collect horizon edges (directed edges appearing in visible faces whose reverse is NOT in visible faces).
    const directed = new Set<string>();
    for (let vi = 0; vi < visible.length; vi++) {
      const f = visible[vi];
      directed.add(`${f.a},${f.b}`);
      directed.add(`${f.b},${f.c}`);
      directed.add(`${f.c},${f.a}`);
    }
    for (let vi = 0; vi < visible.length; vi++) {
      const f = visible[vi];
      const edges: Array<[number, number]> = [
        [f.a, f.b],
        [f.b, f.c],
        [f.c, f.a],
      ];
      for (let ei = 0; ei < 3; ei++) {
        const [u, v] = edges[ei];
        if (!directed.has(`${v},${u}`)) {
          const nf = makeHullFace(u, v, pi, centroid);
          if (nf) kept.push(nf);
        }
      }
    }
    faces = kept;
  }

  const polys: CsgPolygon[] = [];
  for (let i = 0; i < faces.length; i++) {
    const f = faces[i];
    pushFace(polys, [unique[f.a], unique[f.b], unique[f.c]], color);
  }
  return createCsgMesh(polys, color, true, false, { collisionFidelity: 'Hull' });
}

// Build collision proxy geometry matching Roblox PartOperation.CollisionFidelity.
export function buildCollisionMesh(
  mesh: CsgMesh,
  fidelity: CsgCollisionFidelity = mesh.collisionFidelity ?? 'Default',
): CsgMesh {
  if (mesh.polygons.length === 0) {
    return createCsgMesh([], mesh.color, true, false, { collisionFidelity: fidelity });
  }
  if (fidelity === 'Box') {
    const box = buildBoxMesh(mesh.bounds.size, mesh.color);
    const positioned = transformMesh(box, mesh.bounds.center);
    return createCsgMesh(positioned.polygons, mesh.color, true, false, {
      collisionFidelity: 'Box',
    });
  }
  if (fidelity === 'Hull') {
    const pts: CsgVec3[] = [];
    for (let i = 0; i < mesh.polygons.length; i++) {
      const verts = mesh.polygons[i].vertices;
      for (let j = 0; j < verts.length; j++) {
        pts.push(verts[j].pos);
      }
    }
    const hull = computeConvexHullMesh(pts, mesh.color);
    if (hull.polygons.length > 0) return hull;
    return buildCollisionMesh(mesh, 'Box');
  }
  // 'Default' and 'PreciseConvexDecomposition' retain the exact CSG mesh geometry.
  return createCsgMesh(mesh.polygons.map(clonePolygon), mesh.color, mesh.usePartColor, Boolean(mesh.truncated), {
    smoothingAngle: mesh.smoothingAngle,
    collisionFidelity: fidelity,
    renderFidelity: mesh.renderFidelity,
    fluidFidelity: mesh.fluidFidelity,
    origin: mesh.origin,
    rotation: mesh.rotation,
  });
}

// ---------------------------------------------------------------------------
// JSON-safe mesh serialization / deserialization (persistence & worker transfer)
// ---------------------------------------------------------------------------

export interface SerializedCsgMesh {
  version: 1;
  color: [number, number, number];
  usePartColor: boolean;
  smoothingAngle: number;
  collisionFidelity: CsgCollisionFidelity;
  renderFidelity: CsgRenderFidelity;
  fluidFidelity: CsgFluidFidelity;
  origin?: [number, number, number];
  rotation?: [number, number, number];
  truncated?: boolean;
  polygons: Array<{
    v: number[]; // flat [px,py,pz, nx,ny,nz, ...]
    c?: [number, number, number];
  }>;
}

export interface SerializedCsgRegistryEntry {
  resultId: number;
  mesh: SerializedCsgMesh;
  record?: CsgOperationRecord;
}

export interface SerializedCsgRegistry {
  version: 1;
  entries: SerializedCsgRegistryEntry[];
  nestedChildren?: Array<{
    opId: number;
    children: SerializedCsgRegistryEntry[];
  }>;
}

export interface CsgRegistryStats {
  entryCount: number;
  recordCount: number;
  totalPolygons: number;
  totalTriangles: number;
  truncatedCount: number;
  cachedGlBuffers: number;
  cachedIndexedBuffers: number;
  cachedCollisionMeshes: number;
  undoCount: number;
  redoCount: number;
}

export function serializeCsgMesh(mesh: CsgMesh): SerializedCsgMesh {
  return {
    version: 1,
    color: [mesh.color[0], mesh.color[1], mesh.color[2]],
    usePartColor: mesh.usePartColor,
    smoothingAngle: mesh.smoothingAngle ?? 0,
    collisionFidelity: mesh.collisionFidelity ?? 'Default',
    renderFidelity: mesh.renderFidelity ?? 'Automatic',
    fluidFidelity: mesh.fluidFidelity ?? 'UseCollisionGeometry',
    origin: mesh.origin ? [mesh.origin.x, mesh.origin.y, mesh.origin.z] : undefined,
    rotation: mesh.rotation ? [mesh.rotation.x, mesh.rotation.y, mesh.rotation.z] : undefined,
    truncated: mesh.truncated || undefined,
    polygons: mesh.polygons.map((poly) => {
      const flat: number[] = [];
      for (let i = 0; i < poly.vertices.length; i++) {
        const v = poly.vertices[i];
        flat.push(v.pos.x, v.pos.y, v.pos.z, v.normal.x, v.normal.y, v.normal.z);
      }
      const c = poly.shared?.color ?? poly.vertices[0]?.color;
      return c ? { v: flat, c: [c[0], c[1], c[2]] } : { v: flat };
    }),
  };
}

export function deserializeCsgMesh(data: SerializedCsgMesh): CsgMesh {
  const color: [number, number, number] = [
    clampColorChannel(data.color?.[0], DEFAULT_PART_COLOR[0]),
    clampColorChannel(data.color?.[1], DEFAULT_PART_COLOR[1]),
    clampColorChannel(data.color?.[2], DEFAULT_PART_COLOR[2]),
  ];
  const polys: CsgPolygon[] = [];
  if (Array.isArray(data.polygons)) {
    for (let i = 0; i < data.polygons.length; i++) {
      const src = data.polygons[i];
      if (!src || !Array.isArray(src.v) || src.v.length < 18) continue;
      const col: [number, number, number] | undefined = src.c
        ? [
            clampColorChannel(src.c[0], color[0]),
            clampColorChannel(src.c[1], color[1]),
            clampColorChannel(src.c[2], color[2]),
          ]
        : undefined;
      const verts: CsgVertex[] = [];
      for (let k = 0; k + 5 < src.v.length; k += 6) {
        verts.push({
          pos: vec3(finiteOr(src.v[k], 0), finiteOr(src.v[k + 1], 0), finiteOr(src.v[k + 2], 0)),
          normal: vec3Normalize(
            vec3(finiteOr(src.v[k + 3], 0), finiteOr(src.v[k + 4], 1), finiteOr(src.v[k + 5], 0)),
          ),
          color: col ? [col[0], col[1], col[2]] : undefined,
        });
      }
      const poly = makePolygon(verts, col ? { color: col } : undefined);
      if (poly) polys.push(poly);
    }
  }
  return createCsgMesh(polys, color, Boolean(data.usePartColor), Boolean(data.truncated), {
    smoothingAngle: clampSmoothingAngle(data.smoothingAngle),
    collisionFidelity: data.collisionFidelity ?? 'Default',
    renderFidelity: data.renderFidelity ?? 'Automatic',
    fluidFidelity: data.fluidFidelity ?? 'UseCollisionGeometry',
    origin: data.origin ? vec3(finiteOr(data.origin[0], 0), finiteOr(data.origin[1], 0), finiteOr(data.origin[2], 0)) : undefined,
    rotation: data.rotation ? vec3(finiteOr(data.rotation[0], 0), finiteOr(data.rotation[1], 0), finiteOr(data.rotation[2], 0)) : undefined,
  });
}

// Build a CsgMesh directly from decoded triangle buffers (e.g. RBXL CSGMDL / .mesh payloads)
// so pre-baked UnionOperations can participate in live CSG booleans, raycasting, and CollisionFidelity.
export function buildMeshFromTriangles(
  positions: ArrayLike<number>,
  indices?: ArrayLike<number> | null,
  options?: {
    normals?: ArrayLike<number> | null;
    colors?: ArrayLike<number> | null;
    color?: [number, number, number];
    usePartColor?: boolean;
    metadata?: CsgMeshMetadata;
  },
): CsgMesh {
  const baseColor: [number, number, number] = options?.color
    ? [
        clampColorChannel(options.color[0], DEFAULT_PART_COLOR[0]),
        clampColorChannel(options.color[1], DEFAULT_PART_COLOR[1]),
        clampColorChannel(options.color[2], DEFAULT_PART_COLOR[2]),
      ]
    : [...DEFAULT_PART_COLOR];
  const vertCount = Math.floor(positions.length / 3);
  const norms = options?.normals;
  const cols = options?.colors;
  const polys: CsgPolygon[] = [];

  const readVert = (vi: number, fallbackNormal: CsgVec3): CsgVertex => {
    const o = vi * 3;
    const pos = vec3(
      finiteOr(positions[o], 0),
      finiteOr(positions[o + 1], 0),
      finiteOr(positions[o + 2], 0),
    );
    const normal =
      norms && o + 2 < norms.length
        ? vec3Normalize(
            vec3(
              finiteOr(norms[o], fallbackNormal.x),
              finiteOr(norms[o + 1], fallbackNormal.y),
              finiteOr(norms[o + 2], fallbackNormal.z),
            ),
          )
        : vec3Clone(fallbackNormal);
    const col: [number, number, number] =
      cols && o + 2 < cols.length
        ? [
            clampColorChannel(cols[o], baseColor[0]),
            clampColorChannel(cols[o + 1], baseColor[1]),
            clampColorChannel(cols[o + 2], baseColor[2]),
          ]
        : [baseColor[0], baseColor[1], baseColor[2]];
    return { pos, normal, color: col };
  };

  const pushTri = (i0: number, i1: number, i2: number): void => {
    if (
      i0 < 0 || i1 < 0 || i2 < 0 ||
      i0 >= vertCount || i1 >= vertCount || i2 >= vertCount
    ) {
      return;
    }
    const p0 = vec3(finiteOr(positions[i0 * 3], 0), finiteOr(positions[i0 * 3 + 1], 0), finiteOr(positions[i0 * 3 + 2], 0));
    const p1 = vec3(finiteOr(positions[i1 * 3], 0), finiteOr(positions[i1 * 3 + 1], 0), finiteOr(positions[i1 * 3 + 2], 0));
    const p2 = vec3(finiteOr(positions[i2 * 3], 0), finiteOr(positions[i2 * 3 + 1], 0), finiteOr(positions[i2 * 3 + 2], 0));
    const plane = planeFromPoints(p0, p1, p2);
    if (!plane) return;
    const v0 = readVert(i0, plane.normal);
    const v1 = readVert(i1, plane.normal);
    const v2 = readVert(i2, plane.normal);
    const poly = makePolygon([v0, v1, v2], { color: v0.color }, plane);
    if (poly) polys.push(poly);
  };

  if (indices && indices.length >= 3) {
    for (let i = 0; i + 2 < indices.length; i += 3) {
      pushTri(indices[i], indices[i + 1], indices[i + 2]);
    }
  } else {
    for (let i = 0; i + 2 < vertCount; i += 3) {
      pushTri(i, i + 1, i + 2);
    }
  }

  return createCsgMesh(polys, baseColor, Boolean(options?.usePartColor), false, options?.metadata);
}

// Flip winding and normals of a closed mesh if its signed volume is negative (inside-out mesh).
// Useful for imported .obj / .mesh / CSGMDL assets before running BSP booleans.
export function ensureOutwardWinding(mesh: CsgMesh): CsgMesh {
  if (mesh.polygons.length === 0 || mesh.volume >= -CSG_EPSILON) {
    return cloneMeshSnapshot(mesh);
  }
  const flipped = mesh.polygons.map((p) => {
    const c = clonePolygon(p);
    flipPolygon(c);
    return c;
  });
  return createCsgMesh(flipped, mesh.color, mesh.usePartColor, Boolean(mesh.truncated), {
    smoothingAngle: mesh.smoothingAngle,
    collisionFidelity: mesh.collisionFidelity,
    renderFidelity: mesh.renderFidelity,
    fluidFidelity: mesh.fluidFidelity,
    origin: mesh.origin,
    rotation: mesh.rotation,
  });
}

// Split a CSG mesh into disconnected solid shells (Roblox Studio 0.751 GeometryService SplitApart parity).
// Polygons sharing any quantized vertex position belong to the same connected shell.
export function splitDisconnectedShells(mesh: CsgMesh): CsgMesh[] {
  const n = mesh.polygons.length;
  if (n === 0) return [];

  const vertToPolys = new Map<string, number[]>();
  const polyKeys: string[][] = new Array(n);
  for (let i = 0; i < n; i++) {
    const verts = mesh.polygons[i].vertices;
    const keys = new Array<string>(verts.length);
    for (let j = 0; j < verts.length; j++) {
      const k = quantizePosKey(verts[j].pos);
      keys[j] = k;
      let list = vertToPolys.get(k);
      if (!list) {
        list = [];
        vertToPolys.set(k, list);
      }
      list.push(i);
    }
    polyKeys[i] = keys;
  }

  const visited = new Uint8Array(n);
  const shells: CsgMesh[] = [];
  for (let i = 0; i < n; i++) {
    if (visited[i]) continue;
    const queue: number[] = [i];
    visited[i] = 1;
    const shellPolys: CsgPolygon[] = [];
    while (queue.length > 0) {
      const idx = queue.pop()!;
      shellPolys.push(clonePolygon(mesh.polygons[idx]));
      const keys = polyKeys[idx];
      for (let k = 0; k < keys.length; k++) {
        const neighbors = vertToPolys.get(keys[k]);
        if (!neighbors) continue;
        for (let m = 0; m < neighbors.length; m++) {
          const nb = neighbors[m];
          if (!visited[nb]) {
            visited[nb] = 1;
            queue.push(nb);
          }
        }
      }
    }
    const shell = createCsgMesh(shellPolys, mesh.color, mesh.usePartColor, Boolean(mesh.truncated), {
      smoothingAngle: mesh.smoothingAngle,
      collisionFidelity: mesh.collisionFidelity,
      renderFidelity: mesh.renderFidelity,
      fluidFidelity: mesh.fluidFidelity,
    });
    shell.origin = vec3Clone(shell.bounds.center);
    shell.rotation = mesh.rotation ? vec3Clone(mesh.rotation) : undefined;
    shells.push(shell);
  }
  return shells;
}

// Slice a closed CSG mesh along an arbitrary plane into two watertight capped halves
// (`front` on the +normal side and `back` on the -normal side).
export function sliceMeshByPlane(
  mesh: CsgMesh,
  plane: CsgPlane,
  limits?: CsgLimits,
): { front: CsgMesh; back: CsgMesh } {
  if (mesh.polygons.length === 0 || vec3Length(plane.normal) <= 1e-12 || !Number.isFinite(plane.w)) {
    const empty = createCsgMesh([], mesh.color, mesh.usePartColor, false);
    return {
      front: mesh.polygons.length === 0 ? empty : cloneMeshSnapshot(mesh),
      back: cloneMeshSnapshot(empty),
    };
  }
  const n = vec3Normalize(plane.normal);
  const b = mesh.bounds;
  const diag = Math.max(1, vec3Length(b.size)) * 2 + 2;

  // Build an orthonormal basis (u, v, n) on the slicing plane.
  const ref = Math.abs(n.y) < 0.9 ? vec3(0, 1, 0) : vec3(1, 0, 0);
  const u = vec3Normalize(vec3Cross(ref, n));
  const v = vec3Normalize(vec3Cross(n, u));

  // Project mesh bounds center onto the slicing plane so the half-space box stays centered on the mesh.
  const distCenter = vec3Dot(n, b.center) - plane.w;
  const planeCenter = vec3Sub(b.center, vec3Scale(n, distCenter));

  // Construct an oriented half-space box covering the +n side from 0 to +diag.
  const halfU = vec3Scale(u, diag);
  const halfV = vec3Scale(v, diag);
  const spanN = vec3Scale(n, diag);

  const c00 = vec3Sub(vec3Sub(planeCenter, halfU), halfV);
  const c10 = vec3Sub(vec3Add(planeCenter, halfU), halfV);
  const c11 = vec3Add(vec3Add(planeCenter, halfU), halfV);
  const c01 = vec3Add(vec3Sub(planeCenter, halfU), halfV);

  const t00 = vec3Add(c00, spanN);
  const t10 = vec3Add(c10, spanN);
  const t11 = vec3Add(c11, spanN);
  const t01 = vec3Add(c01, spanN);

  const halfSpacePolys: CsgPolygon[] = [];
  // Outward CCW faces in right-handed (u, v, n) basis where u x v = n.
  pushFace(halfSpacePolys, [t00, t10, t11, t01], mesh.color); // +n top
  pushFace(halfSpacePolys, [c00, c01, c11, c10], mesh.color); // -n bottom (slicing plane)
  pushFace(halfSpacePolys, [c10, c11, t11, t10], mesh.color); // +u
  pushFace(halfSpacePolys, [c01, c00, t00, t01], mesh.color); // -u
  pushFace(halfSpacePolys, [c11, c01, t01, t11], mesh.color); // +v
  pushFace(halfSpacePolys, [c00, c10, t10, t00], mesh.color); // -v

  const frontHalfSpace = createCsgMesh(halfSpacePolys, mesh.color, mesh.usePartColor, false);
  const front = csgIntersect(mesh, frontHalfSpace, limits);
  const back = csgSubtract(mesh, frontHalfSpace, limits);
  return { front, back };
}

// ---------------------------------------------------------------------------
// Wave 4 Roblox Studio 0.751 GeometryService & PhysicalProperties parity
// ---------------------------------------------------------------------------

// Canonical Roblox Enum.Material default densities (g/cm^3, Roblox PhysicalProperties).
export const ROBLOX_MATERIAL_DENSITIES: Readonly<Record<string, number>> = {
  Plastic: 0.7,
  SmoothPlastic: 0.7,
  Neon: 0.7,
  Wood: 0.35,
  WoodPlanks: 0.35,
  Slate: 2.3,
  Concrete: 2.3,
  CorrodedMetal: 7.85,
  DiamondPlate: 7.85,
  Foil: 2.7,
  Grass: 0.7,
  Ice: 0.92,
  Marble: 2.6,
  Granite: 2.6,
  Brick: 2.3,
  Pebble: 2.3,
  Sand: 1.6,
  Fabric: 0.5,
  Metal: 7.85,
  Glass: 2.4,
  ForceField: 0.7,
  Cobblestone: 2.3,
  Glacier: 0.92,
  Snow: 0.4,
  Sandstone: 2.3,
  Mud: 1.4,
  Basalt: 2.8,
  Ground: 1.8,
  CrackedLava: 2.4,
  Asphalt: 2.2,
  LeafyGrass: 0.7,
  Salt: 2.1,
  Limestone: 2.4,
  Pavement: 2.3,
  Cardboard: 0.25,
  Carpet: 0.4,
  CeramicTiles: 2.2,
  ClayRoofTiles: 2.0,
  Leather: 0.9,
  Plaster: 1.5,
  RoofShingles: 1.1,
  Rubber: 1.2,
  Water: 1.0,
};

export function getRobloxMaterialDensity(material?: string): number {
  if (!material) return 0.7;
  const exact = ROBLOX_MATERIAL_DENSITIES[material];
  if (exact !== undefined) return exact;
  return 0.7;
}

export function computePartOperationMassProperties(
  mesh: CsgMesh,
  material?: string,
): CsgInertiaTensor & { density: number; surfaceArea: number; volume: number } {
  const density = getRobloxMaterialDensity(material);
  const inertia = computeMeshInertiaTensor(mesh.polygons, density);
  return {
    ...inertia,
    density,
    surfaceArea: computeMeshSurfaceArea(mesh.polygons),
    volume: mesh.volume,
  };
}

// Deterministic pseudo-random helper (Mulberry32) so GeometryService:FragmentAsync
// produces repeatable shards when given the same seed.
function makeMulberry32(seed: number): () => number {
  let state = seed >>> 0;
  return () => {
    state = (state + 0x6d2b79f5) >>> 0;
    let t = Math.imul(state ^ (state >>> 15), 1 | state);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

// Shatter a closed CSG mesh into up to `maxFragments` watertight solid shards using
// deterministic bisecting planes (mirrors Roblox Studio 0.751 GeometryService:FragmentAsync).
// Conserves total volume across all returned fragments.
export function fragmentMesh(
  mesh: CsgMesh,
  fragmentCount = 4,
  options?: { seed?: number; limits?: CsgLimits },
): CsgMesh[] {
  if (mesh.polygons.length === 0 || mesh.volume <= CSG_EPSILON) return [];
  const target = Math.max(1, Math.min(32, Math.floor(finiteOr(fragmentCount, 4))));
  if (target === 1) return [cloneMeshSnapshot(mesh)];

  const rand = makeMulberry32(options?.seed ?? 1337);
  const shards: CsgMesh[] = [cloneMeshSnapshot(mesh)];

  let guard = 0;
  while (shards.length < target && guard < target * 4) {
    guard++;
    // Pick the largest-volume shard to split next for balanced fragment sizes.
    let bestIdx = 0;
    let bestVol = shards[0].volume;
    for (let i = 1; i < shards.length; i++) {
      if (shards[i].volume > bestVol) {
        bestVol = shards[i].volume;
        bestIdx = i;
      }
    }
    if (bestVol <= CSG_EPSILON * 10) break;
    const current = shards[bestIdx];

    // Generate a random unit normal biased slightly toward the shard's longest axis.
    const s = current.bounds.size;
    let nx = (rand() - 0.5) * 2;
    let ny = (rand() - 0.5) * 2;
    let nz = (rand() - 0.5) * 2;
    if (s.x >= s.y && s.x >= s.z) nx *= 1.8;
    else if (s.y >= s.x && s.y >= s.z) ny *= 1.8;
    else nz *= 1.8;
    const normal = vec3Normalize(vec3(nx, ny, nz));
    const jitter = (rand() - 0.5) * 0.25;
    const c = current.bounds.center;
    const pt = vec3(c.x + s.x * jitter * normal.x, c.y + s.y * jitter * normal.y, c.z + s.z * jitter * normal.z);
    const plane: CsgPlane = { normal, w: vec3Dot(normal, pt) };

    const { front, back } = sliceMeshByPlane(current, plane, options?.limits);
    if (front.volume > CSG_EPSILON && back.volume > CSG_EPSILON) {
      shards[bestIdx] = front;
      shards.push(back);
    }
  }

  // Center each fragment's local origin at its bounding-box center.
  return shards.map((sh) => {
    sh.origin = vec3Clone(sh.bounds.center);
    return sh;
  });
}

export interface GeometryServiceOptions extends CsgOperationOptions {
  usePartColor?: boolean;
  splitApart?: boolean;
}

// High-level wrapper matching Roblox Studio 0.751 GeometryService:
// UnionAsync / SubtractAsync / IntersectAsync with SplitApart support.
export function geometryServiceOperation(
  kind: 'union' | 'subtract' | 'intersect',
  mainPart: CsgPartInput,
  otherParts: CsgPartInput[],
  options?: GeometryServiceOptions,
): CsgMesh[] {
  const usePartColor = Boolean(options?.usePartColor);
  let result: CsgOperationResult;
  if (kind === 'subtract') {
    result =
      otherParts.length > 0
        ? subtractParts(mainPart, otherParts, usePartColor, options)
        : unionParts([mainPart], usePartColor, options);
  } else if (kind === 'intersect') {
    result =
      otherParts.length > 0
        ? intersectParts([mainPart, ...otherParts], usePartColor, options)
        : unionParts([mainPart], usePartColor, options);
  } else {
    result = unionParts([mainPart, ...otherParts], usePartColor, options);
  }
  if (options?.splitApart) {
    return splitDisconnectedShells(result.mesh);
  }
  return [result.mesh];
}

// Pre-flight check for Solid Modeling UI enablement and GeometryService validation.
export function canPerformCsgOperation(
  kind: CsgOperationKind,
  parts: CsgPartInput[],
): { ok: boolean; reason?: string; eligibleCount: number; negatedCount: number } {
  if (!Array.isArray(parts) || parts.length === 0) {
    return { ok: false, reason: 'Select at least one BasePart', eligibleCount: 0, negatedCount: 0 };
  }
  let eligibleCount = 0;
  let negatedCount = 0;
  for (let i = 0; i < parts.length; i++) {
    const p = parts[i];
    if (!isCsgEligiblePart(p)) continue;
    eligibleCount++;
    if (isNegatedPart(p)) negatedCount++;
  }
  if (kind === 'negate') {
    return eligibleCount >= 1
      ? { ok: true, eligibleCount, negatedCount }
      : { ok: false, reason: 'Select at least one CSG-eligible BasePart to Negate', eligibleCount, negatedCount };
  }
  if (kind === 'intersect') {
    if (eligibleCount < 2) {
      return { ok: false, reason: 'Select at least 2 BaseParts to Intersect', eligibleCount, negatedCount };
    }
    return { ok: true, eligibleCount, negatedCount };
  }
  if (kind === 'subtract') {
    const positives = eligibleCount - negatedCount;
    if (eligibleCount < 2 || positives < 1) {
      return { ok: false, reason: 'Subtract requires a target BasePart and at least one cutter', eligibleCount, negatedCount };
    }
    return { ok: true, eligibleCount, negatedCount };
  }
  // union
  const positives = eligibleCount - negatedCount;
  if (positives < 1) {
    return { ok: false, reason: 'Union requires at least one non-negated BasePart', eligibleCount, negatedCount };
  }
  if (eligibleCount < 2) {
    return { ok: false, reason: 'Select at least 2 BaseParts to Union', eligibleCount, negatedCount };
  }
  return { ok: true, eligibleCount, negatedCount };
}

// Compute combined AssemblyMass, AssemblyCenterOfMass, and parallel-axis-theorem
// inertia tensor across multiple meshes (e.g. welded PartOperations).
export function computeAssemblyMassProperties(
  items: Array<{ mesh: CsgMesh; material?: string; density?: number }>,
): CsgInertiaTensor & { totalVolume: number } {
  let totalMass = 0;
  let totalVolume = 0;
  let cx = 0;
  let cy = 0;
  let cz = 0;
  const computed: Array<{ props: CsgInertiaTensor; volume: number }> = [];

  for (let i = 0; i < items.length; i++) {
    const item = items[i];
    if (!item || item.mesh.polygons.length === 0) continue;
    const density =
      item.density !== undefined
        ? Math.max(0, finiteOr(item.density, 0.7))
        : getRobloxMaterialDensity(item.material);
    const props = computeMeshInertiaTensor(item.mesh.polygons, density);
    if (props.mass <= 0) continue;
    computed.push({ props, volume: item.mesh.volume });
    totalMass += props.mass;
    totalVolume += item.mesh.volume;
    cx += props.centerOfMass.x * props.mass;
    cy += props.centerOfMass.y * props.mass;
    cz += props.centerOfMass.z * props.mass;
  }

  if (totalMass <= 0) {
    return {
      mass: 0,
      totalVolume: 0,
      centerOfMass: vec3(0, 0, 0),
      ixx: 0,
      iyy: 0,
      izz: 0,
      ixy: 0,
      ixz: 0,
      iyz: 0,
    };
  }

  const com = vec3(cx / totalMass, cy / totalMass, cz / totalMass);
  let ixx = 0;
  let iyy = 0;
  let izz = 0;
  let ixy = 0;
  let ixz = 0;
  let iyz = 0;

  for (let i = 0; i < computed.length; i++) {
    const p = computed[i].props;
    const rx = p.centerOfMass.x - com.x;
    const ry = p.centerOfMass.y - com.y;
    const rz = p.centerOfMass.z - com.z;
    const m = p.mass;
    // Parallel axis theorem: I_world = I_local + m * ((r.r) * E - r * r^T)
    ixx += p.ixx + m * (ry * ry + rz * rz);
    iyy += p.iyy + m * (rx * rx + rz * rz);
    izz += p.izz + m * (rx * rx + ry * ry);
    ixy += p.ixy - m * rx * ry;
    ixz += p.ixz - m * rx * rz;
    iyz += p.iyz - m * ry * rz;
  }

  return { mass: totalMass, totalVolume, centerOfMass: com, ixx, iyy, izz, ixy, ixz, iyz };
}

// Rebuild a CsgMesh directly from a replicated or saved CsgOperationRecord recipe.
export function rebuildFromOperationRecord(
  record: CsgOperationRecord,
  options?: { registry?: CsgRegistry; limits?: CsgLimits; buildOptions?: CsgBuildPartOptions },
): CsgOperationResult {
  const opts: CsgOperationOptions = {
    resultId: record.resultId,
    registry: options?.registry,
    limits: options?.limits,
    buildOptions: options?.buildOptions,
    smoothingAngle: record.smoothingAngle,
    collisionFidelity: record.collisionFidelity,
    renderFidelity: record.renderFidelity,
    fluidFidelity: record.fluidFidelity,
  };
  if (record.kind === 'negate') {
    return negatePart(record.sources[0], opts);
  }
  if (record.kind === 'intersect') {
    return intersectParts(record.sources, record.usePartColor, opts);
  }
  return unionParts(record.sources, record.usePartColor, opts);
}

export function getCsgParitySummary(): {
  studioVersion: string;
  supportedOperations: string[];
  supportedShapes: CsgPartShape[];
  collisionFidelities: CsgCollisionFidelity[];
  renderFidelities: CsgRenderFidelity[];
  fluidFidelities: CsgFluidFidelity[];
  materialDensityCount: number;
  eligibleClassCount: number;
  domFree: boolean;
} {
  return {
    studioVersion: '0.751',
    supportedOperations: [
      'UnionOperation',
      'NegateOperation',
      'IntersectOperation',
      'SubtractAsync',
      'Separate',
      'SplitApart',
      'FragmentAsync',
      'SliceByPlane',
      'SymmetricDifference',
    ],
    supportedShapes: ['Block', 'Ball', 'Cylinder', 'Wedge', 'CornerWedge', 'Capsule'],
    collisionFidelities: ['Default', 'Hull', 'Box', 'PreciseConvexDecomposition'],
    renderFidelities: ['Automatic', 'Precise', 'Performance'],
    fluidFidelities: ['UseCollisionGeometry', 'Automatic', 'Precise'],
    materialDensityCount: Object.keys(ROBLOX_MATERIAL_DENSITIES).length,
    eligibleClassCount: CSG_ELIGIBLE_CLASSES.size,
    domFree: true,
  };
}
