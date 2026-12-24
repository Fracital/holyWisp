// Ported from kiemfp-Roblox/Rendering/GfxCore/GL/GeometryGL.{h,cpp}

import {
    BufferUsage,
    Format,
    LockMode,
    Primitive,
    Semantic,
    type VertexLayoutElement,
} from './types';

interface VertexFormatGL {
    readonly size: number;
    readonly type: number;
    readonly normalized: boolean;
}

const VERTEX_ATTRIBUTE_NAMES: ReadonlyArray<string> = [
    'vertex',
    'normal',
    'colour',
    'secondary_colour',
    'uv0',
    'uv1',
    'uv2',
    'uv3',
    'uv4',
    'uv5',
    'uv6',
    'uv7',
];

export function getVertexAttributeGL(semantic: Semantic, index: number): number {
    switch (semantic) {
        case Semantic.Semantic_Position:
            if (index !== 0) throw new Error(`Invalid position semantic index: ${index}`);
            return 0;
        case Semantic.Semantic_Normal:
            if (index !== 0) throw new Error(`Invalid normal semantic index: ${index}`);
            return 1;
        case Semantic.Semantic_Color:
            if (index < 0 || index >= 2) throw new Error(`Invalid color semantic index: ${index}`);
            return 2 + index;
        case Semantic.Semantic_Texture:
            if (index < 0 || index >= 8) throw new Error(`Invalid texture semantic index: ${index}`);
            return 4 + index;
        default:
            throw new Error(`Invalid vertex semantic: ${semantic}`);
    }
}

function getBufferUsageGL(gl: WebGL2RenderingContext, usage: BufferUsage): number {
    return usage === BufferUsage.Usage_Dynamic ? gl.DYNAMIC_DRAW : gl.STATIC_DRAW;
}

function getVertexFormatGL(gl: WebGL2RenderingContext, format: Format): VertexFormatGL {
    switch (format) {
        case Format.Format_Float1:
            return { size: 1, type: gl.FLOAT, normalized: false };
        case Format.Format_Float2:
            return { size: 2, type: gl.FLOAT, normalized: false };
        case Format.Format_Float3:
            return { size: 3, type: gl.FLOAT, normalized: false };
        case Format.Format_Float4:
            return { size: 4, type: gl.FLOAT, normalized: false };
        case Format.Format_Short2:
            return { size: 2, type: gl.SHORT, normalized: false };
        case Format.Format_Short4:
            return { size: 4, type: gl.SHORT, normalized: false };
        case Format.Format_UByte4:
            return { size: 4, type: gl.UNSIGNED_BYTE, normalized: false };
        case Format.Format_Color:
            return { size: 4, type: gl.UNSIGNED_BYTE, normalized: true };
        default:
            throw new Error(`Invalid vertex format: ${format}`);
    }
}

export function getGeometryPrimitiveGL(gl: WebGL2RenderingContext, primitive: Primitive): number {
    switch (primitive) {
        case Primitive.Primitive_Triangles:
            return gl.TRIANGLES;
        case Primitive.Primitive_Lines:
            return gl.LINES;
        case Primitive.Primitive_Points:
            return gl.POINTS;
        case Primitive.Primitive_TriangleStrip:
            return gl.TRIANGLE_STRIP;
        default:
            throw new Error(`Invalid geometry primitive: ${primitive}`);
    }
}

export class VertexLayout {
    readonly elements: ReadonlyArray<VertexLayoutElement>;

    static getShaderAttributeName(id: number): string | null {
        return id >= 0 && id < VERTEX_ATTRIBUTE_NAMES.length ? VERTEX_ATTRIBUTE_NAMES[id] : null;
    }

    constructor(elements: ReadonlyArray<VertexLayoutElement>) {
        this.elements = elements.slice();
    }

    getElements(): ReadonlyArray<VertexLayoutElement> {
        return this.elements;
    }
}

