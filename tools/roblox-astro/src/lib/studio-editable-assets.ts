/**
 * Modern Studio EditableMesh and EditableImage runtime API.
 * Mirrors the Roblox Full-API-Dump surface for AssetService:CreateEditableMesh()
 * and AssetService:CreateEditableImage() with packed WebGL2 buffer generation
 * and dirty-tracked incremental upload support.
 */

export type Vec2 = [number, number];
export type Vec3 = [number, number, number];
export type RgbaTuple = [number, number, number, number];

export type Vec2Input = Vec2 | { x: number; y: number };
export type Vec3Input = Vec3 | { x: number; y: number; z: number };
export type RgbaInput =
  | RgbaTuple
  | [number, number, number]
  | { r: number; g: number; b: number; a?: number };

/** Matches Enum.ImageCombineType from Full-API-Dump.json. */
export const ImageCombineType = {
  BlendSourceOver: 1,
  Overwrite: 2,
  Add: 3,
  Multiply: 4,
  AlphaBlend: 5,
  NormalMapBlend: 6,
  Subtract: 7,
  Darken: 8,
  Lighten: 9,
  Screen: 10,
  Overlay: 11,
  SoftLight: 12,
  HardLight: 13,
  Difference: 14,
} as const;

export type ImageCombineTypeValue =
  | (typeof ImageCombineType)[keyof typeof ImageCombineType]
  | keyof typeof ImageCombineType;

/** Matches Enum.ImageAlphaType from Full-API-Dump.json. */
export const ImageAlphaType = {
  Default: 1,
  LockCanvasAlpha: 2,
  LockCanvasColor: 3,
} as const;

export type ImageAlphaTypeValue =
  (typeof ImageAlphaType)[keyof typeof ImageAlphaType];

export interface EditableMeshBounds {
  min: Vec3;
  max: Vec3;
  center: Vec3;
  size: Vec3;
}

export interface EditableMeshGlBuffers {
  positions: Float32Array;
  normals: Float32Array;
  uvs: Float32Array;
  colors: Float32Array;
  indices: Uint32Array;
  vertexCount: number;
  triangleCount: number;
}

export interface EditableMeshOptions {
  fixedSize?: boolean;
  label?: string;
}

export interface EditableImageOptions {
  size?: Vec2Input;
  width?: number;
  height?: number;
  fillRgba?: RgbaInput;
  label?: string;
}

export interface EditableMeshTriangle {
  id: number;
  vertices: [number, number, number];
  normals: [number, number, number];
  uvs: [number, number, number];
  colors: [number, number, number];
}

export interface EditableAssetRegistryStats {
  meshCount: number;
  imageCount: number;
  dirtyMeshCount: number;
  dirtyImageCount: number;
}

function toVec2(v: Vec2Input): Vec2 {
  if (Array.isArray(v)) {
    return [v[0], v[1]];
  }
  return [v.x, v.y];
}

function toVec3(v: Vec3Input): Vec3 {
  if (Array.isArray(v)) {
    return [v[0], v[1], v[2]];
  }
  return [v.x, v.y, v.z];
}

function normalizeVec3(v: Vec3): Vec3 {
  const len = Math.hypot(v[0], v[1], v[2]);
  if (len <= 1e-8) {
    return [0, 1, 0];
  }
  const inv = 1 / len;
  return [v[0] * inv, v[1] * inv, v[2] * inv];
}

function clampByte(v: number): number {
  if (!Number.isFinite(v)) return 0;
  if (v <= 0) return 0;
  if (v >= 255) return 255;
  return Math.round(v);
}

function clampUnit(v: number): number {
  if (!Number.isFinite(v)) return 0;
  if (v <= 0) return 0;
  if (v >= 1) return 1;
  return v;
}

/**
 * Convert an RGBA input into 0..255 integer channels.
 * If all provided channels are in [0, 1] and the input is an object (Color3 style)
 * without explicit 0..255 values, callers passing floats <= 1 still work when
 * they explicitly pass normalized values to EditableMesh.addColor.
 * For EditableImage, channels are treated as 0..255 bytes directly.
 */
function toRgbaBytes(input: RgbaInput | undefined, defaultAlpha = 255): RgbaTuple {
  if (!input) {
    return [0, 0, 0, 0];
  }
  if (Array.isArray(input)) {
    return [
      clampByte(input[0]),
      clampByte(input[1]),
      clampByte(input[2]),
      input.length >= 4 && input[3] !== undefined ? clampByte(input[3]) : defaultAlpha,
    ];
  }
  return [
    clampByte(input.r),
    clampByte(input.g),
    clampByte(input.b),
    input.a !== undefined ? clampByte(input.a) : defaultAlpha,
  ];
}

function resolveCombineType(mode: ImageCombineTypeValue | undefined): number {
  if (mode === undefined) return ImageCombineType.BlendSourceOver;
  if (typeof mode === "number") return mode;
  return ImageCombineType[mode] ?? ImageCombineType.BlendSourceOver;
}

function blendChannel(mode: number, dst: number, src: number): number {
  switch (mode) {
    case ImageCombineType.Add:
      return Math.min(1, dst + src);
    case ImageCombineType.Subtract:
      return Math.max(0, dst - src);
    case ImageCombineType.Multiply:
      return dst * src;
    case ImageCombineType.Darken:
      return Math.min(dst, src);
    case ImageCombineType.Lighten:
      return Math.max(dst, src);
    case ImageCombineType.Screen:
      return 1 - (1 - dst) * (1 - src);
    case ImageCombineType.Overlay:
      return dst < 0.5 ? 2 * dst * src : 1 - 2 * (1 - dst) * (1 - src);
    case ImageCombineType.HardLight:
      return src < 0.5 ? 2 * dst * src : 1 - 2 * (1 - dst) * (1 - src);
    case ImageCombineType.SoftLight:
      return (1 - 2 * src) * dst * dst + 2 * src * dst;
    case ImageCombineType.Difference:
      return Math.abs(dst - src);
    default:
      return src;
  }
}

