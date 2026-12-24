// Ported from /home/dev/src/kiemfp-Roblox/Rendering/GfxRender/FastCluster.cpp
// and GeometryGenerator.cpp (addBlock, addWedge, addSphere, addCylinder).
// Builds batched Roblox part geometry with outward normals, stud UVs, Color3,
// Transparency, Reflectance, and Material shading using GLSL ES 3.00 Blinn-Phong
// + hemisphere ambient + directional sun + procedural stud pattern.

import type { CFrame, Mat4, RenderCamera, Vec3 } from './camera';
import { createIdentityCFrame } from './camera';

export type PartShape = 'Block' | 'Wedge' | 'Sphere' | 'Cylinder' | 'Baseplate';

export type PartMaterial =
  | 'Plastic'
  | 'SmoothPlastic'
  | 'Neon'
  | 'Wood'
  | 'WoodPlanks'
  | 'Marble'
  | 'Slate'
  | 'Concrete'
  | 'Granite'
  | 'Brick'
  | 'Pebble'
  | 'Cobblestone'
  | 'CorrodedMetal'
  | 'DiamondPlate'
  | 'Foil'
  | 'Metal'
  | 'Grass'
  | 'Sand'
  | 'Fabric'
  | 'Ice'
  | 'Glass';

export interface PartDescriptor {
  id: string;
  shape: PartShape;
  size: Vec3;
  cframe: CFrame;
  color: Vec3; // linear/sRGB 0..1 Color3
  transparency?: number; // 0 = opaque, 1 = invisible
  reflectance?: number; // 0..1
  material?: PartMaterial;
  studs?: boolean;
}

export interface ClusterLighting {
  ambientColor: Vec3;
  lamp0Color: Vec3;
  lamp0Dir: Vec3; // points toward light source or normalized sun direction
  lamp1Color: Vec3; // hemisphere fill color
  fogColor: Vec3;
  fogStart: number;
  fogEnd: number;
  skyHorizonColor: Vec3;
}

// Per-vertex layout (interleaved floats):
// position(3) + normal(3) + uvStuds(2) + color(4) + extra(3: specPower, specIntensity, reflectance) = 15 floats (60 bytes)
const FLOATS_PER_VERTEX = 15;
const STRIDE_BYTES = FLOATS_PER_VERTEX * 4;

// Material specular profiles matching MaterialGenerator::getSpecular spirit.
const MATERIAL_SPECULAR: Record<PartMaterial, [number, number]> = {
  Plastic: [32, 0.25],
  SmoothPlastic: [48, 0.35],
  Neon: [16, 0.0],
  Wood: [12, 0.08],
  WoodPlanks: [12, 0.08],
  Marble: [64, 0.35],
  Slate: [10, 0.08],
  Concrete: [8, 0.06],
  Granite: [24, 0.16],
  Brick: [10, 0.07],
  Pebble: [16, 0.10],
  Cobblestone: [12, 0.08],
  CorrodedMetal: [20, 0.22],
  DiamondPlate: [40, 0.40],
  Foil: [96, 0.72],
  Metal: [64, 0.58],
  Grass: [8, 0.04],
  Sand: [8, 0.05],
  Fabric: [6, 0.03],
  Ice: [80, 0.52],
  Glass: [96, 0.65],
};

const FAST_CLUSTER_VS = `#version 300 es
precision highp float;

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUvStuds;
layout(location = 3) in vec4 aColor;
layout(location = 4) in vec3 aExtra; // x=specPower, y=specIntensity, z=reflectance

uniform mat4 uViewProjection;

out vec3 vWorldPos;
out vec3 vNormal;
out vec2 vUvStuds;
out vec4 vColor;
out vec3 vExtra;

void main() {
  vWorldPos = aPosition;
  vNormal = aNormal;
  vUvStuds = aUvStuds;
  vColor = aColor;
  vExtra = aExtra;
  gl_Position = uViewProjection * vec4(aPosition, 1.0);
}
`;

