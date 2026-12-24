// Ported from kiemfp-Roblox/Rendering/GfxCore/GL/{DeviceGL.h,DeviceGL.cpp,DeviceContextGL.cpp}

import { Framebuffer, Renderbuffer } from './framebuffer';
import { Geometry, GeometryBatch, IndexBuffer, VertexBuffer, VertexLayout } from './geometry';
import { FragmentShader, ShaderProgram, VertexShader } from './shader';
import { Texture } from './texture';
import {
    BlendFactor,
    BlendMode,
    BlendState,
    BufferMask,
    BufferUsage,
    ColorMask,
    CompareFunction,
    CullMode,
    DepthState,
    Primitive,
    RasterizerState,
    SamplerFilter,
    SamplerState,
    StencilMode,
    TextureFormat,
    TextureType,
    TextureUsage,
    type DeviceCapsGL,
    type DeviceStats,
    type ShaderGlobalConstant,
    type VertexLayoutElement,
} from './types';

function getCullModeGL(gl: WebGL2RenderingContext, mode: CullMode): number {
    switch (mode) {
        case CullMode.Cull_Back:
            return gl.BACK;
        case CullMode.Cull_Front:
            return gl.FRONT;
        default:
            return gl.NONE;
    }
}

function getBlendFactorGL(gl: WebGL2RenderingContext, factor: BlendFactor): number {
    switch (factor) {
        case BlendFactor.Factor_One:
            return gl.ONE;
        case BlendFactor.Factor_Zero:
            return gl.ZERO;
        case BlendFactor.Factor_DstColor:
            return gl.DST_COLOR;
        case BlendFactor.Factor_SrcAlpha:
            return gl.SRC_ALPHA;
        case BlendFactor.Factor_InvSrcAlpha:
            return gl.ONE_MINUS_SRC_ALPHA;
        case BlendFactor.Factor_DstAlpha:
            return gl.DST_ALPHA;
        case BlendFactor.Factor_InvDstAlpha:
            return gl.ONE_MINUS_DST_ALPHA;
        default:
            return gl.ONE;
    }
}

function getDepthFuncGL(gl: WebGL2RenderingContext, fn: CompareFunction): number {
    switch (fn) {
        case CompareFunction.Function_Always:
            return gl.ALWAYS;
        case CompareFunction.Function_Less:
            return gl.LESS;
        case CompareFunction.Function_LessEqual:
            return gl.LEQUAL;
        default:
            return gl.ALWAYS;
    }
}

function createDeviceCaps(gl: WebGL2RenderingContext): DeviceCapsGL {
    const texSize = (gl.getParameter(gl.MAX_TEXTURE_SIZE) as number) || 4096;
    const stencilBits = (gl.getParameter(gl.STENCIL_BITS) as number) || 0;
    const drawBuffers = (gl.getParameter(gl.MAX_DRAW_BUFFERS) as number) || 1;
    const samples = (gl.getParameter(gl.MAX_SAMPLES) as number) || 1;
    const maxTexUnits = Math.min(16, (gl.getParameter(gl.MAX_TEXTURE_IMAGE_UNITS) as number) || 8);

    const anisoExt = gl.getExtension('EXT_texture_filter_anisotropic');
    const maxAnisotropy = anisoExt
        ? (gl.getParameter(anisoExt.MAX_TEXTURE_MAX_ANISOTROPY_EXT) as number) || 1
        : 1;

    return {
        supportsFramebuffer: true,
        supportsShaders: true,
        supportsFFP: false,
        supportsStencil: stencilBits >= 8,
        supportsIndex32: true,

        supportsTextureDXT: gl.getExtension('WEBGL_compressed_texture_s3tc') !== null,
        supportsTexturePVR: gl.getExtension('WEBGL_compressed_texture_pvrtc') !== null,
        supportsTextureHalfFloat: true,
        supportsTexture3D: true,
        supportsTextureNPOT: true,
        supportsTextureETC1: gl.getExtension('WEBGL_compressed_texture_etc1') !== null,

        supportsTexturePartialMipChain: true,

        maxDrawBuffers: drawBuffers,
        maxSamples: samples,
        maxTextureSize: texSize,
        maxTextureUnits: maxTexUnits,

        colorOrderBGR: false,
        needsHalfPixelOffset: false,
        requiresRenderTargetFlipping: true,

        retina: typeof window !== 'undefined' ? window.devicePixelRatio > 1 : false,

        ext3: true,
        extVertexArrayObject: true,
        extTextureStorage: true,
        extMapBuffer: false,
        extMapBufferRange: false,
        extTimerQuery: gl.getExtension('EXT_disjoint_timer_query_webgl2') !== null,
        extDebugMarkers: false,
        extSync: true,
        extAnisotropy: anisoExt !== null,
        maxAnisotropy,
    };
}