function compositePixel(
  buf: Uint8ClampedArray,
  idx: number,
  sr: number,
  sg: number,
  sb: number,
  sa: number,
  mode: number,
  alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
): void {
  if (mode === ImageCombineType.Overwrite) {
    if (alphaType === ImageAlphaType.LockCanvasAlpha) {
      buf[idx] = sr;
      buf[idx + 1] = sg;
      buf[idx + 2] = sb;
    } else if (alphaType === ImageAlphaType.LockCanvasColor) {
      buf[idx + 3] = sa;
    } else {
      buf[idx] = sr;
      buf[idx + 1] = sg;
      buf[idx + 2] = sb;
      buf[idx + 3] = sa;
    }
    return;
  }

  const sAlpha = sa / 255;
  if (sAlpha <= 0 && mode !== ImageCombineType.AlphaBlend) {
    return;
  }

  const dr = buf[idx] / 255;
  const dg = buf[idx + 1] / 255;
  const db = buf[idx + 2] / 255;
  const dAlpha = buf[idx + 3] / 255;

  const br = blendChannel(mode, dr, sr / 255);
  const bg = blendChannel(mode, dg, sg / 255);
  const bb = blendChannel(mode, db, sb / 255);

  const outA = sAlpha + dAlpha * (1 - sAlpha);
  let outR = dr;
  let outG = dg;
  let outB = db;

  if (outA > 1e-6) {
    outR = (br * sAlpha + dr * dAlpha * (1 - sAlpha)) / outA;
    outG = (bg * sAlpha + dg * dAlpha * (1 - sAlpha)) / outA;
    outB = (bb * sAlpha + db * dAlpha * (1 - sAlpha)) / outA;
  }

  if (alphaType !== ImageAlphaType.LockCanvasColor) {
    buf[idx] = clampByte(outR * 255);
    buf[idx + 1] = clampByte(outG * 255);
    buf[idx + 2] = clampByte(outB * 255);
  }
  if (alphaType !== ImageAlphaType.LockCanvasAlpha) {
    buf[idx + 3] = clampByte(outA * 255);
  }
}

/**
 * EditableMesh runtime representation compatible with Roblox EditableMesh.
 */
export class EditableMesh {
  readonly id: number;
  readonly fixedSize: boolean;
  readonly label: string;
  private nextId = 1;
  private vertices = new Map<number, Vec3>();
  private normals = new Map<number, Vec3>();
  private uvs = new Map<number, Vec2>();
  private colors = new Map<number, RgbaTuple>();
  private faces = new Map<number, EditableMeshTriangle>();
  private dirtyFlag = true;
  private destroyed = false;
  private revision = 1;

  constructor(options: EditableMeshOptions = {}, id = 0) {
    this.id = id;
    this.fixedSize = Boolean(options.fixedSize);
    this.label = options.label ?? "EditableMesh";
  }

  private assertAlive(): void {
    if (this.destroyed) {
      throw new Error(`EditableMesh ${this.id} has been destroyed`);
    }
  }

  private markDirty(): void {
    this.dirtyFlag = true;
    this.revision += 1;
  }

  isDirty(): boolean {
    return this.dirtyFlag;
  }

  getVersion(): number {
    return this.revision;
  }

  markClean(): void {
    this.dirtyFlag = false;
  }

  isDestroyed(): boolean {
    return this.destroyed;
  }

  addVertex(pos: Vec3Input): number {
    this.assertAlive();
    const id = this.nextId++;
    this.vertices.set(id, toVec3(pos));
    this.markDirty();
    return id;
  }

  addNormal(n: Vec3Input = [0, 1, 0]): number {
    this.assertAlive();
    const id = this.nextId++;
    this.normals.set(id, normalizeVec3(toVec3(n)));
    this.markDirty();
    return id;
  }

  addUV(u: number, v: number): number {
    this.assertAlive();
    const id = this.nextId++;
    this.uvs.set(id, [u, v]);
    this.markDirty();
    return id;
  }

  addColor(r: number, g: number, b: number, a = 1): number {
    this.assertAlive();
    const id = this.nextId++;
    this.colors.set(id, [clampUnit(r), clampUnit(g), clampUnit(b), clampUnit(a)]);
    this.markDirty();
    return id;
  }

  addTriangle(v0: number, v1: number, v2: number): number {
    this.assertAlive();
    if (!this.vertices.has(v0) || !this.vertices.has(v1) || !this.vertices.has(v2)) {
      throw new Error(`addTriangle requires existing vertex IDs (${v0}, ${v1}, ${v2})`);
    }
    const id = this.nextId++;
    this.faces.set(id, {
      id,
      vertices: [v0, v1, v2],
      normals: [0, 0, 0],
      uvs: [0, 0, 0],
      colors: [0, 0, 0],
    });
    this.markDirty();
    return id;
  }

  setPosition(id: number, pos: Vec3Input): void {
    this.assertAlive();
    if (!this.vertices.has(id)) {
      throw new Error(`Unknown vertex ID: ${id}`);
    }
    this.vertices.set(id, toVec3(pos));
    this.markDirty();
  }

