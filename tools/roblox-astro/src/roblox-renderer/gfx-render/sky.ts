// Ported from /home/dev/src/kiemfp-Roblox/Rendering/GfxRender/Sky.h and Sky.cpp.
// Renders the sky dome gradient, horizon haze, directional sun disk, moon disk,
// and twinkling starfield driven by LightingParameters matching Sky::update/render.

import type { RenderCamera, Vec3 } from './camera';

// Constants from Sky.cpp.
export const SKY_SUN_SIZE = 1000 / 2;
export const SKY_MOON_SIZE = 500 / 2;
export const SKY_SIZE = 2700;
export const SKY_STAR_DISTANCE = 2500;
export const SKY_STAR_TWINKLE_RATE = 40;
export const SKY_STAR_TWINKLE_RATIO = 0.2;

export const enum SkyBrightness {
  Bright = 0,
  Dimmer = 1,
  Dim = 2,
  None = 3,
}

export interface SkyLightingParameters {
  skyAmbient: Vec3;
  skyAmbient2: Vec3;
  sunPosition: Vec3;
  moonPosition: Vec3;
  emissiveScale?: number;
  clockTime?: number;
}

interface StarEntry {
  x: number;
  y: number;
  z: number;
  intensity: number;
}

const SKY_DOME_VS = `#version 300 es
precision highp float;

layout(location = 0) in vec3 aPosition;

uniform mat4 uViewProjection;
uniform vec3 uCameraPos;
uniform float uSkyRadius;

out vec3 vDir;

void main() {
  vDir = aPosition;
  vec3 worldPos = uCameraPos + aPosition * uSkyRadius;
  vec4 clip = uViewProjection * vec4(worldPos, 1.0);
  // Push sky to far plane so it always passes depth test behind opaque geometry.
  gl_Position = clip.xyww;
}
`;

const SKY_DOME_FS = `#version 300 es
precision highp float;

in vec3 vDir;

uniform vec3 uSkyZenith;
uniform vec3 uSkyHorizon;
uniform vec3 uGroundColor;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uMoonDir;
uniform vec3 uMoonColor;
uniform float uDrawCelestial;

out vec4 fragColor;

void main() {
  vec3 dir = normalize(vDir);
  float h = dir.y;

  // Upper sky gradient from horizon haze to zenith.
  float skyT = pow(clamp(h, 0.0, 1.0), 0.55);
  vec3 col = mix(uSkyHorizon, uSkyZenith, skyT);

  // Subtle lower hemisphere fog falloff matching Roblox skybox bottom blend.
  if (h < 0.0) {
    float gT = pow(clamp(-h, 0.0, 1.0), 0.45);
    col = mix(uSkyHorizon, uGroundColor, gT);
  }

  // Horizon atmospheric haze band.
  float haze = exp(-abs(h) * 8.0);
  col = mix(col, uSkyHorizon * 1.06, haze * 0.4);

  if (uDrawCelestial > 0.5) {
    vec3 sDir = normalize(uSunDir);
    float sunCos = max(dot(dir, sDir), 0.0);
    // Warm scatter halo around sun + crisp solar disk matching kSunSize ratio.
    float sunGlow = pow(sunCos, 16.0) * 0.35 + pow(sunCos, 128.0) * 0.6;
    float sunDisk = smoothstep(0.9965, 0.9985, sunCos);
    col += uSunColor * (sunGlow + sunDisk * 1.8);

    vec3 mDir = normalize(uMoonDir);
    float moonCos = max(dot(dir, mDir), 0.0);
    float moonGlow = pow(moonCos, 48.0) * 0.16;
    float moonDisk = smoothstep(0.9982, 0.9991, moonCos);
    col += uMoonColor * (moonGlow + moonDisk * 0.95);
  }

  fragColor = vec4(col, 1.0);
}
`;

