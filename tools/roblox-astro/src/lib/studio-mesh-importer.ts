export interface ImportedMeshData {
  name: string;
  vertices: Float32Array;
  normals: Float32Array;
  vertexCount: number;
  triangleCount: number;
  bounds: { sx: number; sy: number; sz: number };
}

function finalizeMesh(
  name: string,
  vertices: Float32Array,
  normals: Float32Array,
): ImportedMeshData {
  const vertexCount = Math.floor(vertices.length / 3);
  const triangleCount = Math.floor(vertexCount / 3);
  if (vertexCount === 0) {
    return {
      name,
      vertices,
      normals,
      vertexCount: 0,
      triangleCount: 0,
      bounds: { sx: 0, sy: 0, sz: 0 },
    };
  }

  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;

  for (let i = 0; i < vertices.length; i += 3) {
    const x = vertices[i];
    const y = vertices[i + 1];
    const z = vertices[i + 2];
    if (x < minX) minX = x;
    if (y < minY) minY = y;
    if (z < minZ) minZ = z;
    if (x > maxX) maxX = x;
    if (y > maxY) maxY = y;
    if (z > maxZ) maxZ = z;
  }

  const cx = (minX + maxX) * 0.5;
  const cy = (minY + maxY) * 0.5;
  const cz = (minZ + maxZ) * 0.5;

  for (let i = 0; i < vertices.length; i += 3) {
    vertices[i] -= cx;
    vertices[i + 1] -= cy;
    vertices[i + 2] -= cz;
  }

  return {
    name,
    vertices,
    normals,
    vertexCount,
    triangleCount,
    bounds: {
      sx: Math.max(0, maxX - minX),
      sy: Math.max(0, maxY - minY),
      sz: Math.max(0, maxZ - minZ),
    },
  };
}

function writeFlatNormal(
  outNormals: Float32Array,
  baseOffset: number,
  ax: number,
  ay: number,
  az: number,
  bx: number,
  by: number,
  bz: number,
  cx: number,
  cy: number,
  cz: number,
): void {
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
  if (len > 1e-8) {
    nx /= len;
    ny /= len;
    nz /= len;
  } else {
    nx = 0;
    ny = 1;
    nz = 0;
  }
  for (let k = 0; k < 3; k++) {
    outNormals[baseOffset + k * 3] = nx;
    outNormals[baseOffset + k * 3 + 1] = ny;
    outNormals[baseOffset + k * 3 + 2] = nz;
  }
}

function resolveObjIndex(raw: string | undefined, length: number): number {
  if (!raw) return -1;
  const idx = parseInt(raw, 10);
  if (Number.isNaN(idx) || idx === 0) return -1;
  return idx > 0 ? idx - 1 : length + idx;
}