  getPosition(id: number): Vec3 {
    const pos = this.vertices.get(id);
    if (!pos) {
      throw new Error(`Unknown vertex ID: ${id}`);
    }
    return [pos[0], pos[1], pos[2]];
  }

  setNormal(id: number, n: Vec3Input): void {
    this.assertAlive();
    if (!this.normals.has(id)) {
      throw new Error(`Unknown normal ID: ${id}`);
    }
    this.normals.set(id, normalizeVec3(toVec3(n)));
    this.markDirty();
  }

  getNormal(id: number): Vec3 | null {
    const n = this.normals.get(id);
    return n ? [n[0], n[1], n[2]] : null;
  }

  setUV(id: number, u: number, v: number): void {
    this.assertAlive();
    if (!this.uvs.has(id)) {
      throw new Error(`Unknown UV ID: ${id}`);
    }
    this.uvs.set(id, [u, v]);
    this.markDirty();
  }

  getUV(id: number): Vec2 | null {
    const uv = this.uvs.get(id);
    return uv ? [uv[0], uv[1]] : null;
  }

  setColor(id: number, r: number, g: number, b: number, a = 1): void {
    this.assertAlive();
    if (!this.colors.has(id)) {
      throw new Error(`Unknown color ID: ${id}`);
    }
    this.colors.set(id, [clampUnit(r), clampUnit(g), clampUnit(b), clampUnit(a)]);
    this.markDirty();
  }

  getColor(id: number): RgbaTuple | null {
    const c = this.colors.get(id);
    return c ? [c[0], c[1], c[2], c[3]] : null;
  }

  setFaceNormals(faceId: number, normalIds: [number, number, number]): void {
    this.assertAlive();
    const face = this.faces.get(faceId);
    if (!face) {
      throw new Error(`Unknown face ID: ${faceId}`);
    }
    face.normals = [normalIds[0], normalIds[1], normalIds[2]];
    this.markDirty();
  }

  setFaceUVs(faceId: number, uvIds: [number, number, number]): void {
    this.assertAlive();
    const face = this.faces.get(faceId);
    if (!face) {
      throw new Error(`Unknown face ID: ${faceId}`);
    }
    face.uvs = [uvIds[0], uvIds[1], uvIds[2]];
    this.markDirty();
  }

  setFaceColors(faceId: number, colorIds: [number, number, number]): void {
    this.assertAlive();
    const face = this.faces.get(faceId);
    if (!face) {
      throw new Error(`Unknown face ID: ${faceId}`);
    }
    face.colors = [colorIds[0], colorIds[1], colorIds[2]];
    this.markDirty();
  }

  removeFace(id: number): boolean {
    this.assertAlive();
    const removed = this.faces.delete(id);
    if (removed) {
      this.markDirty();
    }
    return removed;
  }

  recomputeNormals(): void {
    this.assertAlive();
    const accum = new Map<number, Vec3>();
    for (const vid of this.vertices.keys()) {
      accum.set(vid, [0, 0, 0]);
    }

    for (const face of this.faces.values()) {
      const p0 = this.vertices.get(face.vertices[0]);
      const p1 = this.vertices.get(face.vertices[1]);
      const p2 = this.vertices.get(face.vertices[2]);
      if (!p0 || !p1 || !p2) continue;

      const e1x = p1[0] - p0[0];
      const e1y = p1[1] - p0[1];
      const e1z = p1[2] - p0[2];
      const e2x = p2[0] - p0[0];
      const e2y = p2[1] - p0[1];
      const e2z = p2[2] - p0[2];

      // Area-weighted face normal (magnitude = 2 * triangle area).
      const nx = e1y * e2z - e1z * e2y;
      const ny = e1z * e2x - e1x * e2z;
      const nz = e1x * e2y - e1y * e2x;

      for (let i = 0; i < 3; i += 1) {
        const a = accum.get(face.vertices[i]);
        if (a) {
          a[0] += nx;
          a[1] += ny;
          a[2] += nz;
        }
      }
    }

    const vertexNormalIds = new Map<number, number>();
    for (const [vid, sum] of accum.entries()) {
      const nid = this.nextId++;
      this.normals.set(nid, normalizeVec3(sum));
      vertexNormalIds.set(vid, nid);
    }

    for (const face of this.faces.values()) {
      face.normals = [
        vertexNormalIds.get(face.vertices[0]) ?? 0,
        vertexNormalIds.get(face.vertices[1]) ?? 0,
        vertexNormalIds.get(face.vertices[2]) ?? 0,
      ];
    }

    this.markDirty();
  }

  getVertices(): number[] {
    return Array.from(this.vertices.keys());
  }

  getTriangles(): number[] {
    return Array.from(this.faces.keys());
  }

  getFaces(): EditableMeshTriangle[] {
    return Array.from(this.faces.values()).map((f) => ({
      id: f.id,
      vertices: [f.vertices[0], f.vertices[1], f.vertices[2]],
      normals: [f.normals[0], f.normals[1], f.normals[2]],
      uvs: [f.uvs[0], f.uvs[1], f.uvs[2]],
      colors: [f.colors[0], f.colors[1], f.colors[2]],
    }));
  }

  getNormals(): number[] {
    return Array.from(this.normals.keys());
  }

  getUVs(): number[] {
    return Array.from(this.uvs.keys());
  }

  getColors(): number[] {
    return Array.from(this.colors.keys());
  }

