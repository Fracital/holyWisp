// Direct port of kiemfp-Roblox App/gui/GuiDraw.cpp, App/gui/GUI.cpp, and
// App/v8datamodel/GuiObject.cpp layout and paint math to HTML DOM elements
// overlaid on the WebGL2 canvas.

import type { Color3, GuiElementData, UDim2, Vec2 } from './rbxlx-loader';

// Matches MAX_BORDER_SIZE_PIXEL in App/v8datamodel/GuiObject.cpp
export const MAX_BORDER_SIZE_PIXEL = 100;

// Matches Gui::WidgetState in App/gui/GuiDraw.cpp
export const enum WidgetState {
  NOTHING = 0,
  HOVER = 1,
  DOWN_AWAY = 2,
  DOWN_OVER = 3,
}

export interface Rect2D {
  x: number;
  y: number;
  width: number;
  height: number;
}

export function clamp01(value: number): number {
  if (value < 0) return 0;
  if (value > 1) return 1;
  return value;
}

// Matches GuiObject::recalculateAbsolutePlacement size math (GuiObject.cpp:763)
export function computeAbsoluteSize(size: UDim2, parentSize: Vec2): Vec2 {
  return {
    x: size.x.scale * parentSize.x + size.x.offset,
    y: size.y.scale * parentSize.y + size.y.offset,
  };
}

// Matches GuiObject::recalculateAbsolutePlacement position + AnchorPoint math
// (GuiObject.cpp:766-773, with AnchorPoint clamped to [0, 1] per line 820)
export function computeAbsolutePosition(
  position: UDim2,
  anchorPoint: Vec2,
  absSize: Vec2,
  parentPos: Vec2,
  parentSize: Vec2,
): Vec2 {
  const ax = clamp01(anchorPoint.x);
  const ay = clamp01(anchorPoint.y);
  const baseX = parentPos.x + (position.x.scale * parentSize.x + position.x.offset);
  const baseY = parentPos.y + (position.y.scale * parentSize.y + position.y.offset);
  return {
    x: baseX - absSize.x * ax,
    y: baseY - absSize.y * ay,
  };
}

export function computeGuiRect(
  node: GuiElementData,
  parentPos: Vec2,
  parentSize: Vec2,
): Rect2D {
  const size = computeAbsoluteSize(node.size, parentSize);
  const pos = computeAbsolutePosition(node.position, node.anchorPoint, size, parentPos, parentSize);
  return {
    x: pos.x,
    y: pos.y,
    width: size.x,
    height: size.y,
  };
}

// Direct port of GuiDrawImage::computeUV (App/gui/GuiDraw.cpp:259-272)
export function computeUV(
  imageRectOffset: Vec2,
  imageRectSize: Vec2,
  imageSize: Vec2,
): { uvtl: Vec2; uvbr: Vec2 } {
  if (
    (imageRectOffset.x === 0 &&
      imageRectOffset.y === 0 &&
      imageRectSize.x === 0 &&
      imageRectSize.y === 0) ||
    imageSize.x === 0 ||
    imageSize.y === 0
  ) {
    return {
      uvtl: { x: 0, y: 0 },
      uvbr: { x: 1, y: 1 },
    };
  }
  return {
    uvtl: {
      x: clamp01(imageRectOffset.x / imageSize.x),
      y: clamp01(imageRectOffset.y / imageSize.y),
    },
    uvbr: {
      x: clamp01((imageRectOffset.x + imageRectSize.x) / imageSize.x),
      y: clamp01((imageRectOffset.y + imageRectSize.y) / imageSize.y),
    },
  };
}

export function color3ToCssRgba(color: Color3, alpha: number): string {
  const r = Math.round(clamp01(color.r) * 255);
  const g = Math.round(clamp01(color.g) * 255);
  const b = Math.round(clamp01(color.b) * 255);
  const a = clamp01(alpha);
  return `rgba(${r}, ${g}, ${b}, ${a})`;
}

function mapTextXAlign(align: GuiElementData['textXAlignment']): {
  textAlign: string;
  justifyContent: string;
} {
  if (align === 'Left') return { textAlign: 'left', justifyContent: 'flex-start' };
  if (align === 'Right') return { textAlign: 'right', justifyContent: 'flex-end' };
  return { textAlign: 'center', justifyContent: 'center' };
}

function mapTextYAlign(align: GuiElementData['textYAlignment']): string {
  if (align === 'Top') return 'flex-start';
  if (align === 'Bottom') return 'flex-end';
  return 'center';
}

export interface GuiDrawOptions {
  resolveAssetUrl?: (contentId: string) => string | null;
  onButtonClick?: (node: GuiElementData) => void;
}

export class GuiDrawRenderer {
  readonly root: HTMLDivElement;
  private readonly host: HTMLElement;
  private readonly options: GuiDrawOptions;
  private screenGuis: GuiElementData[] = [];

  constructor(host: HTMLElement, options: GuiDrawOptions = {}) {
    this.host = host;
    this.options = options;

    this.root = document.createElement('div');
    this.root.dataset.robloxGuiRoot = '1';
    this.root.style.position = 'absolute';
    this.root.style.inset = '0';
    this.root.style.pointerEvents = 'none';
    this.root.style.overflow = 'hidden';
    this.root.addEventListener('contextmenu', (ev) => {
      ev.preventDefault();
    });

    this.host.appendChild(this.root);
  }