const FAST_CLUSTER_FS = `#version 300 es
precision highp float;

in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUvStuds;
in vec4 vColor;
in vec3 vExtra; // x=specPower, y=specIntensity, z=reflectance

uniform vec3 uCameraPos;
uniform vec3 uAmbientColor;
uniform vec3 uLamp0Color;
uniform vec3 uLamp0Dir;
uniform vec3 uLamp1Color;
uniform vec3 uSkyHorizon;
uniform vec3 uFogColor;
uniform vec2 uFogRange; // x=start, y=end

out vec4 fragColor;

float studPattern(vec2 uv) {
  // Subtle Roblox stud embossing when uv.x >= 0 (negative sentinel disables studs).
  if (uv.x < -0.5) return 1.0;
  vec2 cell = fract(uv) - 0.5;
  float dist = length(cell);
  // Circular raised stud cap + bevel ring inside each 1x1 stud cell.
  float cap = 1.0 - smoothstep(0.24, 0.30, dist);
  float ring = smoothstep(0.20, 0.25, dist) * (1.0 - smoothstep(0.28, 0.33, dist));
  float grid = max(smoothstep(0.46, 0.50, abs(cell.x)), smoothstep(0.46, 0.50, abs(cell.y)));
  return 1.0 + cap * 0.055 - ring * 0.095 - grid * 0.065;
}

void main() {
  vec3 N = normalize(vNormal);
  vec3 V = normalize(uCameraPos - vWorldPos);
  vec3 L = normalize(uLamp0Dir);
  vec3 H = normalize(L + V);

  float ndl = max(dot(N, L), 0.0);
  // Hemisphere ambient matching GlobalShaderData AmbientColor + Lamp1Color fill.
  float hemi = N.y * 0.5 + 0.5;
  vec3 ambient = mix(uAmbientColor * 0.72, uAmbientColor + uLamp1Color * 0.22, hemi);

  // Subtle back-fill so shadowed faces keep readable shape.
  float backFill = max(dot(N, -L), 0.0) * 0.12;
  vec3 diffuse = uLamp0Color * ndl + uLamp1Color * backFill;

  // Blinn-Phong specular term.
  float specPower = max(vExtra.x, 1.0);
  float specIntensity = vExtra.y;
  float spec = pow(max(dot(N, H), 0.0), specPower) * specIntensity * step(0.001, ndl);

  float stud = studPattern(vUvStuds);
  vec3 albedo = vColor.rgb * stud;

  // Reflectance sky tint via Fresnel approximation.
  float reflectance = clamp(vExtra.z, 0.0, 1.0);
  vec3 R = reflect(-V, N);
  float skyReflT = clamp(R.y * 0.5 + 0.5, 0.0, 1.0);
  vec3 reflColor = mix(uFogColor * 0.75, uSkyHorizon * 1.15, skyReflT);
  float fresnel = mix(0.35, 1.0, pow(1.0 - max(dot(N, V), 0.0), 3.0));

  vec3 lit = albedo * (ambient + diffuse) + uLamp0Color * spec;
  lit = mix(lit, reflColor, reflectance * fresnel * 0.65);

  // Distance fog matching GlobalShaderData.FogParams.
  float dist = length(uCameraPos - vWorldPos);
  float fogT = clamp((dist - uFogRange.x) / max(uFogRange.y - uFogRange.x, 1.0), 0.0, 1.0);
  lit = mix(lit, uFogColor, fogT);

  fragColor = vec4(lit, vColor.a);
}
`;

function compileShader(gl: WebGL2RenderingContext, type: number, src: string): WebGLShader {
  const s = gl.createShader(type);
  if (!s) throw new Error('Failed to create FastCluster shader');
  gl.shaderSource(s, src);
  gl.compileShader(s);
  if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) {
    const info = gl.getShaderInfoLog(s) || 'Unknown shader compile error';
    gl.deleteShader(s);
    throw new Error(`FastCluster shader compile error: ${info}`);
  }
  return s;
}

