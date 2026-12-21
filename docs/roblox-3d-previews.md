# Roblox Interactive 3D Avatar & Catalog Item Previews

Zero-dependency WebGL1 interactive 3D renderers (with automatic 2D `<canvas>` fallback) for the Astro Roblox portal (`tools/roblox-astro/`).

## Modules

| File | Responsibility |
| --- | --- |
| `tools/roblox-astro/src/lib/avatar_3d.ts` | Shared zero-dep WebGL1 studio stage (`createInteractiveStage`), procedural unit geometry, articulated **R6 / R15** avatar rig builder, and `mountAvatar3D(container, opts)`. |
| `tools/roblox-astro/src/lib/preview_3d.ts` | Catalog item turntable previewer (`mountItemPreview3D(container, item, opts?)`) with stylized 3D archetypes and 2D canvas fallback. |
| `tools/roblox-astro/src/lib/avatar_canvas.ts` | Existing 2D layered `<canvas>` avatar renderer used automatically when WebGL1 is unavailable or when the user switches to `2D` mode. |

## Architecture & Rendering Pipeline

- **Zero external dependencies**: No Three.js, Babylon.js, or CDN scripts. All 4x4/3x3 matrix math, color parsing (CSS hex/rgb/hsl + Roblox BrickColor IDs), and procedural meshes are implemented in strict TypeScript.
- **Shared unit primitive VBOs**: Eight unit primitives (`box`, `bevelBox`, `cylinder`, `head`, `sphere`, `cone`, `torus`, `disc`) are uploaded once per WebGL context and reused across all body parts and accessories. Updating colors, rig type, scales, or equipped items incurs **zero GPU buffer reallocations**.
- **WebGL1 studio shader**:
  - Hemisphere ambient sky/ground fill
  - Warm front-top-right directional key light with wrapped diffuse + Blinn-Phong specular
  - Cool back-left rim light + Fresnel silhouette highlight
  - Soft radial floor shadow disc (`uMode = 1`) rendered in a dedicated transparent pass
  - Unlit/emissive mode (`uMode = 2`) for facial features and glowing accents
- **Interactive camera & controls**:
  - Smooth exponentially-damped pointer drag-to-orbit (`PointerEvent` + pointer capture)
  - Mouse wheel zoom (clamped distance bounds), double-click or `R` key to reset
  - Keyboard navigation (`ArrowLeft/Right/Up/Down`, `+/-`, `R`)
  - Compact overlay HUD pills: rig/category badge, `2D`/`3D` toggle, `Spin` auto-rotate toggle, and `Reset`
- **HiDPI & lifecycle**:
  - Automatic `devicePixelRatio` sizing (capped at `2x`) via `ResizeObserver` (with `window.resize` fallback)
  - Graceful `webglcontextlost` recovery into 2D fallback mode
  - `dispose()` cancels `requestAnimationFrame`, disconnects `ResizeObserver`, detaches all listeners, deletes all WebGL buffers/programs, and removes the mounted DOM root

## Avatar API (`avatar_3d.ts`)

```ts
import { mountAvatar3D, avatarStateTo3DOptions } from '../lib/avatar_3d';
import { AvatarApi } from '../lib/api';

const state = await AvatarApi.getMe();
const handle = mountAvatar3D(containerEl, {
  ...avatarStateTo3DOptions(state),
  autoRotate: true,
});

// Live updates without recreating the WebGL context:
handle.update({
  rigType: 'R15',
  headColor: '#f5cd30',
  heightScale: 1.05,
  wearing: ['valkyrie-helm', 'linked-sword', 'royal-cape'],
});

// Cleanup on unmount:
handle.dispose();
```

### Supported Avatar Features

- **R6**: 6 classic blocky parts (Head, Torso, Left/Right Arm, Left/Right Leg).
- **R15**: 15 articulated parts (Head, Upper/Lower Torso, Upper/Lower Arms + Hands, Upper/Lower Legs + Feet) with beveled plastic edges and subtle idle breathing/arm sway.
- **Equipped item layers**: Shirts/jackets/armor, pants/jeans/shorts, capes/wings, hats/crowns/valkyries/dominus/hair/halos, face shades/visors, and right-hand gear (swords, staffs, blasters).

## Catalog Item Turntable API (`preview_3d.ts`)

```ts
import { mountItemPreview3D } from '../lib/preview_3d';

const preview = mountItemPreview3D(containerEl, {
  itemKey: 'emerald-valkyrie',
  title: 'Emerald Valkyrie',
  category: 'Hat',
  isLimited: true,
});

preview.setAutoRotate(true);
preview.dispose();
```

### Supported Item Archetypes

`classifyItemArchetype(item)` maps catalog metadata (`itemKey`, `title`, `category`, `subcategory`, `itemType`) onto stylized 3D turntable silhouettes:

- **Hats**: `crown`, `valkyrie`, `dominus`, `wizard`, `fedora`, `helmet`
- **Accessories**: `wings`, `cape`, `glasses`, `headphones`, `halo`, `accessory`
- **Gear**: `sword`, `staff`, `blaster`, `shield`
- **Heads & Bundles**: `head`, `bundle`, `shirt`, `pants`

Limited items (`isLimited: true`) are presented on a dark turntable plinth with a gold rim ring.

## Verification

```bash
cd tools/roblox-astro && npx tsc --noEmit
```
