// Ported from kiemfp-Roblox/Rendering/GfxCore/include/GfxCore/{States.h,Geometry.h,Texture.h,Shader.h,Device.h}

// --- States.h ---

export enum CullMode {
    Cull_None = 0,
    Cull_Back = 1,
    Cull_Front = 2,
    Cull_Count = 3,
}

export class RasterizerState {
    readonly cullMode: CullMode;
    readonly depthBias: number;

    constructor(cullMode: CullMode, depthBias = 0) {
        this.cullMode = cullMode;
        this.depthBias = depthBias | 0;
    }

    getCullMode(): CullMode {
        return this.cullMode;
    }

    getDepthBias(): number {
        return this.depthBias;
    }

    equals(other: RasterizerState): boolean {
        return this.cullMode === other.cullMode && this.depthBias === other.depthBias;
    }

    getHashId(): number {
        let seed = 0;
        seed = hashCombine(seed, this.cullMode);
        seed = hashCombine(seed, this.depthBias);
        return seed >>> 0;
    }
}

export enum BlendMode {
    Mode_None = 0,
    Mode_Additive = 1,
    Mode_Multiplicative = 2,
    Mode_AlphaBlend = 3,
    Mode_PremultipliedAlphaBlend = 4,
    Mode_Count = 5,
}

export enum BlendFactor {
    Factor_One = 0,
    Factor_Zero = 1,
    Factor_DstColor = 2,
    Factor_SrcAlpha = 3,
    Factor_InvSrcAlpha = 4,
    Factor_DstAlpha = 5,
    Factor_InvDstAlpha = 6,
    Factor_Count = 7,
}

export enum ColorMask {
    Color_None = 0,
    Color_R = 1 << 0,
    Color_G = 1 << 1,
    Color_B = 1 << 2,
    Color_A = 1 << 3,
    Color_All = Color_R | Color_G | Color_B | Color_A,
}

const BLEND_MODE_TRANSLATION: ReadonlyArray<{ src: BlendFactor; dst: BlendFactor }> = [
    { src: BlendFactor.Factor_One, dst: BlendFactor.Factor_Zero },
    { src: BlendFactor.Factor_One, dst: BlendFactor.Factor_One },
    { src: BlendFactor.Factor_DstColor, dst: BlendFactor.Factor_Zero },
    { src: BlendFactor.Factor_SrcAlpha, dst: BlendFactor.Factor_InvSrcAlpha },
    { src: BlendFactor.Factor_One, dst: BlendFactor.Factor_InvSrcAlpha },
];

export class BlendState {
    readonly colorSrc: BlendFactor;
    readonly colorDst: BlendFactor;
    readonly alphaSrc: BlendFactor;
    readonly alphaDst: BlendFactor;
    readonly colorMask: number;

    constructor(mode: BlendMode, colorMask?: number);
    constructor(src: BlendFactor, dst: BlendFactor, colorMask?: number);
    constructor(
        colorSrc: BlendFactor,
        colorDst: BlendFactor,
        alphaSrc: BlendFactor,
        alphaDst: BlendFactor,
        colorMask?: number
    );
    constructor(
        a: BlendMode | BlendFactor,
        b?: number | BlendFactor,
        c?: number | BlendFactor,
        d?: BlendFactor,
        e?: number
    ) {
        if (d !== undefined) {
            this.colorSrc = a as BlendFactor;
            this.colorDst = b as BlendFactor;
            this.alphaSrc = c as BlendFactor;
            this.alphaDst = d;
            this.colorMask = e ?? ColorMask.Color_All;
        } else if (c !== undefined || (b !== undefined && typeof b === 'number' && arguments.length >= 2 && a === BlendFactor.Factor_One && b === BlendFactor.Factor_Zero)) {
            this.colorSrc = a as BlendFactor;
            this.colorDst = b as BlendFactor;
            this.alphaSrc = a as BlendFactor;
            this.alphaDst = b as BlendFactor;
            this.colorMask = (c as number | undefined) ?? ColorMask.Color_All;
        } else {
            const mode = a as BlendMode;
            const t = BLEND_MODE_TRANSLATION[mode] ?? BLEND_MODE_TRANSLATION[BlendMode.Mode_None];
            this.colorSrc = t.src;
            this.colorDst = t.dst;
            this.alphaSrc = t.src;
            this.alphaDst = t.dst;
            this.colorMask = b ?? ColorMask.Color_All;
        }
    }