function createProgram(gl: WebGL2RenderingContext, vsSrc: string, fsSrc: string): WebGLProgram {
  const vs = compileShader(gl, gl.VERTEX_SHADER, vsSrc);
  const fs = compileShader(gl, gl.FRAGMENT_SHADER, fsSrc);
  const p = gl.createProgram();
  if (!p) throw new Error('Failed to create FastCluster program');
  gl.attachShader(p, vs);
  gl.attachShader(p, fs);
  gl.linkProgram(p);
  gl.deleteShader(vs);
  gl.deleteShader(fs);
  if (!gl.getProgramParameter(p, gl.LINK_STATUS)) {
    const info = gl.getProgramInfoLog(p) || 'Unknown program link error';
    gl.deleteProgram(p);
    throw new Error(`FastCluster program link error: ${info}`);
  }
  return p;
}

function transformPoint(cf: CFrame, p: Vec3): Vec3 {
  const r = cf.rotation;
  const t = cf.position;
  return [
    r[0] * p[0] + r[1] * p[1] + r[2] * p[2] + t[0],
    r[3] * p[0] + r[4] * p[1] + r[5] * p[2] + t[1],
    r[6] * p[0] + r[7] * p[1] + r[8] * p[2] + t[2],
  ];
}

function transformDir(cf: CFrame, n: Vec3): Vec3 {
  const r = cf.rotation;
  const x = r[0] * n[0] + r[1] * n[1] + r[2] * n[2];
  const y = r[3] * n[0] + r[4] * n[1] + r[5] * n[2];
  const z = r[6] * n[0] + r[7] * n[1] + r[8] * n[2];
  const len = Math.hypot(x, y, z) || 1;
  return [x / len, y / len, z / len];
}

interface MeshBuilder {
  verts: number[];
  indices: number[];
}

function pushVertex(
  b: MeshBuilder,
  pos: Vec3,
  normal: Vec3,
  uv: [number, number],
  color: [number, number, number, number],
  extra: [number, number, number],
): number {
  const idx = b.verts.length / FLOATS_PER_VERTEX;
  b.verts.push(
    pos[0], pos[1], pos[2],
    normal[0], normal[1], normal[2],
    uv[0], uv[1],
    color[0], color[1], color[2], color[3],
    extra[0], extra[1], extra[2],
  );
  return idx;
}

function pushTri(b: MeshBuilder, i0: number, i1: number, i2: number): void {
  b.indices.push(i0, i1, i2);
}

function pushQuad(
  b: MeshBuilder,
  cf: CFrame,
  p0: Vec3,
  p1: Vec3,
  p2: Vec3,
  p3: Vec3,
  localNormal: Vec3,
  uv0: [number, number],
  uv1: [number, number],
  uv2: [number, number],
  uv3: [number, number],
  color: [number, number, number, number],
  extra: [number, number, number],
): void {
  const n = transformDir(cf, localNormal);
  const i0 = pushVertex(b, transformPoint(cf, p0), n, uv0, color, extra);
  const i1 = pushVertex(b, transformPoint(cf, p1), n, uv1, color, extra);
  const i2 = pushVertex(b, transformPoint(cf, p2), n, uv2, color, extra);
  const i3 = pushVertex(b, transformPoint(cf, p3), n, uv3, color, extra);
  pushTri(b, i0, i1, i2);
  pushTri(b, i0, i2, i3);
}

function resolveColorAndExtra(part: PartDescriptor): {
  color: [number, number, number, number];
  extra: [number, number, number];
  isTransparent: boolean;
} {
  const material = part.material ?? 'Plastic';
  const [specPower, specIntensity] = MATERIAL_SPECULAR[material] ?? MATERIAL_SPECULAR.Plastic;
  const reflectance = Math.max(0, Math.min(1, part.reflectance ?? 0));
  const rawTransparency = Math.max(0, Math.min(1, part.transparency ?? 0));
  // Matches GeometryGenerator::getPartTransparency for plastic parts.
  const effectiveTransparency =
    material === 'Plastic' ? rawTransparency * (1 - reflectance) : rawTransparency;
  const alpha = 1 - effectiveTransparency;
  return {
    color: [part.color[0], part.color[1], part.color[2], alpha],
    extra: [specPower, specIntensity, reflectance],
    isTransparent: alpha < 0.999,
  };
}

