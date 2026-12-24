// Ported from /home/dev/src/kiemfp-Roblox/Rendering/GfxRender/AdornRender.h
// and AdornRender.cpp.
// Renders 3D line/wireframe adornments: selection boxes, orientation axes, and
// arbitrary line3d segments with optional always-on-top depth bypass.

import type { CFrame, RenderCamera, Vec3, Vec4 } from './camera';
import { createIdentityCFrame } from './camera';

interface LineCommand {
  p0: Vec3;
  p1: Vec3;
  color: Vec4;
  alwaysOnTop: boolean;
}

const ADORN_VS = `#version 300 es
precision highp float;

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec4 aColor;

uniform mat4 uViewProjection;

out vec4 vColor;

void main() {
  vColor = aColor;
  gl_Position = uViewProjection * vec4(aPosition, 1.0);
}
`;

const ADORN_FS = `#version 300 es
precision highp float;

in vec4 vColor;
out vec4 fragColor;

void main() {
  fragColor = vColor;
}
`;

function compileShader(gl: WebGL2RenderingContext, type: number, src: string): WebGLShader {
  const s = gl.createShader(type);
  if (!s) throw new Error('Failed to create adorn shader');
  gl.shaderSource(s, src);
  gl.compileShader(s);
  if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) {
    const info = gl.getShaderInfoLog(s) || 'Unknown shader compile error';
    gl.deleteShader(s);
    throw new Error(`Adorn shader compile error: ${info}`);
  }
  return s;
}

function createProgram(gl: WebGL2RenderingContext, vsSrc: string, fsSrc: string): WebGLProgram {
  const vs = compileShader(gl, gl.VERTEX_SHADER, vsSrc);
  const fs = compileShader(gl, gl.FRAGMENT_SHADER, fsSrc);
  const p = gl.createProgram();
  if (!p) throw new Error('Failed to create adorn program');
  gl.attachShader(p, vs);
  gl.attachShader(p, fs);
  gl.linkProgram(p);
  gl.deleteShader(vs);
  gl.deleteShader(fs);
  if (!gl.getProgramParameter(p, gl.LINK_STATUS)) {
    const info = gl.getProgramInfoLog(p) || 'Unknown program link error';
    gl.deleteProgram(p);
    throw new Error(`Adorn program link error: ${info}`);
  }
  return p;
}

function toWorld(cf: CFrame, p: Vec3): Vec3 {
  const r = cf.rotation;
  const t = cf.position;
  return [
    r[0] * p[0] + r[1] * p[1] + r[2] * p[2] + t[0],
    r[3] * p[0] + r[4] * p[1] + r[5] * p[2] + t[1],
    r[6] * p[0] + r[7] * p[1] + r[8] * p[2] + t[2],
  ];
}

export class AdornRender {
  private gl: WebGL2RenderingContext;
  private program: WebGLProgram;
  private vao: WebGLVertexArrayObject;
  private vbo: WebGLBuffer;
  private uVP: WebGLUniformLocation | null;

  private currentCFrame: CFrame = createIdentityCFrame();
  private linesDepth: LineCommand[] = [];
  private linesNoDepth: LineCommand[] = [];

