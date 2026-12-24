// Ported from kiemfp-Roblox/Rendering/GfxCore/Texture.cpp and GL/TextureGL.{h,cpp}

import {
    SamplerAddress,
    SamplerFilter,
    SamplerState,
    TextureFormat,
    TextureType,
    TextureUsage,
    createTextureRegion,
    type DeviceCapsGL,
    type TextureRegion,
} from './types';

interface FormatDescription {
    readonly bpp: number;
    readonly compressed: boolean;
    readonly depth: boolean;
}

const TEXTURE_FORMATS: ReadonlyArray<FormatDescription> = [
    { bpp: 8, compressed: false, depth: false },  // Format_L8
    { bpp: 16, compressed: false, depth: false }, // Format_LA8
    { bpp: 16, compressed: false, depth: false }, // Format_RGB5A1
    { bpp: 32, compressed: false, depth: false }, // Format_RGBA8
    { bpp: 32, compressed: false, depth: false }, // Format_RG16
    { bpp: 64, compressed: false, depth: false }, // Format_RGBA16F
    { bpp: 4, compressed: true, depth: false },   // Format_BC1
    { bpp: 8, compressed: true, depth: false },   // Format_BC2
    { bpp: 8, compressed: true, depth: false },   // Format_BC3
    { bpp: 2, compressed: true, depth: false },   // Format_PVRTC_RGB2
    { bpp: 2, compressed: true, depth: false },   // Format_PVRTC_RGBA2
    { bpp: 4, compressed: true, depth: false },   // Format_PVRTC_RGB4
    { bpp: 4, compressed: true, depth: false },   // Format_PVRTC_RGBA4
    { bpp: 4, compressed: true, depth: false },   // Format_ETC1
    { bpp: 16, compressed: false, depth: true },  // Format_D16
    { bpp: 32, compressed: false, depth: true },  // Format_D24S8
];

export interface TextureFormatGL {
    readonly internalFormat: number;
    readonly dataFormat: number;
    readonly dataType: number;
}

export function getTextureFormatGL(gl: WebGL2RenderingContext, format: TextureFormat): TextureFormatGL {
    switch (format) {
        case TextureFormat.Format_L8:
            return { internalFormat: gl.R8, dataFormat: gl.RED, dataType: gl.UNSIGNED_BYTE };
        case TextureFormat.Format_LA8:
            return { internalFormat: gl.RG8, dataFormat: gl.RG, dataType: gl.UNSIGNED_BYTE };
        case TextureFormat.Format_RGB5A1:
            return { internalFormat: gl.RGB5_A1, dataFormat: gl.RGBA, dataType: gl.UNSIGNED_SHORT_5_5_5_1 };
        case TextureFormat.Format_RGBA8:
            return { internalFormat: gl.RGBA8, dataFormat: gl.RGBA, dataType: gl.UNSIGNED_BYTE };
        case TextureFormat.Format_RG16:
            return { internalFormat: gl.RG16UI, dataFormat: gl.RG_INTEGER, dataType: gl.UNSIGNED_SHORT };
        case TextureFormat.Format_RGBA16F:
            return { internalFormat: gl.RGBA16F, dataFormat: gl.RGBA, dataType: gl.HALF_FLOAT };
        case TextureFormat.Format_D16:
            return { internalFormat: gl.DEPTH_COMPONENT16, dataFormat: gl.DEPTH_COMPONENT, dataType: gl.UNSIGNED_SHORT };
        case TextureFormat.Format_D24S8:
            return { internalFormat: gl.DEPTH24_STENCIL8, dataFormat: gl.DEPTH_STENCIL, dataType: gl.UNSIGNED_INT_24_8 };
        default: {
            const s3tc = gl.getExtension('WEBGL_compressed_texture_s3tc');
            if (s3tc) {
                if (format === TextureFormat.Format_BC1) {
                    return { internalFormat: s3tc.COMPRESSED_RGBA_S3TC_DXT1_EXT, dataFormat: 0, dataType: 0 };
                }
                if (format === TextureFormat.Format_BC2) {
                    return { internalFormat: s3tc.COMPRESSED_RGBA_S3TC_DXT3_EXT, dataFormat: 0, dataType: 0 };
                }
                if (format === TextureFormat.Format_BC3) {
                    return { internalFormat: s3tc.COMPRESSED_RGBA_S3TC_DXT5_EXT, dataFormat: 0, dataType: 0 };
                }
            }
            const pvrtc = gl.getExtension('WEBGL_compressed_texture_pvrtc');
            if (pvrtc) {
                if (format === TextureFormat.Format_PVRTC_RGB2) {
                    return { internalFormat: pvrtc.COMPRESSED_RGB_PVRTC_2BPPV1_IMG, dataFormat: 0, dataType: 0 };
                }
                if (format === TextureFormat.Format_PVRTC_RGBA2) {
                    return { internalFormat: pvrtc.COMPRESSED_RGBA_PVRTC_2BPPV1_IMG, dataFormat: 0, dataType: 0 };
                }
                if (format === TextureFormat.Format_PVRTC_RGB4) {
                    return { internalFormat: pvrtc.COMPRESSED_RGB_PVRTC_4BPPV1_IMG, dataFormat: 0, dataType: 0 };
                }
                if (format === TextureFormat.Format_PVRTC_RGBA4) {
                    return { internalFormat: pvrtc.COMPRESSED_RGBA_PVRTC_4BPPV1_IMG, dataFormat: 0, dataType: 0 };
                }
            }
            const etc1 = gl.getExtension('WEBGL_compressed_texture_etc1');
            if (etc1 && format === TextureFormat.Format_ETC1) {
                return { internalFormat: etc1.COMPRESSED_RGB_ETC1_WEBGL, dataFormat: 0, dataType: 0 };
            }
            return { internalFormat: 0, dataFormat: 0, dataType: 0 };
        }
    }
}