export class DeviceContext {
    private readonly gl: WebGL2RenderingContext;
    private readonly device: Device;

    private globalData = new ArrayBuffer(0);
    private globalDataBytes = new Uint8Array(0);
    private globalDataVersion = 0;

    private defaultAnisotropy = 1;

    private cachedProgram: ShaderProgram | null = null;
    private readonly cachedTextures: Array<Texture | null> = new Array(16).fill(null);

    private cachedRasterizerState: RasterizerState = new RasterizerState(CullMode.Cull_None);
    private cachedBlendState: BlendState = new BlendState(BlendMode.Mode_None);
    private cachedDepthState: DepthState = new DepthState(CompareFunction.Function_Always, false);

    constructor(gl: WebGL2RenderingContext, device: Device) {
        this.gl = gl;
        this.device = device;
    }

    defineGlobalConstants(dataSize: number): void {
        if (dataSize <= 0) {
            throw new Error(`Invalid global constants size: ${dataSize}`);
        }
        this.globalData = new ArrayBuffer(dataSize);
        this.globalDataBytes = new Uint8Array(this.globalData);
    }

    clearStates(): void {
        const gl = this.gl;

        gl.bindFramebuffer(gl.FRAMEBUFFER, null);

        this.cachedProgram = null;
        gl.useProgram(null);

        for (let i = 0; i < this.cachedTextures.length; ++i) {
            this.cachedTextures[i] = null;
        }

        // Sentinel Count values guarantee a cache miss on the next state set
        this.cachedRasterizerState = new RasterizerState(CullMode.Cull_Count);
        this.cachedBlendState = new BlendState(BlendMode.Mode_Count);
        this.cachedDepthState = new DepthState(CompareFunction.Function_Count, false);
    }

    invalidateCachedProgram(): void {
        this.cachedProgram = null;
    }

    invalidateCachedTexture(texture: Texture): void {
        for (let stage = 0; stage < this.cachedTextures.length; ++stage) {
            if (this.cachedTextures[stage] === texture) {
                this.cachedTextures[stage] = null;
            }
        }
    }

    invalidateCachedTextureStage(stage: number): void {
        if (stage >= 0 && stage < this.cachedTextures.length) {
            this.cachedTextures[stage] = null;
        }
    }

    setDefaultAnisotropy(value: number): void {
        this.defaultAnisotropy = Math.max(1, value);
    }

    updateGlobalConstants(data: ArrayBufferView | ArrayBuffer): void {
        const src =
            data instanceof ArrayBuffer
                ? new Uint8Array(data)
                : new Uint8Array(data.buffer, data.byteOffset, data.byteLength);

        if (src.byteLength !== this.globalDataBytes.byteLength) {
            throw new Error(
                `Global constants size mismatch: got ${src.byteLength}, expected ${this.globalDataBytes.byteLength}`
            );
        }
        this.globalDataBytes.set(src);
        this.globalDataVersion++;
    }

