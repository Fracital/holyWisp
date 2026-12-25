// Pure TypeScript 3D BSP-tree CSG v3 solid modeling engine for Roblox Studio (/studio).
// Implements classic Naylor/evanw boolean mesh operations (Union, Subtract/Negate,
// Intersect, Separate) with zero external dependencies and WebGL2-ready buffers.

export const CSG_EPSILON = 1e-5;
export const CSG_DEFAULT_MAX_POLYGONS = 12_000;
export const CSG_DEFAULT_MAX_BSP_DEPTH = 64;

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

export interface CsgMesh {
  polygons: CsgPolygon[];
  bounds: CsgBounds;
  triangleCount: number;
  volume: number;
  color: [number, number, number];
  usePartColor: boolean;
  truncated?: boolean;
}

export interface CsgGlBuffers {
  positions: Float32Array;
  normals: Float32Array;
  colors: Float32Array;
  vertexCount: number;
  triangleCount: number;
}

export type CsgPartShape = 'Block' | 'Ball' | 'Cylinder' | 'Wedge' | 'CornerWedge';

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
  transparency?: number;
  anchored?: boolean;
  canCollide?: boolean;
  negated?: boolean;
}

export type CsgOperationKind = 'union' | 'subtract' | 'intersect' | 'negate';

export interface CsgOperationRecord {
  opId: number;
  resultId: number;
  kind: CsgOperationKind;
  sources: CsgPartInput[];
  usePartColor: boolean;
  color: [number, number, number];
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

function interpolateVertex(a: CsgVertex, b: CsgVertex, t: number): CsgVertex {
  return {
    pos: vec3Lerp(a.pos, b.pos, t),
    normal: vec3Normalize(vec3Lerp(a.normal, b.normal, t)),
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

export function makePolygon(
  vertices: CsgVertex[],
  shared?: CsgPolygonShared,
): CsgPolygon | null {
  if (vertices.length < 3) return null;
  // Find a non-degenerate triple to build the splitting plane.
  for (let i = 1; i < vertices.length - 1; i++) {
    const plane = planeFromPoints(vertices[0].pos, vertices[i].pos, vertices[i + 1].pos);
    if (plane) {
      return {
        vertices,
        plane,
        shared: shared ? { color: cloneColor(shared.color) } : undefined,
      };
    }
  }
  return null;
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

function splitPolygon(
  plane: CsgPlane,
  polygon: CsgPolygon,
  coplanarFront: CsgPolygon[],
  coplanarBack: CsgPolygon[],
  front: CsgPolygon[],
  back: CsgPolygon[],
): void {
  let polygonType = 0;
  const types: number[] = [];
  const verts = polygon.vertices;
  const n = verts.length;

  for (let i = 0; i < n; i++) {
    const t = vec3Dot(plane.normal, verts[i].pos) - plane.w;
    const type = t < -CSG_EPSILON ? BACK : t > CSG_EPSILON ? FRONT : COPLANAR;
    polygonType |= type;
    types.push(type);
  }

  switch (polygonType) {
    case COPLANAR:
      if (vec3Dot(plane.normal, polygon.plane.normal) > 0) {
        coplanarFront.push(polygon);
      } else {
        coplanarBack.push(polygon);
      }
      break;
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
          const denom = vec3Dot(plane.normal, vec3Sub(vj.pos, vi.pos));
          if (Math.abs(denom) > 1e-12) {
            const t = (plane.w - vec3Dot(plane.normal, vi.pos)) / denom;
            const v = interpolateVertex(vi, vj, Math.max(0, Math.min(1, t)));
            f.push(v);
            b.push(cloneVertex(v));
          }
        }
      }
      if (f.length >= 3) {
        const fp = makePolygon(f, polygon.shared);
        if (fp) front.push(fp);
      }
      if (b.length >= 3) {
        const bp = makePolygon(b, polygon.shared);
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
    const node = new CsgNode();
    node.plane = this.plane ? clonePlane(this.plane) : null;
    node.front = this.front ? this.front.clone() : null;
    node.back = this.back ? this.back.clone() : null;
    node.polygons = this.polygons.map(clonePolygon);
    return node;
  }

  invert(): void {
    for (let i = 0; i < this.polygons.length; i++) {
      flipPolygon(this.polygons[i]);
    }
    if (this.plane) flipPlane(this.plane);
    if (this.front) this.front.invert();
    if (this.back) this.back.invert();
    const tmp = this.front;
    this.front = this.back;
    this.back = tmp;
  }

  clipPolygons(polygons: CsgPolygon[], budget?: BspBudget): CsgPolygon[] {
    if (!this.plane) return polygons.slice();
    let front: CsgPolygon[] = [];
    let back: CsgPolygon[] = [];
    for (let i = 0; i < polygons.length; i++) {
      splitPolygon(this.plane, polygons[i], front, back, front, back);
      if (budget && front.length + back.length > budget.maxPolygons) {
        budget.truncated = true;
        break;
      }
    }
    if (this.front) front = this.front.clipPolygons(front, budget);
    if (this.back) back = this.back.clipPolygons(back, budget);
    else back = [];
    return front.concat(back);
  }

  clipTo(bsp: CsgNode, budget?: BspBudget): void {
    this.polygons = bsp.clipPolygons(this.polygons, budget);
    if (this.front) this.front.clipTo(bsp, budget);
    if (this.back) this.back.clipTo(bsp, budget);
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

  build(polygons: CsgPolygon[], budget?: BspBudget, depth = 0): void {
    if (polygons.length === 0) return;
    if (budget) {
      if (depth >= budget.maxDepth || budget.polygonCount >= budget.maxPolygons) {
        budget.truncated = true;
        const room = Math.max(0, budget.maxPolygons - budget.polygonCount);
        for (let i = 0; i < Math.min(room, polygons.length); i++) {
          this.polygons.push(polygons[i]);
          budget.polygonCount++;
        }
        return;
      }
    }

    if (!this.plane) {
      this.plane = clonePlane(polygons[0].plane);
    }
    const front: CsgPolygon[] = [];
    const back: CsgPolygon[] = [];
    for (let i = 0; i < polygons.length; i++) {
      if (budget && budget.polygonCount >= budget.maxPolygons) {
        budget.truncated = true;
        break;
      }
      splitPolygon(this.plane, polygons[i], this.polygons, this.polygons, front, back);
    }
    if (budget) {
      budget.polygonCount += polygons.length;
    }
    if (front.length > 0) {
      if (!this.front) this.front = new CsgNode();
      this.front.build(front, budget, depth + 1);
    }
    if (back.length > 0) {
      if (!this.back) this.back = new CsgNode();
      this.back.build(back, budget, depth + 1);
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

export function createCsgMesh(
  polygons: CsgPolygon[],
  color: [number, number, number] = [163 / 255, 162 / 255, 165 / 255],
  usePartColor = false,
  truncated = false,
): CsgMesh {
  return {
    polygons,
    bounds: computeMeshBounds(polygons),
    triangleCount: countMeshTriangles(polygons),
    volume: computeMeshVolume(polygons),
    color: [color[0], color[1], color[2]],
    usePartColor,
    truncated: truncated || undefined,
  };
}

// Build flat Float32Array position, normal, and RGB color buffers for direct WebGL2 VBO upload.
export function buildGlBuffers(mesh: CsgMesh): CsgGlBuffers {
  const maxTris = countMeshTriangles(mesh.polygons);
  const tmpPos: number[] = [];
  const tmpNorm: number[] = [];
  const tmpCol: number[] = [];
  tmpPos.length = 0;
  tmpNorm.length = 0;
  tmpCol.length = 0;

  const fallbackColor = mesh.color;
  const forceColor = mesh.usePartColor;

  for (let i = 0; i < mesh.polygons.length; i++) {
    const poly = mesh.polygons[i];
    const verts = poly.vertices;
    if (verts.length < 3) continue;
    const sharedColor = poly.shared?.color;
    const v0 = verts[0];
    for (let j = 1; j < verts.length - 1; j++) {
      const v1 = verts[j];
      const v2 = verts[j + 1];
      // Skip degenerate zero-area triangles.
      const area2 = vec3Length(vec3Cross(vec3Sub(v1.pos, v0.pos), vec3Sub(v2.pos, v0.pos)));
      if (area2 <= 1e-10) continue;

      const triVerts = [v0, v1, v2];
      for (let k = 0; k < 3; k++) {
        const v = triVerts[k];
        tmpPos.push(v.pos.x, v.pos.y, v.pos.z);
        tmpNorm.push(v.normal.x, v.normal.y, v.normal.z);
        const col = forceColor
          ? fallbackColor
          : v.color ?? sharedColor ?? fallbackColor;
        tmpCol.push(col[0], col[1], col[2]);
      }
    }
  }

  const vertexCount = tmpPos.length / 3;
  return {
    positions: new Float32Array(tmpPos),
    normals: new Float32Array(tmpNorm),
    colors: new Float32Array(tmpCol),
    vertexCount,
    triangleCount: Math.min(maxTris, vertexCount / 3),
  };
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
  const segs = Math.max(6, Math.floor(segments));
  const stks = Math.max(4, Math.floor(stacks));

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
  const segs = Math.max(6, Math.floor(segments));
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

export function inferPartShape(part: CsgPartInput): CsgPartShape {
  if (part.shape) return part.shape;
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
  return createCsgMesh(polys, mesh.color, mesh.usePartColor, mesh.truncated);
}

export function buildPartMesh(part: CsgPartInput, options?: CsgBuildPartOptions): CsgMesh {
  const size = vec3(
    Math.max(1e-4, Math.abs(part.sx)),
    Math.max(1e-4, Math.abs(part.sy)),
    Math.max(1e-4, Math.abs(part.sz)),
  );
  const color: [number, number, number] = [part.r, part.g, part.b];
  const shape = inferPartShape(part);

  let local: CsgMesh;
  switch (shape) {
    case 'Ball':
      local = buildSphereMesh(
        size,
        options?.sphereSegments ?? 16,
        options?.sphereStacks ?? 10,
        color,
      );
      break;
    case 'Cylinder':
      local = buildCylinderMesh(
        size,
        options?.cylinderSegments ?? 20,
        color,
        options?.cylinderAxis ?? 'x',
      );
      break;
    case 'Wedge':
      local = buildWedgeMesh(size, color);
      break;
    case 'CornerWedge':
      local = buildCornerWedgeMesh(size, color);
      break;
    default:
      local = buildBoxMesh(size, color);
      break;
  }

  return transformMesh(
    local,
    vec3(part.x, part.y, part.z),
    part.rx ?? 0,
    part.ry ?? 0,
    part.rz ?? 0,
  );
}

// ---------------------------------------------------------------------------
// Core BSP boolean operations
// ---------------------------------------------------------------------------

export function csgUnion(
  meshA: CsgMesh,
  meshB: CsgMesh,
  limits?: CsgLimits,
): CsgMesh {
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

// ---------------------------------------------------------------------------
// High-level part operations and operation registry
// ---------------------------------------------------------------------------

function clonePartSnapshot(part: CsgPartInput): CsgPartInput {
  return { ...part };
}

function isNegatedPart(part: CsgPartInput): boolean {
  return Boolean(part.negated) || part.className === 'NegateOperation';
}

let nextOpId = 1;

export class CsgRegistry {
  private readonly meshes = new Map<number, CsgMesh>();
  private readonly glBuffers = new Map<number, CsgGlBuffers>();
  private readonly recordsByOpId = new Map<number, CsgOperationRecord>();
  private readonly opIdByResultId = new Map<number, number>();

  register(resultId: number, mesh: CsgMesh, record?: CsgOperationRecord): void {
    this.meshes.set(resultId, mesh);
    this.glBuffers.delete(resultId);
    if (record) {
      this.recordsByOpId.set(record.opId, {
        ...record,
        sources: record.sources.map(clonePartSnapshot),
        color: [record.color[0], record.color[1], record.color[2]],
      });
      this.opIdByResultId.set(resultId, record.opId);
    }
  }

  getMesh(id: number): CsgMesh | undefined {
    return this.meshes.get(id);
  }

  hasMesh(id: number): boolean {
    return this.meshes.has(id);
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

  getRecord(opId: number): CsgOperationRecord | undefined {
    const rec = this.recordsByOpId.get(opId);
    if (!rec) return undefined;
    return {
      ...rec,
      sources: rec.sources.map(clonePartSnapshot),
      color: [rec.color[0], rec.color[1], rec.color[2]],
    };
  }

  getRecordByResultId(resultId: number): CsgOperationRecord | undefined {
    const opId = this.opIdByResultId.get(resultId);
    if (opId === undefined) return undefined;
    return this.getRecord(opId);
  }

  separateOperation(opId: number): CsgPartInput[] | null {
    const rec = this.recordsByOpId.get(opId);
    if (!rec) return null;
    const restored = rec.sources.map(clonePartSnapshot);
    this.recordsByOpId.delete(opId);
    this.opIdByResultId.delete(rec.resultId);
    this.meshes.delete(rec.resultId);
    this.glBuffers.delete(rec.resultId);
    return restored;
  }

  remove(id: number): boolean {
    const hadMesh = this.meshes.delete(id);
    this.glBuffers.delete(id);
    const opId = this.opIdByResultId.get(id);
    if (opId !== undefined) {
      this.opIdByResultId.delete(id);
      this.recordsByOpId.delete(opId);
    }
    return hadMesh || opId !== undefined;
  }

  clear(): void {
    this.meshes.clear();
    this.glBuffers.clear();
    this.recordsByOpId.clear();
    this.opIdByResultId.clear();
  }

  get size(): number {
    return this.meshes.size;
  }

  allIds(): number[] {
    return Array.from(this.meshes.keys());
  }

  allRecords(): CsgOperationRecord[] {
    return Array.from(this.recordsByOpId.values()).map((rec) => ({
      ...rec,
      sources: rec.sources.map(clonePartSnapshot),
      color: [rec.color[0], rec.color[1], rec.color[2]],
    }));
  }
}

export const defaultCsgRegistry = new CsgRegistry();

export function unionParts(
  parts: CsgPartInput[],
  usePartColor = false,
  options?: {
    resultId?: number;
    registry?: CsgRegistry;
    limits?: CsgLimits;
    buildOptions?: CsgBuildPartOptions;
  },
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
  const color: [number, number, number] = [primary.r, primary.g, primary.b];
  let acc = buildPartMesh(primary, options?.buildOptions);

  for (let i = 1; i < positives.length; i++) {
    const next = buildPartMesh(positives[i], options?.buildOptions);
    acc = csgUnion(acc, next, options?.limits);
  }
  for (let i = 0; i < negatives.length; i++) {
    const cutter = buildPartMesh(negatives[i], options?.buildOptions);
    acc = csgSubtract(acc, cutter, options?.limits);
  }

  const mesh = createCsgMesh(acc.polygons, color, usePartColor, acc.truncated);
  const opId = nextOpId++;
  const resultId = options?.resultId ?? primary.id;
  const record: CsgOperationRecord = {
    opId,
    resultId,
    kind: negatives.length > 0 ? 'subtract' : 'union',
    sources: parts.map(clonePartSnapshot),
    usePartColor,
    color: [...color],
    createdAt: Date.now(),
  };

  if (options?.registry) {
    options.registry.register(resultId, mesh, record);
  }
  return { mesh, record };
}

export function negatePart(
  part: CsgPartInput,
  options?: {
    resultId?: number;
    registry?: CsgRegistry;
    buildOptions?: CsgBuildPartOptions;
  },
): CsgOperationResult {
  const color: [number, number, number] = [part.r, part.g, part.b];
  const mesh = buildPartMesh({ ...part, negated: false }, options?.buildOptions);
  const opId = nextOpId++;
  const resultId = options?.resultId ?? part.id;
  const record: CsgOperationRecord = {
    opId,
    resultId,
    kind: 'negate',
    sources: [clonePartSnapshot(part)],
    usePartColor: true,
    color: [...color],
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
  options?: {
    resultId?: number;
    registry?: CsgRegistry;
    limits?: CsgLimits;
    buildOptions?: CsgBuildPartOptions;
  },
): CsgOperationResult {
  if (parts.length < 2) {
    throw new Error('intersectParts requires at least two parts');
  }

  const primary = parts[0];
  const color: [number, number, number] = [primary.r, primary.g, primary.b];
  let acc = buildPartMesh(primary, options?.buildOptions);

  for (let i = 1; i < parts.length; i++) {
    const next = buildPartMesh(parts[i], options?.buildOptions);
    acc = csgIntersect(acc, next, options?.limits);
  }

  const mesh = createCsgMesh(acc.polygons, color, usePartColor, acc.truncated);
  const opId = nextOpId++;
  const resultId = options?.resultId ?? primary.id;
  const record: CsgOperationRecord = {
    opId,
    resultId,
    kind: 'intersect',
    sources: parts.map(clonePartSnapshot),
    usePartColor,
    color: [...color],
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