function appendBlock(b: MeshBuilder, part: PartDescriptor, color: [number, number, number, number], extra: [number, number, number]): void {
  const [sx, sy, sz] = part.size;
  const hx = sx * 0.5;
  const hy = sy * 0.5;
  const hz = sz * 0.5;
  const cf = part.cframe;
  const useStuds = part.studs ?? part.shape === 'Baseplate';
  const noUv: [number, number] = [-1, -1];

  // +X (NORM_X)
  pushQuad(
    b, cf,
    [hx, -hy, hz], [hx, -hy, -hz], [hx, hy, -hz], [hx, hy, hz],
    [1, 0, 0],
    useStuds ? [0, 0] : noUv, useStuds ? [sz, 0] : noUv, useStuds ? [sz, sy] : noUv, useStuds ? [0, sy] : noUv,
    color, extra,
  );
  // -X (NORM_X_NEG)
  pushQuad(
    b, cf,
    [-hx, -hy, -hz], [-hx, -hy, hz], [-hx, hy, hz], [-hx, hy, -hz],
    [-1, 0, 0],
    useStuds ? [0, 0] : noUv, useStuds ? [sz, 0] : noUv, useStuds ? [sz, sy] : noUv, useStuds ? [0, sy] : noUv,
    color, extra,
  );
  // +Y (NORM_Y - top face carries studs by default on Baseplate/Block)
  pushQuad(
    b, cf,
    [-hx, hy, hz], [hx, hy, hz], [hx, hy, -hz], [-hx, hy, -hz],
    [0, 1, 0],
    useStuds ? [0, 0] : noUv, useStuds ? [sx, 0] : noUv, useStuds ? [sx, sz] : noUv, useStuds ? [0, sz] : noUv,
    color, extra,
  );
  // -Y (NORM_Y_NEG)
  pushQuad(
    b, cf,
    [-hx, -hy, -hz], [hx, -hy, -hz], [hx, -hy, hz], [-hx, -hy, hz],
    [0, -1, 0],
    noUv, noUv, noUv, noUv,
    color, extra,
  );
  // +Z (NORM_Z)
  pushQuad(
    b, cf,
    [-hx, -hy, hz], [hx, -hy, hz], [hx, hy, hz], [-hx, hy, hz],
    [0, 0, 1],
    useStuds ? [0, 0] : noUv, useStuds ? [sx, 0] : noUv, useStuds ? [sx, sy] : noUv, useStuds ? [0, sy] : noUv,
    color, extra,
  );
  // -Z (NORM_Z_NEG)
  pushQuad(
    b, cf,
    [hx, -hy, -hz], [-hx, -hy, -hz], [-hx, hy, -hz], [hx, hy, -hz],
    [0, 0, -1],
    useStuds ? [0, 0] : noUv, useStuds ? [sx, 0] : noUv, useStuds ? [sx, sy] : noUv, useStuds ? [0, sy] : noUv,
    color, extra,
  );
}