  getBounds(): EditableMeshBounds {
    if (this.vertices.size === 0) {
      return {
        min: [0, 0, 0],
        max: [0, 0, 0],
        center: [0, 0, 0],
        size: [0, 0, 0],
      };
    }

    let minX = Infinity;
    let minY = Infinity;
    let minZ = Infinity;
    let maxX = -Infinity;
    let maxY = -Infinity;
    let maxZ = -Infinity;

    for (const p of this.vertices.values()) {
      if (p[0] < minX) minX = p[0];
      if (p[1] < minY) minY = p[1];
      if (p[2] < minZ) minZ = p[2];
      if (p[0] > maxX) maxX = p[0];
      if (p[1] > maxY) maxY = p[1];
      if (p[2] > maxZ) maxZ = p[2];
    }

    return {
      min: [minX, minY, minZ],
      max: [maxX, maxY, maxZ],
      center: [(minX + maxX) * 0.5, (minY + maxY) * 0.5, (minZ + maxZ) * 0.5],
      size: [maxX - minX, maxY - minY, maxZ - minZ],
    };
  }

  getSize(): Vec3 {
    return this.getBounds().size;
  }

  /**
   * Build packed WebGL2 VBO/IBO typed arrays.
   * Deduplicates identical (vertexId, normalId, uvId, colorId) corners so
   * smooth shading shares vertices while hard edges or UV seams split cleanly.
   */
  buildGlBuffers(): EditableMeshGlBuffers {
    const faceCount = this.faces.size;
    if (faceCount === 0) {
      return {
        positions: new Float32Array(0),
        normals: new Float32Array(0),
        uvs: new Float32Array(0),
        colors: new Float32Array(0),
        indices: new Uint32Array(0),
        vertexCount: 0,
        triangleCount: 0,
      };
    }

    const posList: number[] = [];
    const normList: number[] = [];
    const uvList: number[] = [];
    const colList: number[] = [];
    const indices = new Uint32Array(faceCount * 3);
    const cornerMap = new Map<string, number>();

    let writeIdx = 0;
    for (const face of this.faces.values()) {
      for (let i = 0; i < 3; i += 1) {
        const vid = face.vertices[i];
        const nid = face.normals[i];
        const uid = face.uvs[i];
        const cid = face.colors[i];
        const key = `${vid}:${nid}:${uid}:${cid}`;
        let packedIdx = cornerMap.get(key);

        if (packedIdx === undefined) {
          packedIdx = posList.length / 3;
          cornerMap.set(key, packedIdx);

          const p = this.vertices.get(vid) ?? [0, 0, 0];
          const n = nid !== 0 ? this.normals.get(nid) : undefined;
          const u = uid !== 0 ? this.uvs.get(uid) : undefined;
          const c = cid !== 0 ? this.colors.get(cid) : undefined;

          posList.push(p[0], p[1], p[2]);
          if (n) {
            normList.push(n[0], n[1], n[2]);
          } else {
            normList.push(0, 1, 0);
          }
          if (u) {
            uvList.push(u[0], u[1]);
          } else {
            uvList.push(0, 0);
          }
          if (c) {
            colList.push(c[0], c[1], c[2], c[3]);
          } else {
            colList.push(1, 1, 1, 1);
          }
        }

        indices[writeIdx++] = packedIdx;
      }
    }

    return {
      positions: new Float32Array(posList),
      normals: new Float32Array(normList),
      uvs: new Float32Array(uvList),
      colors: new Float32Array(colList),
      indices,
      vertexCount: posList.length / 3,
      triangleCount: faceCount,
    };
  }

  clear(): void {
    this.assertAlive();
    this.vertices.clear();
    this.normals.clear();
    this.uvs.clear();
    this.colors.clear();
    this.faces.clear();
    this.markDirty();
  }

  destroy(): void {
    if (this.destroyed) return;
    this.vertices.clear();
    this.normals.clear();
    this.uvs.clear();
    this.colors.clear();
    this.faces.clear();
    this.dirtyFlag = false;
    this.destroyed = true;
  }
}

const CRC32_TABLE = (() => {
  const table = new Uint32Array(256);
  for (let i = 0; i < 256; i += 1) {
    let c = i;
    for (let k = 0; k < 8; k += 1) {
      c = (c & 1) !== 0 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    }
    table[i] = c >>> 0;
  }
  return table;
})();

function crc32(bytes: Uint8Array): number {
  let c = 0xffffffff;
  for (let i = 0; i < bytes.length; i += 1) {
    c = CRC32_TABLE[(c ^ bytes[i]) & 0xff] ^ (c >>> 8);
  }
  return (c ^ 0xffffffff) >>> 0;
}

function adler32(bytes: Uint8Array): number {
  let s1 = 1;
  let s2 = 0;
  for (let i = 0; i < bytes.length; i += 1) {
    s1 = (s1 + bytes[i]) % 65521;
    s2 = (s2 + s1) % 65521;
  }
  return ((s2 << 16) | s1) >>> 0;
}

function writeU32BE(buf: Uint8Array, offset: number, val: number): void {
  buf[offset] = (val >>> 24) & 0xff;
  buf[offset + 1] = (val >>> 16) & 0xff;
  buf[offset + 2] = (val >>> 8) & 0xff;
  buf[offset + 3] = val & 0xff;
}

function pngChunk(type: string, data: Uint8Array): Uint8Array {
  const out = new Uint8Array(12 + data.length);
  writeU32BE(out, 0, data.length);
  for (let i = 0; i < 4; i += 1) {
    out[4 + i] = type.charCodeAt(i);
  }
  out.set(data, 8);
  const crc = crc32(out.subarray(4, 8 + data.length));
  writeU32BE(out, 8 + data.length, crc);
  return out;
}

