/**
 * Binary and ASCII parser + memoized loader for official Roblox `.mesh` assets
 * (version 1.00, 1.01, 2.00, 3.00, 3.01), face texture, starter hair accessories,
 * and Shirt/Pants template PNGs.
 *
 * Output vertex layout is interleaved: pos(3), norm(3), uv(2) => 8 floats/vert,
 * matching the WebGL1 buffer layout in `./avatar_3d.ts`.
 */

export type RobloxBodyMeshKey =
  | 'head'
  | 'torso'
  | 'leftArm'
  | 'rightArm'
  | 'leftLeg'
  | 'rightLeg';

export interface ParsedRobloxMesh {
  version: string;
  vertices: Float32Array;
  indices: Uint16Array;
  vertexCount: number;
  faceCount: number;
  min: [number, number, number];
  max: [number, number, number];
  size: [number, number, number];
}

export type RobloxMeshSet = Partial<Record<RobloxBodyMeshKey, ParsedRobloxMesh>>;

export interface StarterAccessorySpec {
  assetId: string;
  meshId: number;
  textureId: number;
  offset: [number, number, number];
  scale: [number, number, number];
}

export interface LoadedAccessory {
  spec: StarterAccessorySpec;
  mesh: ParsedRobloxMesh;
  texture: HTMLImageElement | null;
}

export interface ClothingTemplateImages {
  assetId: string;
  kind: 'shirt' | 'pants';
  upperTorso: HTMLCanvasElement;
  lowerTorso: HTMLCanvasElement;
  upperLimb: HTMLCanvasElement;
  lowerLimb: HTMLCanvasElement;
  foot: HTMLCanvasElement;
}

const MESH_URLS: Record<RobloxBodyMeshKey, string> = {
  head: '/rbx/cdn/content/avatar/heads/head.mesh',
  torso: '/rbx/cdn/content/avatar/meshes/torso.mesh',
  leftArm: '/rbx/cdn/content/avatar/meshes/leftarm.mesh',
  rightArm: '/rbx/cdn/content/avatar/meshes/rightarm.mesh',
  leftLeg: '/rbx/cdn/content/avatar/meshes/leftleg.mesh',
  rightLeg: '/rbx/cdn/content/avatar/meshes/rightleg.mesh',
};

const FACE_TEXTURE_URL = '/rbx/cdn/content/textures/face.png';

export const STARTER_ACCESSORY_SPECS: Record<string, StarterAccessorySpec> = {
  '62724852': {
    assetId: '62724852',
    meshId: 81642452,
    textureId: 6858317942,
    offset: [0, 0.24, 0.04],
    scale: [1.0, 1.0, 1.0],
  },
  '62234425': {
    assetId: '62724852',
    meshId: 81642452,
    textureId: 6858317942,
    offset: [0, 0.24, 0.04],
    scale: [1.0, 1.0, 1.0],
  },
  '63690008': {
    assetId: '63690008',
    meshId: 83293901,
    textureId: 6858317867,
    offset: [0, 0.30, -0.04],
    scale: [1.0, 1.04, 1.0],
  },
};

export const STARTER_CLOTHING_SPECS: Record<string, { kind: 'shirt' | 'pants'; templateId: number }> = {
  '144076436': { kind: 'shirt', templateId: 144076435 },
  '144076358': { kind: 'shirt', templateId: 144076357 },
  '144076512': { kind: 'pants', templateId: 144076511 },
  '144076511': { kind: 'pants', templateId: 144076511 },
  '144076760': { kind: 'pants', templateId: 144076759 },
};

/**
 * Parse a Roblox ASCII `.mesh` buffer (version 1.00 / 1.01).
 * `version 1.00` vertices are authored at 2x scale in Roblox's legacy format.
 */