    blendingNeeded(): boolean {
        return (
            this.colorSrc !== BlendFactor.Factor_One ||
            this.colorDst !== BlendFactor.Factor_Zero ||
            this.alphaSrc !== BlendFactor.Factor_One ||
            this.alphaDst !== BlendFactor.Factor_Zero
        );
    }

    separateAlphaBlend(): boolean {
        return this.colorSrc !== this.alphaSrc || this.colorDst !== this.alphaDst;
    }

    getColorMask(): number {
        return this.colorMask;
    }

    getColorSrc(): BlendFactor {
        return this.colorSrc;
    }

    getColorDst(): BlendFactor {
        return this.colorDst;
    }

    getAlphaSrc(): BlendFactor {
        return this.alphaSrc;
    }

    getAlphaDst(): BlendFactor {
        return this.alphaDst;
    }

    equals(other: BlendState): boolean {
        return (
            this.colorSrc === other.colorSrc &&
            this.colorDst === other.colorDst &&
            this.alphaSrc === other.alphaSrc &&
            this.alphaDst === other.alphaDst &&
            this.colorMask === other.colorMask
        );
    }

    getHashId(): number {
        let seed = 0;
        seed = hashCombine(seed, this.colorSrc);
        seed = hashCombine(seed, this.colorDst);
        seed = hashCombine(seed, this.alphaSrc);
        seed = hashCombine(seed, this.alphaDst);
        seed = hashCombine(seed, this.colorMask);
        return seed >>> 0;
    }
}

export enum CompareFunction {
    Function_Always = 0,
    Function_Less = 1,
    Function_LessEqual = 2,
    Function_Count = 3,
}

export enum StencilMode {
    Stencil_None = 0,
    Stencil_IsNotZero = 1,
    Stencil_UpdateZFail = 2,
    Stencil_Count = 3,
}

export class DepthState {
    readonly fn: CompareFunction;
    readonly write: boolean;
    readonly stencilMode: StencilMode;

    constructor(fn: CompareFunction, write: boolean, stencilMode: StencilMode = StencilMode.Stencil_None) {
        this.fn = fn;
        this.write = write;
        this.stencilMode = stencilMode;
    }

    getFunction(): CompareFunction {
        return this.fn;
    }

    getWrite(): boolean {
        return this.write;
    }

    getStencilMode(): StencilMode {
        return this.stencilMode;
    }

    equals(other: DepthState): boolean {
        return this.fn === other.fn && this.write === other.write && this.stencilMode === other.stencilMode;
    }

    getHashId(): number {
        let seed = 0;
        seed = hashCombine(seed, this.fn);
        seed = hashCombine(seed, this.write ? 1 : 0);
        seed = hashCombine(seed, this.stencilMode);
        return seed >>> 0;
    }
}

export enum SamplerFilter {
    Filter_Point = 0,
    Filter_Linear = 1,
    Filter_Anisotropic = 2,
    Filter_Count = 3,
}

export enum SamplerAddress {
    Address_Wrap = 0,
    Address_Clamp = 1,
    Address_Count = 2,
}

export class SamplerState {
    readonly filter: SamplerFilter;
    readonly address: SamplerAddress;
    readonly anisotropy: number;

    constructor(filter: SamplerFilter, address: SamplerAddress = SamplerAddress.Address_Wrap, anisotropy = 0) {
        this.filter = filter;
        this.address = address;
        this.anisotropy = anisotropy >>> 0;
    }

    getFilter(): SamplerFilter {
        return this.filter;
    }

    getAddress(): SamplerAddress {
        return this.address;
    }

    getAnisotropy(): number {
        return this.anisotropy;
    }

    equals(other: SamplerState): boolean {
        return (
            this.filter === other.filter &&
            this.address === other.address &&
            this.anisotropy === other.anisotropy
        );
    }

    getHashId(): number {
        let seed = 0;
        seed = hashCombine(seed, this.filter);
        seed = hashCombine(seed, this.address);
        seed = hashCombine(seed, this.anisotropy);
        return seed >>> 0;
    }
}

// --- Geometry.h ---

export enum Semantic {
    Semantic_Position = 0,
    Semantic_Normal = 1,
    Semantic_Color = 2,
    Semantic_Texture = 3,
    Semantic_Count = 4,
}

export enum Format {
    Format_Float1 = 0,
    Format_Float2 = 1,
    Format_Float3 = 2,
    Format_Float4 = 3,
    Format_Short2 = 4,
    Format_Short4 = 5,
    Format_UByte4 = 6,
    Format_Color = 7,
    Format_Count = 8,
}

