// Hardware-accelerated WebGL2 3D viewport engine for Roblox Studio 0.578 (/studio).
// Uses authentic Roblox textures decoded from RobloxStudio.app:
// - /studio-textures/studs.png (from studs.dds, 2x2 stud tile -> worldPos.xz * 0.5 = 1-stud spacing)
// - /studio-textures/sky512_{rt,lf,up,dn,ft,bk}.jpg (from PlatformContent/pc/textures/sky/sky512_*.tex)
// - Exact DraggerFramework constants from SelectDragger.rbxm (Colors/Move/Scale/RotateHandleView.luau)

export interface GlStudioPart {
  id: number;
  parentId?: number;
  name: string;
  className: string;
  x: number;
  y: number;
  z: number;
  sx: number;
  sy: number;
  sz: number;
  r: number;
  g: number;
  b: number;
  transparency?: number;
  anchored?: boolean;
  canCollide?: boolean;
}

export interface GlStudioState {
  screen: number;
  theme?: string;
  selectedId: number;
  gizmoTool?: number;
  parts?: GlStudioPart[];
}

export interface GlViewportCallbacks {
  onSelect: (id: number, mods?: { ctrlKey?: boolean; shiftKey?: boolean }) => void;
  onMovePart: (id: number, x: number, y: number, z: number) => void;
  onScalePart: (id: number, sx: number, sy: number, sz: number, x: number, y: number, z: number) => void;
  onMarqueeSelect?: (partIds: number[], additive: boolean) => void;
}

export interface GlCameraState {
  x: number;
  y: number;
  z: number;
  yaw: number;
  pitch: number;
}

export interface StudioPartMeshSpec {
  meshUrl: string;
  textureUrl?: string;
  scale?: [number, number, number];
}

export interface StudioSkyboxFacesSpec {
  bk?: string;
  dn?: string;
  ft?: string;
  lf?: string;
  rt?: string;
  up?: string;
}

export interface ViewportRenderOptions {
  wireframe?: boolean;
  showGrid?: boolean;
  gridSize?: number;
  boundingBoxes?: boolean;
  selectionStyle?: 'outline' | 'box' | 'both';
  showWelds?: boolean;
}

export interface StudioWebGLViewportHandle {
  render: (st: GlStudioState, selectedIds?: Set<number>) => void;
  pickPartsInScreenRect: (x1: number, y1: number, x2: number, y2: number) => number[];
  orbit: (dyaw: number, dpitch: number) => void;
  move: (fwd: number, right: number, up: number) => void;
  zoom: (delta: number) => void;
  focusPart: (p: GlStudioPart | null) => void;
  resetCamera: () => void;
  raycastGround: (clientX: number, clientY: number) => { x: number; y: number; z: number };
  getCameraState: () => GlCameraState;
  getStats: () => { backend: 'webgl2' | 'unavailable'; drawCalls: number; partCount: number };
  setPartMesh: (partId: number, spec: StudioPartMeshSpec | null) => void;
  setSkyboxFaces: (faces: StudioSkyboxFacesSpec) => void;
  setRenderOptions: (partial: Partial<ViewportRenderOptions>) => void;
  getRenderOptions: () => ViewportRenderOptions;
  captureScreenshot: () => string | null;
  destroy: () => void;
}

interface Vec3 {
  x: number;
  y: number;
  z: number;
}

interface MeshBuf {
  vao: WebGLVertexArrayObject;
  count: number;
  mode: number;
}

const DEFAULT_CAM: GlCameraState = { x: 0, y: 14, z: 24, yaw: 0, pitch: -0.46 };

const RENDERABLE_CLASSES = new Set([
  'Part', 'WedgePart', 'CornerWedgePart', 'TrussPart', 'MeshPart',
  'SpawnLocation', 'Seat', 'VehicleSeat', 'UnionOperation', 'NegateOperation',
  'Sphere', 'Ball', 'Cylinder',
]);

const AXIS_DEFS: Array<{ dir: Vec3; color: [number, number, number]; dim: [number, number, number]; axis: 0 | 1 | 2 }> = [
  { dir: { x: 1, y: 0, z: 0 }, color: [1, 0, 0], dim: [0.85, 0.1, 0.1], axis: 0 },
  { dir: { x: -1, y: 0, z: 0 }, color: [1, 0, 0], dim: [0.85, 0.1, 0.1], axis: 0 },
  { dir: { x: 0, y: 1, z: 0 }, color: [0, 1, 0], dim: [0.1, 0.85, 0.1], axis: 1 },
  { dir: { x: 0, y: -1, z: 0 }, color: [0, 1, 0], dim: [0.1, 0.85, 0.1], axis: 1 },
  { dir: { x: 0, y: 0, z: 1 }, color: [0.15, 0.15, 1], dim: [0.15, 0.15, 0.8], axis: 2 },
  { dir: { x: 0, y: 0, z: -1 }, color: [0.15, 0.15, 1], dim: [0.15, 0.15, 0.8], axis: 2 },
];

function isBaseplatePart(p: GlStudioPart): boolean {
  return p.name === 'Baseplate' || (p.sx >= 128 && p.sz >= 128 && p.y <= 1);
}

function clamp(v: number, lo: number, hi: number): number {
  return Math.max(lo, Math.min(hi, v));
}

function snap(v: number, step = 0.25): number {
  return Math.round(v / step) * step;
}

function sub3(a: Vec3, b: Vec3): Vec3 {
  return { x: a.x - b.x, y: a.y - b.y, z: a.z - b.z };
}

function add3(a: Vec3, b: Vec3): Vec3 {
  return { x: a.x + b.x, y: a.y + b.y, z: a.z + b.z };
}

function scale3(a: Vec3, s: number): Vec3 {
  return { x: a.x * s, y: a.y * s, z: a.z * s };
}

function dot3(a: Vec3, b: Vec3): number {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}

function cross3(a: Vec3, b: Vec3): Vec3 {
  return {
    x: a.y * b.z - a.z * b.y,
    y: a.z * b.x - a.x * b.z,
    z: a.x * b.y - a.y * b.x,
  };
}

function norm3(a: Vec3): Vec3 {
  const len = Math.hypot(a.x, a.y, a.z);
  return len > 1e-6 ? { x: a.x / len, y: a.y / len, z: a.z / len } : { x: 0, y: 1, z: 0 };
}

function mat4Identity(): Float32Array {
  const m = new Float32Array(16);
  m[0] = 1; m[5] = 1; m[10] = 1; m[15] = 1;
  return m;
}

function mat4Multiply(a: Float32Array, b: Float32Array): Float32Array {
  const o = new Float32Array(16);
  for (let c = 0; c < 4; c++) {
    for (let r = 0; r < 4; r++) {
      o[c * 4 + r] =
        a[0 * 4 + r] * b[c * 4 + 0] +
        a[1 * 4 + r] * b[c * 4 + 1] +
        a[2 * 4 + r] * b[c * 4 + 2] +
        a[3 * 4 + r] * b[c * 4 + 3];
    }
  }
  return o;
}

function mat4Perspective(fovY: number, aspect: number, near: number, far: number): Float32Array {
  const f = 1 / Math.tan(fovY * 0.5);
  const nf = 1 / (near - far);
  const m = new Float32Array(16);
  m[0] = f / Math.max(0.01, aspect);
  m[5] = f;
  m[10] = (far + near) * nf;
  m[11] = -1;
  m[14] = 2 * far * near * nf;
  return m;
}

function mat4LookAt(eye: Vec3, target: Vec3, upHint: Vec3): Float32Array {
  const z = norm3(sub3(eye, target));
  const x = norm3(cross3(upHint, z));
  const y = cross3(z, x);
  const m = new Float32Array(16);
  m[0] = x.x; m[4] = x.y; m[8] = x.z; m[12] = -dot3(x, eye);
  m[1] = y.x; m[5] = y.y; m[9] = y.z; m[13] = -dot3(y, eye);
  m[2] = z.x; m[6] = z.y; m[10] = z.z; m[14] = -dot3(z, eye);
  m[3] = 0;   m[7] = 0;   m[11] = 0;   m[15] = 1;
  return m;
}

function mat4FromTRS(tx: number, ty: number, tz: number, sx: number, sy: number, sz: number): Float32Array {
  const m = mat4Identity();
  m[0] = sx; m[5] = sy; m[10] = sz;
  m[12] = tx; m[13] = ty; m[14] = tz;
  return m;
}

function mat4FromTRSEuler(
  tx: number, ty: number, tz: number,
  rx: number, ry: number, rz: number,
  sx: number, sy: number, sz: number,
): Float32Array {
  const cx = Math.cos(rx), sinx = Math.sin(rx);
  const cy = Math.cos(ry), siny = Math.sin(ry);
  const cz = Math.cos(rz), sinz = Math.sin(rz);
  // R = Rz * Ry * Rx
  const r00 = cy * cz;
  const r01 = cz * siny * sinx - sinz * cx;
  const r02 = cz * siny * cx + sinz * sinx;
  const r10 = cy * sinz;
  const r11 = sinz * siny * sinx + cz * cx;
  const r12 = sinz * siny * cx - cz * sinx;
  const r20 = -siny;
  const r21 = cy * sinx;
  const r22 = cy * cx;
  const m = new Float32Array(16);
  m[0] = r00 * sx; m[1] = r10 * sx; m[2] = r20 * sx; m[3] = 0;
  m[4] = r01 * sy; m[5] = r11 * sy; m[6] = r21 * sy; m[7] = 0;
  m[8] = r02 * sz; m[9] = r12 * sz; m[10] = r22 * sz; m[11] = 0;
  m[12] = tx;      m[13] = ty;      m[14] = tz;      m[15] = 1;
  return m;
}

function mat4FromBasis(origin: Vec3, right: Vec3, up: Vec3, dir: Vec3, sRad: number, sLen: number): Float32Array {
  const m = mat4Identity();
  m[0] = right.x * sRad; m[1] = right.y * sRad; m[2] = right.z * sRad;
  m[4] = dir.x * sLen;   m[5] = dir.y * sLen;   m[6] = dir.z * sLen;
  m[8] = up.x * sRad;    m[9] = up.y * sRad;    m[10] = up.z * sRad;
  m[12] = origin.x;      m[13] = origin.y;      m[14] = origin.z;
  return m;
}

function mat4Invert(m: Float32Array): Float32Array | null {
  const inv = new Float32Array(16);
  inv[0] = m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
  inv[4] = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
  inv[8] = m[4]*m[9]*m[15] - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
  inv[12] = -m[4]*m[9]*m[14] + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
  inv[1] = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
  inv[5] = m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
  inv[9] = -m[0]*m[9]*m[15] + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
  inv[13] = m[0]*m[9]*m[14] - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
  inv[2] = m[1]*m[6]*m[15] - m[1]*m[7]*m[14] - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7] - m[13]*m[3]*m[6];
  inv[6] = -m[0]*m[6]*m[15] + m[0]*m[7]*m[14] + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7] + m[12]*m[3]*m[6];
  inv[10] = m[0]*m[5]*m[15] - m[0]*m[7]*m[13] - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7] - m[12]*m[3]*m[5];
  inv[14] = -m[0]*m[5]*m[14] + m[0]*m[6]*m[13] + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6] + m[12]*m[2]*m[5];
  inv[3] = -m[1]*m[6]*m[11] + m[1]*m[7]*m[10] + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7] + m[9]*m[3]*m[6];
  inv[7] = m[0]*m[6]*m[11] - m[0]*m[7]*m[10] - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7] - m[8]*m[3]*m[6];
  inv[11] = -m[0]*m[5]*m[11] + m[0]*m[7]*m[9] + m[4]*m[1]*m[11] - m[4]*m[3]*m[9] - m[8]*m[1]*m[7] + m[8]*m[3]*m[5];
  inv[15] = m[0]*m[5]*m[10] - m[0]*m[6]*m[9] - m[4]*m[1]*m[10] + m[4]*m[2]*m[9] + m[8]*m[1]*m[6] - m[8]*m[2]*m[5];
  const det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
  if (Math.abs(det) < 1e-8) return null;
  const s = 1 / det;
  for (let i = 0; i < 16; i++) inv[i] *= s;
  return inv;
}