export function getTextureTargetGL(gl: WebGL2RenderingContext, type: TextureType): number {
    switch (type) {
        case TextureType.Type_2D:
            return gl.TEXTURE_2D;
        case TextureType.Type_3D:
            return gl.TEXTURE_3D;
        case TextureType.Type_Cube:
            return gl.TEXTURE_CUBE_MAP;
        default:
            throw new Error(`Invalid texture type: ${type}`);
    }
}

function getSamplerFilterMinGL(gl: WebGL2RenderingContext, filter: SamplerFilter, hasMips: boolean): number {
    if (filter === SamplerFilter.Filter_Point) {
        return hasMips ? gl.NEAREST_MIPMAP_NEAREST : gl.NEAREST;
    }
    return hasMips ? gl.LINEAR_MIPMAP_LINEAR : gl.LINEAR;
}

function getSamplerFilterMagGL(gl: WebGL2RenderingContext, filter: SamplerFilter): number {
    return filter === SamplerFilter.Filter_Point ? gl.NEAREST : gl.LINEAR;
}

function getSamplerAddressGL(gl: WebGL2RenderingContext, address: SamplerAddress): number {
    return address === SamplerAddress.Address_Clamp ? gl.CLAMP_TO_EDGE : gl.REPEAT;
}

export class Texture {
    private readonly gl: WebGL2RenderingContext;
    private readonly caps: DeviceCapsGL;
    private id: WebGLTexture | null = null;
    private cachedState: SamplerState = new SamplerState(SamplerFilter.Filter_Count);
    private readonly external: boolean;
    private readonly onInvalidateStage0?: () => void;
    private readonly onInvalidateTexture?: (tex: Texture) => void;

    readonly type: TextureType;
    readonly format: TextureFormat;
    readonly width: number;
    readonly height: number;
    readonly depth: number;
    readonly mipLevels: number;
    readonly usage: TextureUsage;

    static isFormatCompressed(format: TextureFormat): boolean {
        return TEXTURE_FORMATS[format].compressed;
    }

    static isFormatDepth(format: TextureFormat): boolean {
        return TEXTURE_FORMATS[format].depth;
    }

    static getFormatBits(format: TextureFormat): number {
        return TEXTURE_FORMATS[format].bpp;
    }

    static getImageSize(format: TextureFormat, width: number, height: number): number {
        const desc = TEXTURE_FORMATS[format];
        switch (format) {
            case TextureFormat.Format_BC1:
            case TextureFormat.Format_BC2:
            case TextureFormat.Format_BC3:
            case TextureFormat.Format_ETC1:
                return Math.floor((width + 3) / 4) * Math.floor((height + 3) / 4) * ((desc.bpp * 16) / 8);
            case TextureFormat.Format_PVRTC_RGB2:
            case TextureFormat.Format_PVRTC_RGBA2:
                return Math.floor((Math.max(width, 16) * Math.max(height, 8) * 2 + 7) / 8);
            case TextureFormat.Format_PVRTC_RGB4:
            case TextureFormat.Format_PVRTC_RGBA4:
                return Math.floor((Math.max(width, 8) * Math.max(height, 8) * 4 + 7) / 8);
            default:
                return width * height * (desc.bpp / 8);
        }
    }