    bindFramebuffer(buffer: Framebuffer): void {
        const gl = this.gl;
        gl.bindFramebuffer(gl.FRAMEBUFFER, buffer.getId());
        gl.viewport(0, 0, buffer.getWidth(), buffer.getHeight());

        if (buffer.isDefaultFramebuffer()) {
            gl.drawBuffers([gl.BACK]);
        } else {
            const count = buffer.getDrawBuffers();
            const buffers: number[] = [];
            for (let i = 0; i < count; ++i) {
                buffers.push(gl.COLOR_ATTACHMENT0 + i);
            }
            gl.drawBuffers(buffers);
        }
    }

    clearFramebuffer(
        mask: number,
        color: readonly [number, number, number, number] | Float32Array,
        depth: number,
        stencil: number
    ): void {
        const gl = this.gl;
        let maskGL = 0;

        if (mask & BufferMask.Buffer_Color) {
            // Need color writes for color clear to work
            this.setBlendState(new BlendState(BlendMode.Mode_None, ColorMask.Color_All));
            maskGL |= gl.COLOR_BUFFER_BIT;
            gl.clearColor(color[0], color[1], color[2], color[3]);
        }

        if (mask & BufferMask.Buffer_Depth) {
            // Need depth writes for depth clear to work
            this.setDepthState(new DepthState(CompareFunction.Function_Always, true));
            maskGL |= gl.DEPTH_BUFFER_BIT;
            gl.clearDepth(depth);
        }

        if (mask & BufferMask.Buffer_Stencil) {
            // Need stencil writes for stencil clear to work
            gl.stencilMask(0xffffffff);
            maskGL |= gl.STENCIL_BUFFER_BIT;
            gl.clearStencil(stencil);
        }

        if (maskGL !== 0) {
            gl.clear(maskGL);
        }
    }

    copyFramebuffer(buffer: Framebuffer, texture: Texture): void {
        if (texture.type !== TextureType.Type_2D) {
            throw new Error('copyFramebuffer requires a 2D texture');
        }
        const gl = this.gl;
        this.invalidateCachedTextureStage(0);

        const oldFb = gl.getParameter(gl.FRAMEBUFFER_BINDING) as WebGLFramebuffer | null;
        gl.bindFramebuffer(gl.FRAMEBUFFER, buffer.getId());
        gl.activeTexture(gl.TEXTURE0);
        gl.bindTexture(gl.TEXTURE_2D, texture.getId());
        gl.readBuffer(buffer.isDefaultFramebuffer() ? gl.BACK : gl.COLOR_ATTACHMENT0);
        gl.copyTexSubImage2D(gl.TEXTURE_2D, 0, 0, 0, 0, 0, texture.width, texture.height);
        gl.bindTexture(gl.TEXTURE_2D, null);
        gl.bindFramebuffer(gl.FRAMEBUFFER, oldFb);
    }

    resolveFramebuffer(msaaBuffer: Framebuffer, buffer: Framebuffer, mask: number): void {
        const gl = this.gl;
        const oldFb = gl.getParameter(gl.FRAMEBUFFER_BINDING) as WebGLFramebuffer | null;

        gl.bindFramebuffer(gl.READ_FRAMEBUFFER, msaaBuffer.getId());
        gl.bindFramebuffer(gl.DRAW_FRAMEBUFFER, buffer.getId());

        const w = buffer.getWidth();
        const h = buffer.getHeight();

        if (mask & BufferMask.Buffer_Color) {
            gl.readBuffer(gl.COLOR_ATTACHMENT0);
            gl.blitFramebuffer(0, 0, w, h, 0, 0, w, h, gl.COLOR_BUFFER_BIT, gl.LINEAR);
        }

        if (mask & (BufferMask.Buffer_Depth | BufferMask.Buffer_Stencil)) {
            let maskGL = 0;
            if (mask & BufferMask.Buffer_Depth) maskGL |= gl.DEPTH_BUFFER_BIT;
            if (mask & BufferMask.Buffer_Stencil) maskGL |= gl.STENCIL_BUFFER_BIT;
            gl.blitFramebuffer(0, 0, w, h, 0, 0, w, h, maskGL, gl.NEAREST);
        }

        gl.bindFramebuffer(gl.FRAMEBUFFER, oldFb);
    }