function encodeUncompressedPng(width: number, height: number, pixels: Uint8ClampedArray): Uint8Array {
  const stride = width * 4;
  const raw = new Uint8Array((stride + 1) * height);
  for (let y = 0; y < height; y += 1) {
    const rowStart = y * (stride + 1);
    raw[rowStart] = 0; // filter type 0 (None)
    raw.set(pixels.subarray(y * stride, (y + 1) * stride), rowStart + 1);
  }

  // Wrap raw scanlines in a zlib stream using uncompressed DEFLATE stored blocks.
  const maxBlock = 65535;
  const blockCount = Math.max(1, Math.ceil(raw.length / maxBlock));
  const zlib = new Uint8Array(2 + raw.length + blockCount * 5 + 4);
  zlib[0] = 0x78;
  zlib[1] = 0x01;
  let pos = 2;
  let offset = 0;
  for (let b = 0; b < blockCount; b += 1) {
    const len = Math.min(maxBlock, raw.length - offset);
    const isFinal = b === blockCount - 1 ? 1 : 0;
    zlib[pos++] = isFinal;
    zlib[pos++] = len & 0xff;
    zlib[pos++] = (len >>> 8) & 0xff;
    const nlen = ~len & 0xffff;
    zlib[pos++] = nlen & 0xff;
    zlib[pos++] = (nlen >>> 8) & 0xff;
    zlib.set(raw.subarray(offset, offset + len), pos);
    pos += len;
    offset += len;
  }
  writeU32BE(zlib, pos, adler32(raw));

  const sig = new Uint8Array([137, 80, 78, 71, 13, 10, 26, 10]);
  const ihdrData = new Uint8Array(13);
  writeU32BE(ihdrData, 0, width);
  writeU32BE(ihdrData, 4, height);
  ihdrData[8] = 8; // bit depth
  ihdrData[9] = 6; // RGBA
  ihdrData[10] = 0; // compression
  ihdrData[11] = 0; // filter
  ihdrData[12] = 0; // interlace

  const ihdr = pngChunk("IHDR", ihdrData);
  const idat = pngChunk("IDAT", zlib);
  const iend = pngChunk("IEND", new Uint8Array(0));

  const total = sig.length + ihdr.length + idat.length + iend.length;
  const out = new Uint8Array(total);
  let p = 0;
  out.set(sig, p);
  p += sig.length;
  out.set(ihdr, p);
  p += ihdr.length;
  out.set(idat, p);
  p += idat.length;
  out.set(iend, p);
  return out;
}

function bytesToBase64(bytes: Uint8Array): string {
  const g = globalThis as { Buffer?: { from(b: Uint8Array): { toString(enc: string): string } } };
  if (g.Buffer) {
    return g.Buffer.from(bytes).toString("base64");
  }
  let binary = "";
  for (let i = 0; i < bytes.length; i += 1) {
    binary += String.fromCharCode(bytes[i]);
  }
  return btoa(binary);
}

/**
 * EditableImage runtime representation backed by an RGBA Uint8ClampedArray.
 */
export class EditableImage {
  readonly id: number;
  readonly label: string;
  private widthValue: number;
  private heightValue: number;
  private pixels: Uint8ClampedArray;
  private dirtyFlag = true;
  private destroyed = false;
  private revision = 1;

  constructor(width: number, height: number, fillRgba?: RgbaInput, id = 0, label = "EditableImage") {
    const w = Math.max(1, Math.floor(width));
    const h = Math.max(1, Math.floor(height));
    this.id = id;
    this.label = label;
    this.widthValue = w;
    this.heightValue = h;
    this.pixels = new Uint8ClampedArray(w * h * 4);

    if (fillRgba) {
      const [r, g, b, a] = toRgbaBytes(fillRgba, 255);
      for (let i = 0; i < this.pixels.length; i += 4) {
        this.pixels[i] = r;
        this.pixels[i + 1] = g;
        this.pixels[i + 2] = b;
        this.pixels[i + 3] = a;
      }
    }
  }

  get width(): number {
    return this.widthValue;
  }

  get height(): number {
    return this.heightValue;
  }

  get Size(): Vec2 {
    return [this.widthValue, this.heightValue];
  }

  private assertAlive(): void {
    if (this.destroyed) {
      throw new Error(`EditableImage ${this.id} has been destroyed`);
    }
  }

  private markDirty(): void {
    this.dirtyFlag = true;
    this.revision += 1;
  }

  isDirty(): boolean {
    return this.dirtyFlag;
  }

  getVersion(): number {
    return this.revision;
  }

  markClean(): void {
    this.dirtyFlag = false;
  }

  isDestroyed(): boolean {
    return this.destroyed;
  }

  getBuffer(): Uint8ClampedArray {
    return this.pixels;
  }

  readPixelsBuffer(x: number, y: number, w: number, h: number): Uint8ClampedArray {
    this.assertAlive();
    const rx = Math.floor(x);
    const ry = Math.floor(y);
    const rw = Math.max(0, Math.floor(w));
    const rh = Math.max(0, Math.floor(h));
    const out = new Uint8ClampedArray(rw * rh * 4);

    for (let row = 0; row < rh; row += 1) {
      const sy = ry + row;
      if (sy < 0 || sy >= this.heightValue) continue;
      for (let col = 0; col < rw; col += 1) {
        const sx = rx + col;
        if (sx < 0 || sx >= this.widthValue) continue;
        const srcIdx = (sy * this.widthValue + sx) * 4;
        const dstIdx = (row * rw + col) * 4;
        out[dstIdx] = this.pixels[srcIdx];
        out[dstIdx + 1] = this.pixels[srcIdx + 1];
        out[dstIdx + 2] = this.pixels[srcIdx + 2];
        out[dstIdx + 3] = this.pixels[srcIdx + 3];
      }
    }
    return out;
  }