    static getTextureSize(
        type: TextureType,
        format: TextureFormat,
        width: number,
        height: number,
        depth: number,
        mipLevels: number
    ): number {
        let result = 0;
        for (let mip = 0; mip < mipLevels; ++mip) {
            result +=
                Texture.getImageSize(format, Texture.getMipSide(width, mip), Texture.getMipSide(height, mip)) *
                Texture.getMipSide(depth, mip);
        }
        return result * (type === TextureType.Type_Cube ? 6 : 1);
    }

    static getMipSide(value: number, mip: number): number {
        const result = value >>> mip;
        return result > 0 ? result : 1;
    }

    static getMaxMipCount(width: number, height: number, depth = 1): number {
        let result = 0;
        let w = width;
        let h = height;
        let d = depth;
        while (w > 0 || h > 0 || d > 0) {
            result++;
            w = w >>> 1;
            h = h >>> 1;
            d = d >>> 1;
        }
        return result;
    }

    constructor(
        gl: WebGL2RenderingContext,
        caps: DeviceCapsGL,
        type: TextureType,
        format: TextureFormat,
        width: number,
        height: number,
        depth: number,
        mipLevels: number,
        usage: TextureUsage,
        onInvalidateStage0?: () => void,
        onInvalidateTexture?: (tex: Texture) => void,
        externalId?: WebGLTexture
    ) {
        if (width <= 0 || height <= 0 || depth <= 0) {
            throw new Error(`Invalid texture dimensions: ${width}x${height}x${depth}`);
        }
        if (mipLevels <= 0 || mipLevels > Texture.getMaxMipCount(width, height, depth)) {
            throw new Error(`Invalid mipLevels: ${mipLevels}`);
        }
        if (type !== TextureType.Type_3D && depth !== 1) {
            throw new Error(`Non-3D texture must have depth == 1, got ${depth}`);
        }

        this.gl = gl;
        this.caps = caps;
        this.type = type;
        this.format = format;
        this.width = width;
        this.height = height;
        this.depth = depth;
        this.mipLevels = mipLevels;
        this.usage = usage;
        this.onInvalidateStage0 = onInvalidateStage0;
        this.onInvalidateTexture = onInvalidateTexture;

        if (externalId) {
            this.id = externalId;
            this.external = true;
            return;
        }

        this.external = false;
        const formatGL = getTextureFormatGL(gl, format);
        if (!formatGL.internalFormat) {
            throw new Error(`Unsupported texture format: ${format}`);
        }

        if (format === TextureFormat.Format_RGBA16F && !caps.supportsTextureHalfFloat) {
            throw new Error(`Unsupported format: ${format} (caps)`);
        }
        if (
            (format === TextureFormat.Format_BC1 ||
                format === TextureFormat.Format_BC2 ||
                format === TextureFormat.Format_BC3) &&
            !caps.supportsTextureDXT
        ) {
            throw new Error(`Unsupported format: ${format} (caps)`);
        }
        if (
            (format === TextureFormat.Format_PVRTC_RGB2 ||
                format === TextureFormat.Format_PVRTC_RGBA2 ||
                format === TextureFormat.Format_PVRTC_RGB4 ||
                format === TextureFormat.Format_PVRTC_RGBA4) &&
            !caps.supportsTexturePVR
        ) {
            throw new Error(`Unsupported format: ${format} (caps)`);
        }
        if (format === TextureFormat.Format_ETC1 && !caps.supportsTextureETC1) {
            throw new Error(`Unsupported format: ${format} (caps)`);
        }

        // createTexture poisons binding on texture unit 0
        this.onInvalidateStage0?.();

        const target = getTextureTargetGL(gl, type);
        const tex = gl.createTexture();
        if (!tex) {
            throw new Error('Failed to create WebGL texture');
        }
        this.id = tex;

        gl.activeTexture(gl.TEXTURE0);
        gl.bindTexture(target, tex);

        if (type === TextureType.Type_3D) {
            gl.texStorage3D(target, mipLevels, formatGL.internalFormat, width, height, depth);
        } else {
            gl.texStorage2D(target, mipLevels, formatGL.internalFormat, width, height);
        }

        if (caps.supportsTexturePartialMipChain) {
            gl.texParameteri(target, gl.TEXTURE_MAX_LEVEL, mipLevels - 1);
        }

        gl.bindTexture(target, null);
    }