  setScreenGuis(screenGuis: GuiElementData[]): void {
    this.screenGuis = screenGuis;
    this.render();
  }

  render(): void {
    const rect = this.root.getBoundingClientRect();
    const viewport: Vec2 = {
      x: rect.width || this.host.clientWidth,
      y: rect.height || this.host.clientHeight,
    };

    this.root.textContent = '';

    for (const gui of this.screenGuis) {
      if (!gui.visible) continue;
      const layer = this.createNodeElement(gui, { x: 0, y: 0 }, viewport);
      this.root.appendChild(layer);
    }
  }

  private createNodeElement(
    node: GuiElementData,
    parentPos: Vec2,
    parentSize: Vec2,
  ): HTMLElement {
    const isButton = node.className === 'TextButton';
    const isScreenGui = node.className === 'ScreenGui';
    const el = document.createElement(isButton ? 'button' : 'div');
    if (isButton) {
      (el as HTMLButtonElement).type = 'button';
    }

    el.dataset.robloxClass = node.className;
    el.dataset.robloxName = node.name;

    const absRect: Rect2D = isScreenGui
      ? { x: 0, y: 0, width: parentSize.x, height: parentSize.y }
      : computeGuiRect(node, parentPos, parentSize);

    // Position and size in parent-local coordinates (offset from parentPos)
    const localLeft = absRect.x - parentPos.x;
    const localTop = absRect.y - parentPos.y;

    el.style.position = 'absolute';
    el.style.left = `${localLeft}px`;
    el.style.top = `${localTop}px`;
    el.style.width = `${absRect.width}px`;
    el.style.height = `${absRect.height}px`;
    el.style.boxSizing = 'border-box';
    el.style.margin = '0';
    el.style.padding = '0';
    el.style.zIndex = String(node.zIndex);
    el.style.display = node.visible ? 'flex' : 'none';
    el.style.overflow = node.clipsDescendants ? 'hidden' : 'visible';
    el.style.pointerEvents = isButton ? 'auto' : 'none';

    // Matches GuiObject::render2dImpl (GuiObject.cpp:1166-1185):
    // background alpha = 1 - BackgroundTransparency, and border uses the same alpha.
    const alpha = clamp01(1 - node.backgroundTransparency);
    if (alpha > 0) {
      el.style.backgroundColor = color3ToCssRgba(node.backgroundColor3, alpha);
      const borderWidth = Math.max(0, Math.min(MAX_BORDER_SIZE_PIXEL, node.borderSizePixel));
      if (borderWidth > 0) {
        el.style.border = `${borderWidth}px solid ${color3ToCssRgba(node.borderColor3, alpha)}`;
      } else {
        el.style.border = 'none';
      }
    } else {
      el.style.backgroundColor = 'transparent';
      el.style.border = 'none';
    }

    if (node.className === 'TextLabel' || node.className === 'TextButton') {
      const xAlign = mapTextXAlign(node.textXAlignment);
      const yAlign = mapTextYAlign(node.textYAlignment);
      el.style.alignItems = yAlign;
      el.style.justifyContent = xAlign.justifyContent;
      el.style.textAlign = xAlign.textAlign;
      el.style.color = color3ToCssRgba(node.textColor3, 1);
      el.style.fontSize = `${node.textSize}px`;
      el.style.lineHeight = '1.15';
      el.style.whiteSpace = 'pre-wrap';
      el.style.fontFamily = '"Source Sans Pro", Arial, sans-serif';
      el.textContent = node.text;
    }

    if (isButton) {
      el.style.cursor = 'pointer';
      const setState = (state: WidgetState): void => {
        el.dataset.widgetState = String(state);
      };
      setState(WidgetState.NOTHING);
      el.addEventListener('pointerenter', () => setState(WidgetState.HOVER));
      el.addEventListener('pointerleave', () => setState(WidgetState.NOTHING));
      el.addEventListener('pointerdown', () => setState(WidgetState.DOWN_OVER));
      el.addEventListener('pointerup', () => setState(WidgetState.HOVER));
      el.addEventListener('click', () => {
        this.options.onButtonClick?.(node);
      });
    }

    if (node.className === 'ImageLabel' && node.image) {
      const resolved = this.options.resolveAssetUrl
        ? this.options.resolveAssetUrl(node.image)
        : node.image;
      if (resolved) {
        const img = document.createElement('img');
        img.src = resolved;
        img.alt = '';
        img.draggable = false;
        img.style.width = '100%';
        img.style.height = '100%';
        img.style.objectFit = 'fill';
        img.style.pointerEvents = 'none';
        el.appendChild(img);
      }
    }

    if (node.children.length > 0) {
      const childParentSize: Vec2 = { x: absRect.width, y: absRect.height };
      const childParentPos: Vec2 = { x: absRect.x, y: absRect.y };
      for (const child of node.children) {
        const childEl = this.createNodeElement(child, childParentPos, childParentSize);
        el.appendChild(childEl);
      }
    }

    return el;
  }

  destroy(): void {
    this.root.remove();
  }
}