  writePixelsBuffer(
    x: number,
    y: number,
    w: number,
    h: number,
    data: Uint8ClampedArray | Uint8Array | ArrayLike<number>,
  ): void {
    this.assertAlive();
    const wx = Math.floor(x);
    const wy = Math.floor(y);
    const ww = Math.max(0, Math.floor(w));
    const wh = Math.max(0, Math.floor(h));
    const expected = ww * wh * 4;
    if (data.length < expected) {
      throw new Error(`writePixelsBuffer expected at least ${expected} bytes, got ${data.length}`);
    }

    for (let row = 0; row < wh; row += 1) {
      const dy = wy + row;
      if (dy < 0 || dy >= this.heightValue) continue;
      for (let col = 0; col < ww; col += 1) {
        const dx = wx + col;
        if (dx < 0 || dx >= this.widthValue) continue;
        const srcIdx = (row * ww + col) * 4;
        const dstIdx = (dy * this.widthValue + dx) * 4;
        this.pixels[dstIdx] = data[srcIdx];
        this.pixels[dstIdx + 1] = data[srcIdx + 1];
        this.pixels[dstIdx + 2] = data[srcIdx + 2];
        this.pixels[dstIdx + 3] = data[srcIdx + 3];
      }
    }
    this.markDirty();
  }

  private plotPixel(
    x: number,
    y: number,
    rgba: RgbaTuple,
    mode = ImageCombineType.BlendSourceOver,
  ): void {
    const px = Math.floor(x);
    const py = Math.floor(y);
    if (px < 0 || px >= this.widthValue || py < 0 || py >= this.heightValue) return;
    const idx = (py * this.widthValue + px) * 4;
    compositePixel(this.pixels, idx, rgba[0], rgba[1], rgba[2], rgba[3], mode);
  }

  drawCircle(cx: number, cy: number, r: number, rgba: RgbaInput, filled = true): void {
    this.assertAlive();
    const col = toRgbaBytes(rgba, 255);
    const radius = Math.max(0, Math.floor(r));
    const icx = Math.floor(cx);
    const icy = Math.floor(cy);
    const r2 = radius * radius;

    if (filled) {
      const minY = Math.max(0, icy - radius);
      const maxY = Math.min(this.heightValue - 1, icy + radius);
      const minX = Math.max(0, icx - radius);
      const maxX = Math.min(this.widthValue - 1, icx + radius);
      for (let y = minY; y <= maxY; y += 1) {
        const dy = y - icy;
        for (let x = minX; x <= maxX; x += 1) {
          const dx = x - icx;
          if (dx * dx + dy * dy <= r2) {
            this.plotPixel(x, y, col);
          }
        }
      }
    } else {
      let x = radius;
      let y = 0;
      let err = 1 - x;
      while (x >= y) {
        this.plotPixel(icx + x, icy + y, col);
        this.plotPixel(icx + y, icy + x, col);
        this.plotPixel(icx - y, icy + x, col);
        this.plotPixel(icx - x, icy + y, col);
        this.plotPixel(icx - x, icy - y, col);
        this.plotPixel(icx - y, icy - x, col);
        this.plotPixel(icx + y, icy - x, col);
        this.plotPixel(icx + x, icy - y, col);
        y += 1;
        if (err < 0) {
          err += 2 * y + 1;
        } else {
          x -= 1;
          err += 2 * (y - x) + 1;
        }
      }
    }
    this.markDirty();
  }

  drawLine(
    x0: number,
    y0: number,
    x1: number,
    y1: number,
    rgba: RgbaInput,
    thickness = 1,
  ): void {
    this.assertAlive();
    const col = toRgbaBytes(rgba, 255);
    const t = Math.max(1, Math.floor(thickness));
    const brushR = (t - 1) * 0.5;

    let ix0 = Math.floor(x0);
    let iy0 = Math.floor(y0);
    const ix1 = Math.floor(x1);
    const iy1 = Math.floor(y1);
    const dx = Math.abs(ix1 - ix0);
    const dy = -Math.abs(iy1 - iy0);
    const sx = ix0 < ix1 ? 1 : -1;
    const sy = iy0 < iy1 ? 1 : -1;
    let err = dx + dy;

    while (true) {
      if (t <= 1) {
        this.plotPixel(ix0, iy0, col);
      } else {
        const span = Math.ceil(brushR);
        const br2 = brushR * brushR + 0.25;
        for (let oy = -span; oy <= span; oy += 1) {
          for (let ox = -span; ox <= span; ox += 1) {
            if (ox * ox + oy * oy <= br2) {
              this.plotPixel(ix0 + ox, iy0 + oy, col);
            }
          }
        }
      }

      if (ix0 === ix1 && iy0 === iy1) break;
      const e2 = 2 * err;
      if (e2 >= dy) {
        err += dy;
        ix0 += sx;
      }
      if (e2 <= dx) {
        err += dx;
        iy0 += sy;
      }
    }
    this.markDirty();
  }