function parseRobloxMeshV1(text: string, version: string, normalize: boolean): ParsedRobloxMesh | null {
  const nl = text.indexOf('\n');
  if (nl < 0) return null;
  const nl2 = text.indexOf('\n', nl + 1);
  if (nl2 < 0) return null;
  const numFaces = parseInt(text.slice(nl + 1, nl2).trim(), 10);
  if (!Number.isFinite(numFaces) || numFaces <= 0) return null;

  const numVerts = numFaces * 3;
  // Cap for WebGL1 UNSIGNED_SHORT index buffer
  if (numVerts > 65535) return null;

  const scaleFactor = version === '1.00' ? 0.5 : 1.0;
  const vertices = new Float32Array(numVerts * 8);
  const indices = new Uint16Array(numVerts);

  const tripletRe = /\[([^\]]+)\]/g;
  tripletRe.lastIndex = nl2 + 1;

  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;

  for (let i = 0; i < numVerts; i++) {
    const mp = tripletRe.exec(text);
    const mn = tripletRe.exec(text);
    const mt = tripletRe.exec(text);
    if (!mp || !mn || !mt) return null;

    const p = mp[1].split(',');
    const n = mn[1].split(',');
    const uv = mt[1].split(',');
    const px = parseFloat(p[0]) * scaleFactor;
    const py = parseFloat(p[1]) * scaleFactor;
    const pz = parseFloat(p[2]) * scaleFactor;
    const nx = parseFloat(n[0]);
    const ny = parseFloat(n[1]);
    const nz = parseFloat(n[2]);
    const u = parseFloat(uv[0]);
    const v = 1.0 - parseFloat(uv[1]);

    if (!Number.isFinite(px) || !Number.isFinite(py) || !Number.isFinite(pz)) return null;

    if (px < minX) minX = px;
    if (py < minY) minY = py;
    if (pz < minZ) minZ = pz;
    if (px > maxX) maxX = px;
    if (py > maxY) maxY = py;
    if (pz > maxZ) maxZ = pz;

    const nLen = Math.hypot(nx, ny, nz) || 1;
    const dst = i * 8;
    vertices[dst] = px;
    vertices[dst + 1] = py;
    vertices[dst + 2] = pz;
    vertices[dst + 3] = nx / nLen;
    vertices[dst + 4] = ny / nLen;
    vertices[dst + 5] = nz / nLen;
    vertices[dst + 6] = Number.isFinite(u) ? u : 0;
    vertices[dst + 7] = Number.isFinite(v) ? v : 0;
    indices[i] = i;
  }

  const sizeX = maxX - minX || 1;
  const sizeY = maxY - minY || 1;
  const sizeZ = maxZ - minZ || 1;

  if (normalize) {
    const cx = (minX + maxX) * 0.5;
    const cy = (minY + maxY) * 0.5;
    const cz = (minZ + maxZ) * 0.5;
    for (let i = 0; i < numVerts; i++) {
      const dst = i * 8;
      vertices[dst] = (vertices[dst] - cx) / sizeX;
      vertices[dst + 1] = (vertices[dst + 1] - cy) / sizeY;
      vertices[dst + 2] = (vertices[dst + 2] - cz) / sizeZ;
    }
  }

  return {
    version,
    vertices,
    indices,
    vertexCount: numVerts,
    faceCount: numFaces,
    min: [minX, minY, minZ],
    max: [maxX, maxY, maxZ],
    size: [sizeX, sizeY, sizeZ],
  };
}

/**
 * Parse a Roblox `.mesh` buffer (version 1.00, 1.01, 2.00, 3.00, 3.01).
 * Positions are normalized into [-0.5, 0.5] when `normalize = true` (body parts).
 */