function unproject(invVP: Float32Array, nx: number, ny: number, nz: number): Vec3 {
  const x = invVP[0]*nx + invVP[4]*ny + invVP[8]*nz + invVP[12];
  const y = invVP[1]*nx + invVP[5]*ny + invVP[9]*nz + invVP[13];
  const z = invVP[2]*nx + invVP[6]*ny + invVP[10]*nz + invVP[14];
  const w = invVP[3]*nx + invVP[7]*ny + invVP[11]*nz + invVP[15];
  const iw = Math.abs(w) > 1e-8 ? 1 / w : 1;
  return { x: x * iw, y: y * iw, z: z * iw };
}

function compileShader(gl: WebGL2RenderingContext, type: number, src: string): WebGLShader {
  const sh = gl.createShader(type);
  if (!sh) throw new Error('createShader failed');
  gl.shaderSource(sh, src);
  gl.compileShader(sh);
  if (!gl.getShaderParameter(sh, gl.COMPILE_STATUS)) {
    const info = gl.getShaderInfoLog(sh) || 'unknown';
    gl.deleteShader(sh);
    throw new Error(`shader compile error: ${info}`);
  }
  return sh;
}

function createProgram(gl: WebGL2RenderingContext, vsSrc: string, fsSrc: string): WebGLProgram {
  const vs = compileShader(gl, gl.VERTEX_SHADER, vsSrc);
  const fs = compileShader(gl, gl.FRAGMENT_SHADER, fsSrc);
  const prog = gl.createProgram();
  if (!prog) throw new Error('createProgram failed');
  gl.attachShader(prog, vs);
  gl.attachShader(prog, fs);
  gl.linkProgram(prog);
  gl.deleteShader(vs);
  gl.deleteShader(fs);
  if (!gl.getProgramParameter(prog, gl.LINK_STATUS)) {
    const info = gl.getProgramInfoLog(prog) || 'unknown';
    gl.deleteProgram(prog);
    throw new Error(`program link error: ${info}`);
  }
  return prog;
}

function parseRobloxMesh(buffer: ArrayBuffer): Float32Array | null {
  const bytes = new Uint8Array(buffer);
  if (bytes.length < 12) return null;

  // Find end of header line ("version X.XX\n" or "\r\n")
  let nl = -1;
  const maxHdr = Math.min(bytes.length, 32);
  for (let i = 0; i < maxHdr; i++) {
    if (bytes[i] === 0x0a) {
      nl = i;
      break;
    }
  }
  if (nl < 0) return null;

  let version = '';
  for (let i = 0; i < nl; i++) {
    if (bytes[i] !== 0x0d) version += String.fromCharCode(bytes[i]);
  }
  version = version.trim();

  // ASCII formats: version 1.00 (positions scaled by 0.5, V flipped) & version 1.01 (unscaled, V flipped)
  if (version === 'version 1.00' || version === 'version 1.01') {
    const text = new TextDecoder('ascii').decode(bytes.subarray(nl + 1));
    const lines = text.split(/\r?\n/);
    const numFaces = parseInt((lines[0] || '').trim(), 10);
    if (!Number.isFinite(numFaces) || numFaces <= 0) return null;
    const posScale = version === 'version 1.00' ? 0.5 : 1.0;
    const body = lines.slice(1).join(' ');
    const re = /\[\s*([^\]]+?)\s*\]/g;
    const tuples: number[][] = [];
    let m: RegExpExecArray | null;
    while ((m = re.exec(body)) !== null) {
      const parts = m[1].split(',').map((s) => parseFloat(s.trim()));
      tuples.push([parts[0] || 0, parts[1] || 0, parts[2] || 0]);
    }
    const maxVerts = numFaces * 3;
    const vertCount = Math.min(maxVerts, Math.floor(tuples.length / 3));
    if (vertCount <= 0) return null;
    const out = new Float32Array(vertCount * 8);
    for (let i = 0; i < vertCount; i++) {
      const pos = tuples[i * 3];
      const norm = tuples[i * 3 + 1];
      const uv = tuples[i * 3 + 2];
      const base = i * 8;
      out[base] = pos[0] * posScale;
      out[base + 1] = pos[1] * posScale;
      out[base + 2] = pos[2] * posScale;
      out[base + 3] = norm[0];
      out[base + 4] = norm[1];
      out[base + 5] = norm[2];
      out[base + 6] = uv[0];
      out[base + 7] = 1.0 - uv[1];
    }
    return out;
  }

  // Binary formats: version 2.00/2.01 (12-byte header) & version 3.00/3.01 (16-byte header)
  const bodyStart = nl + 1;
  const dv = new DataView(buffer, bodyStart);

  if (version === 'version 2.00' || version === 'version 2.01') {
    if (dv.byteLength < 12) return null;
    const headerSize = dv.getUint16(0, true);
    const vertexSize = dv.getUint8(2);
    const faceSize = dv.getUint8(3);
    const numVerts = dv.getUint32(4, true);
    const numFaces = dv.getUint32(8, true);
    if (headerSize < 12 || vertexSize < 32 || faceSize < 12) return null;
    const vertsStart = headerSize;
    const facesStart = vertsStart + numVerts * vertexSize;
    if (facesStart + numFaces * faceSize > dv.byteLength) return null;
    const out = new Float32Array(numFaces * 3 * 8);
    let oi = 0;
    for (let f = 0; f < numFaces; f++) {
      const fo = facesStart + f * faceSize;
      for (let k = 0; k < 3; k++) {
        const idx = dv.getUint32(fo + k * 4, true);
        if (idx >= numVerts) return null;
        const vo = vertsStart + idx * vertexSize;
        out[oi++] = dv.getFloat32(vo, true);
        out[oi++] = dv.getFloat32(vo + 4, true);
        out[oi++] = dv.getFloat32(vo + 8, true);
        out[oi++] = dv.getFloat32(vo + 12, true);
        out[oi++] = dv.getFloat32(vo + 16, true);
        out[oi++] = dv.getFloat32(vo + 20, true);
        out[oi++] = dv.getFloat32(vo + 24, true);
        out[oi++] = dv.getFloat32(vo + 28, true);
      }
    }
    return out;
  }

  if (version === 'version 3.00' || version === 'version 3.01') {
    if (dv.byteLength < 16) return null;
    const headerSize = dv.getUint16(0, true);
    const vertexSize = dv.getUint8(2);
    const faceSize = dv.getUint8(3);
    const lodSize = dv.getUint16(4, true);
    const numLods = dv.getUint16(6, true);
    const numVerts = dv.getUint32(8, true);
    const numFaces = dv.getUint32(12, true);
    if (headerSize < 16 || vertexSize < 32 || faceSize < 12) return null;
    const vertsStart = headerSize;
    const facesStart = vertsStart + numVerts * vertexSize;
    const lodsStart = facesStart + numFaces * faceSize;
    if (facesStart + numFaces * faceSize > dv.byteLength) return null;

    let firstFace = 0;
    let faceCount = numFaces;
    if (numLods >= 2 && lodSize >= 4 && lodsStart + 8 <= dv.byteLength) {
      const lod0 = dv.getUint32(lodsStart, true);
      const lod1 = dv.getUint32(lodsStart + lodSize, true);
      if (lod1 > lod0 && lod1 <= numFaces) {
        firstFace = lod0;
        faceCount = lod1 - lod0;
      }
    }

    const out = new Float32Array(faceCount * 3 * 8);
    let oi = 0;
    for (let f = 0; f < faceCount; f++) {
      const fo = facesStart + (firstFace + f) * faceSize;
      for (let k = 0; k < 3; k++) {
        const idx = dv.getUint32(fo + k * 4, true);
        if (idx >= numVerts) return null;
        const vo = vertsStart + idx * vertexSize;
        out[oi++] = dv.getFloat32(vo, true);
        out[oi++] = dv.getFloat32(vo + 4, true);
        out[oi++] = dv.getFloat32(vo + 8, true);
        out[oi++] = dv.getFloat32(vo + 12, true);
        out[oi++] = dv.getFloat32(vo + 16, true);
        out[oi++] = dv.getFloat32(vo + 20, true);
        out[oi++] = dv.getFloat32(vo + 24, true);
        out[oi++] = dv.getFloat32(vo + 28, true);
      }
    }
    return out;
  }

  return null;
}

function uploadMesh(
  gl: WebGL2RenderingContext,
  data: Float32Array,
  strideFloats: number,
  mode = gl.TRIANGLES,
): MeshBuf {
  const vao = gl.createVertexArray()!;
  gl.bindVertexArray(vao);
  const vbo = gl.createBuffer()!;
  gl.bindBuffer(gl.ARRAY_BUFFER, vbo);
  gl.bufferData(gl.ARRAY_BUFFER, data, gl.STATIC_DRAW);
  const stride = strideFloats * 4;
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 3, gl.FLOAT, false, stride, 0);
  if (strideFloats >= 6) {
    gl.enableVertexAttribArray(1);
    gl.vertexAttribPointer(1, 3, gl.FLOAT, false, stride, 12);
  }
  if (strideFloats >= 8) {
    gl.enableVertexAttribArray(2);
    gl.vertexAttribPointer(2, 2, gl.FLOAT, false, stride, 24);
  }
  gl.bindVertexArray(null);
  return { vao, count: data.length / strideFloats, mode };
}

function buildBoxData(): Float32Array {
  const out: number[] = [];
  const push = (p: [number, number, number], n: [number, number, number], u: number, v: number) => {
    out.push(p[0], p[1], p[2], n[0], n[1], n[2], u, v);
  };
  const quad = (
    a: [number, number, number], b: [number, number, number],
    c: [number, number, number], d: [number, number, number],
    n: [number, number, number],
  ) => {
    push(a, n, 0, 0); push(b, n, 1, 0); push(c, n, 1, 1);
    push(a, n, 0, 0); push(c, n, 1, 1); push(d, n, 0, 1);
  };
  // +Y (top)
  quad([-0.5, 0.5, -0.5], [-0.5, 0.5, 0.5], [0.5, 0.5, 0.5], [0.5, 0.5, -0.5], [0, 1, 0]);
  // -Y (bottom)
  quad([-0.5, -0.5, 0.5], [-0.5, -0.5, -0.5], [0.5, -0.5, -0.5], [0.5, -0.5, 0.5], [0, -1, 0]);
  // +Z (front)
  quad([-0.5, -0.5, 0.5], [0.5, -0.5, 0.5], [0.5, 0.5, 0.5], [-0.5, 0.5, 0.5], [0, 0, 1]);
  // -Z (back)
  quad([0.5, -0.5, -0.5], [-0.5, -0.5, -0.5], [-0.5, 0.5, -0.5], [0.5, 0.5, -0.5], [0, 0, -1]);
  // +X (right)
  quad([0.5, -0.5, 0.5], [0.5, -0.5, -0.5], [0.5, 0.5, -0.5], [0.5, 0.5, 0.5], [1, 0, 0]);
  // -X (left)
  quad([-0.5, -0.5, -0.5], [-0.5, -0.5, 0.5], [-0.5, 0.5, 0.5], [-0.5, 0.5, -0.5], [-1, 0, 0]);
  return new Float32Array(out);
}

