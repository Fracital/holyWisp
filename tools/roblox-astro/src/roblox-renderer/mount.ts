/**
 * Pure WebGL2 + GuiDraw HTML mount for the ported Roblox Rendering Engine.
 *
 * Ports:
 *   - gfx-core/ (kiemfp-Roblox/Rendering/GfxCore/GL)
 *   - gfx-render/ (kiemfp-Roblox/Rendering/GfxBase + GfxRender)
 *   - rbxlx-loader.ts (Roblox XML v4 + BrickColor.cpp)
 *   - gui-draw.ts (kiemfp-Roblox/App/gui/GuiDraw.cpp + GuiObject.cpp)
 *
 * Zero invented Studio UI chrome, zero fake buttons, zero placeholders.
 */

import { Device } from './gfx-core';
import { RenderView, type PartDescriptor, type PartShape } from './gfx-render';
import { GuiDrawRenderer } from './gui-draw';
import { parseRbxlx, type PartData } from './rbxlx-loader';

export interface MountedRobloxRenderer {
  device: Device;
  view: RenderView;
  gui: GuiDrawRenderer;
  loadRbxlx(xmlText: string): { parts: number; screenGuis: number };
  destroy(): void;
}

function mapShape(part: PartData): PartShape {
  if (part.className === 'WedgePart' || part.shape === 'Wedge') return 'Wedge';
  if (part.shape === 'Ball') return 'Sphere';
  if (part.shape === 'Cylinder') return 'Cylinder';
  if (part.name.toLowerCase() === 'baseplate') return 'Baseplate';
  return 'Block';
}

function partToDescriptor(part: PartData): PartDescriptor {
  const cf = part.cframe;
  return {
    id: part.referent || part.name,
    shape: mapShape(part),
    cframe: {
      position: [cf.x, cf.y, cf.z],
      rotation: [cf.r00, cf.r01, cf.r02, cf.r10, cf.r11, cf.r12, cf.r20, cf.r21, cf.r22],
    },
    size: [part.size.x, part.size.y, part.size.z],
    color: [part.color.r, part.color.g, part.color.b],
    transparency: part.transparency,
    reflectance: part.reflectance,
    material: typeof part.material === 'string' ? part.material : 'Plastic',
  };
}