export function parseRobloxMesh(buffer: ArrayBuffer, normalize = true): ParsedRobloxMesh | null {
  if (!(buffer instanceof ArrayBuffer) || buffer.byteLength < 25) return null;

  const bytes = new Uint8Array(buffer);
  let lineEnd = -1;
  const maxHeaderScan = Math.min(bytes.length, 32);
  for (let i = 0; i < maxHeaderScan; i++) {
    if (bytes[i] === 0x0a) {
      lineEnd = i;
      break;
    }
  }
  if (lineEnd < 0) return null;

  let versionLine = '';
  for (let i = 0; i < lineEnd; i++) {
    if (bytes[i] !== 0x0d) versionLine += String.fromCharCode(bytes[i]);
  }

  if (/^version\s+(1\.00|1\.01)$/.test(versionLine)) {
    const version = versionLine.replace(/^version\s+/, '');
    const text = new TextDecoder('ascii').decode(bytes);
    return parseRobloxMeshV1(text, version, normalize);
  }

  if (!/^version\s+(2\.00|3\.00|3\.01)$/.test(versionLine)) {
    return null;
  }
  const version = versionLine.replace(/^version\s+/, '');
  const isV3 = version.startsWith('3.');

  const dv = new DataView(buffer);
  let offset = lineEnd + 1;
  if (offset + 12 > buffer.byteLength) return null;

  const headerSize = dv.getUint16(offset, true);
  if (headerSize < 12 || offset + headerSize > buffer.byteLength) return null;

  const vertexSize = dv.getUint8(offset + 2);
  const faceSize = dv.getUint8(offset + 3);
  if (vertexSize < 32 || faceSize < 12) return null;

  let numVerts = 0;
  let numFaces = 0;
  let numLodOffsets = 0;
  let lodOffsetSize = 0;

  if (isV3) {
    if (headerSize < 16) return null;
    lodOffsetSize = dv.getUint16(offset + 4, true);
    numLodOffsets = dv.getUint16(offset + 6, true);
    numVerts = dv.getUint32(offset + 8, true);
    numFaces = dv.getUint32(offset + 12, true);
  } else {
    numVerts = dv.getUint32(offset + 4, true);
    numFaces = dv.getUint32(offset + 8, true);
  }

  offset += headerSize;

  if (numVerts === 0 || numFaces === 0) return null;
  // WebGL1 UNSIGNED_SHORT index buffer cap.
  if (numVerts > 65535) return null;

  const vertsByteLen = numVerts * vertexSize;
  const facesByteLen = numFaces * faceSize;
  if (offset + vertsByteLen + facesByteLen > buffer.byteLength) return null;

  const vertices = new Float32Array(numVerts * 8);
  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;

  for (let i = 0; i < numVerts; i++) {
    const base = offset + i * vertexSize;
    const px = dv.getFloat32(base, true);
    const py = dv.getFloat32(base + 4, true);
    const pz = dv.getFloat32(base + 8, true);
    const nx = dv.getFloat32(base + 12, true);
    const ny = dv.getFloat32(base + 16, true);
    const nz = dv.getFloat32(base + 20, true);
    const u = dv.getFloat32(base + 24, true);
    const v = dv.getFloat32(base + 28, true);

    if (!Number.isFinite(px) || !Number.isFinite(py) || !Number.isFinite(pz)) {
      return null;
    }

    if (px < minX) minX = px;
    if (py < minY) minY = py;
    if (pz < minZ) minZ = pz;
    if (px > maxX) maxX = px;
    if (py > maxY) maxY = py;
    if (pz > maxZ) maxZ = pz;

    const nLen = Math.hypot(nx, ny, nz) || 1;
    const dst = i * 8;
    vertices[dst] = px;
    vertices[dst + 1] = py;
    vertices[dst + 2] = pz;
    vertices[dst + 3] = nx / nLen;
    vertices[dst + 4] = ny / nLen;
    vertices[dst + 5] = nz / nLen;
    vertices[dst + 6] = Number.isFinite(u) ? u : 0;
    vertices[dst + 7] = Number.isFinite(v) ? v : 0;
  }

  const sizeX = maxX - minX || 1;
  const sizeY = maxY - minY || 1;
  const sizeZ = maxZ - minZ || 1;

  if (normalize) {
    const cx = (minX + maxX) * 0.5;
    const cy = (minY + maxY) * 0.5;
    const cz = (minZ + maxZ) * 0.5;
    for (let i = 0; i < numVerts; i++) {
      const dst = i * 8;
      vertices[dst] = (vertices[dst] - cx) / sizeX;
      vertices[dst + 1] = (vertices[dst + 1] - cy) / sizeY;
      vertices[dst + 2] = (vertices[dst + 2] - cz) / sizeZ;
    }
  }

  const facesStart = offset + vertsByteLen;
  let activeFaceCount = numFaces;

  if (isV3 && numLodOffsets >= 2 && lodOffsetSize >= 4) {
    const lodTableStart = facesStart + facesByteLen;
    if (lodTableStart + numLodOffsets * lodOffsetSize <= buffer.byteLength) {
      const lod0Start = dv.getUint32(lodTableStart, true);
      const lod0End = dv.getUint32(lodTableStart + lodOffsetSize, true);
      if (lod0Start === 0 && lod0End > 0 && lod0End <= numFaces) {
        activeFaceCount = lod0End;
      }
    }
  }

  const indices = new Uint16Array(activeFaceCount * 3);
  for (let i = 0; i < activeFaceCount; i++) {
    const base = facesStart + i * faceSize;
    const a = dv.getUint32(base, true);
    const b = dv.getUint32(base + 4, true);
    const c = dv.getUint32(base + 8, true);
    if (a >= numVerts || b >= numVerts || c >= numVerts) return null;
    const dst = i * 3;
    indices[dst] = a;
    indices[dst + 1] = b;
    indices[dst + 2] = c;
  }

  return {
    version,
    vertices,
    indices,
    vertexCount: numVerts,
    faceCount: activeFaceCount,
    min: [minX, minY, minZ],
    max: [maxX, maxY, maxZ],
    size: [sizeX, sizeY, sizeZ],
  };
}