export function parseObjMesh(text: string, name = 'ImportedMesh'): ImportedMeshData {
  const positions: number[] = [];
  const rawNormals: number[] = [];
  const outVerts: number[] = [];
  const outNorms: number[] = [];

  const lines = text.split(/\r?\n/);
  for (let i = 0; i < lines.length; i++) {
    const trimmed = lines[i].trim();
    if (!trimmed || trimmed.charCodeAt(0) === 35) continue;
    const parts = trimmed.split(/\s+/);
    const tag = parts[0];

    if (tag === 'v' && parts.length >= 4) {
      positions.push(
        parseFloat(parts[1]) || 0,
        parseFloat(parts[2]) || 0,
        parseFloat(parts[3]) || 0,
      );
    } else if (tag === 'vn' && parts.length >= 4) {
      rawNormals.push(
        parseFloat(parts[1]) || 0,
        parseFloat(parts[2]) || 0,
        parseFloat(parts[3]) || 0,
      );
    } else if (tag === 'f' && parts.length >= 4) {
      const posCount = positions.length / 3;
      const normCount = rawNormals.length / 3;
      const faceVerts: number[] = [];
      const faceNorms: number[] = [];

      for (let j = 1; j < parts.length; j++) {
        const segs = parts[j].split('/');
        const vi = resolveObjIndex(segs[0], posCount);
        const ni = segs.length >= 3 ? resolveObjIndex(segs[2], normCount) : -1;
        if (vi >= 0 && vi < posCount) {
          faceVerts.push(vi);
          faceNorms.push(ni >= 0 && ni < normCount ? ni : -1);
        }
      }

      if (faceVerts.length < 3) continue;

      for (let j = 1; j < faceVerts.length - 1; j++) {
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
            if (len > 1e-8) {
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
          if (len > 1e-8) {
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

  return finalizeMesh(name, new Float32Array(outVerts), new Float32Array(outNorms));
}

interface GltfBufferView {
  buffer?: number;
  byteOffset?: number;
  byteLength: number;
  byteStride?: number;
}

interface GltfAccessor {
  bufferView?: number;
  byteOffset?: number;
  componentType: number;
  count: number;
  type: string;
}

interface GltfPrimitive {
  attributes?: Record<string, number>;
  indices?: number;
  mode?: number;
}

interface GltfMesh {
  name?: string;
  primitives?: GltfPrimitive[];
}

interface GltfJson {
  accessors?: GltfAccessor[];
  bufferViews?: GltfBufferView[];
  meshes?: GltfMesh[];
}

const GLB_MAGIC = 0x46546c67;
const GLB_CHUNK_JSON = 0x4e4f534a;
const GLB_CHUNK_BIN = 0x004e4942;

function readAccessorVec3(
  json: GltfJson,
  binView: DataView,
  binOffsetBase: number,
  accessorIndex: number,
): Float32Array {
  const accessor = json.accessors?.[accessorIndex];
  if (!accessor || accessor.bufferView === undefined) {
    throw new Error('GLB accessor missing bufferView');
  }
  const bv = json.bufferViews?.[accessor.bufferView];
  if (!bv) {
    throw new Error('GLB bufferView not found');
  }
  if (accessor.componentType !== 5126 || accessor.type !== 'VEC3') {
    throw new Error('GLB VEC3 accessor must use FLOAT componentType');
  }
  const stride = bv.byteStride && bv.byteStride >= 12 ? bv.byteStride : 12;
  const start = binOffsetBase + (bv.byteOffset ?? 0) + (accessor.byteOffset ?? 0);
  const out = new Float32Array(accessor.count * 3);
  for (let i = 0; i < accessor.count; i++) {
    const off = start + i * stride;
    out[i * 3] = binView.getFloat32(off, true);
    out[i * 3 + 1] = binView.getFloat32(off + 4, true);
    out[i * 3 + 2] = binView.getFloat32(off + 8, true);
  }
  return out;
}

function readAccessorIndices(
  json: GltfJson,
  binView: DataView,
  binOffsetBase: number,
  accessorIndex: number,
): Uint32Array {
  const accessor = json.accessors?.[accessorIndex];
  if (!accessor || accessor.bufferView === undefined) {
    throw new Error('GLB index accessor missing bufferView');
  }
  const bv = json.bufferViews?.[accessor.bufferView];
  if (!bv) {
    throw new Error('GLB index bufferView not found');
  }
  const start = binOffsetBase + (bv.byteOffset ?? 0) + (accessor.byteOffset ?? 0);
  const out = new Uint32Array(accessor.count);
  const compType = accessor.componentType;
  if (compType === 5121) {
    const stride = bv.byteStride && bv.byteStride >= 1 ? bv.byteStride : 1;
    for (let i = 0; i < accessor.count; i++) {
      out[i] = binView.getUint8(start + i * stride);
    }
  } else if (compType === 5123) {
    const stride = bv.byteStride && bv.byteStride >= 2 ? bv.byteStride : 2;
    for (let i = 0; i < accessor.count; i++) {
      out[i] = binView.getUint16(start + i * stride, true);
    }
  } else if (compType === 5125) {
    const stride = bv.byteStride && bv.byteStride >= 4 ? bv.byteStride : 4;
    for (let i = 0; i < accessor.count; i++) {
      out[i] = binView.getUint32(start + i * stride, true);
    }
  } else {
    throw new Error(`Unsupported GLB index componentType: ${compType}`);
  }
  return out;
}

export function parseGlbMesh(bytes: Uint8Array, name = 'ImportedMesh'): ImportedMeshData {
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
  const totalLength = Math.min(view.getUint32(8, true), bytes.byteLength);

  let jsonText = '';
  let binStart = -1;
  let offset = 12;

  while (offset + 8 <= totalLength) {
    const chunkLength = view.getUint32(offset, true);
    const chunkType = view.getUint32(offset + 4, true);
    const dataStart = offset + 8;
    if (dataStart + chunkLength > totalLength) break;
    if (chunkType === GLB_CHUNK_JSON) {
      const slice = bytes.subarray(dataStart, dataStart + chunkLength);
      jsonText = new TextDecoder('utf-8').decode(slice);
    } else if (chunkType === GLB_CHUNK_BIN && binStart < 0) {
      binStart = dataStart;
    }
    offset = dataStart + chunkLength;
  }

  if (!jsonText) {
    throw new Error('GLB missing JSON chunk');
  }
  if (binStart < 0) {
    throw new Error('GLB missing BIN chunk');
  }

  const json = JSON.parse(jsonText) as GltfJson;
  const meshes = json.meshes ?? [];
  let chosenMesh: GltfMesh | null = null;
  let chosenPrim: GltfPrimitive | null = null;

  for (let i = 0; i < meshes.length && !chosenPrim; i++) {
    const prims = meshes[i].primitives ?? [];
    for (let j = 0; j < prims.length; j++) {
      const p = prims[j];
      const mode = p.mode ?? 4;
      if (mode === 4 && p.attributes && p.attributes.POSITION !== undefined) {
        chosenMesh = meshes[i];
        chosenPrim = p;
        break;
      }
    }
  }

  if (!chosenPrim || !chosenPrim.attributes || chosenPrim.attributes.POSITION === undefined) {
    throw new Error('GLB contains no triangle mesh with POSITION attribute');
  }

  const rawPos = readAccessorVec3(json, view, binStart, chosenPrim.attributes.POSITION);
  const rawNorm =
    chosenPrim.attributes.NORMAL !== undefined
      ? readAccessorVec3(json, view, binStart, chosenPrim.attributes.NORMAL)
      : null;

  let indexArray: Uint32Array | null = null;
  if (chosenPrim.indices !== undefined) {
    indexArray = readAccessorIndices(json, view, binStart, chosenPrim.indices);
  }

  const totalVerts = indexArray
    ? Math.floor(indexArray.length / 3) * 3
    : Math.floor(rawPos.length / 9) * 3;

  const outVerts = new Float32Array(totalVerts * 3);
  const outNorms = new Float32Array(totalVerts * 3);

  for (let t = 0; t < totalVerts; t += 3) {
    const i0 = indexArray ? indexArray[t] : t;
    const i1 = indexArray ? indexArray[t + 1] : t + 1;
    const i2 = indexArray ? indexArray[t + 2] : t + 2;

    const ax = rawPos[i0 * 3];
    const ay = rawPos[i0 * 3 + 1];
    const az = rawPos[i0 * 3 + 2];
    const bx = rawPos[i1 * 3];
    const by = rawPos[i1 * 3 + 1];
    const bz = rawPos[i1 * 3 + 2];
    const cx = rawPos[i2 * 3];
    const cy = rawPos[i2 * 3 + 1];
    const cz = rawPos[i2 * 3 + 2];

    const base = t * 3;
    outVerts[base] = ax;
    outVerts[base + 1] = ay;
    outVerts[base + 2] = az;
    outVerts[base + 3] = bx;
    outVerts[base + 4] = by;
    outVerts[base + 5] = bz;
    outVerts[base + 6] = cx;
    outVerts[base + 7] = cy;
    outVerts[base + 8] = cz;

    if (rawNorm) {
      const ids = [i0, i1, i2];
      for (let k = 0; k < 3; k++) {
        const idx = ids[k] * 3;
        let nx = rawNorm[idx];
        let ny = rawNorm[idx + 1];
        let nz = rawNorm[idx + 2];
        const len = Math.hypot(nx, ny, nz);
        if (len > 1e-8) {
          nx /= len;
          ny /= len;
          nz /= len;
        } else {
          nx = 0;
          ny = 1;
          nz = 0;
        }
        outNorms[base + k * 3] = nx;
        outNorms[base + k * 3 + 1] = ny;
        outNorms[base + k * 3 + 2] = nz;
      }
    } else {
      writeFlatNormal(outNorms, base, ax, ay, az, bx, by, bz, cx, cy, cz);
    }
  }

  return finalizeMesh(chosenMesh?.name || name, outVerts, outNorms);
}

export function openMeshFilePicker(): Promise<ImportedMeshData | null> {
  return new Promise((resolve, reject) => {
    const input = document.createElement('input');
    input.type = 'file';
    input.accept = '.obj,.glb';
    input.style.display = 'none';
    let settled = false;

    const cleanup = () => {
      input.remove();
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
      const baseName = file.name.replace(/\.(obj|glb)$/i, '') || 'ImportedMesh';
      try {
        if (file.name.toLowerCase().endsWith('.glb')) {
          const buf = await file.arrayBuffer();
          done(parseGlbMesh(new Uint8Array(buf), baseName));
        } else {
          const text = await file.text();
          done(parseObjMesh(text, baseName));
        }
      } catch (err) {
        if (!settled) {
          settled = true;
          cleanup();
          reject(err);
        }
      }
    });

    document.body.appendChild(input);
    input.click();
  });
}