export interface VertexLayoutElement {
    readonly stream: number;
    readonly offset: number;
    readonly format: Format;
    readonly semantic: Semantic;
    readonly semanticIndex: number;
}

export function createVertexLayoutElement(
    stream: number,
    offset: number,
    format: Format,
    semantic: Semantic,
    semanticIndex = 0
): VertexLayoutElement {
    return { stream, offset, format, semantic, semanticIndex };
}

export enum BufferUsage {
    Usage_Static = 0,
    Usage_Dynamic = 1,
    Usage_Count = 2,
}

export enum Usage {
    Usage_Static = BufferUsage.Usage_Static,
    Usage_Dynamic = BufferUsage.Usage_Dynamic,
    Usage_Count = BufferUsage.Usage_Count,
}

export enum LockMode {
    Lock_Normal = 0,
    Lock_Discard = 1,
    Lock_Count = 2,
}

export enum Primitive {
    Primitive_Triangles = 0,
    Primitive_Lines = 1,
    Primitive_Points = 2,
    Primitive_TriangleStrip = 3,
    Primitive_Count = 4,
}

// --- Texture.h ---

export interface TextureRegion {
    readonly x: number;
    readonly y: number;
    readonly z: number;
    readonly width: number;
    readonly height: number;
    readonly depth: number;
}

export function createTextureRegion(
    x: number,
    y: number,
    width: number,
    height: number,
    z = 0,
    depth = 1
): TextureRegion {
    return { x, y, z, width, height, depth };
}

export enum TextureType {
    Type_2D = 0,
    Type_3D = 1,
    Type_Cube = 2,
    Type_Count = 3,
}

export enum TextureUsage {
    Usage_Static = 0,
    Usage_Dynamic = 1,
    Usage_Renderbuffer = 2,
    Usage_Count = 3,
}

export enum TextureFormat {
    Format_L8 = 0,
    Format_LA8 = 1,
    Format_RGB5A1 = 2,
    Format_RGBA8 = 3,
    Format_RG16 = 4,
    Format_RGBA16F = 5,
    Format_BC1 = 6,
    Format_BC2 = 7,
    Format_BC3 = 8,
    Format_PVRTC_RGB2 = 9,
    Format_PVRTC_RGBA2 = 10,
    Format_PVRTC_RGB4 = 11,
    Format_PVRTC_RGBA4 = 12,
    Format_ETC1 = 13,
    Format_D16 = 14,
    Format_D24S8 = 15,
    Format_Count = 16,
}

export interface TextureLockResult {
    data: Uint8Array;
    rowPitch: number;
    slicePitch: number;
}

// --- Shader.h ---

export interface ShaderGlobalConstant {
    readonly name: string;
    readonly offset: number;
    readonly size: number;
}

export function createShaderGlobalConstant(
    name: string,
    offset: number,
    size: number
): ShaderGlobalConstant {
    return { name, offset, size };
}

// --- Device.h ---

export enum BufferMask {
    Buffer_Color = 1 << 0,
    Buffer_Depth = 1 << 1,
    Buffer_Stencil = 1 << 2,
}

export interface DeviceCaps {
    supportsFramebuffer: boolean;
    supportsShaders: boolean;
    supportsFFP: boolean;
    supportsStencil: boolean;
    supportsIndex32: boolean;

    supportsTextureDXT: boolean;
    supportsTexturePVR: boolean;
    supportsTextureHalfFloat: boolean;
    supportsTexture3D: boolean;
    supportsTextureNPOT: boolean;
    supportsTextureETC1: boolean;

    supportsTexturePartialMipChain: boolean;

    maxDrawBuffers: number;
    maxSamples: number;
    maxTextureSize: number;
    maxTextureUnits: number;

    colorOrderBGR: boolean;
    needsHalfPixelOffset: boolean;
    requiresRenderTargetFlipping: boolean;

    retina: boolean;
}

export interface DeviceCapsGL extends DeviceCaps {
    ext3: boolean;
    extVertexArrayObject: boolean;
    extTextureStorage: boolean;
    extMapBuffer: boolean;
    extMapBufferRange: boolean;
    extTimerQuery: boolean;
    extDebugMarkers: boolean;
    extSync: boolean;
    extAnisotropy: boolean;
    maxAnisotropy: number;
}

export interface DeviceStats {
    gpuFrameTime: number;
}

// boost::hash_combine equivalent for 32-bit JS integers
function hashCombine(seed: number, value: number): number {
    seed ^= (value | 0) + 0x9e3779b9 + (seed << 6) + (seed >>> 2);
    return seed | 0;
}