/* ---- Memoized In-Memory Asset Cache ---- */

const meshCache: RobloxMeshSet = {};
const meshPromises: Partial<Record<RobloxBodyMeshKey, Promise<ParsedRobloxMesh | null>>> = {};
let allMeshesPromise: Promise<RobloxMeshSet> | null = null;

let cachedFaceImage: HTMLImageElement | null = null;
let faceImagePromise: Promise<HTMLImageElement | null> | null = null;

const accessoryCache = new Map<string, LoadedAccessory>();
const accessoryPromises = new Map<string, Promise<LoadedAccessory | null>>();

const clothingCache = new Map<string, ClothingTemplateImages>();
const clothingPromises = new Map<string, Promise<ClothingTemplateImages | null>>();

export function getCachedRobloxMeshes(): RobloxMeshSet {
  return meshCache;
}

export function getCachedFaceImage(): HTMLImageElement | null {
  return cachedFaceImage;
}

export function getCachedAccessory(assetId: string): LoadedAccessory | null {
  return accessoryCache.get(assetId) ?? null;
}

export function getCachedClothingTemplate(assetId: string): ClothingTemplateImages | null {
  return clothingCache.get(assetId) ?? null;
}

function loadImageUrl(url: string): Promise<HTMLImageElement | null> {
  if (typeof Image === 'undefined') return Promise.resolve(null);
  return new Promise<HTMLImageElement | null>((resolve) => {
    const img = new Image();
    img.crossOrigin = 'anonymous';
    img.decoding = 'async';
    img.onload = () => resolve(img);
    img.onerror = () => resolve(null);
    img.src = url;
  });
}

function cropTemplateRegion(
  img: HTMLImageElement,
  sx: number,
  sy: number,
  sw: number,
  sh: number,
): HTMLCanvasElement {
  const c = document.createElement('canvas');
  c.width = sw;
  c.height = sh;
  const ctx = c.getContext('2d');
  if (ctx) {
    ctx.drawImage(img, sx, sy, sw, sh, 0, 0, sw, sh);
  }
  return c;
}