function buildWedgeData(): Float32Array {
  const out: number[] = [];
  const push = (p: [number, number, number], n: [number, number, number], u: number, v: number) => {
    out.push(p[0], p[1], p[2], n[0], n[1], n[2], u, v);
  };
  const sn = Math.SQRT1_2;
  // Back (+Z)
  push([-0.5, -0.5, 0.5], [0, 0, 1], 0, 0); push([0.5, -0.5, 0.5], [0, 0, 1], 1, 0); push([0.5, 0.5, 0.5], [0, 0, 1], 1, 1);
  push([-0.5, -0.5, 0.5], [0, 0, 1], 0, 0); push([0.5, 0.5, 0.5], [0, 0, 1], 1, 1); push([-0.5, 0.5, 0.5], [0, 0, 1], 0, 1);
  // Bottom (-Y)
  push([-0.5, -0.5, -0.5], [0, -1, 0], 0, 0); push([0.5, -0.5, -0.5], [0, -1, 0], 1, 0); push([0.5, -0.5, 0.5], [0, -1, 0], 1, 1);
  push([-0.5, -0.5, -0.5], [0, -1, 0], 0, 0); push([0.5, -0.5, 0.5], [0, -1, 0], 1, 1); push([-0.5, -0.5, 0.5], [0, -1, 0], 0, 1);
  // Slope
  push([-0.5, -0.5, -0.5], [0, sn, -sn], 0, 0); push([-0.5, 0.5, 0.5], [0, sn, -sn], 0, 1); push([0.5, 0.5, 0.5], [0, sn, -sn], 1, 1);
  push([-0.5, -0.5, -0.5], [0, sn, -sn], 0, 0); push([0.5, 0.5, 0.5], [0, sn, -sn], 1, 1); push([0.5, -0.5, -0.5], [0, sn, -sn], 1, 0);
  // Left (-X)
  push([-0.5, -0.5, -0.5], [-1, 0, 0], 0, 0); push([-0.5, -0.5, 0.5], [-1, 0, 0], 1, 0); push([-0.5, 0.5, 0.5], [-1, 0, 0], 1, 1);
  // Right (+X)
  push([0.5, -0.5, 0.5], [1, 0, 0], 0, 0); push([0.5, -0.5, -0.5], [1, 0, 0], 1, 0); push([0.5, 0.5, 0.5], [1, 0, 0], 0, 1);
  return new Float32Array(out);
}

function buildSphereData(stacks = 14, slices = 22): Float32Array {
  const out: number[] = [];
  const push = (lat: number, lon: number) => {
    const theta = (lat / stacks) * Math.PI;
    const phi = (lon / slices) * Math.PI * 2;
    const x = Math.sin(theta) * Math.cos(phi);
    const y = Math.cos(theta);
    const z = Math.sin(theta) * Math.sin(phi);
    out.push(x * 0.5, y * 0.5, z * 0.5, x, y, z, lon / slices, lat / stacks);
  };
  for (let i = 0; i < stacks; i++) {
    for (let j = 0; j < slices; j++) {
      push(i, j); push(i, j + 1); push(i + 1, j + 1);
      push(i, j); push(i + 1, j + 1); push(i + 1, j);
    }
  }
  return new Float32Array(out);
}

function buildCylinderData(slices = 20): Float32Array {
  const out: number[] = [];
  const p = (x: number, y: number, z: number, nx: number, ny: number, nz: number, u: number, v: number) => {
    out.push(x, y, z, nx, ny, nz, u, v);
  };
  for (let i = 0; i < slices; i++) {
    const a0 = (i / slices) * Math.PI * 2;
    const a1 = ((i + 1) / slices) * Math.PI * 2;
    const x0 = Math.cos(a0), z0 = Math.sin(a0);
    const x1 = Math.cos(a1), z1 = Math.sin(a1);
    p(x0, 0, z0, x0, 0, z0, 0, 0);
    p(x1, 0, z1, x1, 0, z1, 1, 0);
    p(x1, 1, z1, x1, 0, z1, 1, 1);
    p(x0, 0, z0, x0, 0, z0, 0, 0);
    p(x1, 1, z1, x1, 0, z1, 1, 1);
    p(x0, 1, z0, x0, 0, z0, 0, 1);
    // Caps
    p(0, 1, 0, 0, 1, 0, 0.5, 0.5); p(x0, 1, z0, 0, 1, 0, 0, 0); p(x1, 1, z1, 0, 1, 0, 1, 0);
    p(0, 0, 0, 0, -1, 0, 0.5, 0.5); p(x1, 0, z1, 0, -1, 0, 1, 0); p(x0, 0, z0, 0, -1, 0, 0, 0);
  }
  return new Float32Array(out);
}

function buildConeData(slices = 20): Float32Array {
  const out: number[] = [];
  const p = (x: number, y: number, z: number, nx: number, ny: number, nz: number) => {
    out.push(x, y, z, nx, ny, nz, 0, 0);
  };
  const ny = 0.45;
  for (let i = 0; i < slices; i++) {
    const a0 = (i / slices) * Math.PI * 2;
    const a1 = ((i + 1) / slices) * Math.PI * 2;
    const x0 = Math.cos(a0), z0 = Math.sin(a0);
    const x1 = Math.cos(a1), z1 = Math.sin(a1);
    const xm = (x0 + x1) * 0.5, zm = (z0 + z1) * 0.5;
    const nLen = Math.hypot(xm, ny, zm) || 1;
    p(0, 1, 0, xm / nLen, ny / nLen, zm / nLen);
    p(x1, 0, z1, x1 / nLen, ny / nLen, z1 / nLen);
    p(x0, 0, z0, x0 / nLen, ny / nLen, z0 / nLen);
    p(0, 0, 0, 0, -1, 0);
    p(x0, 0, z0, 0, -1, 0);
    p(x1, 0, z1, 0, -1, 0);
  }
  return new Float32Array(out);
}

function buildTorusData(majorSegs = 64, minorSegs = 10, minorRatio = 0.025): Float32Array {
  const out: number[] = [];
  const p = (u: number, v: number) => {
    const cu = Math.cos(u), su = Math.sin(u);
    const cv = Math.cos(v), sv = Math.sin(v);
    const rad = 1 + minorRatio * cv;
    out.push(rad * cu, minorRatio * sv, rad * su, cv * cu, sv, cv * su, 0, 0);
  };
  for (let i = 0; i < majorSegs; i++) {
    const u0 = (i / majorSegs) * Math.PI * 2;
    const u1 = ((i + 1) / majorSegs) * Math.PI * 2;
    for (let j = 0; j < minorSegs; j++) {
      const v0 = (j / minorSegs) * Math.PI * 2;
      const v1 = ((j + 1) / minorSegs) * Math.PI * 2;
      p(u0, v0); p(u1, v0); p(u1, v1);
      p(u0, v0); p(u1, v1); p(u0, v1);
    }
  }
  return new Float32Array(out);
}

function buildWireBoxData(): Float32Array {
  const v: [number, number, number][] = [
    [-0.5, -0.5, -0.5], [0.5, -0.5, -0.5], [0.5, 0.5, -0.5], [-0.5, 0.5, -0.5],
    [-0.5, -0.5, 0.5], [0.5, -0.5, 0.5], [0.5, 0.5, 0.5], [-0.5, 0.5, 0.5],
  ];
  const edges = [
    [0, 1], [1, 2], [2, 3], [3, 0],
    [4, 5], [5, 6], [6, 7], [7, 4],
    [0, 4], [1, 5], [2, 6], [3, 7],
  ];
  const out: number[] = [];
  for (const [a, b] of edges) {
    out.push(v[a][0], v[a][1], v[a][2], v[b][0], v[b][1], v[b][2]);
  }
  return new Float32Array(out);
}

function createSpawnDecalCanvas(): HTMLCanvasElement {
  const c = document.createElement('canvas');
  c.width = 512;
  c.height = 512;
  const ctx = c.getContext('2d')!;
  ctx.clearRect(0, 0, 512, 512);
  ctx.translate(256, 256);
  // Subtle rounded border matching Roblox SpawnLocation decal
  ctx.strokeStyle = 'rgba(0,0,0,0.22)';
  ctx.lineWidth = 10;
  ctx.strokeRect(-228, -228, 456, 456);
  // Iconic 8-point sunburst star
  ctx.beginPath();
  for (let i = 0; i < 16; i++) {
    const a = (i / 16) * Math.PI * 2 - Math.PI * 0.5;
    const r = i % 2 === 0 ? 196 : 112;
    const x = Math.cos(a) * r;
    const y = Math.sin(a) * r;
    if (i === 0) ctx.moveTo(x, y);
    else ctx.lineTo(x, y);
  }
  ctx.closePath();
  ctx.fillStyle = '#202226';
  ctx.fill();
  ctx.lineWidth = 8;
  ctx.strokeStyle = '#e6e8eb';
  ctx.stroke();
  // Inner ring + core
  ctx.beginPath();
  ctx.arc(0, 0, 74, 0, Math.PI * 2);
  ctx.fillStyle = '#f2f3f5';
  ctx.fill();
  ctx.beginPath();
  ctx.arc(0, 0, 48, 0, Math.PI * 2);
  ctx.fillStyle = '#202226';
  ctx.fill();
  ctx.beginPath();
  ctx.arc(0, 0, 22, 0, Math.PI * 2);
  ctx.fillStyle = '#f2f3f5';
  ctx.fill();
  return c;
}

const SKY_VS = `#version 300 es
precision highp float;
out vec2 vUv;
void main() {
  vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
  vUv = p * 2.0 - 1.0;
  gl_Position = vec4(vUv, 0.9999, 1.0);
}`;

const SKY_FS = `#version 300 es
precision highp float;
in vec2 vUv;
out vec4 fragColor;
uniform mat4 uInvVP;
uniform vec3 uCamPos;
uniform samplerCube uSky;
uniform int uHasSky;
uniform int uDark;
void main() {
  vec4 farW = uInvVP * vec4(vUv, 1.0, 1.0);
  vec3 dir = normalize(farW.xyz / farW.w - uCamPos);
  if (uHasSky == 1) {
    vec3 col = texture(uSky, dir).rgb;
    if (uDark == 1) col *= 0.48;
    fragColor = vec4(col, 1.0);
  } else {
    float h = clamp(dir.y * 0.5 + 0.5, 0.0, 1.0);
    vec3 top = uDark == 1 ? vec3(0.08, 0.13, 0.22) : vec3(0.42, 0.65, 0.91);
    vec3 bot = uDark == 1 ? vec3(0.18, 0.26, 0.38) : vec3(0.86, 0.92, 0.97);
    fragColor = vec4(mix(bot, top, smoothstep(0.42, 0.95, h)), 1.0);
  }
}`;

const PART_VS = `#version 300 es
precision highp float;
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNorm;
layout(location = 2) in vec2 aUv;
uniform mat4 uVP;
uniform mat4 uModel;
out vec3 vWorldPos;
out vec3 vNorm;
out vec2 vUv;
void main() {
  vec4 wp = uModel * vec4(aPos, 1.0);
  vWorldPos = wp.xyz;
  vNorm = normalize(mat3(uModel) * aNorm);
  vUv = aUv;
  gl_Position = uVP * wp;
}`;