const STAR_VS = `#version 300 es
precision highp float;

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec4 aColor;

uniform mat4 uViewProjection;
uniform vec3 uCameraPos;

out vec4 vColor;

void main() {
  vColor = aColor;
  vec3 worldPos = uCameraPos + aPosition;
  vec4 clip = uViewProjection * vec4(worldPos, 1.0);
  gl_Position = clip.xyww;
  gl_PointSize = 2.0;
}
`;

const STAR_FS = `#version 300 es
precision highp float;

in vec4 vColor;
out vec4 fragColor;

void main() {
  fragColor = vColor;
}
`;

function compileShader(gl: WebGL2RenderingContext, type: number, source: string): WebGLShader {
  const shader = gl.createShader(type);
  if (!shader) throw new Error('Failed to create sky shader');
  gl.shaderSource(shader, source);
  gl.compileShader(shader);
  if (!gl.getShaderParameter(shader, gl.COMPILE_STATUS)) {
    const info = gl.getShaderInfoLog(shader) || 'Unknown shader compile error';
    gl.deleteShader(shader);
    throw new Error(`Sky shader compile error: ${info}`);
  }
  return shader;
}

function createProgram(gl: WebGL2RenderingContext, vsSrc: string, fsSrc: string): WebGLProgram {
  const vs = compileShader(gl, gl.VERTEX_SHADER, vsSrc);
  const fs = compileShader(gl, gl.FRAGMENT_SHADER, fsSrc);
  const program = gl.createProgram();
  if (!program) throw new Error('Failed to create sky program');
  gl.attachShader(program, vs);
  gl.attachShader(program, fs);
  gl.linkProgram(program);
  gl.deleteShader(vs);
  gl.deleteShader(fs);
  if (!gl.getProgramParameter(program, gl.LINK_STATUS)) {
    const info = gl.getProgramInfoLog(program) || 'Unknown program link error';
    gl.deleteProgram(program);
    throw new Error(`Sky program link error: ${info}`);
  }
  return program;
}

function normalizeVec3(v: Vec3): Vec3 {
  const len = Math.hypot(v[0], v[1], v[2]) || 1;
  return [v[0] / len, v[1] / len, v[2] / len];
}

function clamp(x: number, lo: number, hi: number): number {
  return Math.max(lo, Math.min(hi, x));
}

function buildSkyCubeVertices(): Float32Array {
  // Unit cube enclosing camera; faces drawn with Cull_None matching Sky.cpp.
  const p = [
    [-1, -1, -1], [1, -1, -1], [1, 1, -1], [-1, 1, -1],
    [-1, -1, 1],  [1, -1, 1],  [1, 1, 1],  [-1, 1, 1],
  ];
  const faces = [
    [0, 1, 2, 0, 2, 3], // -Z
    [5, 4, 7, 5, 7, 6], // +Z
    [4, 0, 3, 4, 3, 7], // -X
    [1, 5, 6, 1, 6, 2], // +X
    [3, 2, 6, 3, 6, 7], // +Y
    [4, 5, 1, 4, 1, 0], // -Y
  ];
  const out = new Float32Array(36 * 3);
  let k = 0;
  for (const f of faces) {
    for (const idx of f) {
      out[k++] = p[idx][0];
      out[k++] = p[idx][1];
      out[k++] = p[idx][2];
    }
  }
  return out;
}

function pickStarColor(intensity: number, rand: number): [number, number, number, number] {
  // Distribution from Sky.cpp updateStarsNormal/updateStarsTwinkle:
  // yellow 15%, white 40%, blue 25%, purple 20%.
  if (rand < 0.15) return [1.0, 0.80, 0.70, intensity];
  if (rand < 0.55) return [1.0, 1.0, 1.0, intensity];
  if (rand < 0.80) return [0.70, 0.80, 1.0, intensity];
  return [0.75, 0.50, 1.0, intensity];
}

export class SkyRenderer {
  private gl: WebGL2RenderingContext;
  private domeProgram: WebGLProgram;
  private starProgram: WebGLProgram;
  private domeVao: WebGLVertexArrayObject;
  private domeVbo: WebGLBuffer;
  private starNormalVao: WebGLVertexArrayObject | null = null;
  private starNormalVbo: WebGLBuffer | null = null;
  private starTwinkleVao: WebGLVertexArrayObject | null = null;
  private starTwinkleVbo: WebGLBuffer | null = null;