export function loadRobloxMesh(key: RobloxBodyMeshKey): Promise<ParsedRobloxMesh | null> {
  if (meshCache[key]) return Promise.resolve(meshCache[key]!);
  if (meshPromises[key]) return meshPromises[key]!;
  if (typeof fetch !== 'function') return Promise.resolve(null);

  const p = fetch(MESH_URLS[key], { credentials: 'same-origin' })
    .then((res) => (res.ok ? res.arrayBuffer() : null))
    .then((buf) => {
      if (!buf) return null;
      const parsed = parseRobloxMesh(buf, true);
      if (parsed) meshCache[key] = parsed;
      return parsed;
    })
    .catch(() => null);

  meshPromises[key] = p;
  return p;
}

export function loadAllRobloxBodyMeshes(): Promise<RobloxMeshSet> {
  if (allMeshesPromise) return allMeshesPromise;
  const keys = Object.keys(MESH_URLS) as RobloxBodyMeshKey[];
  allMeshesPromise = Promise.all(keys.map((k) => loadRobloxMesh(k))).then(() => ({
    ...meshCache,
  }));
  return allMeshesPromise;
}

export function loadRobloxFaceTexture(): Promise<HTMLImageElement | null> {
  if (cachedFaceImage) return Promise.resolve(cachedFaceImage);
  if (faceImagePromise) return faceImagePromise;

  faceImagePromise = loadImageUrl(FACE_TEXTURE_URL).then((img) => {
    if (img) cachedFaceImage = img;
    else faceImagePromise = null;
    return img;
  });
  return faceImagePromise;
}

export function loadStarterAccessory(assetId: string): Promise<LoadedAccessory | null> {
  const cached = accessoryCache.get(assetId);
  if (cached) return Promise.resolve(cached);
  const inflight = accessoryPromises.get(assetId);
  if (inflight) return inflight;

  const spec = STARTER_ACCESSORY_SPECS[assetId];
  if (!spec || typeof fetch !== 'function') return Promise.resolve(null);

  const p = Promise.all([
    fetch(`/asset/?id=${spec.meshId}`, { credentials: 'same-origin' })
      .then((r) => (r.ok ? r.arrayBuffer() : null))
      .then((buf) => (buf ? parseRobloxMesh(buf, false) : null))
      .catch(() => null),
    loadImageUrl(`/asset/?id=${spec.textureId}`),
  ]).then(([mesh, texture]) => {
    if (!mesh) return null;
    const loaded: LoadedAccessory = { spec, mesh, texture };
    accessoryCache.set(assetId, loaded);
    return loaded;
  });

  accessoryPromises.set(assetId, p);
  return p;
}

export function loadClothingTemplate(assetId: string): Promise<ClothingTemplateImages | null> {
  const cached = clothingCache.get(assetId);
  if (cached) return Promise.resolve(cached);
  const inflight = clothingPromises.get(assetId);
  if (inflight) return inflight;

  const spec = STARTER_CLOTHING_SPECS[assetId];
  if (!spec || typeof document === 'undefined') return Promise.resolve(null);

  const p = loadImageUrl(`/asset/?id=${spec.templateId}`).then((img) => {
    if (!img || img.naturalWidth < 300 || img.naturalHeight < 300) return null;
    // Standard Roblox 585x559 Shirt/Pants template front UV regions split for R15 parts
    const upperTorso = cropTemplateRegion(img, 231, 74, 128, 102);
    const lowerTorso = cropTemplateRegion(img, 231, 176, 128, 26);
    const upperLimb = cropTemplateRegion(img, 217, 355, 64, 58);
    const lowerLimb = cropTemplateRegion(img, 217, 413, 64, 52);
    const foot = cropTemplateRegion(img, 217, 465, 64, 18);
    const result: ClothingTemplateImages = {
      assetId,
      kind: spec.kind,
      upperTorso,
      lowerTorso,
      upperLimb,
      lowerLimb,
      foot,
    };
    clothingCache.set(assetId, result);
    return result;
  });

  clothingPromises.set(assetId, p);
  return p;
}