const PART_FS = `#version 300 es
precision highp float;
in vec3 vWorldPos;
in vec3 vNorm;
in vec2 vUv;
out vec4 fragColor;
uniform vec3 uColor;
uniform float uAlpha;
uniform vec3 uCamPos;
uniform int uTopStuds;
uniform int uTopDecal;
uniform int uUseTex;
uniform int uUnlit;
uniform sampler2D uStudTex;
uniform sampler2D uDecalTex;
uniform sampler2D uMeshTex;
void main() {
  vec3 col = uColor;
  if (uUseTex == 1) {
    vec4 t = texture(uMeshTex, vUv);
    if (t.a < 0.05) discard;
    col = t.rgb;
  }
  vec3 n = normalize(vNorm);
  if (n.y > 0.7 && uTopStuds == 1) {
    // studs.png is a 2x2 stud tile (128x128 from studs.dds) -> 0.5 UV per stud
    vec2 suv = vWorldPos.xz * 0.5;
    float s = texture(uStudTex, suv).r;
    float modFactor = mix(0.68, 1.32, s);
    float dist = length(vWorldPos - uCamPos);
    float fade = 1.0 - smoothstep(140.0, 260.0, dist);
    col *= mix(1.0, modFactor, fade);
  }
  if (n.y > 0.7 && uTopDecal == 1) {
    vec4 d = texture(uDecalTex, vUv);
    col = mix(col, d.rgb, d.a);
  }
  if (uUnlit == 1) {
    fragColor = vec4(col, uAlpha);
    return;
  }
  vec3 sun = normalize(vec3(0.45, 0.80, 0.40));
  float diff = max(dot(n, sun), 0.0);
  float hemi = n.y * 0.5 + 0.5;
  vec3 ambient = mix(vec3(0.42, 0.44, 0.48), vec3(0.64, 0.68, 0.74), hemi);
  vec3 viewDir = normalize(uCamPos - vWorldPos);
  vec3 halfDir = normalize(sun + viewDir);
  float spec = pow(max(dot(n, halfDir), 0.0), 32.0) * 0.14;
  vec3 lit = col * (ambient + diff * 0.58) + vec3(spec);
  fragColor = vec4(lit, uAlpha);
}`;

const LINE_VS = `#version 300 es
precision highp float;
layout(location = 0) in vec3 aPos;
uniform mat4 uVP;
uniform mat4 uModel;
void main() {
  gl_Position = uVP * uModel * vec4(aPos, 1.0);
}`;

const LINE_FS = `#version 300 es
precision highp float;
out vec4 fragColor;
uniform vec4 uColor;
void main() {
  fragColor = uColor;
}`;