    discardFramebuffer(buffer: Framebuffer, mask: number): void {
        const gl = this.gl;
        const attachments: number[] = [];

        if (mask & BufferMask.Buffer_Color) {
            const count = buffer.isDefaultFramebuffer() ? 1 : buffer.getDrawBuffers();
            if (buffer.isDefaultFramebuffer()) {
                attachments.push(gl.COLOR);
            } else {
                for (let i = 0; i < count; ++i) {
                    attachments.push(gl.COLOR_ATTACHMENT0 + i);
                }
            }
        }
        if (mask & BufferMask.Buffer_Depth) {
            attachments.push(buffer.isDefaultFramebuffer() ? gl.DEPTH : gl.DEPTH_ATTACHMENT);
        }
        if (mask & BufferMask.Buffer_Stencil) {
            attachments.push(buffer.isDefaultFramebuffer() ? gl.STENCIL : gl.STENCIL_ATTACHMENT);
        }

        if (attachments.length > 0) {
            const oldFb = gl.getParameter(gl.FRAMEBUFFER_BINDING) as WebGLFramebuffer | null;
            gl.bindFramebuffer(gl.FRAMEBUFFER, buffer.getId());
            gl.invalidateFramebuffer(gl.FRAMEBUFFER, attachments);
            gl.bindFramebuffer(gl.FRAMEBUFFER, oldFb);
        }
    }

    bindProgram(program: ShaderProgram): void {
        this.cachedProgram = program.bind(this.globalData, this.globalDataVersion, this.cachedProgram);
    }

    setWorldTransforms4x3(data: Float32Array, matrixCount: number): void {
        this.cachedProgram?.setWorldTransforms4x3(data, matrixCount);
    }

    setConstant(handle: number, data: Float32Array, vectorCount: number): void {
        this.cachedProgram?.setConstant(handle, data, vectorCount);
    }

    bindTexture(stage: number, texture: Texture, state: SamplerState): void {
        const caps = this.device.getCaps();
        if (stage < 0 || stage >= caps.maxTextureUnits || stage >= this.cachedTextures.length) {
            throw new Error(`Texture stage ${stage} out of range`);
        }

        const realState =
            state.getFilter() === SamplerFilter.Filter_Anisotropic && state.getAnisotropy() === 0
                ? new SamplerState(state.getFilter(), state.getAddress(), this.defaultAnisotropy)
                : state;

        this.cachedTextures[stage] = texture.bind(stage, realState, this.cachedTextures[stage]);
    }

    setRasterizerState(state: RasterizerState): void {
        if (this.cachedRasterizerState.equals(state)) return;
        this.cachedRasterizerState = state;
        const gl = this.gl;

        if (state.getCullMode() === CullMode.Cull_None) {
            gl.disable(gl.CULL_FACE);
        } else {
            gl.enable(gl.CULL_FACE);
            gl.cullFace(getCullModeGL(gl, state.getCullMode()));
        }

        const bias = state.getDepthBias();
        if (bias === 0) {
            gl.disable(gl.POLYGON_OFFSET_FILL);
        } else {
            const slopeBias = bias / 32.0;
            gl.enable(gl.POLYGON_OFFSET_FILL);
            gl.polygonOffset(slopeBias, bias);
        }
    }

