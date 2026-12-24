// Ported from kiemfp-Roblox/Rendering/GfxCore/GL/FramebufferGL.{h,cpp}

import { Texture, getTextureFormatGL } from './texture';
import type { DeviceCapsGL, TextureFormat } from './types';

export class Renderbuffer {
    private readonly gl: WebGL2RenderingContext;
    readonly format: TextureFormat;
    readonly width: number;
    readonly height: number;
    readonly samples: number;
    readonly target: number;
    readonly owner: Texture | null;
    private bufferId: WebGLRenderbuffer | null = null;

    static fromTexture(
        gl: WebGL2RenderingContext,
        owner: Texture,
        target: number
    ): Renderbuffer {
        return new Renderbuffer(
            gl,
            owner.format,
            owner.width,
            owner.height,
            1,
            target,
            owner,
            null
        );
    }

    static create(
        gl: WebGL2RenderingContext,
        caps: DeviceCapsGL,
        format: TextureFormat,
        width: number,
        height: number,
        samples = 1
    ): Renderbuffer {
        if (samples <= 0 || samples > caps.maxSamples) {
            throw new Error(`Unsupported renderbuffer sample count: ${samples} (max ${caps.maxSamples})`);
        }
        const formatGL = getTextureFormatGL(gl, format);
        if (!formatGL.internalFormat) {
            throw new Error(`Unsupported renderbuffer format: ${format}`);
        }
        const rb = gl.createRenderbuffer();
        if (!rb) {
            throw new Error('Failed to create WebGL renderbuffer');
        }
        gl.bindRenderbuffer(gl.RENDERBUFFER, rb);
        if (samples > 1) {
            gl.renderbufferStorageMultisample(gl.RENDERBUFFER, samples, formatGL.internalFormat, width, height);
        } else {
            gl.renderbufferStorage(gl.RENDERBUFFER, formatGL.internalFormat, width, height);
        }
        gl.bindRenderbuffer(gl.RENDERBUFFER, null);

        return new Renderbuffer(gl, format, width, height, samples, 0, null, rb);
    }

    private constructor(
        gl: WebGL2RenderingContext,
        format: TextureFormat,
        width: number,
        height: number,
        samples: number,
        target: number,
        owner: Texture | null,
        bufferId: WebGLRenderbuffer | null
    ) {
        this.gl = gl;
        this.format = format;
        this.width = width;
        this.height = height;
        this.samples = samples;
        this.target = target;
        this.owner = owner;
        this.bufferId = bufferId;
    }

    dispose(): void {
        if (this.bufferId) {
            this.gl.deleteRenderbuffer(this.bufferId);
            this.bufferId = null;
        }
    }

    getTextureId(): WebGLTexture | null {
        return this.owner ? this.owner.getId() : null;
    }

    getBufferId(): WebGLRenderbuffer | null {
        return this.bufferId;
    }

    getTarget(): number {
        return this.target;
    }
}

export class Framebuffer {
    private readonly gl: WebGL2RenderingContext;
    private id: WebGLFramebuffer | null;
    private width: number;
    private height: number;
    private samples: number;
    private readonly color: ReadonlyArray<Renderbuffer>;
    private readonly depth: Renderbuffer | null;
    private readonly isDefault: boolean;

    static createDefault(gl: WebGL2RenderingContext, width: number, height: number): Framebuffer {
        return new Framebuffer(gl, null, width, height, 1, [], null, true);
    }

    static create(
        gl: WebGL2RenderingContext,
        caps: DeviceCapsGL,
        color: ReadonlyArray<Renderbuffer>,
        depth: Renderbuffer | null = null
    ): Framebuffer {
        if (color.length === 0) {
            throw new Error('Framebuffer requires at least one color attachment');
        }
        if (color.length > caps.maxDrawBuffers) {
            throw new Error(`Too many framebuffer color attachments: ${color.length} (max ${caps.maxDrawBuffers})`);
        }

        const fb = gl.createFramebuffer();
        if (!fb) {
            throw new Error('Failed to create WebGL framebuffer');
        }
        gl.bindFramebuffer(gl.FRAMEBUFFER, fb);

        let width = 0;
        let height = 0;
        let samples = 0;

        for (let i = 0; i < color.length; ++i) {
            const buffer = color[i];
            if (Texture.isFormatDepth(buffer.format)) {
                gl.deleteFramebuffer(fb);
                throw new Error('Color attachment cannot have a depth format');
            }

            const texId = buffer.getTextureId();
            if (texId) {
                gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0 + i, buffer.getTarget(), texId, 0);
            } else {
                gl.framebufferRenderbuffer(
                    gl.FRAMEBUFFER,
                    gl.COLOR_ATTACHMENT0 + i,
                    gl.RENDERBUFFER,
                    buffer.getBufferId()
                );
            }

            if (i === 0) {
                width = buffer.width;
                height = buffer.height;
                samples = buffer.samples;
            } else if (width !== buffer.width || height !== buffer.height || samples !== buffer.samples) {
                gl.deleteFramebuffer(fb);
                throw new Error('Framebuffer color attachments must share dimensions and sample count');
            }
        }