function appendWedge(b: MeshBuilder, part: PartDescriptor, color: [number, number, number, number], extra: [number, number, number]): void {
  const [sx, sy, sz] = part.size;
  const hx = sx * 0.5;
  const hy = sy * 0.5;
  const hz = sz * 0.5;
  const cf = part.cframe;
  const noUv: [number, number] = [-1, -1];
  const useStuds = part.studs ?? false;
  const diagLen = Math.hypot(sy, sz);

  // Slope normal facing -Z and +Y (Roblox WedgePart rises toward +Z).
  const slopeNy = sz / (diagLen || 1);
  const slopeNz = -sy / (diagLen || 1);

  // Bottom (-Y)
  pushQuad(
    b, cf,
    [-hx, -hy, -hz], [hx, -hy, -hz], [hx, -hy, hz], [-hx, -hy, hz],
    [0, -1, 0], noUv, noUv, noUv, noUv, color, extra,
  );
  // Back (+Z)
  pushQuad(
    b, cf,
    [-hx, -hy, hz], [hx, -hy, hz], [hx, hy, hz], [-hx, hy, hz],
    [0, 0, 1],
    useStuds ? [0, 0] : noUv, useStuds ? [sx, 0] : noUv, useStuds ? [sx, sy] : noUv, useStuds ? [0, sy] : noUv,
    color, extra,
  );
  // Slope (-Z/+Y)
  pushQuad(
    b, cf,
    [hx, -hy, -hz], [-hx, -hy, -hz], [-hx, hy, hz], [hx, hy, hz],
    [0, slopeNy, slopeNz],
    useStuds ? [0, 0] : noUv, useStuds ? [sx, 0] : noUv, useStuds ? [sx, diagLen] : noUv, useStuds ? [0, diagLen] : noUv,
    color, extra,
  );
  // Left triangular side (-X)
  {
    const n = transformDir(cf, [-1, 0, 0]);
    const i0 = pushVertex(b, transformPoint(cf, [-hx, -hy, -hz]), n, noUv, color, extra);
    const i1 = pushVertex(b, transformPoint(cf, [-hx, -hy, hz]), n, noUv, color, extra);
    const i2 = pushVertex(b, transformPoint(cf, [-hx, hy, hz]), n, noUv, color, extra);
    pushTri(b, i0, i1, i2);
  }
  // Right triangular side (+X)
  {
    const n = transformDir(cf, [1, 0, 0]);
    const i0 = pushVertex(b, transformPoint(cf, [hx, -hy, hz]), n, noUv, color, extra);
    const i1 = pushVertex(b, transformPoint(cf, [hx, -hy, -hz]), n, noUv, color, extra);
    const i2 = pushVertex(b, transformPoint(cf, [hx, hy, hz]), n, noUv, color, extra);
    pushTri(b, i0, i1, i2);
  }
}

function appendSphere(b: MeshBuilder, part: PartDescriptor, color: [number, number, number, number], extra: [number, number, number]): void {
  // Roblox PartType=Ball uses min(size.x, size.y, size.z) / 2 as radius.
  const radius = Math.min(part.size[0], part.size[1], part.size[2]) * 0.5;
  const cf = part.cframe;
  const noUv: [number, number] = [-1, -1];
  const segmentsU = 20;
  const segmentsV = 12;
  const baseIdx = b.verts.length / FLOATS_PER_VERTEX;

  for (let v = 0; v <= segmentsV; v++) {
    const phi = (v / segmentsV) * Math.PI;
    const sp = Math.sin(phi);
    const cp = Math.cos(phi);
    for (let u = 0; u <= segmentsU; u++) {
      const theta = (u / segmentsU) * Math.PI * 2;
      const nx = sp * Math.cos(theta);
      const ny = cp;
      const nz = sp * Math.sin(theta);
      const pos = transformPoint(cf, [nx * radius, ny * radius, nz * radius]);
      const normal = transformDir(cf, [nx, ny, nz]);
      pushVertex(b, pos, normal, noUv, color, extra);
    }
  }

  const row = segmentsU + 1;
  for (let v = 0; v < segmentsV; v++) {
    for (let u = 0; u < segmentsU; u++) {
      const a = baseIdx + v * row + u;
      const c = a + row;
      pushTri(b, a, a + 1, c);
      pushTri(b, a + 1, c + 1, c);
    }
  }
}