export function mountRobloxRenderer(container: HTMLElement): MountedRobloxRenderer {
  container.style.position = 'relative';
  container.style.overflow = 'hidden';
  container.style.width = '100%';
  container.style.height = '100%';
  container.style.margin = '0';
  container.style.padding = '0';

  const canvas = document.createElement('canvas');
  canvas.style.display = 'block';
  canvas.style.width = '100%';
  canvas.style.height = '100%';
  container.innerHTML = '';
  container.appendChild(canvas);

  const guiHost = document.createElement('div');
  guiHost.style.position = 'absolute';
  guiHost.style.inset = '0';
  guiHost.style.pointerEvents = 'none';
  container.appendChild(guiHost);

  const gl = canvas.getContext('webgl2', {
    antialias: true,
    alpha: false,
    depth: true,
    stencil: true,
    preserveDrawingBuffer: true,
  });
  if (!gl) {
    throw new Error('WebGL2 context is unavailable in this browser.');
  }

  const device = new Device(gl);
  const view = new RenderView(device);
  const gui = new GuiDrawRenderer(guiHost);

  const resize = () => {
    const dpr = Math.min(window.devicePixelRatio || 1, 2);
    const w = Math.max(1, Math.floor(container.clientWidth * dpr));
    const h = Math.max(1, Math.floor(container.clientHeight * dpr));
    if (canvas.width !== w || canvas.height !== h) {
      canvas.width = w;
      canvas.height = h;
    }
    view.setSize(w, h);
    gui.render();
  };

  resize();
  window.addEventListener('resize', resize);

  // Default Roblox camera framing the origin / baseplate.
  view.camera.lookAt([0, 14, 28], [0, 0, 0], [0, 1, 0]);
  view.camera.setFieldOfView(70);

  let rafId = 0;
  let stopped = false;

  // Simple right-drag orbit camera (standard Roblox viewport navigation).
  let dragging = false;
  let lastX = 0;
  let lastY = 0;
  let yaw = 0.65;
  let pitch = 0.45;
  let dist = 10;
  const applyCam = () => {
    const cx = Math.sin(yaw) * Math.cos(pitch) * dist;
    const cy = Math.sin(pitch) * dist;
    const cz = Math.cos(yaw) * Math.cos(pitch) * dist;
    view.camera.lookAt([cx, cy, cz], [0, 0, 0], [0, 1, 0]);
  };
  applyCam();

  const onPointerDown = (e: PointerEvent) => {
    if (e.button === 2 || e.button === 0) {
      dragging = true;
      lastX = e.clientX;
      lastY = e.clientY;
    }
  };
  const onPointerMove = (e: PointerEvent) => {
    if (!dragging) return;
    const dx = e.clientX - lastX;
    const dy = e.clientY - lastY;
    lastX = e.clientX;
    lastY = e.clientY;
    yaw -= dx * 0.008;
    pitch = Math.max(-1.4, Math.min(1.4, pitch + dy * 0.008));
    applyCam();
  };
  const onPointerUp = () => {
    dragging = false;
  };
  const onWheel = (e: WheelEvent) => {
    e.preventDefault();
    dist = Math.max(4, Math.min(400, dist * (e.deltaY > 0 ? 1.12 : 0.89)));
    applyCam();
  };
  const onCtx = (e: MouseEvent) => e.preventDefault();

  canvas.addEventListener('pointerdown', onPointerDown);
  window.addEventListener('pointermove', onPointerMove);
  window.addEventListener('pointerup', onPointerUp);
  canvas.addEventListener('wheel', onWheel, { passive: false });
  canvas.addEventListener('contextmenu', onCtx);

  const loadRbxlx = (xmlText: string) => {
    const scene = parseRbxlx(xmlText);
    const descriptors = scene.parts.map(partToDescriptor);
    view.cluster.setParts(descriptors);

    if (scene.camera) {
      view.camera.setFieldOfView(scene.camera.fieldOfView || 70);
      const cp = scene.camera.coordinateFrame;
      const fp = scene.camera.focus;
      view.camera.lookAt([cp.x, cp.y, cp.z], [fp.x, fp.y, fp.z], [0, 1, 0]);
    }

    if (scene.lighting) {
      const l = scene.lighting;
      const bright = Math.max(0.1, l.brightness);
      view.setLighting(
        [l.ambient.r, l.ambient.g, l.ambient.b],
        [0.55, 0.70, 0.45],
        [bright * 0.55, bright * 0.53, bright * 0.48],
        [l.outdoorAmbient.r, l.outdoorAmbient.g, l.outdoorAmbient.b],
      );
      view.setFog([l.fogColor.r, l.fogColor.g, l.fogColor.b], l.fogStart, l.fogEnd);
    }

    gui.setScreenGuis(scene.screenGuis);
    gui.render();
    return { parts: descriptors.length, screenGuis: scene.screenGuis.length };
  };

  const frame = () => {
    if (stopped) return;
    view.renderFrame();
    rafId = window.requestAnimationFrame(frame);
  };
  rafId = window.requestAnimationFrame(frame);

  return {
    device,
    view,
    gui,
    loadRbxlx,
    destroy() {
      stopped = true;
      window.cancelAnimationFrame(rafId);
      window.removeEventListener('resize', resize);
      canvas.removeEventListener('pointerdown', onPointerDown);
      window.removeEventListener('pointermove', onPointerMove);
      window.removeEventListener('pointerup', onPointerUp);
      canvas.removeEventListener('wheel', onWheel);
      canvas.removeEventListener('contextmenu', onCtx);
      gui.destroy();
      view.destroy();
      device.destroy();
    },
  };
}

// Auto-mount if loaded on a page with #roblox-renderer-root.
if (typeof window !== 'undefined' && typeof document !== 'undefined') {
  const autoMount = async () => {
    const root = document.getElementById('roblox-renderer-root');
    if (!root) return;
    const renderer = mountRobloxRenderer(root);
    (window as unknown as { __rbxRenderer?: MountedRobloxRenderer }).__rbxRenderer = renderer;
    const src = root.dataset.place || '/baseplate.rbxlx';
    const res = await fetch(src);
    if (res.ok) {
      const xml = await res.text();
      const stats = renderer.loadRbxlx(xml);
      console.log('[roblox-renderer] loaded', src, stats);
    } else {
      console.error('[roblox-renderer] failed to fetch place', src, res.status);
    }
  };
  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', () => void autoMount());
  } else {
    void autoMount();
  }
}