  private uDomeVP: WebGLUniformLocation | null;
  private uDomeCamPos: WebGLUniformLocation | null;
  private uDomeRadius: WebGLUniformLocation | null;
  private uSkyZenith: WebGLUniformLocation | null;
  private uSkyHorizon: WebGLUniformLocation | null;
  private uGroundColor: WebGLUniformLocation | null;
  private uSunDir: WebGLUniformLocation | null;
  private uSunColor: WebGLUniformLocation | null;
  private uMoonDir: WebGLUniformLocation | null;
  private uMoonColor: WebGLUniformLocation | null;
  private uDrawCelestial: WebGLUniformLocation | null;

  private uStarVP: WebGLUniformLocation | null;
  private uStarCamPos: WebGLUniformLocation | null;

  private skyColor: Vec3 = [0.54, 0.71, 0.90];
  private skyColor2: Vec3 = [0.78, 0.86, 0.96];
  private groundColor: Vec3 = [0.46, 0.50, 0.55];
  private sunPosition: Vec3 = normalizeVec3([0.55, 0.70, 0.45]);
  private sunColor: Vec3 = [1.0, 0.96, 0.88];
  private moonPosition: Vec3 = normalizeVec3([-0.55, -0.70, -0.45]);
  private moonColor: Vec3 = [0.72, 0.78, 0.90];
  private drawCelestialBodies = true;
  private starLight: SkyBrightness = SkyBrightness.None;
  private starsNormal: StarEntry[] = [];
  private starsTwinkle: StarEntry[] = [];
  private starTwinkleCounter = 0;