    dispose(): void {
        this.onInvalidateTexture?.(this);
        if (!this.external && this.id) {
            this.gl.deleteTexture(this.id);
            this.id = null;
        }
    }

    getId(): WebGLTexture | null {
        return this.id;
    }

    getTarget(): number {
        return getTextureTargetGL(this.gl, this.type);
    }

    upload(
        index: number,
        mip: number,
        region: TextureRegion,
        data: ArrayBufferView
    ): void {
        const gl = this.gl;
        const maxFaces = this.type === TextureType.Type_Cube ? 6 : 1;
        if (index < 0 || index >= maxFaces) {
            throw new Error(`Invalid texture face index: ${index}`);
        }
        const mipWidth = Texture.getMipSide(this.width, mip);
        const mipHeight = Texture.getMipSide(this.height, mip);
        const mipDepth = Texture.getMipSide(this.depth, mip);

        if (mip < 0 || mip >= this.mipLevels) {
            throw new Error(`Invalid mip level: ${mip}`);
        }
        if (
            region.x + region.width > mipWidth ||
            region.y + region.height > mipHeight ||
            region.z + region.depth > mipDepth
        ) {
            throw new Error('Texture upload region out of bounds');
        }

        const expectedSize = Texture.getImageSize(this.format, region.width, region.height) * region.depth;
        if (data.byteLength !== expectedSize) {
            throw new Error(`Texture upload size mismatch: got ${data.byteLength}, expected ${expectedSize}`);
        }

        this.onInvalidateStage0?.();

        const target = getTextureTargetGL(gl, this.type);
        const faceTarget =
            this.type === TextureType.Type_Cube ? gl.TEXTURE_CUBE_MAP_POSITIVE_X + index : target;
        const formatGL = getTextureFormatGL(gl, this.format);

        gl.activeTexture(gl.TEXTURE0);
        gl.bindTexture(target, this.id);

        const needsCustomAlignment =
            !Texture.isFormatCompressed(this.format) && Texture.getFormatBits(this.format) < 32;
        gl.pixelStorei(gl.UNPACK_ALIGNMENT, needsCustomAlignment ? 1 : 4);

        const bytes = new Uint8Array(data.buffer, data.byteOffset, data.byteLength);

        if (this.type === TextureType.Type_3D) {
            gl.texSubImage3D(
                faceTarget,
                mip,
                region.x,
                region.y,
                region.z,
                region.width,
                region.height,
                region.depth,
                formatGL.dataFormat,
                formatGL.dataType,
                bytes
            );
        } else if (Texture.isFormatCompressed(this.format)) {
            gl.compressedTexSubImage2D(
                faceTarget,
                mip,
                region.x,
                region.y,
                region.width,
                region.height,
                formatGL.internalFormat,
                bytes
            );
        } else {
            gl.texSubImage2D(
                faceTarget,
                mip,
                region.x,
                region.y,
                region.width,
                region.height,
                formatGL.dataFormat,
                formatGL.dataType,
                bytes
            );
        }

        gl.bindTexture(target, null);
    }

    /**
     * Convenience upload for a full face/mip image (level 0 by default).
     */
    uploadFull(index: number, mip: number, data: ArrayBufferView): void {
        const w = Texture.getMipSide(this.width, mip);
        const h = Texture.getMipSide(this.height, mip);
        const d = Texture.getMipSide(this.depth, mip);
        this.upload(index, mip, createTextureRegion(0, 0, w, h, 0, d), data);
    }