  constructor(gl: WebGL2RenderingContext) {
    this.gl = gl;
    this.program = createProgram(gl, ADORN_VS, ADORN_FS);
    this.uVP = gl.getUniformLocation(this.program, 'uViewProjection');

    const vao = gl.createVertexArray();
    const vbo = gl.createBuffer();
    if (!vao || !vbo) throw new Error('Failed to create adorn buffers');
    this.vao = vao;
    this.vbo = vbo;

    gl.bindVertexArray(this.vao);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.vbo);
    gl.enableVertexAttribArray(0);
    gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 28, 0);
    gl.enableVertexAttribArray(1);
    gl.vertexAttribPointer(1, 4, gl.FLOAT, false, 28, 12);
    gl.bindVertexArray(null);
  }

  public setObjectToWorldMatrix(cframe: CFrame): void {
    this.currentCFrame = cframe;
  }

  public line3d(startPoint: Vec3, endPoint: Vec3, color: Vec4, alwaysOnTop = false): void {
    const cmd: LineCommand = {
      p0: toWorld(this.currentCFrame, startPoint),
      p1: toWorld(this.currentCFrame, endPoint),
      color,
      alwaysOnTop,
    };
    if (alwaysOnTop) this.linesNoDepth.push(cmd);
    else this.linesDepth.push(cmd);
  }

  public boxWireframe(
    cframe: CFrame,
    size: Vec3,
    color: Vec4 = [0.05, 0.65, 1.0, 1.0],
    alwaysOnTop = true,
  ): void {
    const prev = this.currentCFrame;
    this.currentCFrame = cframe;
    const hx = size[0] * 0.5;
    const hy = size[1] * 0.5;
    const hz = size[2] * 0.5;
    const c: Vec3[] = [
      [-hx, -hy, -hz], [hx, -hy, -hz], [hx, -hy, hz], [-hx, -hy, hz],
      [-hx, hy, -hz],  [hx, hy, -hz],  [hx, hy, hz],  [-hx, hy, hz],
    ];
    const edges: [number, number][] = [
      [0, 1], [1, 2], [2, 3], [3, 0],
      [4, 5], [5, 6], [6, 7], [7, 4],
      [0, 4], [1, 5], [2, 6], [3, 7],
    ];
    for (const [a, b] of edges) {
      this.line3d(c[a], c[b], color, alwaysOnTop);
    }
    this.currentCFrame = prev;
  }

  public axes(
    scale = 4.0,
    xColor: Vec4 = [1, 0.2, 0.2, 1],
    yColor: Vec4 = [0.2, 0.9, 0.2, 1],
    zColor: Vec4 = [0.2, 0.45, 1, 1],
    alwaysOnTop = true,
  ): void {
    this.line3d([0, 0, 0], [scale, 0, 0], xColor, alwaysOnTop);
    this.line3d([0, 0, 0], [0, scale, 0], yColor, alwaysOnTop);
    this.line3d([0, 0, 0], [0, 0, scale], zColor, alwaysOnTop);
  }

  private drawLineList(camera: RenderCamera, list: LineCommand[], depthTest: boolean): number {
    if (list.length === 0) return 0;

    const data = new Float32Array(list.length * 14);
    for (let i = 0; i < list.length; i++) {
      const l = list[i];
      const off = i * 14;
      data[off + 0] = l.p0[0];
      data[off + 1] = l.p0[1];
      data[off + 2] = l.p0[2];
      data[off + 3] = l.color[0];
      data[off + 4] = l.color[1];
      data[off + 5] = l.color[2];
      data[off + 6] = l.color[3];

      data[off + 7] = l.p1[0];
      data[off + 8] = l.p1[1];
      data[off + 9] = l.p1[2];
      data[off + 10] = l.color[0];
      data[off + 11] = l.color[1];
      data[off + 12] = l.color[2];
      data[off + 13] = l.color[3];
    }

    const gl = this.gl;
    if (depthTest) {
      gl.enable(gl.DEPTH_TEST);
      gl.depthFunc(gl.LEQUAL);
    } else {
      gl.disable(gl.DEPTH_TEST);
    }
    gl.depthMask(false);
    gl.enable(gl.BLEND);
    gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA);

    gl.useProgram(this.program);
    gl.uniformMatrix4fv(this.uVP, false, camera.getViewProjectionMatrix());

    gl.bindVertexArray(this.vao);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.vbo);
    gl.bufferData(gl.ARRAY_BUFFER, data, gl.DYNAMIC_DRAW);
    gl.drawArrays(gl.LINES, 0, list.length * 2);
    gl.bindVertexArray(null);

    gl.disable(gl.BLEND);
    gl.enable(gl.DEPTH_TEST);
    gl.depthMask(true);
    return 1;
  }

  public render(camera: RenderCamera): number {
    let batches = 0;
    batches += this.drawLineList(camera, this.linesDepth, true);
    batches += this.drawLineList(camera, this.linesNoDepth, false);
    return batches;
  }

  public finishRenderPass(): void {
    this.linesDepth.length = 0;
    this.linesNoDepth.length = 0;
  }

  public dispose(): void {
    const gl = this.gl;
    gl.deleteVertexArray(this.vao);
    gl.deleteBuffer(this.vbo);
    gl.deleteProgram(this.program);
  }
}