  drawRectangle(
    x: number,
    y: number,
    w: number,
    h: number,
    rgba: RgbaInput,
    filled = true,
  ): void {
    this.assertAlive();
    const col = toRgbaBytes(rgba, 255);
    const rx = Math.floor(x);
    const ry = Math.floor(y);
    const rw = Math.floor(w);
    const rh = Math.floor(h);
    if (rw <= 0 || rh <= 0) return;

    const minX = Math.max(0, rx);
    const minY = Math.max(0, ry);
    const maxX = Math.min(this.widthValue - 1, rx + rw - 1);
    const maxY = Math.min(this.heightValue - 1, ry + rh - 1);

    if (filled) {
      for (let py = minY; py <= maxY; py += 1) {
        for (let px = minX; px <= maxX; px += 1) {
          this.plotPixel(px, py, col);
        }
      }
    } else {
      const top = ry;
      const bottom = ry + rh - 1;
      const left = rx;
      const right = rx + rw - 1;
      for (let px = minX; px <= maxX; px += 1) {
        this.plotPixel(px, top, col);
        if (bottom !== top) this.plotPixel(px, bottom, col);
      }
      for (let py = minY + 1; py <= maxY - 1; py += 1) {
        this.plotPixel(left, py, col);
        if (right !== left) this.plotPixel(right, py, col);
      }
    }
    this.markDirty();
  }

  drawImage(
    src: EditableImage,
    dx: number,
    dy: number,
    mode?: ImageCombineTypeValue,
    alphaType: ImageAlphaTypeValue = ImageAlphaType.Default,
  ): void {
    this.assertAlive();
    const combineMode = resolveCombineType(mode);
    const ix = Math.floor(dx);
    const iy = Math.floor(dy);
    const srcBuf = src.getBuffer();
    const sw = src.width;
    const sh = src.height;

    for (let row = 0; row < sh; row += 1) {
      const ty = iy + row;
      if (ty < 0 || ty >= this.heightValue) continue;
      for (let col = 0; col < sw; col += 1) {
        const tx = ix + col;
        if (tx < 0 || tx >= this.widthValue) continue;
        const sIdx = (row * sw + col) * 4;
        const dIdx = (ty * this.widthValue + tx) * 4;
        compositePixel(
          this.pixels,
          dIdx,
          srcBuf[sIdx],
          srcBuf[sIdx + 1],
          srcBuf[sIdx + 2],
          srcBuf[sIdx + 3],
          combineMode,
          alphaType,
        );
      }
    }
    this.markDirty();
  }

  resize(newW: number, newH: number): void {
    this.assertAlive();
    const w = Math.max(1, Math.floor(newW));
    const h = Math.max(1, Math.floor(newH));
    const next = new Uint8ClampedArray(w * h * 4);

    for (let y = 0; y < h; y += 1) {
      const sy = Math.min(this.heightValue - 1, (y * this.heightValue) / h);
      const y0 = Math.floor(sy);
      const y1 = Math.min(this.heightValue - 1, y0 + 1);
      const fy = sy - y0;
      for (let x = 0; x < w; x += 1) {
        const sx = Math.min(this.widthValue - 1, (x * this.widthValue) / w);
        const x0 = Math.floor(sx);
        const x1 = Math.min(this.widthValue - 1, x0 + 1);
        const fx = sx - x0;

        const i00 = (y0 * this.widthValue + x0) * 4;
        const i10 = (y0 * this.widthValue + x1) * 4;
        const i01 = (y1 * this.widthValue + x0) * 4;
        const i11 = (y1 * this.widthValue + x1) * 4;
        const di = (y * w + x) * 4;

        for (let c = 0; c < 4; c += 1) {
          const top = this.pixels[i00 + c] * (1 - fx) + this.pixels[i10 + c] * fx;
          const bot = this.pixels[i01 + c] * (1 - fx) + this.pixels[i11 + c] * fx;
          next[di + c] = clampByte(top * (1 - fy) + bot * fy);
        }
      }
    }

    this.widthValue = w;
    this.heightValue = h;
    this.pixels = next;
    this.markDirty();
  }

  crop(x: number, y: number, w: number, h: number): void {
    this.assertAlive();
    const cw = Math.max(1, Math.floor(w));
    const ch = Math.max(1, Math.floor(h));
    const next = this.readPixelsBuffer(x, y, cw, ch);
    this.widthValue = cw;
    this.heightValue = ch;
    this.pixels = next;
    this.markDirty();
  }

  rotate(deg: number): void {
    this.assertAlive();
    const normalized = ((deg % 360) + 360) % 360;
    if (normalized === 0) return;

    const sw = this.widthValue;
    const sh = this.heightValue;
    const rad = (normalized * Math.PI) / 180;
    const cos = Math.cos(rad);
    const sin = Math.sin(rad);

    const newW =
      normalized === 90 || normalized === 270
        ? sh
        : normalized === 180
          ? sw
          : Math.max(1, Math.round(Math.abs(sw * cos) + Math.abs(sh * sin)));
    const newH =
      normalized === 90 || normalized === 270
        ? sw
        : normalized === 180
          ? sh
          : Math.max(1, Math.round(Math.abs(sw * sin) + Math.abs(sh * cos)));

    const next = new Uint8ClampedArray(newW * newH * 4);
    const scx = (sw - 1) * 0.5;
    const scy = (sh - 1) * 0.5;
    const dcx = (newW - 1) * 0.5;
    const dcy = (newH - 1) * 0.5;

    for (let dy = 0; dy < newH; dy += 1) {
      const ry = dy - dcy;
      for (let dx = 0; dx < newW; dx += 1) {
        const rx = dx - dcx;
        const sx = Math.round(rx * cos + ry * sin + scx);
        const sy = Math.round(-rx * sin + ry * cos + scy);
        if (sx < 0 || sx >= sw || sy < 0 || sy >= sh) continue;
        const srcIdx = (sy * sw + sx) * 4;
        const dstIdx = (dy * newW + dx) * 4;
        next[dstIdx] = this.pixels[srcIdx];
        next[dstIdx + 1] = this.pixels[srcIdx + 1];
        next[dstIdx + 2] = this.pixels[srcIdx + 2];
        next[dstIdx + 3] = this.pixels[srcIdx + 3];
      }
    }

    this.widthValue = newW;
    this.heightValue = newH;
    this.pixels = next;
    this.markDirty();
  }

