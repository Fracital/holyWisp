// Ported from kiemfp-Roblox/Rendering/GfxCore/GL/ShaderGL.{h,cpp}

import { VertexLayout } from './geometry';
import type { ShaderGlobalConstant } from './types';

export interface SamplerEntry {
    readonly name: string;
    readonly slot: number;
}

export enum UniformType {
    Type_Unknown = 0,
    Type_Float = 1,
    Type_Float2 = 2,
    Type_Float3 = 3,
    Type_Float4 = 4,
    Type_Float4x4 = 5,
    Type_Count = 6,
}

export interface Uniform {
    readonly location: WebGLUniformLocation;
    readonly type: UniformType;
    readonly size: number;
    offset: number;
}

function compileShader(gl: WebGL2RenderingContext, source: string, type: number): WebGLShader {
    const id = gl.createShader(type);
    if (!id) {
        throw new Error('Failed to create WebGL shader');
    }

    gl.shaderSource(id, source);
    gl.compileShader(id);

    if (!gl.getShaderParameter(id, gl.COMPILE_STATUS)) {
        const infoLog = gl.getShaderInfoLog(id) ?? 'Unknown shader compile error';
        gl.deleteShader(id);
        throw new Error(infoLog);
    }

    return id;
}

function parseAttribs(source: string, prefix: string): number {
    const attribs = new Set<string>();
    let offset = 0;

    while (offset < source.length) {
        const start = source.indexOf(prefix, offset);
        if (start === -1) break;

        let eol = source.indexOf('\n', start);
        if (eol === -1) eol = source.length;

        offset = eol + 1;

        const semi = source.indexOf(';', start);
        const space = source.lastIndexOf(' ', eol);

        if (
            (start === 0 || source[start - 1] === '\n') &&
            semi !== -1 &&
            space !== -1 &&
            space < semi
        ) {
            attribs.add(source.slice(space + 1, semi).trim());
        }
    }

    let result = 0;
    for (let attr = 0; attr < 16; ++attr) {
        const name = VertexLayout.getShaderAttributeName(attr);
        if (name && attribs.has(name)) {
            result |= 1 << attr;
        }
    }
    return result;
}

function applyAttribs(gl: WebGL2RenderingContext, id: WebGLProgram, attribMask: number): void {
    for (let attr = 0; attr < 16; ++attr) {
        if (attribMask & (1 << attr)) {
            const name = VertexLayout.getShaderAttributeName(attr);
            if (name) {
                gl.bindAttribLocation(id, attr, name);
            }
        }
    }
}

function parseSamplers(source: string): SamplerEntry[] {
    const result: SamplerEntry[] = [];
    let offset = 0;

    while (offset < source.length) {
        const start = source.indexOf('//$$', offset);
        if (start === -1) break;

        const equals = source.indexOf('=', start);
        if (equals === -1) break;

        let end = source.indexOf('\n', equals);
        if (end === -1) end = source.length;

        const name = source.slice(start + 4, equals).trim();
        const value = source.slice(equals + 1, end).trim();

        if (value.length > 0 && value[0] === 's') {
            const slot = parseInt(value.slice(1), 10);
            if (!Number.isNaN(slot)) {
                result.push({ name, slot });
            }
        }

        offset = end + 1;
    }

    return result;
}

function getSamplerLocation(gl: WebGL2RenderingContext, id: WebGLProgram, name: string): WebGLUniformLocation | null {
    const loc = gl.getUniformLocation(id, name);
    if (loc !== null) return loc;
    return gl.getUniformLocation(id, `xlu_${name}`);
}

function applySamplers(gl: WebGL2RenderingContext, id: WebGLProgram, samplers: ReadonlyArray<SamplerEntry>): number {
    let mask = 0;
    gl.useProgram(id);

    for (let i = 0; i < samplers.length; ++i) {
        const location = getSamplerLocation(gl, id, samplers[i].name);
        if (location !== null) {
            gl.uniform1i(location, samplers[i].slot);
            mask |= 1 << samplers[i].slot;
        }
    }

    gl.useProgram(null);
    return mask;
}

function getUniformType(gl: WebGL2RenderingContext, type: number): UniformType {
    switch (type) {
        case gl.FLOAT:
            return UniformType.Type_Float;
        case gl.FLOAT_VEC2:
            return UniformType.Type_Float2;
        case gl.FLOAT_VEC3:
            return UniformType.Type_Float3;
        case gl.FLOAT_VEC4:
            return UniformType.Type_Float4;
        case gl.FLOAT_MAT4:
            return UniformType.Type_Float4x4;
        default:
            return UniformType.Type_Unknown;
    }
}