    setBlendState(state: BlendState): void {
        if (this.cachedBlendState.equals(state)) return;
        this.cachedBlendState = state;
        const gl = this.gl;

        const colorMask = state.getColorMask();
        gl.colorMask(
            (colorMask & ColorMask.Color_R) !== 0,
            (colorMask & ColorMask.Color_G) !== 0,
            (colorMask & ColorMask.Color_B) !== 0,
            (colorMask & ColorMask.Color_A) !== 0
        );

        if (!state.blendingNeeded()) {
            gl.disable(gl.BLEND);
        } else {
            gl.enable(gl.BLEND);
            if (!state.separateAlphaBlend()) {
                gl.blendFunc(
                    getBlendFactorGL(gl, state.getColorSrc()),
                    getBlendFactorGL(gl, state.getColorDst())
                );
            } else {
                gl.blendFuncSeparate(
                    getBlendFactorGL(gl, state.getColorSrc()),
                    getBlendFactorGL(gl, state.getColorDst()),
                    getBlendFactorGL(gl, state.getAlphaSrc()),
                    getBlendFactorGL(gl, state.getAlphaDst())
                );
            }
        }
    }

    setDepthState(state: DepthState): void {
        if (this.cachedDepthState.equals(state)) return;
        this.cachedDepthState = state;
        const gl = this.gl;

        if (state.getFunction() === CompareFunction.Function_Always && !state.getWrite()) {
            gl.disable(gl.DEPTH_TEST);
        } else {
            gl.enable(gl.DEPTH_TEST);
            gl.depthFunc(getDepthFuncGL(gl, state.getFunction()));
            gl.depthMask(state.getWrite());
        }

        switch (state.getStencilMode()) {
            case StencilMode.Stencil_None:
                gl.disable(gl.STENCIL_TEST);
                break;
            case StencilMode.Stencil_IsNotZero:
                gl.enable(gl.STENCIL_TEST);
                gl.stencilFunc(gl.NOTEQUAL, 0, 0xffffffff);
                gl.stencilOp(gl.KEEP, gl.KEEP, gl.KEEP);
                break;
            case StencilMode.Stencil_UpdateZFail:
                gl.enable(gl.STENCIL_TEST);
                gl.stencilFunc(gl.ALWAYS, 0, 0xffffffff);
                gl.stencilOpSeparate(gl.FRONT, gl.KEEP, gl.DECR_WRAP, gl.KEEP);
                gl.stencilOpSeparate(gl.BACK, gl.KEEP, gl.INCR_WRAP, gl.KEEP);
                break;
            default:
                break;
        }
    }

    draw(geometry: Geometry, primitive: Primitive, offset: number, count: number): void;
    draw(batch: GeometryBatch): void;
    draw(
        geometryOrBatch: Geometry | GeometryBatch,
        primitive?: Primitive,
        offset?: number,
        count?: number
    ): void {
        if (geometryOrBatch instanceof GeometryBatch) {
            geometryOrBatch.geometry.draw(
                geometryOrBatch.primitive,
                geometryOrBatch.offset,
                geometryOrBatch.count
            );
        } else {
            geometryOrBatch.draw(primitive!, offset!, count!);
        }
    }
}

export { DeviceContext as Context };

export class Device {
    readonly gl: WebGL2RenderingContext;
    private readonly caps: DeviceCapsGL;
    private readonly immediateContext: DeviceContext;
    private readonly mainFramebuffer: Framebuffer;
    private globalConstants: ShaderGlobalConstant[] = [];
    private gpuTime = 0;

    constructor(gl: WebGL2RenderingContext) {
        this.gl = gl;
        this.caps = createDeviceCaps(gl);
        this.immediateContext = new DeviceContext(gl, this);
        this.mainFramebuffer = Framebuffer.createDefault(
            gl,
            gl.drawingBufferWidth || gl.canvas.width,
            gl.drawingBufferHeight || gl.canvas.height
        );
    }

    getAPIName(): string {
        return 'WebGL2';
    }

    getFeatureLevel(): string {
        const version = this.gl.getParameter(this.gl.VERSION) as string | null;
        return version ? `WebGL2 (${version})` : 'WebGL2';
    }

    getShadingLanguage(): string {
        return 'glsles3';
    }

    getCaps(): DeviceCapsGL {
        return this.caps;
    }