    /**
     * Upload a procedural RGBA8 stud/surface pattern directly into a 2D texture.
     * Matches Roblox classic surface normal/diffuse tiling (studs, inlets, weld, glue).
     */
    uploadProceduralSurface(surface: 'studs' | 'inlet' | 'weld' | 'glue' | 'smooth'): void {
        if (this.type !== TextureType.Type_2D || this.format !== TextureFormat.Format_RGBA8) {
            throw new Error('uploadProceduralSurface requires a 2D RGBA8 texture');
        }
        const w = this.width;
        const h = this.height;
        const pixels = new Uint8Array(w * h * 4);
        const cx = w * 0.5;
        const cy = h * 0.5;
        const studRadius = Math.min(w, h) * 0.31;

        for (let y = 0; y < h; ++y) {
            for (let x = 0; x < w; ++x) {
                const idx = (y * w + x) * 4;
                let shade = 128;

                if (surface === 'smooth') {
                    shade = 128;
                } else if (surface === 'studs' || surface === 'inlet') {
                    const dx = x + 0.5 - cx;
                    const dy = y + 0.5 - cy;
                    const dist = Math.hypot(dx, dy);
                    const sign = surface === 'studs' ? 1 : -1;
                    if (dist >= studRadius * 0.82 && dist <= studRadius) {
                        const nx = dx / (dist || 1);
                        const ny = dy / (dist || 1);
                        // Light from top-left (-0.7, -0.7)
                        const rim = (-nx - ny) * 0.7071 * sign;
                        shade = Math.round(128 + rim * 64);
                    } else if (dist < studRadius * 0.82) {
                        shade = surface === 'studs' ? 136 : 118;
                    } else {
                        // Subtle tile border crease
                        const edge = x === 0 || y === 0 || x === w - 1 || y === h - 1;
                        shade = edge ? 112 : 128;
                    }
                } else if (surface === 'weld') {
                    const onDiag = Math.abs(x - y) < 2 || Math.abs(x + y - (w - 1)) < 2;
                    shade = onDiag ? 156 : 122;
                } else if (surface === 'glue') {
                    const inRing =
                        Math.abs(Math.hypot(x + 0.5 - cx, y + 0.5 - cy) - Math.min(w, h) * 0.25) < 2.2;
                    shade = inRing ? 152 : 124;
                }

                const c = Math.max(0, Math.min(255, shade));
                pixels[idx + 0] = c;
                pixels[idx + 1] = c;
                pixels[idx + 2] = c;
                pixels[idx + 3] = 255;
            }
        }

        this.uploadFull(0, 0, pixels);
        if (this.mipLevels > 1 && this.usage !== TextureUsage.Usage_Dynamic) {
            this.generateMipmaps();
        }
    }

    generateMipmaps(): void {
        if (this.usage === TextureUsage.Usage_Dynamic) {
            throw new Error('Cannot generate mipmaps for dynamic texture');
        }
        if (this.mipLevels <= 1) return;

        const gl = this.gl;
        this.onInvalidateStage0?.();

        const target = getTextureTargetGL(gl, this.type);
        gl.activeTexture(gl.TEXTURE0);
        gl.bindTexture(target, this.id);
        gl.generateMipmap(target);
        gl.bindTexture(target, null);
    }

    bind(stage: number, state: SamplerState, currentCached: Texture | null): Texture {
        const gl = this.gl;
        if (currentCached !== this || !this.cachedState.equals(state)) {
            gl.activeTexture(gl.TEXTURE0 + stage);
            const target = getTextureTargetGL(gl, this.type);

            if (currentCached !== this) {
                gl.bindTexture(target, this.id);
            }

            if (!this.cachedState.equals(state)) {
                this.cachedState = state;
                const hasMips = this.mipLevels > 1;

                gl.texParameteri(target, gl.TEXTURE_MIN_FILTER, getSamplerFilterMinGL(gl, state.getFilter(), hasMips));
                gl.texParameteri(target, gl.TEXTURE_MAG_FILTER, getSamplerFilterMagGL(gl, state.getFilter()));
                gl.texParameteri(target, gl.TEXTURE_WRAP_S, getSamplerAddressGL(gl, state.getAddress()));
                gl.texParameteri(target, gl.TEXTURE_WRAP_T, getSamplerAddressGL(gl, state.getAddress()));

                if (this.caps.extAnisotropy) {
                    const ext = gl.getExtension('EXT_texture_filter_anisotropic');
                    if (ext) {
                        const anisotropy =
                            state.getFilter() === SamplerFilter.Filter_Anisotropic
                                ? Math.max(1, Math.min(state.getAnisotropy(), this.caps.maxAnisotropy))
                                : 1;
                        gl.texParameterf(target, ext.TEXTURE_MAX_ANISOTROPY_EXT, anisotropy);
                    }
                }
            }
        }
        return this;
    }
}