function extractUniforms(gl: WebGL2RenderingContext, id: WebGLProgram): Map<string, Uniform> {
    const uniformCount = gl.getProgramParameter(id, gl.ACTIVE_UNIFORMS) as number;
    const result = new Map<string, Uniform>();

    for (let i = 0; i < uniformCount; ++i) {
        const info = gl.getActiveUniform(id, i);
        if (!info) continue;

        const uniformType = getUniformType(gl, info.type);
        const location = gl.getUniformLocation(id, info.name);

        if (location !== null && uniformType !== UniformType.Type_Unknown) {
            let name = info.name;

            // Remove xlu_ prefix for entrypoint-local uniforms
            if (name.startsWith('xlu_')) {
                name = name.slice(4);
            }

            // Remove [0] from arrays
            const bracketIndex = name.indexOf('[');
            if (bracketIndex !== -1) {
                name = name.slice(0, bracketIndex);
            }

            result.set(name, {
                location,
                type: uniformType,
                size: info.size,
                offset: 0,
            });
        }
    }

    return result;
}

function transposeMatrix(
    dest: Float32Array,
    source: Float32Array,
    sourceOffset: number,
    lastColumn: Float32Array,
    lastColumnOffset: number
): void {
    dest[0] = source[sourceOffset + 0];
    dest[1] = source[sourceOffset + 4];
    dest[2] = source[sourceOffset + 8];
    dest[3] = lastColumn[lastColumnOffset + 0];
    dest[4] = source[sourceOffset + 1];
    dest[5] = source[sourceOffset + 5];
    dest[6] = source[sourceOffset + 9];
    dest[7] = lastColumn[lastColumnOffset + 1];
    dest[8] = source[sourceOffset + 2];
    dest[9] = source[sourceOffset + 6];
    dest[10] = source[sourceOffset + 10];
    dest[11] = lastColumn[lastColumnOffset + 2];
    dest[12] = source[sourceOffset + 3];
    dest[13] = source[sourceOffset + 7];
    dest[14] = source[sourceOffset + 11];
    dest[15] = lastColumn[lastColumnOffset + 3];
}

const IDENTITY_LAST_COLUMN = new Float32Array([0, 0, 0, 1]);

export class VertexShader {
    private readonly gl: WebGL2RenderingContext;
    private id: WebGLShader | null;
    private readonly attribMask: number;

    constructor(gl: WebGL2RenderingContext, source: string) {
        this.gl = gl;
        this.id = compileShader(gl, source, gl.VERTEX_SHADER);
        this.attribMask = parseAttribs(source, 'in ');
    }

    dispose(): void {
        if (this.id) {
            this.gl.deleteShader(this.id);
            this.id = null;
        }
    }

    getId(): WebGLShader | null {
        return this.id;
    }

    getAttribMask(): number {
        return this.attribMask;
    }
}

export class FragmentShader {
    private readonly gl: WebGL2RenderingContext;
    private id: WebGLShader | null;
    private readonly samplers: SamplerEntry[];

    constructor(gl: WebGL2RenderingContext, source: string) {
        this.gl = gl;
        this.id = compileShader(gl, source, gl.FRAGMENT_SHADER);
        this.samplers = parseSamplers(source);
    }

    dispose(): void {
        if (this.id) {
            this.gl.deleteShader(this.id);
            this.id = null;
        }
    }

    getId(): WebGLShader | null {
        return this.id;
    }

    getSamplers(): ReadonlyArray<SamplerEntry> {
        return this.samplers;
    }
}

export class ShaderProgram {
    private readonly gl: WebGL2RenderingContext;
    private id: WebGLProgram | null = null;
    readonly vertexShader: VertexShader;
    readonly fragmentShader: FragmentShader;

    private uniformWorldMatrix: WebGLUniformLocation | null = null;
    private uniformWorldMatrixArray: WebGLUniformLocation | null = null;

    private cachedGlobalVersion = 0;

    private readonly globalUniforms: Uniform[] = [];
    private readonly uniforms: Array<[string, Uniform]> = [];
    private readonly onInvalidateProgram?: () => void;

    private maxWorldTransforms = 0;
    private samplerMask = 0;

    private readonly scratchMatrix = new Float32Array(16);