  toDataUrl(): string {
    this.assertAlive();
    const g = globalThis as {
      document?: {
        createElement(tag: string): {
          width: number;
          height: number;
          getContext(type: "2d"): {
            createImageData(w: number, h: number): { data: Uint8ClampedArray };
            putImageData(img: unknown, x: number, y: number): void;
          } | null;
          toDataURL(type?: string): string;
        };
      };
    };

    if (g.document && typeof g.document.createElement === "function") {
      const canvas = g.document.createElement("canvas");
      canvas.width = this.widthValue;
      canvas.height = this.heightValue;
      const ctx = canvas.getContext("2d");
      if (ctx) {
        const imgData = ctx.createImageData(this.widthValue, this.heightValue);
        imgData.data.set(this.pixels);
        ctx.putImageData(imgData, 0, 0);
        return canvas.toDataURL("image/png");
      }
    }

    const png = encodeUncompressedPng(this.widthValue, this.heightValue, this.pixels);
    return `data:image/png;base64,${bytesToBase64(png)}`;
  }

  destroy(): void {
    if (this.destroyed) return;
    this.pixels = new Uint8ClampedArray(0);
    this.widthValue = 0;
    this.heightValue = 0;
    this.dirtyFlag = false;
    this.destroyed = true;
  }
}

/**
 * Registry backing AssetService:CreateEditableMesh() and CreateEditableImage()
 * with dirty tracking for incremental WebGL2 buffer and texture uploads.
 */
export class EditableAssetRegistry {
  private nextId = 1;
  private meshes = new Map<number, EditableMesh>();
  private images = new Map<number, EditableImage>();

  createEditableMesh(options: EditableMeshOptions = {}): EditableMesh {
    const id = this.nextId++;
    const mesh = new EditableMesh(options, id);
    this.meshes.set(id, mesh);
    return mesh;
  }

  createEditableImage(options: EditableImageOptions = {}): EditableImage {
    const id = this.nextId++;
    let w = options.width ?? 256;
    let h = options.height ?? 256;
    if (options.size) {
      const sz = toVec2(options.size);
      w = sz[0];
      h = sz[1];
    }
    const image = new EditableImage(w, h, options.fillRgba, id, options.label ?? "EditableImage");
    this.images.set(id, image);
    return image;
  }

  getMesh(id: number): EditableMesh | undefined {
    return this.meshes.get(id);
  }

  getImage(id: number): EditableImage | undefined {
    return this.images.get(id);
  }

  get(id: number): EditableMesh | EditableImage | undefined {
    return this.meshes.get(id) ?? this.images.get(id);
  }

  listMeshes(): EditableMesh[] {
    return Array.from(this.meshes.values());
  }

  listImages(): EditableImage[] {
    return Array.from(this.images.values());
  }

  getDirtyMeshes(): EditableMesh[] {
    const out: EditableMesh[] = [];
    for (const mesh of this.meshes.values()) {
      if (!mesh.isDestroyed() && mesh.isDirty()) {
        out.push(mesh);
      }
    }
    return out;
  }

  getDirtyImages(): EditableImage[] {
    const out: EditableImage[] = [];
    for (const img of this.images.values()) {
      if (!img.isDestroyed() && img.isDirty()) {
        out.push(img);
      }
    }
    return out;
  }

  markMeshClean(id: number): boolean {
    const mesh = this.meshes.get(id);
    if (!mesh) return false;
    mesh.markClean();
    return true;
  }

  markImageClean(id: number): boolean {
    const img = this.images.get(id);
    if (!img) return false;
    img.markClean();
    return true;
  }

  flushDirty(handlers: {
    onMesh?: (mesh: EditableMesh, buffers: EditableMeshGlBuffers) => void;
    onImage?: (image: EditableImage, pixels: Uint8ClampedArray) => void;
  }): { meshesUploaded: number; imagesUploaded: number } {
    let meshesUploaded = 0;
    let imagesUploaded = 0;

    if (handlers.onMesh) {
      for (const mesh of this.getDirtyMeshes()) {
        handlers.onMesh(mesh, mesh.buildGlBuffers());
        mesh.markClean();
        meshesUploaded += 1;
      }
    }

    if (handlers.onImage) {
      for (const img of this.getDirtyImages()) {
        handlers.onImage(img, img.getBuffer());
        img.markClean();
        imagesUploaded += 1;
      }
    }

    return { meshesUploaded, imagesUploaded };
  }

  destroy(id: number): boolean {
    const mesh = this.meshes.get(id);
    if (mesh) {
      mesh.destroy();
      this.meshes.delete(id);
      return true;
    }
    const img = this.images.get(id);
    if (img) {
      img.destroy();
      this.images.delete(id);
      return true;
    }
    return false;
  }

  clear(): void {
    for (const mesh of this.meshes.values()) {
      mesh.destroy();
    }
    for (const img of this.images.values()) {
      img.destroy();
    }
    this.meshes.clear();
    this.images.clear();
  }

  getStats(): EditableAssetRegistryStats {
    return {
      meshCount: this.meshes.size,
      imageCount: this.images.size,
      dirtyMeshCount: this.getDirtyMeshes().length,
      dirtyImageCount: this.getDirtyImages().length,
    };
  }
}