class GeometryBufferGL {
    protected readonly gl: WebGL2RenderingContext;
    protected readonly target: number;
    protected readonly elementSize: number;
    protected readonly elementCount: number;
    protected readonly usage: BufferUsage;
    protected id: WebGLBuffer | null = null;
    private lockedBuffer: Uint8Array | null = null;

    constructor(
        gl: WebGL2RenderingContext,
        elementSize: number,
        elementCount: number,
        usage: BufferUsage,
        target: number
    ) {
        this.gl = gl;
        this.elementSize = elementSize;
        this.elementCount = elementCount;
        this.usage = usage;
        this.target = target;
        this.create();
    }

    protected create(): void {
        const buf = this.gl.createBuffer();
        if (!buf) {
            throw new Error('Failed to create WebGL buffer');
        }
        this.id = buf;
        this.gl.bindBuffer(this.target, buf);
        this.gl.bufferData(this.target, this.elementSize * this.elementCount, getBufferUsageGL(this.gl, this.usage));
    }

    dispose(): void {
        if (this.lockedBuffer) {
            throw new Error('Cannot dispose a locked GeometryBuffer');
        }
        if (this.id) {
            this.gl.deleteBuffer(this.id);
            this.id = null;
        }
    }

    lock(_mode: LockMode = LockMode.Lock_Normal): Uint8Array {
        if (this.lockedBuffer) {
            throw new Error('GeometryBuffer is already locked');
        }
        this.lockedBuffer = new Uint8Array(this.elementSize * this.elementCount);
        return this.lockedBuffer;
    }

    unlock(): void {
        if (!this.lockedBuffer) {
            throw new Error('GeometryBuffer is not locked');
        }
        this.gl.bindBuffer(this.target, this.id);
        this.gl.bufferSubData(this.target, 0, this.lockedBuffer);
        this.lockedBuffer = null;
    }

    upload(offset: number, data: ArrayBufferView | ArrayBuffer, size?: number): void {
        if (this.lockedBuffer) {
            throw new Error('Cannot upload to a locked GeometryBuffer');
        }
        const totalBytes = this.elementSize * this.elementCount;
        const view =
            data instanceof ArrayBuffer
                ? new Uint8Array(data, 0, size ?? data.byteLength)
                : new Uint8Array(data.buffer, data.byteOffset, size ?? data.byteLength);

        if (offset + view.byteLength > totalBytes) {
            throw new Error(`Buffer upload out of bounds: ${offset} + ${view.byteLength} > ${totalBytes}`);
        }
        this.gl.bindBuffer(this.target, this.id);
        this.gl.bufferSubData(this.target, offset, view);
    }

    getId(): WebGLBuffer | null {
        return this.id;
    }

    getElementSize(): number {
        return this.elementSize;
    }

    getElementCount(): number {
        return this.elementCount;
    }
}

export class VertexBuffer extends GeometryBufferGL {
    constructor(
        gl: WebGL2RenderingContext,
        elementSize: number,
        elementCount: number,
        usage: BufferUsage
    ) {
        super(gl, elementSize, elementCount, usage, gl.ARRAY_BUFFER);
    }
}

export class IndexBuffer extends GeometryBufferGL {
    constructor(
        gl: WebGL2RenderingContext,
        elementSize: number,
        elementCount: number,
        usage: BufferUsage
    ) {
        if (elementSize !== 2 && elementSize !== 4) {
            throw new Error(`Invalid element size: ${elementSize}`);
        }
        super(gl, elementSize, elementCount, usage, gl.ELEMENT_ARRAY_BUFFER);
    }
}

export class Geometry {
    private readonly gl: WebGL2RenderingContext;
    readonly layout: VertexLayout;
    readonly vertexBuffers: ReadonlyArray<VertexBuffer>;
    readonly indexBuffer: IndexBuffer | null;
    readonly baseVertexIndex: number;
    private id: WebGLVertexArrayObject | null = null;
    private readonly indexElementSize: number;