    getStatistics(): DeviceStats {
        return { gpuFrameTime: this.gpuTime };
    }

    getImmediateContext(): DeviceContext {
        return this.immediateContext;
    }

    getMainFramebuffer(): Framebuffer {
        return this.mainFramebuffer;
    }

    validate(): boolean {
        const w = this.gl.drawingBufferWidth || this.gl.canvas.width;
        const h = this.gl.drawingBufferHeight || this.gl.canvas.height;
        this.mainFramebuffer.updateDimensions(w, h);
        return !this.gl.isContextLost();
    }

    beginFrame(): DeviceContext {
        this.validate();
        this.immediateContext.bindFramebuffer(this.mainFramebuffer);
        this.immediateContext.clearStates();
        return this.immediateContext;
    }

    endFrame(): void {
        // Browser compositor handles buffer swap on requestAnimationFrame end
    }

    defineGlobalConstants(dataSize: number, constants: ReadonlyArray<ShaderGlobalConstant>): void {
        if (this.globalConstants.length > 0) {
            throw new Error('Global constants already defined');
        }
        if (constants.length === 0) {
            throw new Error('Global constants list cannot be empty');
        }
        this.globalConstants = constants.slice();
        this.immediateContext.defineGlobalConstants(dataSize);
    }

    getGlobalConstants(): ReadonlyArray<ShaderGlobalConstant> {
        return this.globalConstants;
    }

    createVertexShader(source: string): VertexShader {
        return new VertexShader(this.gl, source);
    }

    createFragmentShader(source: string): FragmentShader {
        return new FragmentShader(this.gl, source);
    }

    createShaderProgram(vertexShader: VertexShader, fragmentShader: FragmentShader): ShaderProgram {
        return new ShaderProgram(
            this.gl,
            vertexShader,
            fragmentShader,
            this.globalConstants,
            () => this.immediateContext.invalidateCachedProgram()
        );
    }

    createVertexBuffer(elementSize: number, elementCount: number, usage: BufferUsage): VertexBuffer {
        return new VertexBuffer(this.gl, elementSize, elementCount, usage);
    }

    createIndexBuffer(elementSize: number, elementCount: number, usage: BufferUsage): IndexBuffer {
        return new IndexBuffer(this.gl, elementSize, elementCount, usage);
    }

    createVertexLayout(elements: ReadonlyArray<VertexLayoutElement>): VertexLayout {
        return new VertexLayout(elements);
    }

    createGeometry(
        layout: VertexLayout,
        vertexBuffers: VertexBuffer | ReadonlyArray<VertexBuffer>,
        indexBuffer: IndexBuffer | null,
        baseVertexIndex = 0
    ): Geometry {
        const list = Array.isArray(vertexBuffers) ? vertexBuffers : [vertexBuffers];
        return new Geometry(this.gl, layout, list, indexBuffer, baseVertexIndex);
    }

    createTexture(
        type: TextureType,
        format: TextureFormat,
        width: number,
        height: number,
        depth: number,
        mipLevels: number,
        usage: TextureUsage
    ): Texture {
        return new Texture(
            this.gl,
            this.caps,
            type,
            format,
            width,
            height,
            depth,
            mipLevels,
            usage,
            () => this.immediateContext.invalidateCachedTextureStage(0),
            (tex) => this.immediateContext.invalidateCachedTexture(tex)
        );
    }

    createRenderbuffer(
        format: TextureFormat,
        width: number,
        height: number,
        samples = 1
    ): Renderbuffer {
        return Renderbuffer.create(this.gl, this.caps, format, width, height, samples);
    }

    createFramebuffer(
        color: Renderbuffer | ReadonlyArray<Renderbuffer>,
        depth: Renderbuffer | null = null
    ): Framebuffer {
        const list = Array.isArray(color) ? color : [color];
        return Framebuffer.create(this.gl, this.caps, list, depth);
    }
}