        if (depth) {
            if (depth.getTextureId() !== null || !Texture.isFormatDepth(depth.format)) {
                gl.deleteFramebuffer(fb);
                throw new Error('Depth attachment must be a depth renderbuffer');
            }
            if (width !== depth.width || height !== depth.height || samples !== depth.samples) {
                gl.deleteFramebuffer(fb);
                throw new Error('Framebuffer depth attachment dimensions must match color attachments');
            }
            gl.framebufferRenderbuffer(gl.FRAMEBUFFER, gl.DEPTH_ATTACHMENT, gl.RENDERBUFFER, depth.getBufferId());
            gl.framebufferRenderbuffer(gl.FRAMEBUFFER, gl.STENCIL_ATTACHMENT, gl.RENDERBUFFER, depth.getBufferId());
        }

        const status = gl.checkFramebufferStatus(gl.FRAMEBUFFER);
        if (status !== gl.FRAMEBUFFER_COMPLETE) {
            gl.deleteFramebuffer(fb);
            throw new Error(`Unsupported framebuffer configuration: error 0x${status.toString(16)}`);
        }

        gl.bindFramebuffer(gl.FRAMEBUFFER, null);
        return new Framebuffer(gl, fb, width, height, samples, color.slice(), depth, false);
    }

    private constructor(
        gl: WebGL2RenderingContext,
        id: WebGLFramebuffer | null,
        width: number,
        height: number,
        samples: number,
        color: ReadonlyArray<Renderbuffer>,
        depth: Renderbuffer | null,
        isDefault: boolean
    ) {
        this.gl = gl;
        this.id = id;
        this.width = width;
        this.height = height;
        this.samples = samples;
        this.color = color;
        this.depth = depth;
        this.isDefault = isDefault;
    }

    dispose(): void {
        if (!this.isDefault && this.id) {
            this.gl.deleteFramebuffer(this.id);
            this.id = null;
        }
    }

    getId(): WebGLFramebuffer | null {
        return this.id;
    }

    getWidth(): number {
        return this.width;
    }

    getHeight(): number {
        return this.height;
    }

    getSamples(): number {
        return this.samples;
    }

    getDrawBuffers(): number {
        return this.color.length;
    }

    isDefaultFramebuffer(): boolean {
        return this.isDefault;
    }

    updateDimensions(width: number, height: number): void {
        if (!this.isDefault) {
            throw new Error('Only the default framebuffer can resize via updateDimensions');
        }
        this.width = width;
        this.height = height;
    }

    download(data: Uint8Array): void {
        const expected = this.width * this.height * 4;
        if (data.byteLength !== expected) {
            throw new Error(`Framebuffer download size mismatch: got ${data.byteLength}, expected ${expected}`);
        }
        const gl = this.gl;
        const oldFb = gl.getParameter(gl.FRAMEBUFFER_BINDING) as WebGLFramebuffer | null;
        gl.bindFramebuffer(gl.FRAMEBUFFER, this.id);
        gl.readBuffer(this.isDefault ? gl.BACK : gl.COLOR_ATTACHMENT0);
        gl.readPixels(0, 0, this.width, this.height, gl.RGBA, gl.UNSIGNED_BYTE, data);
        gl.bindFramebuffer(gl.FRAMEBUFFER, oldFb);

        // Flip vertically to match top-down image layout (same as FramebufferGL.cpp)
        const rowBytes = this.width * 4;
        const tempRow = new Uint8Array(rowBytes);
        for (let y = 0; y < Math.floor(this.height / 2); ++y) {
            const topOffset = y * rowBytes;
            const bottomOffset = (this.height - 1 - y) * rowBytes;
            tempRow.set(data.subarray(topOffset, topOffset + rowBytes));
            data.copyWithin(topOffset, bottomOffset, bottomOffset + rowBytes);
            data.set(tempRow, bottomOffset);
        }
    }
}