function appendCylinder(b: MeshBuilder, part: PartDescriptor, color: [number, number, number, number], extra: [number, number, number]): void {
  // Matches GeometryGenerator::addCylinder (default X-aligned cylinder in Roblox).
  const halfLen = part.size[0] * 0.5;
  const radius = Math.min(part.size[1], part.size[2]) * 0.5;
  const cf = part.cframe;
  const noUv: [number, number] = [-1, -1];
  const sides = 20;

  for (let i = 0; i < sides; i++) {
    const a0 = (i / sides) * Math.PI * 2;
    const a1 = ((i + 1) / sides) * Math.PI * 2;
    const y0 = Math.cos(a0);
    const z0 = Math.sin(a0);
    const y1 = Math.cos(a1);
    const z1 = Math.sin(a1);

    // Side quad
    const n0 = transformDir(cf, [0, y0, z0]);
    const n1 = transformDir(cf, [0, y1, z1]);
    const s0 = pushVertex(b, transformPoint(cf, [-halfLen, y0 * radius, z0 * radius]), n0, noUv, color, extra);
    const s1 = pushVertex(b, transformPoint(cf, [halfLen, y0 * radius, z0 * radius]), n0, noUv, color, extra);
    const s2 = pushVertex(b, transformPoint(cf, [halfLen, y1 * radius, z1 * radius]), n1, noUv, color, extra);
    const s3 = pushVertex(b, transformPoint(cf, [-halfLen, y1 * radius, z1 * radius]), n1, noUv, color, extra);
    pushTri(b, s0, s2, s1);
    pushTri(b, s0, s3, s2);

    // +X cap
    const np = transformDir(cf, [1, 0, 0]);
    const cp = pushVertex(b, transformPoint(cf, [halfLen, 0, 0]), np, noUv, color, extra);
    const p0 = pushVertex(b, transformPoint(cf, [halfLen, y0 * radius, z0 * radius]), np, noUv, color, extra);
    const p1 = pushVertex(b, transformPoint(cf, [halfLen, y1 * radius, z1 * radius]), np, noUv, color, extra);
    pushTri(b, cp, p0, p1);

    // -X cap
    const nn = transformDir(cf, [-1, 0, 0]);
    const cn = pushVertex(b, transformPoint(cf, [-halfLen, 0, 0]), nn, noUv, color, extra);
    const q0 = pushVertex(b, transformPoint(cf, [-halfLen, y0 * radius, z0 * radius]), nn, noUv, color, extra);
    const q1 = pushVertex(b, transformPoint(cf, [-halfLen, y1 * radius, z1 * radius]), nn, noUv, color, extra);
    pushTri(b, cn, q1, q0);
  }
}

function appendPartGeometry(b: MeshBuilder, part: PartDescriptor, color: [number, number, number, number], extra: [number, number, number]): void {
  switch (part.shape) {
    case 'Block':
    case 'Baseplate':
      appendBlock(b, part, color, extra);
      break;
    case 'Wedge':
      appendWedge(b, part, color, extra);
      break;
    case 'Sphere':
      appendSphere(b, part, color, extra);
      break;
    case 'Cylinder':
      appendCylinder(b, part, color, extra);
      break;
  }
}

interface TransparentBatch {
  center: Vec3;
  vao: WebGLVertexArrayObject;
  vbo: WebGLBuffer;
  ibo: WebGLBuffer;
  indexCount: number;
  distanceSq: number;
}

export class FastCluster {
  private gl: WebGL2RenderingContext;
  private program: WebGLProgram;
  private parts: PartDescriptor[] = [];

  private opaqueVao: WebGLVertexArrayObject;
  private opaqueVbo: WebGLBuffer;
  private opaqueIbo: WebGLBuffer;
  private opaqueIndexCount = 0;

  private transparentBatches: TransparentBatch[] = [];
  private dirty = false;

  private uVP: WebGLUniformLocation | null;
  private uCamPos: WebGLUniformLocation | null;
  private uAmbient: WebGLUniformLocation | null;
  private uLamp0Color: WebGLUniformLocation | null;
  private uLamp0Dir: WebGLUniformLocation | null;
  private uLamp1Color: WebGLUniformLocation | null;
  private uSkyHorizon: WebGLUniformLocation | null;
  private uFogColor: WebGLUniformLocation | null;
  private uFogRange: WebGLUniformLocation | null;

  constructor(gl: WebGL2RenderingContext) {
    this.gl = gl;
    this.program = createProgram(gl, FAST_CLUSTER_VS, FAST_CLUSTER_FS);

    this.uVP = gl.getUniformLocation(this.program, 'uViewProjection');
    this.uCamPos = gl.getUniformLocation(this.program, 'uCameraPos');
    this.uAmbient = gl.getUniformLocation(this.program, 'uAmbientColor');
    this.uLamp0Color = gl.getUniformLocation(this.program, 'uLamp0Color');
    this.uLamp0Dir = gl.getUniformLocation(this.program, 'uLamp0Dir');
    this.uLamp1Color = gl.getUniformLocation(this.program, 'uLamp1Color');
    this.uSkyHorizon = gl.getUniformLocation(this.program, 'uSkyHorizon');
    this.uFogColor = gl.getUniformLocation(this.program, 'uFogColor');
    this.uFogRange = gl.getUniformLocation(this.program, 'uFogRange');

    const vao = gl.createVertexArray();
    const vbo = gl.createBuffer();
    const ibo = gl.createBuffer();
    if (!vao || !vbo || !ibo) throw new Error('Failed to create FastCluster opaque buffers');
    this.opaqueVao = vao;
    this.opaqueVbo = vbo;
    this.opaqueIbo = ibo;
  }