  constructor(gl: WebGL2RenderingContext) {
    this.gl = gl;
    this.domeProgram = createProgram(gl, SKY_DOME_VS, SKY_DOME_FS);
    this.starProgram = createProgram(gl, STAR_VS, STAR_FS);

    this.uDomeVP = gl.getUniformLocation(this.domeProgram, 'uViewProjection');
    this.uDomeCamPos = gl.getUniformLocation(this.domeProgram, 'uCameraPos');
    this.uDomeRadius = gl.getUniformLocation(this.domeProgram, 'uSkyRadius');
    this.uSkyZenith = gl.getUniformLocation(this.domeProgram, 'uSkyZenith');
    this.uSkyHorizon = gl.getUniformLocation(this.domeProgram, 'uSkyHorizon');
    this.uGroundColor = gl.getUniformLocation(this.domeProgram, 'uGroundColor');
    this.uSunDir = gl.getUniformLocation(this.domeProgram, 'uSunDir');
    this.uSunColor = gl.getUniformLocation(this.domeProgram, 'uSunColor');
    this.uMoonDir = gl.getUniformLocation(this.domeProgram, 'uMoonDir');
    this.uMoonColor = gl.getUniformLocation(this.domeProgram, 'uMoonColor');
    this.uDrawCelestial = gl.getUniformLocation(this.domeProgram, 'uDrawCelestial');

    this.uStarVP = gl.getUniformLocation(this.starProgram, 'uViewProjection');
    this.uStarCamPos = gl.getUniformLocation(this.starProgram, 'uCameraPos');

    const vao = gl.createVertexArray();
    const vbo = gl.createBuffer();
    if (!vao || !vbo) throw new Error('Failed to allocate sky cube buffers');
    this.domeVao = vao;
    this.domeVbo = vbo;

    gl.bindVertexArray(this.domeVao);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.domeVbo);
    gl.bufferData(gl.ARRAY_BUFFER, buildSkyCubeVertices(), gl.STATIC_DRAW);
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 12, 0);
    gl.bindVertexArray(null);

    this.update(
      {
        skyAmbient: [0.36, 0.56, 0.85],
        skyAmbient2: [0.76, 0.84, 0.94],
        sunPosition: normalizeVec3([0.55, 0.70, 0.45]),
        moonPosition: normalizeVec3([-0.55, -0.70, -0.45]),
        emissiveScale: 1.0,
      },
      3000,
      true,
    );
  }

  public update(
    lighting: SkyLightingParameters,
    starCount = 3000,
    drawCelestialBodies = true,
  ): void {
    this.skyColor = [lighting.skyAmbient[0], lighting.skyAmbient[1], lighting.skyAmbient[2]];
    this.skyColor2 = [lighting.skyAmbient2[0], lighting.skyAmbient2[1], lighting.skyAmbient2[2]];
    this.groundColor = [
      this.skyColor2[0] * 0.62,
      this.skyColor2[1] * 0.64,
      this.skyColor2[2] * 0.68,
    ];

    this.drawCelestialBodies = drawCelestialBodies;
    this.sunPosition = normalizeVec3(lighting.sunPosition);
    this.moonPosition = normalizeVec3(lighting.moonPosition);

    const emissive = lighting.emissiveScale ?? 1.0;
    const sunIntensity = emissive * 0.8 * clamp((this.sunPosition[1] + 0.1) * 10.0, 0.0, 1.0);
    this.sunColor = [sunIntensity * 1.05, sunIntensity * 0.97, sunIntensity * 0.86];

    const moonIntensity = Math.min(1.0 - this.skyColor[1] + 0.1, 1.0);
    this.moonColor = [moonIntensity * 0.82, moonIntensity * 0.88, moonIntensity];

    if (!drawCelestialBodies || starCount <= 0) {
      this.resetStars();
      this.starLight = SkyBrightness.None;
      return;
    }

    const oldStarLight = this.starLight;
    if (this.moonPosition[1] <= -0.3) {
      this.starLight = SkyBrightness.None;
    } else if (this.moonPosition[1] <= -0.1) {
      this.starLight = SkyBrightness.Dim;
    } else if (this.moonPosition[1] <= 0.2) {
      this.starLight = SkyBrightness.Dimmer;
    } else {
      this.starLight = SkyBrightness.Bright;
    }

    if (this.starsNormal.length + this.starsTwinkle.length !== starCount) {
      this.createStarField(starCount);
      this.updateStarsNormal();
      this.updateStarsTwinkle();
    } else if (oldStarLight !== this.starLight) {
      this.updateStarsNormal();
      this.updateStarsTwinkle();
    }
  }

  public prerender(): void {
    this.starTwinkleCounter++;
  }

  public render(camera: RenderCamera, drawStars = true): void {
    const gl = this.gl;

    if (this.starTwinkleCounter >= SKY_STAR_TWINKLE_RATE) {
      this.starTwinkleCounter = 0;
      if (this.starLight !== SkyBrightness.None && this.starsTwinkle.length > 0) {
        this.updateStarsTwinkle();
      }
    }

    const camPos = camera.getPosition();
    const vp = camera.getViewProjectionMatrix();

    gl.disable(gl.CULL_FACE);
    gl.depthMask(false);
    gl.depthFunc(gl.LEQUAL);
    gl.disable(gl.BLEND);

    gl.useProgram(this.domeProgram);
    gl.uniformMatrix4fv(this.uDomeVP, false, vp);
    gl.uniform3f(this.uDomeCamPos, camPos[0], camPos[1], camPos[2]);
    gl.uniform1f(this.uDomeRadius, SKY_SIZE);
    gl.uniform3f(this.uSkyZenith, this.skyColor[0], this.skyColor[1], this.skyColor[2]);
    gl.uniform3f(this.uSkyHorizon, this.skyColor2[0], this.skyColor2[1], this.skyColor2[2]);
    gl.uniform3f(this.uGroundColor, this.groundColor[0], this.groundColor[1], this.groundColor[2]);
    gl.uniform3f(this.uSunDir, this.sunPosition[0], this.sunPosition[1], this.sunPosition[2]);
    gl.uniform3f(this.uSunColor, this.sunColor[0], this.sunColor[1], this.sunColor[2]);
    gl.uniform3f(this.uMoonDir, this.moonPosition[0], this.moonPosition[1], this.moonPosition[2]);
    gl.uniform3f(this.uMoonColor, this.moonColor[0], this.moonColor[1], this.moonColor[2]);
    gl.uniform1f(this.uDrawCelestial, this.drawCelestialBodies ? 1.0 : 0.0);

    gl.bindVertexArray(this.domeVao);
    gl.drawArrays(gl.TRIANGLES, 0, 36);

    if (drawStars && this.starLight !== SkyBrightness.None) {
      gl.enable(gl.BLEND);
      gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA);
      gl.useProgram(this.starProgram);
      gl.uniformMatrix4fv(this.uStarVP, false, vp);
      gl.uniform3f(this.uStarCamPos, camPos[0], camPos[1], camPos[2]);

      if (this.starNormalVao && this.starsNormal.length > 0) {
        gl.bindVertexArray(this.starNormalVao);
        gl.drawArrays(gl.POINTS, 0, this.starsNormal.length);
      }
      if (this.starLight !== SkyBrightness.Dim && this.starTwinkleVao && this.starsTwinkle.length > 0) {
        gl.bindVertexArray(this.starTwinkleVao);
        gl.drawArrays(gl.POINTS, 0, this.starsTwinkle.length);
      }
      gl.disable(gl.BLEND);
    }

    gl.bindVertexArray(null);
    gl.depthMask(true);
    gl.enable(gl.CULL_FACE);
  }

  public getSunDirection(): Vec3 {
    return this.sunPosition;
  }

  public getSkyColor(): Vec3 {
    return this.skyColor;
  }

  public getHorizonColor(): Vec3 {
    return this.skyColor2;
  }

  private resetStars(): void {
    const gl = this.gl;
    if (this.starNormalVao) gl.deleteVertexArray(this.starNormalVao);
    if (this.starNormalVbo) gl.deleteBuffer(this.starNormalVbo);
    if (this.starTwinkleVao) gl.deleteVertexArray(this.starTwinkleVao);
    if (this.starTwinkleVbo) gl.deleteBuffer(this.starTwinkleVbo);
    this.starNormalVao = null;
    this.starNormalVbo = null;
    this.starTwinkleVao = null;
    this.starTwinkleVbo = null;
    this.starsNormal = [];
    this.starsTwinkle = [];
  }

  private createStarField(starCount: number): void {
    this.resetStars();
    const twinkleCount = Math.floor(starCount * SKY_STAR_TWINKLE_RATIO);
    const normalCount = starCount - twinkleCount;

    let seed = 1337;
    const rand = (): number => {
      seed = (seed * 1664525 + 1013904223) >>> 0;
      return seed / 4294967296;
    };

    const randomUnitVec3 = (): Vec3 => {
      const z = rand() * 2 - 1;
      const a = rand() * Math.PI * 2;
      const r = Math.sqrt(Math.max(0, 1 - z * z));
      return [r * Math.cos(a), z, r * Math.sin(a)];
    };

    for (let i = 0; i < normalCount; i++) {
      const r = randomUnitVec3();
      let intensity = 0.3 + rand() * 0.5;
      const tpos = Math.abs(r[1]);
      if (tpos < 0.15) intensity *= 0.6;
      else if (tpos < 0.3) intensity *= 0.75;
      else if (tpos < 0.6) intensity *= 0.9;
      intensity *= intensity;
      this.starsNormal.push({
        x: r[0] * SKY_STAR_DISTANCE,
        y: r[1] * SKY_STAR_DISTANCE,
        z: r[2] * SKY_STAR_DISTANCE,
        intensity,
      });
    }

    for (let i = 0; i < twinkleCount; i++) {
      const r = randomUnitVec3();
      r[1] = Math.abs(r[1]);
      let intensity = 0.2 + rand() * 0.5;
      const tpos = Math.abs(r[1]);
      if (tpos < 0.3) intensity *= 0.7;
      else if (tpos < 0.6) intensity *= 0.9;
      intensity *= intensity;
      this.starsTwinkle.push({
        x: r[0] * SKY_STAR_DISTANCE,
        y: r[1] * SKY_STAR_DISTANCE,
        z: r[2] * SKY_STAR_DISTANCE,
        intensity,
      });
    }

    const gl = this.gl;
    const initBuffer = (count: number, usage: number): { vao: WebGLVertexArrayObject; vbo: WebGLBuffer } => {
      const vao = gl.createVertexArray();
      const vbo = gl.createBuffer();
      if (!vao || !vbo) throw new Error('Failed to create star buffer');
      gl.bindVertexArray(vao);
      gl.bindBuffer(gl.ARRAY_BUFFER, vbo);
      gl.bufferData(gl.ARRAY_BUFFER, count * 7 * 4, usage);
      gl.enableVertexAttribArray(0);
      gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 28, 0);
      gl.enableVertexAttribArray(1);
      gl.vertexAttribPointer(1, 4, gl.FLOAT, false, 28, 12);
      gl.bindVertexArray(null);
      return { vao, vbo };
    };

    if (this.starsNormal.length > 0) {
      const b = initBuffer(this.starsNormal.length, gl.STATIC_DRAW);
      this.starNormalVao = b.vao;
      this.starNormalVbo = b.vbo;
    }
    if (this.starsTwinkle.length > 0) {
      const b = initBuffer(this.starsTwinkle.length, gl.DYNAMIC_DRAW);
      this.starTwinkleVao = b.vao;
      this.starTwinkleVbo = b.vbo;
    }
  }

  private updateStarsNormal(): void {
    if (!this.starNormalVbo || this.starsNormal.length === 0) return;
    const data = new Float32Array(this.starsNormal.length * 7);
    const mult =
      this.starLight === SkyBrightness.Bright ? 1.5
      : this.starLight === SkyBrightness.Dimmer ? 0.375
      : 0.6;

    for (let i = 0; i < this.starsNormal.length; i++) {
      const s = this.starsNormal[i];
      const [r, g, b, a] = pickStarColor(s.intensity * mult, Math.random());
      const off = i * 7;
      data[off + 0] = s.x;
      data[off + 1] = s.y;
      data[off + 2] = s.z;
      data[off + 3] = r;
      data[off + 4] = g;
      data[off + 5] = b;
      data[off + 6] = a;
    }

    const gl = this.gl;
    gl.bindBuffer(gl.ARRAY_BUFFER, this.starNormalVbo);
    gl.bufferSubData(gl.ARRAY_BUFFER, 0, data);
  }

  private updateStarsTwinkle(): void {
    if (!this.starTwinkleVbo || this.starsTwinkle.length === 0) return;
    const data = new Float32Array(this.starsTwinkle.length * 7);
    const brightFactor = this.starLight === SkyBrightness.Dimmer ? 0.5 : 1.0;

    for (let i = 0; i < this.starsTwinkle.length; i++) {
      const s = this.starsTwinkle[i];
      const randomBrightness = 0.3 + Math.random() * 1.4;
      const intensity = s.intensity * randomBrightness * brightFactor + 0.2;
      const [r, g, b, a] = pickStarColor(intensity, Math.random());
      const off = i * 7;
      data[off + 0] = s.x;
      data[off + 1] = s.y;
      data[off + 2] = s.z;
      data[off + 3] = r;
      data[off + 4] = g;
      data[off + 5] = b;
      data[off + 6] = a;
    }

    const gl = this.gl;
    gl.bindBuffer(gl.ARRAY_BUFFER, this.starTwinkleVbo);
    gl.bufferSubData(gl.ARRAY_BUFFER, 0, data);
  }

  public dispose(): void {
    const gl = this.gl;
    this.resetStars();
    gl.deleteVertexArray(this.domeVao);
    gl.deleteBuffer(this.domeVbo);
    gl.deleteProgram(this.domeProgram);
    gl.deleteProgram(this.starProgram);
  }
}