    constructor(
        gl: WebGL2RenderingContext,
        vertexShader: VertexShader,
        fragmentShader: FragmentShader,
        globalConstants: ReadonlyArray<ShaderGlobalConstant> = [],
        onInvalidateProgram?: () => void
    ) {
        this.gl = gl;
        this.vertexShader = vertexShader;
        this.fragmentShader = fragmentShader;
        this.onInvalidateProgram = onInvalidateProgram;

        const vsId = vertexShader.getId();
        const fsId = fragmentShader.getId();
        if (!vsId || !fsId) {
            throw new Error('Cannot link shader program with disposed shader');
        }

        const program = gl.createProgram();
        if (!program) {
            throw new Error('Failed to create WebGL program');
        }
        this.id = program;

        gl.attachShader(program, vsId);
        gl.attachShader(program, fsId);

        // Setup attribute locations before linking
        applyAttribs(gl, program, vertexShader.getAttribMask());

        gl.linkProgram(program);

        if (!gl.getProgramParameter(program, gl.LINK_STATUS)) {
            const infoLog = gl.getProgramInfoLog(program) ?? 'Unknown shader link error';
            gl.deleteProgram(program);
            this.id = null;
            throw new Error(infoLog);
        }

        // Make sure the program uses correct sampler slot assignments
        // Note: this resets current program to null!
        this.onInvalidateProgram?.();

        this.samplerMask = applySamplers(gl, program, fragmentShader.getSamplers());

        const ctab = extractUniforms(gl, program);

        // Populate global constant table
        for (let i = 0; i < globalConstants.length; ++i) {
            const gc = globalConstants[i];
            const uniform = ctab.get(gc.name);
            if (uniform) {
                this.globalUniforms.push({
                    location: uniform.location,
                    type: uniform.type,
                    size: uniform.size,
                    offset: gc.offset,
                });
                ctab.delete(gc.name);
            }
        }

        // Populate world matrix information
        const worldMatrix = ctab.get('WorldMatrix');
        if (worldMatrix && worldMatrix.type === UniformType.Type_Float4x4) {
            this.uniformWorldMatrix = worldMatrix.location;
            this.maxWorldTransforms = 1;
            ctab.delete('WorldMatrix');
        }

        const worldMatrixArray = ctab.get('WorldMatrixArray');
        if (worldMatrixArray && worldMatrixArray.type === UniformType.Type_Float4) {
            this.uniformWorldMatrixArray = worldMatrixArray.location;
            this.maxWorldTransforms = Math.floor(worldMatrixArray.size / 3);
            ctab.delete('WorldMatrixArray');
        }

        // Populate remaining uniform table
        for (const entry of ctab.entries()) {
            this.uniforms.push(entry);
        }
    }

    dispose(): void {
        if (this.id) {
            this.gl.deleteProgram(this.id);
            this.id = null;
            this.onInvalidateProgram?.();
        }
    }

    getId(): WebGLProgram | null {
        return this.id;
    }

    getConstantHandle(name: string): number {
        for (let i = 0; i < this.uniforms.length; ++i) {
            if (this.uniforms[i][0] === name) {
                return i;
            }
        }
        return -1;
    }

    getMaxWorldTransforms(): number {
        return this.maxWorldTransforms;
    }

    getSamplerMask(): number {
        return this.samplerMask;
    }

    bind(
        globalData: ArrayBuffer,
        globalVersion: number,
        currentCached: ShaderProgram | null
    ): ShaderProgram {
        const gl = this.gl;

        if (currentCached !== this) {
            gl.useProgram(this.id);
        }

        if (this.cachedGlobalVersion !== globalVersion && globalData.byteLength > 0) {
            this.cachedGlobalVersion = globalVersion;

            for (let i = 0; i < this.globalUniforms.length; ++i) {
                const u = this.globalUniforms[i];
                const view = new Float32Array(globalData, u.offset);

                switch (u.type) {
                    case UniformType.Type_Float:
                        gl.uniform1f(u.location, view[0]);
                        break;
                    case UniformType.Type_Float2:
                        gl.uniform2fv(u.location, view.subarray(0, 2));
                        break;
                    case UniformType.Type_Float3:
                        gl.uniform3fv(u.location, view.subarray(0, 3));
                        break;
                    case UniformType.Type_Float4:
                        gl.uniform4fv(u.location, view.subarray(0, 4));
                        break;
                    case UniformType.Type_Float4x4:
                        transposeMatrix(this.scratchMatrix, view, 0, view, 12);
                        gl.uniformMatrix4fv(u.location, false, this.scratchMatrix);
                        break;
                    default:
                        break;
                }
            }
        }

        return this;
    }

    setWorldTransforms4x3(data: Float32Array, matrixCount: number): void {
        if (matrixCount === 0) return;
        const gl = this.gl;

        if (this.uniformWorldMatrix !== null) {
            transposeMatrix(this.scratchMatrix, data, 0, IDENTITY_LAST_COLUMN, 0);
            gl.uniformMatrix4fv(this.uniformWorldMatrix, false, this.scratchMatrix);
        }

        if (this.uniformWorldMatrixArray !== null) {
            gl.uniform4fv(this.uniformWorldMatrixArray, data.subarray(0, matrixCount * 12));
        }
    }

    setConstant(handle: number, data: Float32Array, vectorCount: number): void {
        if (handle < 0 || handle >= this.uniforms.length) return;
        const gl = this.gl;
        const u = this.uniforms[handle][1];

        switch (u.type) {
            case UniformType.Type_Float:
                gl.uniform1f(u.location, data[0]);
                break;
            case UniformType.Type_Float2:
                gl.uniform2fv(u.location, data.subarray(0, 2));
                break;
            case UniformType.Type_Float3:
                gl.uniform3fv(u.location, data.subarray(0, 3));
                break;
            case UniformType.Type_Float4:
                gl.uniform4fv(u.location, data.subarray(0, vectorCount * 4));
                break;
            case UniformType.Type_Float4x4:
                gl.uniformMatrix4fv(u.location, false, data.subarray(0, 16));
                break;
            default:
                break;
        }
    }

    setConstantDirect(name: string, data: Float32Array, vectorCount = 1): void {
        this.setConstant(this.getConstantHandle(name), data, vectorCount);
    }
}