    constructor(
        gl: WebGL2RenderingContext,
        layout: VertexLayout,
        vertexBuffers: ReadonlyArray<VertexBuffer>,
        indexBuffer: IndexBuffer | null,
        baseVertexIndex = 0
    ) {
        this.gl = gl;
        this.layout = layout;
        this.vertexBuffers = vertexBuffers.slice();
        this.indexBuffer = indexBuffer;
        this.baseVertexIndex = baseVertexIndex;
        this.indexElementSize = indexBuffer ? indexBuffer.getElementSize() : 0;

        const vao = gl.createVertexArray();
        if (vao) {
            this.id = vao;
            gl.bindVertexArray(vao);
            this.bindArrays();
            gl.bindVertexArray(null);
        }
    }

    dispose(): void {
        if (this.id) {
            this.gl.deleteVertexArray(this.id);
            this.id = null;
        }
    }

    getId(): WebGLVertexArrayObject | null {
        return this.id;
    }

    draw(primitive: Primitive, offset: number, count: number): void {
        const gl = this.gl;
        let mask = 0;

        if (this.id) {
            gl.bindVertexArray(this.id);
        } else {
            mask = this.bindArrays();
        }

        const mode = getGeometryPrimitiveGL(gl, primitive);

        if (this.indexBuffer) {
            const indexType = this.indexElementSize === 2 ? gl.UNSIGNED_SHORT : gl.UNSIGNED_INT;
            gl.drawElements(mode, count, indexType, offset * this.indexElementSize);
        } else {
            gl.drawArrays(mode, offset, count);
        }

        if (this.id) {
            gl.bindVertexArray(null);
        } else {
            this.unbindArrays(mask);
        }
    }

    private bindArrays(): number {
        const gl = this.gl;
        let mask = 0;
        let vbId: WebGLBuffer | null = null;

        const elements = this.layout.getElements();
        for (let i = 0; i < elements.length; ++i) {
            const e = elements[i];
            const index = getVertexAttributeGL(e.semantic, e.semanticIndex);
            const vb = this.vertexBuffers[e.stream];
            if (!vb) {
                throw new Error(`Vertex buffer stream ${e.stream} out of range`);
            }
            const stride = vb.getElementSize();
            if (e.offset >= stride) {
                throw new Error(`Vertex attribute offset ${e.offset} >= stride ${stride}`);
            }
            const byteOffset = e.offset + stride * this.baseVertexIndex;
            const formatGL = getVertexFormatGL(gl, e.format);

            const currentId = vb.getId();
            if (vbId !== currentId) {
                vbId = currentId;
                gl.bindBuffer(gl.ARRAY_BUFFER, vbId);
            }

            gl.enableVertexAttribArray(index);
            gl.vertexAttribPointer(index, formatGL.size, formatGL.type, formatGL.normalized, stride, byteOffset);
            mask |= 1 << index;
        }

        if (this.indexBuffer) {
            gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, this.indexBuffer.getId());
        }

        return mask;
    }

    private unbindArrays(mask: number): void {
        for (let i = 0; i < 16; ++i) {
            if (mask & (1 << i)) {
                this.gl.disableVertexAttribArray(i);
            }
        }
    }
}

export class GeometryBatch {
    readonly geometry: Geometry;
    readonly primitive: Primitive;
    readonly offset: number;
    readonly count: number;
    readonly indexRangeBegin: number;
    readonly indexRangeEnd: number;

    constructor(
        geometry: Geometry,
        primitive: Primitive,
        offset: number,
        count: number,
        indexRangeBegin: number,
        indexRangeEnd: number
    ) {
        this.geometry = geometry;
        this.primitive = primitive;
        this.offset = offset;
        this.count = count;
        this.indexRangeBegin = indexRangeBegin;
        this.indexRangeEnd = indexRangeEnd;
    }
}
