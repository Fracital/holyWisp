// Ported from /home/dev/src/kiemfp-Roblox/Rendering/GfxRender/RenderView.cpp
// and SceneManager.cpp (renderView pass order):
// clear -> opaque clusters -> sky -> transparent clusters (back-to-front) -> adorn -> flush.

import { AdornRender } from './adorn';
import { RenderCamera, type Vec3, type Vec4 } from './camera';
import { FastCluster, type ClusterLighting, type PartDescriptor } from './fast-cluster';
import { SkyRenderer, type SkyLightingParameters } from './sky';

export interface RenderPassStats {
  batches: number;
  opaqueBatches: number;
  transparentBatches: number;
  adornBatches: number;
  partCount: number;
}

export interface RenderDeviceLike {
  gl: WebGL2RenderingContext;
}

export class RenderView {
  public readonly gl: WebGL2RenderingContext;
  public readonly camera: RenderCamera;
  public readonly sky: SkyRenderer;
  public readonly cluster: FastCluster;
  public readonly adorn: AdornRender;

  private skyEnabled = true;
  private adornsEnabled = true;
  private clearColor: Vec4 = [0.54, 0.71, 0.90, 1.0];
  private lighting: ClusterLighting;
  private width = 1;
  private height = 1;
  private selectedPart: PartDescriptor | null = null;
  private showAxes = false;

  constructor(glOrDevice: WebGL2RenderingContext | RenderDeviceLike) {
    this.gl = 'gl' in glOrDevice ? glOrDevice.gl : glOrDevice;
    this.camera = new RenderCamera('gl');
    this.sky = new SkyRenderer(this.gl);
    this.cluster = new FastCluster(this.gl);
    this.adorn = new AdornRender(this.gl);

    this.lighting = {
      ambientColor: [0.34, 0.36, 0.40],
      lamp0Color: [0.95, 0.92, 0.85],
      lamp0Dir: [0.55, 0.70, 0.45],
      lamp1Color: [0.42, 0.50, 0.62],
      fogColor: [0.76, 0.84, 0.94],
      fogStart: 180,
      fogEnd: 1200,
      skyHorizonColor: [0.76, 0.84, 0.94],
    };
  }

  public setSize(width: number, height: number): void {
    this.width = Math.max(1, Math.floor(width));
    this.height = Math.max(1, Math.floor(height));
    this.gl.viewport(0, 0, this.width, this.height);
    this.camera.setAspect(this.width / this.height);
  }

  public getSize(): { width: number; height: number } {
    return { width: this.width, height: this.height };
  }

  public setSkyEnabled(enabled: boolean): void {
    this.skyEnabled = enabled;
  }

  public setAdornsEnabled(enabled: boolean): void {
    this.adornsEnabled = enabled;
  }

  public setShowAxes(show: boolean): void {
    this.showAxes = show;
  }

  public setSelectedPart(part: PartDescriptor | null): void {
    this.selectedPart = part;
  }

  public setClearColor(color: Vec4): void {
    this.clearColor = color;
  }

  public setLighting(
    ambient: Vec3,
    keyDirection: Vec3,
    keyColor: Vec3,
    fillColor: Vec3,
  ): void {
    this.lighting.ambientColor = ambient;
    this.lighting.lamp0Dir = keyDirection;
    this.lighting.lamp0Color = keyColor;
    this.lighting.lamp1Color = fillColor;
  }

  public setFog(color: Vec3, start: number, end: number): void {
    this.lighting.fogColor = color;
    this.lighting.fogStart = start;
    this.lighting.fogEnd = end;
  }

  public setSkyParameters(params: SkyLightingParameters, starCount = 3000, drawCelestial = true): void {
    this.sky.update(params, starCount, drawCelestial);
    this.lighting.skyHorizonColor = this.sky.getHorizonColor();
    this.lighting.lamp0Dir = this.sky.getSunDirection();
    this.clearColor = [params.skyAmbient[0], params.skyAmbient[1], params.skyAmbient[2], 1.0];
  }

  public renderFrame(): RenderPassStats {
    const gl = this.gl;

    // 1. Prerender sky state.
    this.sky.prerender();

    // 2. Clear color & depth.
    gl.viewport(0, 0, this.width, this.height);
    gl.clearColor(this.clearColor[0], this.clearColor[1], this.clearColor[2], this.clearColor[3]);
    gl.clearDepth(1.0);
    gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);

    // 3. Opaque FastCluster pass.
    const opaqueBatches = this.cluster.renderOpaque(this.camera, this.lighting);

    // 4. Sky pass (behind transparent geometry, passes LEQUAL at far plane).
    if (this.skyEnabled) {
      this.sky.render(this.camera, true);
    }

    // 5. Transparent FastCluster pass sorted back-to-front.
    const transparentBatches = this.cluster.renderTransparent(this.camera, this.lighting);

    // 6. Adorn pass (selection box wireframe, axes).
    let adornBatches = 0;
    if (this.adornsEnabled) {
      if (this.showAxes) {
        this.adorn.setObjectToWorldMatrix({
          position: [0, 0.05, 0],
          rotation: [1, 0, 0, 0, 1, 0, 0, 0, 1],
        });
        this.adorn.axes(6.0);
      }
      if (this.selectedPart) {
        this.adorn.boxWireframe(
          this.selectedPart.cframe,
          [
            this.selectedPart.size[0] + 0.08,
            this.selectedPart.size[1] + 0.08,
            this.selectedPart.size[2] + 0.08,
          ],
          [0.08, 0.68, 1.0, 1.0],
          true,
        );
      }
      adornBatches = this.adorn.render(this.camera);
    }

    // 7. Flush per-frame adorn queues.
    this.adorn.finishRenderPass();

    return {
      batches: opaqueBatches + transparentBatches + adornBatches + (this.skyEnabled ? 1 : 0),
      opaqueBatches,
      transparentBatches,
      adornBatches,
      partCount: this.cluster.getPartCount(),
    };
  }

  public dispose(): void {
    this.adorn.dispose();
    this.cluster.dispose();
    this.sky.dispose();
  }
}