export function createStudioWebGLViewport(
  canvas: HTMLCanvasElement,
  callbacks: GlViewportCallbacks,
): StudioWebGLViewportHandle {
  const gl = canvas.getContext('webgl2', {
    antialias: true,
    alpha: false,
    depth: true,
    preserveDrawingBuffer: true,
    powerPreference: 'high-performance',
  });

  const cam: GlCameraState = { ...DEFAULT_CAM };
  const renderOpts: Required<ViewportRenderOptions> = {
    wireframe: false,
    showGrid: false,
    gridSize: 4,
    boundingBoxes: false,
    selectionStyle: 'outline',
    showWelds: false,
  };

  const getBasis = () => {
    const cp = Math.cos(cam.pitch);
    const sp = Math.sin(cam.pitch);
    const sy = Math.sin(cam.yaw);
    const cy = Math.cos(cam.yaw);
    // Natural FPS/Studio free-look: yaw=0 looks along -Z, +yaw turns right
    const forward: Vec3 = norm3({ x: sy * cp, y: sp, z: -cy * cp });
    const right: Vec3 = norm3(cross3(forward, { x: 0, y: 1, z: 0 }));
    const up: Vec3 = cross3(right, forward);
    return { forward, right, up };
  };

  if (!gl) {
    return {
      render: () => {},
      pickPartsInScreenRect: () => [],
      orbit: () => {},
      move: () => {},
      zoom: () => {},
      focusPart: () => {},
      resetCamera: () => {},
      raycastGround: () => ({ x: 0, y: 0.5, z: 0 }),
      getCameraState: () => ({ ...cam }),
      getStats: () => ({ backend: 'unavailable', drawCalls: 0, partCount: 0 }),
      setPartMesh: () => {},
      setSkyboxFaces: () => {},
      setRenderOptions: (partial: Partial<ViewportRenderOptions>) => {
        Object.assign(renderOpts, partial);
      },
      getRenderOptions: () => ({ ...renderOpts }),
      captureScreenshot: () => null,
      destroy: () => {},
    };
  }

  const skyProg = createProgram(gl, SKY_VS, SKY_FS);
  const partProg = createProgram(gl, PART_VS, PART_FS);
  const lineProg = createProgram(gl, LINE_VS, LINE_FS);

  const skyVao = gl.createVertexArray()!;
  const boxMesh = uploadMesh(gl, buildBoxData(), 8);
  const wedgeMesh = uploadMesh(gl, buildWedgeData(), 8);
  const sphereMesh = uploadMesh(gl, buildSphereData(), 8);
  const cylMesh = uploadMesh(gl, buildCylinderData(), 8);
  const coneMesh = uploadMesh(gl, buildConeData(), 8);
  const torusMesh = uploadMesh(gl, buildTorusData(), 8);
  const wireBoxMesh = uploadMesh(gl, buildWireBoxData(), 3, gl.LINES);

  // Dynamic ground grid buffer (rebuilt when gridSize changes)
  const gridVao = gl.createVertexArray()!;
  const gridVbo = gl.createBuffer()!;
  gl.bindVertexArray(gridVao);
  gl.bindBuffer(gl.ARRAY_BUFFER, gridVbo);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 12, 0);
  gl.bindVertexArray(null);
  let gridCachedStep = -1;
  let gridVertexCount = 0;

  const ensureGrid = (rawStep: number) => {
    const step = Number.isFinite(rawStep) && rawStep >= 0.5 ? rawStep : 4;
    if (step === gridCachedStep) return;
    gridCachedStep = step;
    const extent = 128;
    const y = 0.05;
    const verts: number[] = [];
    for (let i = -extent; i <= extent + 1e-4; i += step) {
      verts.push(i, y, -extent, i, y, extent);
      verts.push(-extent, y, i, extent, y, i);
    }
    const data = new Float32Array(verts);
    gl.bindBuffer(gl.ARRAY_BUFFER, gridVbo);
    gl.bufferData(gl.ARRAY_BUFFER, data, gl.STATIC_DRAW);
    gridVertexCount = data.length / 3;
  };

  // Dynamic weld link buffer (rebuilt when showWelds is enabled)
  const weldVao = gl.createVertexArray()!;
  const weldVbo = gl.createBuffer()!;
  gl.bindVertexArray(weldVao);
  gl.bindBuffer(gl.ARRAY_BUFFER, weldVbo);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 12, 0);
  gl.bindVertexArray(null);

  const uSky = {
    invVP: gl.getUniformLocation(skyProg, 'uInvVP'),
    camPos: gl.getUniformLocation(skyProg, 'uCamPos'),
    sky: gl.getUniformLocation(skyProg, 'uSky'),
    hasSky: gl.getUniformLocation(skyProg, 'uHasSky'),
    dark: gl.getUniformLocation(skyProg, 'uDark'),
  };
  const uPart = {
    vp: gl.getUniformLocation(partProg, 'uVP'),
    model: gl.getUniformLocation(partProg, 'uModel'),
    color: gl.getUniformLocation(partProg, 'uColor'),
    alpha: gl.getUniformLocation(partProg, 'uAlpha'),
    camPos: gl.getUniformLocation(partProg, 'uCamPos'),
    topStuds: gl.getUniformLocation(partProg, 'uTopStuds'),
    topDecal: gl.getUniformLocation(partProg, 'uTopDecal'),
    useTex: gl.getUniformLocation(partProg, 'uUseTex'),
    unlit: gl.getUniformLocation(partProg, 'uUnlit'),
    studTex: gl.getUniformLocation(partProg, 'uStudTex'),
    decalTex: gl.getUniformLocation(partProg, 'uDecalTex'),
    meshTex: gl.getUniformLocation(partProg, 'uMeshTex'),
  };
  const uLine = {
    vp: gl.getUniformLocation(lineProg, 'uVP'),
    model: gl.getUniformLocation(lineProg, 'uModel'),
    color: gl.getUniformLocation(lineProg, 'uColor'),
  };

  let lastState: GlStudioState | null = null;
  let repaint: (() => void) | null = null;
  let destroyed = false;

  interface PartMeshEntry {
    meshUrl: string;
    textureUrl?: string;
    scale: [number, number, number];
    mesh: MeshBuf | null;
    tex: WebGLTexture | null;
  }
  const partMeshes = new Map<number, PartMeshEntry>();
  const meshCache = new Map<string, MeshBuf>();
  const meshInflight = new Set<string>();
  const texCache = new Map<string, WebGLTexture>();
  const texInflight = new Set<string>();

  // Load real Roblox studs.png with hardware mipmaps + anisotropic filtering
  const studTex = gl.createTexture()!;
  gl.bindTexture(gl.TEXTURE_2D, studTex);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 1, 1, 0, gl.RGBA, gl.UNSIGNED_BYTE, new Uint8Array([128, 128, 128, 255]));
  const anisoExt = gl.getExtension('EXT_texture_filter_anisotropic');
  const maxAniso = anisoExt ? (gl.getParameter(anisoExt.MAX_TEXTURE_MAX_ANISOTROPY_EXT) as number) : 0;

  const studImg = new Image();
  studImg.src = '/studio-textures/studs.png';
  studImg.onload = () => {
    gl.bindTexture(gl.TEXTURE_2D, studTex);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, studImg);
    gl.generateMipmap(gl.TEXTURE_2D);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.REPEAT);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.REPEAT);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR_MIPMAP_LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
    if (anisoExt && maxAniso > 0) {
      gl.texParameterf(gl.TEXTURE_2D, anisoExt.TEXTURE_MAX_ANISOTROPY_EXT, Math.min(8, maxAniso));
    }
    repaint?.();
  };

  // Authentic Roblox SpawnLocation decal extracted from RobloxStudio.app (zero studs)
  const decalTex = gl.createTexture()!;
  gl.bindTexture(gl.TEXTURE_2D, decalTex);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, 1, 1, 0, gl.RGBA, gl.UNSIGNED_BYTE, new Uint8Array([0, 0, 0, 0]));
  const decalImg = new Image();
  decalImg.src = '/studio-textures/spawn_decal.png?v=3';
  decalImg.onload = () => {
    gl.bindTexture(gl.TEXTURE_2D, decalTex);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, decalImg);
    gl.generateMipmap(gl.TEXTURE_2D);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR_MIPMAP_LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
    repaint?.();
  };

  // Load real Roblox sky512 cubemap (?v=2 busts edge/browser cache for rotated up/dn faces)
  const skyTex = gl.createTexture()!;
  let hasSky = false;
  let skyGen = 0;
  gl.bindTexture(gl.TEXTURE_CUBE_MAP, skyTex);
  gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
  gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
  gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_WRAP_R, gl.CLAMP_TO_EDGE);
  const SKY_FACE_TARGETS: Record<keyof StudioSkyboxFacesSpec, number> = {
    rt: gl.TEXTURE_CUBE_MAP_POSITIVE_X,
    lf: gl.TEXTURE_CUBE_MAP_NEGATIVE_X,
    up: gl.TEXTURE_CUBE_MAP_POSITIVE_Y,
    dn: gl.TEXTURE_CUBE_MAP_NEGATIVE_Y,
    bk: gl.TEXTURE_CUBE_MAP_POSITIVE_Z,
    ft: gl.TEXTURE_CUBE_MAP_NEGATIVE_Z,
  };
  const skyFaces: Array<{ key: keyof StudioSkyboxFacesSpec; target: number; file: string }> = [
    { key: 'rt', target: SKY_FACE_TARGETS.rt, file: '/studio-textures/sky512_rt.jpg?v=2' },
    { key: 'lf', target: SKY_FACE_TARGETS.lf, file: '/studio-textures/sky512_lf.jpg?v=2' },
    { key: 'up', target: SKY_FACE_TARGETS.up, file: '/studio-textures/sky512_up.jpg?v=2' },
    { key: 'dn', target: SKY_FACE_TARGETS.dn, file: '/studio-textures/sky512_dn.jpg?v=2' },
    { key: 'bk', target: SKY_FACE_TARGETS.bk, file: '/studio-textures/sky512_bk.jpg?v=2' },
    { key: 'ft', target: SKY_FACE_TARGETS.ft, file: '/studio-textures/sky512_ft.jpg?v=2' },
  ];
  const initSkyGen = skyGen;
  let loadedSkyFaces = 0;
  for (const f of skyFaces) {
    gl.texImage2D(f.target, 0, gl.RGBA, 1, 1, 0, gl.RGBA, gl.UNSIGNED_BYTE, new Uint8Array([140, 185, 230, 255]));
    const img = new Image();
    img.crossOrigin = 'anonymous';
    img.src = f.file;
    img.onload = () => {
      if (destroyed || initSkyGen !== skyGen) return;
      gl.bindTexture(gl.TEXTURE_CUBE_MAP, skyTex);
      gl.texImage2D(f.target, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, img);
      loadedSkyFaces++;
      if (loadedSkyFaces === 6) {
        hasSky = true;
        repaint?.();
      }
    };
  }

  const setSkyboxFaces = (faces: StudioSkyboxFacesSpec) => {
    const gen = ++skyGen;
    const keys: Array<keyof StudioSkyboxFacesSpec> = ['rt', 'lf', 'up', 'dn', 'bk', 'ft'];
    for (const key of keys) {
      const url = faces[key];
      if (!url) continue;
      const target = SKY_FACE_TARGETS[key];
      const img = new Image();
      img.crossOrigin = 'anonymous';
      img.onload = () => {
        if (destroyed || gen !== skyGen) return;
        gl.bindTexture(gl.TEXTURE_CUBE_MAP, skyTex);
        gl.texImage2D(target, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, img);
        gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
        gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
        gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
        gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
        gl.texParameteri(gl.TEXTURE_CUBE_MAP, gl.TEXTURE_WRAP_R, gl.CLAMP_TO_EDGE);
        hasSky = true;
        repaint?.();
      };
      img.onerror = () => {
        console.warn(`[StudioWebGLViewport] skybox face '${key}' failed to load: ${url}`);
      };
      img.src = url;
    }
  };

  const setPartMesh = (partId: number, spec: StudioPartMeshSpec | null) => {
    if (!spec) {
      partMeshes.delete(partId);
      repaint?.();
      return;
    }
    const scale: [number, number, number] = spec.scale ? [...spec.scale] : [1, 1, 1];
    const entry: PartMeshEntry = {
      meshUrl: spec.meshUrl,
      textureUrl: spec.textureUrl,
      scale,
      mesh: meshCache.get(spec.meshUrl) || null,
      tex: spec.textureUrl ? texCache.get(spec.textureUrl) || null : null,
    };
    partMeshes.set(partId, entry);
    if (entry.mesh) repaint?.();

    if (!entry.mesh && !meshInflight.has(spec.meshUrl)) {
      meshInflight.add(spec.meshUrl);
      fetch(spec.meshUrl)
        .then((res) => {
          if (!res.ok) throw new Error(`HTTP ${res.status}`);
          return res.arrayBuffer();
        })
        .then((buf) => {
          if (destroyed) return;
          const verts = parseRobloxMesh(buf);
          if (!verts || verts.length === 0) {
            console.warn(`[StudioWebGLViewport] unsupported or invalid .mesh: ${spec.meshUrl}`);
            return;
          }
          const uploaded = uploadMesh(gl, verts, 8);
          meshCache.set(spec.meshUrl, uploaded);
          for (const pm of partMeshes.values()) {
            if (pm.meshUrl === spec.meshUrl) pm.mesh = uploaded;
          }
          repaint?.();
        })
        .catch((err) => {
          console.warn(`[StudioWebGLViewport] failed to load mesh ${spec.meshUrl}:`, err);
        })
        .finally(() => {
          meshInflight.delete(spec.meshUrl);
        });
    }

    if (spec.textureUrl && !entry.tex && !texInflight.has(spec.textureUrl)) {
      const texUrl = spec.textureUrl;
      texInflight.add(texUrl);
      const img = new Image();
      img.crossOrigin = 'anonymous';
      img.onload = () => {
        texInflight.delete(texUrl);
        if (destroyed) return;
        const tex = gl.createTexture()!;
        gl.bindTexture(gl.TEXTURE_2D, tex);
        gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, img);
        gl.generateMipmap(gl.TEXTURE_2D);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.REPEAT);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.REPEAT);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR_MIPMAP_LINEAR);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
        if (anisoExt && maxAniso > 0) {
          gl.texParameterf(gl.TEXTURE_2D, anisoExt.TEXTURE_MAX_ANISOTROPY_EXT, Math.min(8, maxAniso));
        }
        texCache.set(texUrl, tex);
        for (const pm of partMeshes.values()) {
          if (pm.textureUrl === texUrl) pm.tex = tex;
        }
        repaint?.();
      };
      img.onerror = () => {
        texInflight.delete(texUrl);
        console.warn(`[StudioWebGLViewport] failed to load mesh texture: ${texUrl}`);
      };
      img.src = texUrl;
    }
  };
  let lastVP = mat4Identity();
  let lastInvVP = mat4Identity();
  let lastDrawCalls = 0;
  let hoveredGizmoIdx = -1;
  let suppressNextClick = false;

  const partRotations = new Map<number, [number, number, number]>();

  interface ActiveDrag {
    mode: 'move' | 'scale' | 'freeform' | 'rotate';
    tool: number;
    partId: number;
    axisIdx: number;
    axis: 0 | 1 | 2;
    dir: Vec3;
    origin: Vec3;
    startT: number;
    startPos: Vec3;
    startSize: Vec3;
    startRot: [number, number, number];
    startAngle: number;
    startClientX: number;
    startClientY: number;
    planeY: number;
    hitOffsetX: number;
    hitOffsetZ: number;
    dragged: boolean;
  }
  let activeDrag: ActiveDrag | null = null;

  const screenToRay = (clientX: number, clientY: number): { origin: Vec3; dir: Vec3 } => {
    const rect = canvas.getBoundingClientRect();
    const nx = ((clientX - rect.left) / Math.max(1, rect.width)) * 2 - 1;
    const ny = 1 - ((clientY - rect.top) / Math.max(1, rect.height)) * 2;
    const pNear = unproject(lastInvVP, nx, ny, -1);
    const pFar = unproject(lastInvVP, nx, ny, 1);
    return { origin: pNear, dir: norm3(sub3(pFar, pNear)) };
  };

  const rayAABB = (ro: Vec3, rd: Vec3, p: GlStudioPart, pad = 0): number | null => {
    const hx = p.sx * 0.5 + pad, hy = p.sy * 0.5 + pad, hz = p.sz * 0.5 + pad;
    const min = [p.x - hx, p.y - hy, p.z - hz];
    const max = [p.x + hx, p.y + hy, p.z + hz];
    const ori = [ro.x, ro.y, ro.z];
    const dir = [rd.x, rd.y, rd.z];
    let tmin = -Infinity, tmax = Infinity;
    for (let i = 0; i < 3; i++) {
      if (Math.abs(dir[i]) < 1e-6) {
        if (ori[i] < min[i] || ori[i] > max[i]) return null;
      } else {
        let t1 = (min[i] - ori[i]) / dir[i];
        let t2 = (max[i] - ori[i]) / dir[i];
        if (t1 > t2) { const tmp = t1; t1 = t2; t2 = tmp; }
        tmin = Math.max(tmin, t1);
        tmax = Math.min(tmax, t2);
        if (tmin > tmax) return null;
      }
    }
    return tmax >= 0 ? (tmin >= 0 ? tmin : tmax) : null;
  };

  const raySphere = (ro: Vec3, rd: Vec3, center: Vec3, rad: number): number | null => {
    const oc = sub3(ro, center);
    const b = dot3(oc, rd);
    const c = dot3(oc, oc) - rad * rad;
    const disc = b * b - c;
    if (disc < 0) return null;
    const t = -b - Math.sqrt(disc);
    return t >= 0 ? t : null;
  };

  const closestAxisT = (ro: Vec3, rd: Vec3, axisOrigin: Vec3, axisDir: Vec3): { tAxis: number; dist: number } => {
    const w0 = sub3(axisOrigin, ro);
    const a = dot3(axisDir, axisDir);
    const b = dot3(axisDir, rd);
    const c = dot3(rd, rd);
    const d = dot3(axisDir, w0);
    const e = dot3(rd, w0);
    const denom = a * c - b * b;
    let tAxis = 0, tRay = 0;
    if (Math.abs(denom) > 1e-6) {
      tAxis = (b * e - c * d) / denom;
      tRay = (a * e - b * d) / denom;
    }
    if (tRay < 0) tRay = 0;
    const pA = add3(axisOrigin, scale3(axisDir, tAxis));
    const pR = add3(ro, scale3(rd, tRay));
    return { tAxis, dist: Math.hypot(pA.x - pR.x, pA.y - pR.y, pA.z - pR.z) };
  };

  const getGizmoScale = (sp: GlStudioPart): number => {
    const dist = Math.max(2, Math.hypot(sp.x - cam.x, sp.y - cam.y, sp.z - cam.z));
    return Math.max(0.55, dist * 0.042);
  };

  const RING_DEFS: Array<{ r: Vec3; u: Vec3; n: Vec3; axis: 0 | 1 | 2; color: [number, number, number] }> = [
    { r: { x: 0, y: 1, z: 0 }, u: { x: 0, y: 0, z: 1 }, n: { x: 1, y: 0, z: 0 }, axis: 0, color: [1, 0, 0] },
    { r: { x: 1, y: 0, z: 0 }, u: { x: 0, y: 0, z: 1 }, n: { x: 0, y: 1, z: 0 }, axis: 1, color: [0, 1, 0] },
    { r: { x: 1, y: 0, z: 0 }, u: { x: 0, y: 1, z: 0 }, n: { x: 0, y: 0, z: 1 }, axis: 2, color: [0.15, 0.15, 1] },
  ];

  const rayRingAngle = (origin: Vec3, dir: Vec3, center: Vec3, rd: typeof RING_DEFS[number]): { dist: number; angle: number } | null => {
    const denom = dot3(dir, rd.n);
    if (Math.abs(denom) < 1e-4) return null;
    const t = dot3(sub3(center, origin), rd.n) / denom;
    if (t < 0) return null;
    const hit = add3(origin, scale3(dir, t));
    const v = sub3(hit, center);
    return { dist: Math.hypot(v.x, v.y, v.z), angle: Math.atan2(dot3(v, rd.u), dot3(v, rd.r)) };
  };

  const hitTestGizmo = (clientX: number, clientY: number): { idx: number; tAxis: number; angle: number; part: GlStudioPart; tool: number } | null => {
    if (!lastState || lastState.screen !== 1) return null;
    const tool = lastState.gizmoTool || 0;
    if (tool !== 1 && tool !== 2 && tool !== 3) return null;
    const sp = (lastState.parts || []).find((p) => p.id === lastState!.selectedId && !isBaseplatePart(p));
    if (!sp) return null;
    const { origin, dir } = screenToRay(clientX, clientY);
    const hScale = getGizmoScale(sp);
    const center: Vec3 = { x: sp.x, y: sp.y, z: sp.z };
    const half = [sp.sx * 0.5, sp.sy * 0.5, sp.sz * 0.5];

    if (tool === 3) {
      const ringRad = Math.max(half[0], half[1], half[2]) + 2.2 * hScale;
      const tol = 0.6 * hScale;
      let best: { idx: number; angle: number; score: number } | null = null;
      for (let i = 0; i < RING_DEFS.length; i++) {
        const res = rayRingAngle(origin, dir, center, RING_DEFS[i]);
        if (!res) continue;
        const err = Math.abs(res.dist - ringRad);
        if (err <= tol && (!best || err < best.score)) {
          best = { idx: i, angle: res.angle, score: err };
        }
      }
      return best ? { idx: best.idx, tAxis: 0, angle: best.angle, part: sp, tool } : null;
    }

    let best: { idx: number; tAxis: number; score: number } | null = null;
    for (let i = 0; i < AXIS_DEFS.length; i++) {
      const a = AXIS_DEFS[i];
      const ext = half[a.axis];
      if (tool === 1) {
        const startOff = ext + 0.6 * hScale;
        const endOff = startOff + 5.0 * hScale;
        const hit = closestAxisT(origin, dir, center, a.dir);
        const tol = 0.52 * hScale;
        if (hit.tAxis >= startOff - 0.25 * hScale && hit.tAxis <= endOff + 0.35 * hScale && hit.dist <= tol) {
          if (!best || hit.dist < best.score) best = { idx: i, tAxis: hit.tAxis, score: hit.dist };
        }
      } else {
        const ballOff = ext + 1.5 * hScale;
        const ballCenter = add3(center, scale3(a.dir, ballOff));
        const hitT = raySphere(origin, dir, ballCenter, 0.72 * hScale);
        if (hitT !== null) {
          const hit = closestAxisT(origin, dir, center, a.dir);
          if (!best || hitT < best.score) best = { idx: i, tAxis: hit.tAxis, score: hitT };
        }
      }
    }
    return best ? { idx: best.idx, tAxis: best.tAxis, angle: 0, part: sp, tool } : null;
  };

  let lastSelectedIds = new Set<number>();
  let marqueeDrag: { startX: number; startY: number; curX: number; curY: number; active: boolean } | null = null;
  let marqueeEl: HTMLDivElement | null = null;

  const ensureMarqueeEl = (): HTMLDivElement | null => {
    const parent = canvas.parentElement;
    if (!parent) return null;
    if (!marqueeEl) {
      marqueeEl = document.createElement('div');
      marqueeEl.className = 'st-marquee-box';
      parent.appendChild(marqueeEl);
    }
    return marqueeEl;
  };

  const removeMarqueeEl = () => {
    if (marqueeEl) {
      marqueeEl.remove();
      marqueeEl = null;
    }
  };

  const updateMarqueeEl = (x1: number, y1: number, x2: number, y2: number) => {
    const parent = canvas.parentElement;
    if (!parent) return;
    const el = ensureMarqueeEl();
    if (!el) return;
    const pr = parent.getBoundingClientRect();
    const left = Math.min(x1, x2) - pr.left;
    const top = Math.min(y1, y2) - pr.top;
    const width = Math.abs(x2 - x1);
    const height = Math.abs(y2 - y1);
    el.style.left = `${Math.round(left)}px`;
    el.style.top = `${Math.round(top)}px`;
    el.style.width = `${Math.round(width)}px`;
    el.style.height = `${Math.round(height)}px`;
  };

  const pickPartsInScreenRect = (x1: number, y1: number, x2: number, y2: number): number[] => {
    if (!lastState || !lastState.parts) return [];
    const rect = canvas.getBoundingClientRect();
    if (rect.width <= 0 || rect.height <= 0) return [];
    const minX = Math.min(x1, x2);
    const maxX = Math.max(x1, x2);
    const minY = Math.min(y1, y2);
    const maxY = Math.max(y1, y2);
    const hits: number[] = [];
    const m = lastVP;
    for (const p of lastState.parts) {
      if (!RENDERABLE_CLASSES.has(p.className) || isBaseplatePart(p)) continue;
      if (p.className === 'Terrain' || p.name === 'Terrain') continue;
      if ((p.transparency || 0) >= 0.99) continue;
      const cx = m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12];
      const cy = m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13];
      const cw = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
      if (cw <= 1e-4) continue;
      const ndcX = cx / cw;
      const ndcY = cy / cw;
      const sx = rect.left + (ndcX * 0.5 + 0.5) * rect.width;
      const sy = rect.top + (0.5 - ndcY * 0.5) * rect.height;
      if (sx >= minX && sx <= maxX && sy >= minY && sy <= maxY) {
        hits.push(p.id);
      }
    }
    return hits;
  };

  const onPointerDown = (ev: PointerEvent) => {
    if (ev.button !== 0) return;
    const hit = hitTestGizmo(ev.clientX, ev.clientY);
    if (hit) {
      ev.preventDefault();
      ev.stopPropagation();
      const curRot = partRotations.get(hit.part.id) || [0, 0, 0];
      const isRot = hit.tool === 3;
      const a = isRot ? RING_DEFS[hit.idx] : AXIS_DEFS[hit.idx];
      activeDrag = {
        mode: isRot ? 'rotate' : hit.tool === 2 ? 'scale' : 'move',
        tool: hit.tool,
        partId: hit.part.id,
        axisIdx: hit.idx,
        axis: a.axis,
        dir: isRot ? (a as typeof RING_DEFS[number]).n : (a as typeof AXIS_DEFS[number]).dir,
        origin: { x: hit.part.x, y: hit.part.y, z: hit.part.z },
        startT: hit.tAxis,
        startPos: { x: hit.part.x, y: hit.part.y, z: hit.part.z },
        startSize: { x: hit.part.sx, y: hit.part.sy, z: hit.part.sz },
        startRot: [curRot[0], curRot[1], curRot[2]],
        startAngle: hit.angle,
        startClientX: ev.clientX,
        startClientY: ev.clientY,
        planeY: hit.part.y,
        hitOffsetX: 0,
        hitOffsetZ: 0,
        dragged: true,
      };
      hoveredGizmoIdx = hit.idx;
      canvas.style.cursor = 'grabbing';
      try { canvas.setPointerCapture(ev.pointerId); } catch {}
      return;
    }

    // Freeform drag: grab any non-Baseplate part directly and drag across its horizontal plane
    if (!lastState || lastState.screen !== 1) return;
    const { origin, dir } = screenToRay(ev.clientX, ev.clientY);
    let bestPart: GlStudioPart | null = null;
    let bestT = Infinity;
    for (const p of lastState.parts || []) {
      if (!RENDERABLE_CLASSES.has(p.className) || isBaseplatePart(p)) continue;
      if ((p.transparency || 0) >= 0.99) continue;
      const t = rayAABB(origin, dir, p);
      if (t !== null && t < bestT) {
        bestT = t;
        bestPart = p;
      }
    }
    if (bestPart) {
      const planeT = Math.abs(dir.y) > 1e-4 ? (bestPart.y - origin.y) / dir.y : bestT;
      const hitX = origin.x + dir.x * planeT;
      const hitZ = origin.z + dir.z * planeT;
      activeDrag = {
        mode: 'freeform',
        tool: 0,
        partId: bestPart.id,
        axisIdx: -1,
        axis: 0,
        dir: { x: 1, y: 0, z: 0 },
        origin: { x: bestPart.x, y: bestPart.y, z: bestPart.z },
        startT: 0,
        startPos: { x: bestPart.x, y: bestPart.y, z: bestPart.z },
        startSize: { x: bestPart.sx, y: bestPart.sy, z: bestPart.sz },
        startRot: [0, 0, 0],
        startAngle: 0,
        startClientX: ev.clientX,
        startClientY: ev.clientY,
        planeY: bestPart.y,
        hitOffsetX: bestPart.x - hitX,
        hitOffsetZ: bestPart.z - hitZ,
        dragged: false,
      };
      try { canvas.setPointerCapture(ev.pointerId); } catch {}
    } else {
      marqueeDrag = {
        startX: ev.clientX,
        startY: ev.clientY,
        curX: ev.clientX,
        curY: ev.clientY,
        active: false,
      };
      try { canvas.setPointerCapture(ev.pointerId); } catch {}
    }
  };

  const onPointerMove = (ev: PointerEvent) => {
    if (marqueeDrag) {
      marqueeDrag.curX = ev.clientX;
      marqueeDrag.curY = ev.clientY;
      const dist = Math.hypot(marqueeDrag.curX - marqueeDrag.startX, marqueeDrag.curY - marqueeDrag.startY);
      if (!marqueeDrag.active && dist > 4) {
        marqueeDrag.active = true;
      }
      if (marqueeDrag.active) {
        ev.preventDefault();
        updateMarqueeEl(marqueeDrag.startX, marqueeDrag.startY, marqueeDrag.curX, marqueeDrag.curY);
      }
      return;
    }
    if (activeDrag) {
      if (activeDrag.mode === 'freeform') {
        const moveDist = Math.hypot(ev.clientX - activeDrag.startClientX, ev.clientY - activeDrag.startClientY);
        if (!activeDrag.dragged && moveDist <= 4) return;
        if (!activeDrag.dragged) {
          activeDrag.dragged = true;
          canvas.style.cursor = 'grabbing';
          if (lastState?.selectedId !== activeDrag.partId) {
            callbacks.onSelect(activeDrag.partId);
          }
        }
        ev.preventDefault();
        const { origin, dir } = screenToRay(ev.clientX, ev.clientY);
        if (Math.abs(dir.y) > 1e-4) {
          const t = (activeDrag.planeY - origin.y) / dir.y;
          if (t > 0 && t < 500) {
            const nx = snap(origin.x + dir.x * t + activeDrag.hitOffsetX, 0.25);
            const nz = snap(origin.z + dir.z * t + activeDrag.hitOffsetZ, 0.25);
            callbacks.onMovePart(activeDrag.partId, nx, activeDrag.startPos.y, nz);
          }
        }
        return;
      }
      ev.preventDefault();
      const { origin, dir } = screenToRay(ev.clientX, ev.clientY);
      if (activeDrag.mode === 'rotate') {
        const res = rayRingAngle(origin, dir, activeDrag.origin, RING_DEFS[activeDrag.axisIdx]);
        if (res) {
          const step = Math.PI / 12; // 15 deg snap
          const dAng = Math.round((res.angle - activeDrag.startAngle) / step) * step;
          const next: [number, number, number] = [...activeDrag.startRot];
          next[activeDrag.axis] += dAng;
          partRotations.set(activeDrag.partId, next);
        }
        return;
      }
      const hit = closestAxisT(origin, dir, activeDrag.origin, activeDrag.dir);
      const delta = snap(hit.tAxis - activeDrag.startT, 0.25);
      if (activeDrag.mode === 'move') {
        const nx = activeDrag.startPos.x + activeDrag.dir.x * delta;
        const ny = activeDrag.startPos.y + activeDrag.dir.y * delta;
        const nz = activeDrag.startPos.z + activeDrag.dir.z * delta;
        callbacks.onMovePart(activeDrag.partId, nx, ny, nz);
      } else if (activeDrag.mode === 'scale') {
        const sArr = [activeDrag.startSize.x, activeDrag.startSize.y, activeDrag.startSize.z];
        const pArr = [activeDrag.startPos.x, activeDrag.startPos.y, activeDrag.startPos.z];
        const newDim = Math.max(0.25, sArr[activeDrag.axis] + delta);
        const actual = newDim - sArr[activeDrag.axis];
        sArr[activeDrag.axis] = newDim;
        const dirVal = activeDrag.axis === 0 ? activeDrag.dir.x : activeDrag.axis === 1 ? activeDrag.dir.y : activeDrag.dir.z;
        pArr[activeDrag.axis] += dirVal * actual * 0.5;
        callbacks.onScalePart(activeDrag.partId, sArr[0], sArr[1], sArr[2], pArr[0], pArr[1], pArr[2]);
      }
      return;
    }
    const hit = hitTestGizmo(ev.clientX, ev.clientY);
    hoveredGizmoIdx = hit ? hit.idx : -1;
    canvas.style.cursor = hoveredGizmoIdx >= 0 ? 'pointer' : 'default';
  };

  const onPointerUp = (ev: PointerEvent) => {
    if (marqueeDrag) {
      const md = marqueeDrag;
      marqueeDrag = null;
      removeMarqueeEl();
      try { canvas.releasePointerCapture(ev.pointerId); } catch {}
      if (md.active) {
        suppressNextClick = true;
        const partIds = pickPartsInScreenRect(md.startX, md.startY, md.curX, md.curY);
        callbacks.onMarqueeSelect?.(partIds, Boolean(ev.ctrlKey || ev.shiftKey));
      }
      return;
    }
    if (!activeDrag) return;
    const wasDragged = activeDrag.dragged;
    activeDrag = null;
    if (wasDragged) suppressNextClick = true;
    canvas.style.cursor = hoveredGizmoIdx >= 0 ? 'pointer' : 'default';
    try { canvas.releasePointerCapture(ev.pointerId); } catch {}
  };

  const onClick = (ev: MouseEvent) => {
    if (suppressNextClick) {
      suppressNextClick = false;
      return;
    }
    if (!lastState || lastState.screen !== 1) return;
    const { origin, dir } = screenToRay(ev.clientX, ev.clientY);
    let bestId = 0;
    let bestT = Infinity;
    for (const p of lastState.parts || []) {
      if (!RENDERABLE_CLASSES.has(p.className) || isBaseplatePart(p)) continue;
      if ((p.transparency || 0) >= 0.99) continue;
      const t = rayAABB(origin, dir, p);
      if (t !== null && t < bestT) {
        bestT = t;
        bestId = p.id;
      }
    }
    // Clicking empty sky or Baseplate deselects cleanly (id = 0)
    callbacks.onSelect(bestId, { ctrlKey: ev.ctrlKey, shiftKey: ev.shiftKey });
  };

  canvas.addEventListener('pointerdown', onPointerDown);
  window.addEventListener('pointermove', onPointerMove);
  window.addEventListener('pointerup', onPointerUp);
  canvas.addEventListener('click', onClick);

  const syncSize = () => {
    const rect = canvas.parentElement?.getBoundingClientRect() || canvas.getBoundingClientRect();
    const dpr = Math.min(2, window.devicePixelRatio || 1);
    const w = Math.max(1, Math.round(rect.width * dpr));
    const h = Math.max(1, Math.round(rect.height * dpr));
    if (canvas.width !== w || canvas.height !== h) {
      canvas.width = w;
      canvas.height = h;
    }
    return { w, h };
  };

  const render = (st: GlStudioState, selectedIds?: Set<number>) => {
    lastState = st;
    if (selectedIds) {
      lastSelectedIds = new Set(selectedIds);
    } else if (st.selectedId > 0) {
      lastSelectedIds = new Set([st.selectedId]);
    } else {
      lastSelectedIds = new Set();
    }
    if (st.screen !== 1) return;
    const { w, h } = syncSize();
    gl.viewport(0, 0, w, h);

    const basis = getBasis();
    const eye: Vec3 = { x: cam.x, y: cam.y, z: cam.z };
    const target = add3(eye, basis.forward);
    const view = mat4LookAt(eye, target, basis.up);
    const proj = mat4Perspective(1.2217, w / Math.max(1, h), 0.25, 1000);
    lastVP = mat4Multiply(proj, view);
    lastInvVP = mat4Invert(lastVP) || mat4Identity();

    let draws = 0;
    gl.clearColor(0.5, 0.7, 0.92, 1);
    gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);

    // 1. Skybox pass (real Roblox sky512 cubemap)
    gl.disable(gl.DEPTH_TEST);
    gl.depthMask(false);
    gl.useProgram(skyProg);
    gl.uniformMatrix4fv(uSky.invVP, false, lastInvVP);
    gl.uniform3f(uSky.camPos, eye.x, eye.y, eye.z);
    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_CUBE_MAP, skyTex);
    gl.uniform1i(uSky.sky, 0);
    gl.uniform1i(uSky.hasSky, hasSky ? 1 : 0);
    gl.uniform1i(uSky.dark, st.theme === 'dark' ? 1 : 0);
    gl.bindVertexArray(skyVao);
    gl.drawArrays(gl.TRIANGLES, 0, 3);
    draws++;

    // 2. Parts pass
    gl.depthMask(true);
    gl.enable(gl.DEPTH_TEST);
    gl.enable(gl.CULL_FACE);
    gl.cullFace(gl.BACK);
    gl.enable(gl.BLEND);
    gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA);

    gl.useProgram(partProg);
    gl.uniformMatrix4fv(uPart.vp, false, lastVP);
    gl.uniform3f(uPart.camPos, eye.x, eye.y, eye.z);
    gl.uniform1i(uPart.unlit, 0);
    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_2D, studTex);
    gl.uniform1i(uPart.studTex, 0);
    gl.activeTexture(gl.TEXTURE1);
    gl.bindTexture(gl.TEXTURE_2D, decalTex);
    gl.uniform1i(uPart.decalTex, 1);
    gl.uniform1i(uPart.meshTex, 2);
    gl.uniform1i(uPart.useTex, 0);

    const parts = st.parts || [];
    let selectedPart: GlStudioPart | null = null;
    const renderList = parts.filter((p) => RENDERABLE_CLASSES.has(p.className) && (p.transparency || 0) < 0.99);
    // Opaque first, then transparent back-to-front
    renderList.sort((a, b) => {
      const ta = (a.transparency || 0) > 0.01 ? 1 : 0;
      const tb = (b.transparency || 0) > 0.01 ? 1 : 0;
      if (ta !== tb) return ta - tb;
      if (ta === 1) {
        return (
          Math.hypot(b.x - eye.x, b.y - eye.y, b.z - eye.z) -
          Math.hypot(a.x - eye.x, a.y - eye.y, a.z - eye.z)
        );
      }
      return 0;
    });

    for (const p of renderList) {
      if (p.id === st.selectedId && !isBaseplatePart(p)) selectedPart = p;
      const custom = partMeshes.get(p.id);
      const isSpawn = p.className === 'SpawnLocation';
      const wantStuds = !custom?.mesh && !isSpawn && (p.className === 'Part' || p.className === 'Seat' || p.className === 'VehicleSeat');
      const alpha = clamp(1 - (p.transparency || 0), 0, 1);
      gl.depthMask(alpha > 0.98);
      const rot = partRotations.get(p.id) || [0, 0, 0];
      if (custom?.mesh) {
        const sc = custom.scale;
        const model = mat4FromTRSEuler(p.x, p.y, p.z, rot[0], rot[1], rot[2], sc[0], sc[1], sc[2]);
        gl.uniformMatrix4fv(uPart.model, false, model);
        gl.uniform3f(uPart.color, p.r / 255, p.g / 255, p.b / 255);
        gl.uniform1f(uPart.alpha, alpha);
        gl.uniform1i(uPart.topStuds, 0);
        gl.uniform1i(uPart.topDecal, 0);
        if (custom.tex) {
          gl.activeTexture(gl.TEXTURE2);
          gl.bindTexture(gl.TEXTURE_2D, custom.tex);
          gl.uniform1i(uPart.useTex, 1);
        } else {
          gl.uniform1i(uPart.useTex, 0);
        }
        gl.disable(gl.CULL_FACE);
        gl.bindVertexArray(custom.mesh.vao);
        gl.drawArrays(custom.mesh.mode, 0, custom.mesh.count);
        gl.enable(gl.CULL_FACE);
        draws++;
        continue;
      }
      const model = mat4FromTRSEuler(p.x, p.y, p.z, rot[0], rot[1], rot[2], p.sx, p.sy, p.sz);
      gl.uniformMatrix4fv(uPart.model, false, model);
      gl.uniform3f(uPart.color, p.r / 255, p.g / 255, p.b / 255);
      gl.uniform1f(uPart.alpha, alpha);
      gl.uniform1i(uPart.topStuds, wantStuds ? 1 : 0);
      gl.uniform1i(uPart.topDecal, isSpawn ? 1 : 0);
      gl.uniform1i(uPart.useTex, 0);
      let mesh = boxMesh;
      if (p.className === 'WedgePart') mesh = wedgeMesh;
      else if (p.className === 'Sphere' || p.className === 'Ball') mesh = sphereMesh;
      gl.bindVertexArray(mesh.vao);
      gl.drawArrays(mesh.mode, 0, mesh.count);
      draws++;
    }
    gl.depthMask(true);

    // 2b. Ground grid overlay (showGrid)
    if (renderOpts.showGrid) {
      ensureGrid(renderOpts.gridSize);
      if (gridVertexCount > 0) {
        gl.useProgram(lineProg);
        gl.uniformMatrix4fv(uLine.vp, false, lastVP);
        gl.uniformMatrix4fv(uLine.model, false, mat4Identity());
        gl.uniform4f(uLine.color, st.theme === 'dark' ? 0.85 : 0.25, st.theme === 'dark' ? 0.88 : 0.28, st.theme === 'dark' ? 0.92 : 0.32, st.theme === 'dark' ? 0.18 : 0.22);
        gl.depthMask(false);
        gl.bindVertexArray(gridVao);
        gl.drawArrays(gl.LINES, 0, gridVertexCount);
        gl.depthMask(true);
        draws++;
      }
    }

    // 2c. Wireframe edge overlay (wireframe)
    if (renderOpts.wireframe) {
      gl.useProgram(lineProg);
      gl.uniformMatrix4fv(uLine.vp, false, lastVP);
      gl.uniform4f(uLine.color, 0.86, 0.94, 1.0, 0.92);
      gl.bindVertexArray(wireBoxMesh.vao);
      for (const p of renderList) {
        const rot = partRotations.get(p.id) || [0, 0, 0];
        const wm = mat4FromTRSEuler(p.x, p.y, p.z, rot[0], rot[1], rot[2], p.sx + 0.02, p.sy + 0.02, p.sz + 0.02);
        gl.uniformMatrix4fv(uLine.model, false, wm);
        gl.drawArrays(wireBoxMesh.mode, 0, wireBoxMesh.count);
        draws++;
      }
    }

    // 2d. Bounding box AABB overlay (boundingBoxes)
    if (renderOpts.boundingBoxes) {
      gl.useProgram(lineProg);
      gl.uniformMatrix4fv(uLine.vp, false, lastVP);
      gl.uniform4f(uLine.color, 0.0, 0.898, 1.0, 0.95);
      gl.bindVertexArray(wireBoxMesh.vao);
      for (const p of renderList) {
        if (isBaseplatePart(p)) continue;
        const rot = partRotations.get(p.id) || [0, 0, 0];
        let ax = p.sx;
        let ay = p.sy;
        let az = p.sz;
        if (rot[0] !== 0 || rot[1] !== 0 || rot[2] !== 0) {
          const rm = mat4FromTRSEuler(0, 0, 0, rot[0], rot[1], rot[2], p.sx, p.sy, p.sz);
          ax = Math.abs(rm[0]) + Math.abs(rm[4]) + Math.abs(rm[8]);
          ay = Math.abs(rm[1]) + Math.abs(rm[5]) + Math.abs(rm[9]);
          az = Math.abs(rm[2]) + Math.abs(rm[6]) + Math.abs(rm[10]);
        }
        const bm = mat4FromTRS(p.x, p.y, p.z, ax + 0.04, ay + 0.04, az + 0.04);
        gl.uniformMatrix4fv(uLine.model, false, bm);
        gl.drawArrays(wireBoxMesh.mode, 0, wireBoxMesh.count);
        draws++;
      }
    }

    // 2e. Weld / sibling-container link lines (showWelds)
    if (renderOpts.showWelds) {
      const workspaceIds = new Set<number>();
      for (const p of parts) {
        if (p.className === 'Workspace' || p.className === 'DataModel') {
          workspaceIds.add(p.id);
        }
      }
      const groups = new Map<number, GlStudioPart[]>();
      for (const p of renderList) {
        if (isBaseplatePart(p)) continue;
        const pid = p.parentId;
        if (!pid || pid <= 0 || workspaceIds.has(pid)) continue;
        let grp = groups.get(pid);
        if (!grp) {
          grp = [];
          groups.set(pid, grp);
        }
        grp.push(p);
      }
      const weldVerts: number[] = [];
      for (const grp of groups.values()) {
        if (grp.length < 2) continue;
        const root = grp[0];
        for (let i = 1; i < grp.length; i++) {
          const sib = grp[i];
          weldVerts.push(root.x, root.y, root.z, sib.x, sib.y, sib.z);
        }
      }
      if (weldVerts.length > 0) {
        const wData = new Float32Array(weldVerts);
        gl.bindBuffer(gl.ARRAY_BUFFER, weldVbo);
        gl.bufferData(gl.ARRAY_BUFFER, wData, gl.DYNAMIC_DRAW);
        gl.disable(gl.DEPTH_TEST);
        gl.useProgram(lineProg);
        gl.uniformMatrix4fv(uLine.vp, false, lastVP);
        gl.uniformMatrix4fv(uLine.model, false, mat4Identity());
        gl.uniform4f(uLine.color, 0.133, 0.773, 0.369, 0.95);
        gl.bindVertexArray(weldVao);
        gl.drawArrays(gl.LINES, 0, wData.length / 3);
        gl.enable(gl.DEPTH_TEST);
        draws++;
      }
    }

    // 3. SelectionBox + 3D DraggerFramework gizmo overlay pass
    const selPartsForOutline: GlStudioPart[] = [];
    for (const p of renderList) {
      if (isBaseplatePart(p)) continue;
      if (p.id === st.selectedId || lastSelectedIds.has(p.id)) {
        selPartsForOutline.push(p);
      }
    }
    const selStyle = renderOpts.selectionStyle || 'outline';
    if (selPartsForOutline.length > 0) {
      if (selStyle === 'box' || selStyle === 'both') {
        gl.useProgram(partProg);
        gl.uniformMatrix4fv(uPart.vp, false, lastVP);
        gl.uniform1i(uPart.topStuds, 0);
        gl.uniform1i(uPart.topDecal, 0);
        gl.uniform1i(uPart.useTex, 0);
        gl.uniform1i(uPart.unlit, 1);
        gl.uniform3f(uPart.color, 0.0, 0.635, 1.0);
        gl.uniform1f(uPart.alpha, 0.22);
        gl.depthMask(false);
        gl.bindVertexArray(boxMesh.vao);
        for (const sp of selPartsForOutline) {
          const spRot = partRotations.get(sp.id) || [0, 0, 0];
          const boxM = mat4FromTRSEuler(sp.x, sp.y, sp.z, spRot[0], spRot[1], spRot[2], sp.sx + 0.08, sp.sy + 0.08, sp.sz + 0.08);
          gl.uniformMatrix4fv(uPart.model, false, boxM);
          gl.drawArrays(boxMesh.mode, 0, boxMesh.count);
          draws++;
        }
        gl.depthMask(true);
      }
      if (selStyle === 'outline' || selStyle === 'both') {
        gl.useProgram(lineProg);
        gl.uniformMatrix4fv(uLine.vp, false, lastVP);
        gl.uniform4f(uLine.color, 0.0, 0.635, 1.0, 1.0);
        gl.bindVertexArray(wireBoxMesh.vao);
        for (const sp of selPartsForOutline) {
          const spRot = partRotations.get(sp.id) || [0, 0, 0];
          const selM = mat4FromTRSEuler(sp.x, sp.y, sp.z, spRot[0], spRot[1], spRot[2], sp.sx + 0.06, sp.sy + 0.06, sp.sz + 0.06);
          gl.uniformMatrix4fv(uLine.model, false, selM);
          gl.drawArrays(wireBoxMesh.mode, 0, wireBoxMesh.count);
          draws++;
        }
      }
    }
    if (selectedPart) {
      const sp = selectedPart;

      const tool = st.gizmoTool || 0;
      if (tool >= 1 && tool <= 3) {
        gl.clear(gl.DEPTH_BUFFER_BIT);
        gl.useProgram(partProg);
        gl.uniformMatrix4fv(uPart.vp, false, lastVP);
        gl.uniform1i(uPart.topStuds, 0);
        gl.uniform1i(uPart.topDecal, 0);
        gl.uniform1i(uPart.useTex, 0);
        gl.uniform1i(uPart.unlit, 1);

        const hScale = getGizmoScale(sp);
        const half = [sp.sx * 0.5, sp.sy * 0.5, sp.sz * 0.5];
        const center: Vec3 = { x: sp.x, y: sp.y, z: sp.z };

        if (tool === 1) {
          // MoveHandleView.luau exact proportions
          const offset = 0.6 * hScale;
          const shaftLen = 4.0 * hScale;
          const shaftRad = 0.1 * hScale;
          const coneH = 1.0 * hScale;
          const coneRad = 0.3 * hScale;
          for (let i = 0; i < AXIS_DEFS.length; i++) {
            const a = AXIS_DEFS[i];
            const active = i === hoveredGizmoIdx || (activeDrag?.tool === 1 && activeDrag.axisIdx === i);
            const boost = active ? 1.28 : 1.0;
            const col = active ? a.color : a.dim;
            const up = a.axis === 1 ? { x: 0, y: 0, z: 1 } : { x: 0, y: 1, z: 0 };
            const right = norm3(cross3(a.dir, up));
            const fixedUp = cross3(right, a.dir);

            const shaftStart = add3(center, scale3(a.dir, half[a.axis] + offset));
            gl.uniformMatrix4fv(uPart.model, false, mat4FromBasis(shaftStart, right, fixedUp, a.dir, shaftRad * boost, shaftLen));
            gl.uniform3f(uPart.color, col[0], col[1], col[2]);
            gl.uniform1f(uPart.alpha, active ? 1.0 : 0.94);
            gl.bindVertexArray(cylMesh.vao);
            gl.drawArrays(cylMesh.mode, 0, cylMesh.count);
            draws++;

            const coneStart = add3(shaftStart, scale3(a.dir, shaftLen));
            gl.uniformMatrix4fv(uPart.model, false, mat4FromBasis(coneStart, right, fixedUp, a.dir, coneRad * boost, coneH));
            gl.bindVertexArray(coneMesh.vao);
            gl.drawArrays(coneMesh.mode, 0, coneMesh.count);
            draws++;
          }
        } else if (tool === 2) {
          // ScaleHandleView.luau floating spheres (NO stems)
          for (let i = 0; i < AXIS_DEFS.length; i++) {
            const a = AXIS_DEFS[i];
            const active = i === hoveredGizmoIdx || (activeDrag?.tool === 2 && activeDrag.axisIdx === i);
            const boost = active ? 1.22 : 1.0;
            const col = active ? a.color : a.dim;
            const ballPos = add3(center, scale3(a.dir, half[a.axis] + 1.5 * hScale));
            const dia = 1.0 * hScale * boost;
            gl.uniformMatrix4fv(uPart.model, false, mat4FromTRS(ballPos.x, ballPos.y, ballPos.z, dia, dia, dia));
            gl.uniform3f(uPart.color, col[0], col[1], col[2]);
            gl.uniform1f(uPart.alpha, active ? 1.0 : 0.88);
            gl.bindVertexArray(sphereMesh.vao);
            gl.drawArrays(sphereMesh.mode, 0, sphereMesh.count);
            draws++;
          }
        } else if (tool === 3) {
          // RotateHandleView.luau 3 true 3D interactive torus rings
          const ringRad = Math.max(half[0], half[1], half[2]) + 2.2 * hScale;
          gl.bindVertexArray(torusMesh.vao);
          for (let i = 0; i < RING_DEFS.length; i++) {
            const rd = RING_DEFS[i];
            const active = i === hoveredGizmoIdx || (activeDrag?.mode === 'rotate' && activeDrag.axisIdx === i);
            gl.uniformMatrix4fv(uPart.model, false, mat4FromBasis(center, rd.r, rd.u, rd.n, ringRad, ringRad));
            gl.uniform3f(uPart.color, rd.color[0], rd.color[1], rd.color[2]);
            gl.uniform1f(uPart.alpha, active ? 1.0 : 0.82);
            gl.drawArrays(torusMesh.mode, 0, torusMesh.count);
            draws++;
          }
        }
      }
    }

    lastDrawCalls = draws;
  };
  repaint = () => {
    if (lastState) render(lastState, lastSelectedIds);
  };

  return {
    render,
    pickPartsInScreenRect,
    orbit: (dyaw: number, dpitch: number) => {
      // studio-native-input passes dyaw = -dx * 0.008; subtracting turns view right when dragging right
      cam.yaw -= dyaw;
      cam.pitch = clamp(cam.pitch - dpitch, -1.52, 1.52);
    },
    move: (fwd: number, right: number, up: number) => {
      const b = getBasis();
      cam.x += b.forward.x * fwd + b.right.x * right;
      cam.y += b.forward.y * fwd + b.right.y * right + up;
      cam.z += b.forward.z * fwd + b.right.z * right;
    },
    zoom: (delta: number) => {
      const b = getBasis();
      const step = -delta * 0.8;
      cam.x += b.forward.x * step;
      cam.y += b.forward.y * step;
      cam.z += b.forward.z * step;
    },
    focusPart: (p: GlStudioPart | null) => {
      if (!p) {
        Object.assign(cam, DEFAULT_CAM);
        return;
      }
      const dist = Math.max(10, Math.hypot(p.sx, p.sy, p.sz) * 1.45);
      const b = getBasis();
      cam.x = p.x - b.forward.x * dist;
      cam.y = p.y - b.forward.y * dist;
      cam.z = p.z - b.forward.z * dist;
    },
    resetCamera: () => {
      Object.assign(cam, DEFAULT_CAM);
    },
    raycastGround: (clientX: number, clientY: number) => {
      const { origin, dir } = screenToRay(clientX, clientY);
      if (Math.abs(dir.y) > 1e-4) {
        const t = -origin.y / dir.y;
        if (t > 0 && t < 500) {
          return { x: origin.x + dir.x * t, y: 0.5, z: origin.z + dir.z * t };
        }
      }
      return { x: 0, y: 0.5, z: 0 };
    },
    getCameraState: () => ({ ...cam }),
    getStats: () => ({ backend: 'webgl2', drawCalls: lastDrawCalls, partCount: lastState?.parts?.length ?? 0 }),
    setPartMesh,
    setSkyboxFaces,
    setRenderOptions: (partial: Partial<ViewportRenderOptions>) => {
      Object.assign(renderOpts, partial);
      repaint?.();
    },
    getRenderOptions: () => ({ ...renderOpts }),
    captureScreenshot: () => {
      if (lastState) render(lastState);
      try {
        return canvas.toDataURL('image/png');
      } catch {
        return null;
      }
    },
    destroy: () => {
      destroyed = true;
      removeMarqueeEl();
      canvas.removeEventListener('pointerdown', onPointerDown);
      window.removeEventListener('pointermove', onPointerMove);
      window.removeEventListener('pointerup', onPointerUp);
      canvas.removeEventListener('click', onClick);
      gl.deleteBuffer(gridVbo);
      gl.deleteVertexArray(gridVao);
      gl.deleteBuffer(weldVbo);
      gl.deleteVertexArray(weldVao);
    },
  };
}