  public addPart(part: PartDescriptor): void {
    this.parts.push({
      ...part,
      cframe: part.cframe ?? createIdentityCFrame(),
    });
    this.dirty = true;
  }

  public setParts(parts: PartDescriptor[]): void {
    this.parts = parts.map((p) => ({
      ...p,
      cframe: p.cframe ?? createIdentityCFrame(),
    }));
    this.dirty = true;
  }

  public clearParts(): void {
    this.parts = [];
    this.dirty = true;
  }

  public getParts(): readonly PartDescriptor[] {
    return this.parts;
  }

  public getPartCount(): number {
    return this.parts.length;
  }

  private bindVertexAttribs(gl: WebGL2RenderingContext): void {
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 3, gl.FLOAT, false, STRIDE_BYTES, 0);
    gl.enableVertexAttribArray(1);
    gl.vertexAttribPointer(1, 3, gl.FLOAT, false, STRIDE_BYTES, 12);
    gl.enableVertexAttribArray(2);
    gl.vertexAttribPointer(2, 2, gl.FLOAT, false, STRIDE_BYTES, 24);
    gl.enableVertexAttribArray(3);
    gl.vertexAttribPointer(3, 4, gl.FLOAT, false, STRIDE_BYTES, 32);
    gl.enableVertexAttribArray(4);
    gl.vertexAttribPointer(4, 3, gl.FLOAT, false, STRIDE_BYTES, 48);
  }

  private disposeTransparentBatches(): void {
    const gl = this.gl;
    for (const tb of this.transparentBatches) {
      gl.deleteVertexArray(tb.vao);
      gl.deleteBuffer(tb.vbo);
      gl.deleteBuffer(tb.ibo);
    }
    this.transparentBatches = [];
  }

  public rebuildIfNeeded(): void {
    if (!this.dirty) return;
    this.dirty = false;

    const gl = this.gl;
    this.disposeTransparentBatches();

    const opaque: MeshBuilder = { verts: [], indices: [] };

    for (const part of this.parts) {
      const { color, extra, isTransparent } = resolveColorAndExtra(part);
      if (color[3] <= 0.001) continue;

      if (!isTransparent) {
        appendPartGeometry(opaque, part, color, extra);
      } else {
        // Matches FastCluster.cpp: force batch break on transparent parts for back-to-front sort.
        const tb: MeshBuilder = { verts: [], indices: [] };
        appendPartGeometry(tb, part, color, extra);
        if (tb.indices.length === 0) continue;

        const vao = gl.createVertexArray();
        const vbo = gl.createBuffer();
        const ibo = gl.createBuffer();
        if (!vao || !vbo || !ibo) continue;

        gl.bindVertexArray(vao);
        gl.bindBuffer(gl.ARRAY_BUFFER, vbo);
        gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(tb.verts), gl.STATIC_DRAW);
        gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, ibo);
        gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, new Uint32Array(tb.indices), gl.STATIC_DRAW);
        this.bindVertexAttribs(gl);
        gl.bindVertexArray(null);

        this.transparentBatches.push({
          center: [part.cframe.position[0], part.cframe.position[1], part.cframe.position[2]],
          vao,
          vbo,
          ibo,
          indexCount: tb.indices.length,
          distanceSq: 0,
        });
      }
    }

    this.opaqueIndexCount = opaque.indices.length;
    if (this.opaqueIndexCount > 0) {
      gl.bindVertexArray(this.opaqueVao);
      gl.bindBuffer(gl.ARRAY_BUFFER, this.opaqueVbo);
      gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(opaque.verts), gl.STATIC_DRAW);
      gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, this.opaqueIbo);
      gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, new Uint32Array(opaque.indices), gl.STATIC_DRAW);
      this.bindVertexAttribs(gl);
      gl.bindVertexArray(null);
    }
  }

  private bindLighting(camera: RenderCamera, lighting: ClusterLighting): void {
    const gl = this.gl;
    const camPos = camera.getPosition();
    const vp: Mat4 = camera.getViewProjectionMatrix();

    gl.useProgram(this.program);
    gl.uniformMatrix4fv(this.uVP, false, vp);
    gl.uniform3f(this.uCamPos, camPos[0], camPos[1], camPos[2]);
    gl.uniform3f(this.uAmbient, lighting.ambientColor[0], lighting.ambientColor[1], lighting.ambientColor[2]);
    gl.uniform3f(this.uLamp0Color, lighting.lamp0Color[0], lighting.lamp0Color[1], lighting.lamp0Color[2]);
    gl.uniform3f(this.uLamp0Dir, lighting.lamp0Dir[0], lighting.lamp0Dir[1], lighting.lamp0Dir[2]);
    gl.uniform3f(this.uLamp1Color, lighting.lamp1Color[0], lighting.lamp1Color[1], lighting.lamp1Color[2]);
    gl.uniform3f(this.uSkyHorizon, lighting.skyHorizonColor[0], lighting.skyHorizonColor[1], lighting.skyHorizonColor[2]);
    gl.uniform3f(this.uFogColor, lighting.fogColor[0], lighting.fogColor[1], lighting.fogColor[2]);
    gl.uniform2f(this.uFogRange, lighting.fogStart, lighting.fogEnd);
  }

  public renderOpaque(camera: RenderCamera, lighting: ClusterLighting): number {
    this.rebuildIfNeeded();
    if (this.opaqueIndexCount === 0) return 0;

    const gl = this.gl;
    gl.enable(gl.DEPTH_TEST);
    gl.depthFunc(gl.LEQUAL);
    gl.depthMask(true);
    gl.enable(gl.CULL_FACE);
    gl.cullFace(gl.BACK);
    gl.disable(gl.BLEND);

    this.bindLighting(camera, lighting);
    gl.bindVertexArray(this.opaqueVao);
    gl.drawElements(gl.TRIANGLES, this.opaqueIndexCount, gl.UNSIGNED_INT, 0);
    gl.bindVertexArray(null);
    return 1;
  }

  public renderTransparent(camera: RenderCamera, lighting: ClusterLighting): number {
    this.rebuildIfNeeded();
    if (this.transparentBatches.length === 0) return 0;

    const camPos = camera.getPosition();
    for (const tb of this.transparentBatches) {
      const dx = tb.center[0] - camPos[0];
      const dy = tb.center[1] - camPos[1];
      const dz = tb.center[2] - camPos[2];
      tb.distanceSq = dx * dx + dy * dy + dz * dz;
    }
    // Sort back-to-front (largest distance first) matching RenderQueue::Id_Transparent.
    this.transparentBatches.sort((a, b) => b.distanceSq - a.distanceSq);

    const gl = this.gl;
    gl.enable(gl.DEPTH_TEST);
    gl.depthFunc(gl.LEQUAL);
    gl.depthMask(false);
    gl.enable(gl.BLEND);
    gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA);
    gl.disable(gl.CULL_FACE);

    this.bindLighting(camera, lighting);
    for (const tb of this.transparentBatches) {
      gl.bindVertexArray(tb.vao);
      gl.drawElements(gl.TRIANGLES, tb.indexCount, gl.UNSIGNED_INT, 0);
    }
    gl.bindVertexArray(null);

    gl.disable(gl.BLEND);
    gl.depthMask(true);
    gl.enable(gl.CULL_FACE);
    return this.transparentBatches.length;
  }

  public dispose(): void {
    const gl = this.gl;
    this.disposeTransparentBatches();
    gl.deleteVertexArray(this.opaqueVao);
    gl.deleteBuffer(this.opaqueVbo);
    gl.deleteBuffer(this.opaqueIbo);
    gl.deleteProgram(this.program);
  }
}
