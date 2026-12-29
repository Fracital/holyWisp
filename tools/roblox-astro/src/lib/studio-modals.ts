// Roblox Studio 0.578 modal dialogs, popovers, and context menus.
// Pure DOM rendering driven strictly by studio_decomp.wasm UI state.

import {
  TOOLBOX_CATEGORY_TREE,
  TOOLBOX_TIMINGS,
  type ToolboxCategoryDef,
  type ToolboxCategoryId,
} from './studio-toolbox-catalog';
import {
  STUDIO_GENRES,
  renderGameSettingsDialog,
  renderPublishPlaceAsDialog,
  type AvatarAnimationMode,
  type AvatarCollisionMode,
  type AvatarTypeMode,
  type GameSettingsCategoryId,
  type GameSettingsState,
  type PlayableDeviceId,
  type PlayabilityMode,
  type PublishPlaceAsState,
  type StudioDialogHandle,
  type WorldPresetId,
} from './studio-plugin-game-settings';

export {
  TOOLBOX_CATEGORY_TREE,
  TOOLBOX_DRAG_MIME,
  TOOLBOX_INSTANCE_DRAG_MIME,
  TOOLBOX_TIMINGS,
  ToolboxCatalogRegistry,
  VERIFIED_TOOLBOX_MODELS,
  createToolboxCardElement,
  createToolboxDragController,
  createToolboxTooltipController,
  createViewportInstanceDragController,
  filterAndSortToolboxCatalog,
  formatToolboxCost,
  isAvatarAccessoryRow,
  makeCatalogId,
  normalizeCatalogEntry,
  openToolboxCategoryMenu,
  parseCatalogId,
  serializeToolboxDragPayload,
} from './studio-toolbox-catalog';
export type {
  CatalogItemId,
  ToolboxCatalogEntry,
  ToolboxCategoryDef,
  ToolboxCategoryId,
  ToolboxCategoryMenuHandle,
  ToolboxCategoryMenuOptions,
  ToolboxDragController,
  ToolboxDragControllerOptions,
  ToolboxDragPayload,
  ToolboxSortMode,
  ToolboxSubcategoryDef,
  ToolboxTooltipController,
  ToolboxTooltipOptions,
  ViewportInstanceDragOptions,
} from './studio-toolbox-catalog';

export type StudioUiEventFn = (kind: number, id?: number, arg?: string) => void;

export interface StudioAnchorRect {
  left: number;
  top: number;
  right: number;
  bottom: number;
  width?: number;
  height?: number;
}

export interface StudioModalOpts {
  wasmBytes?: number;
  wasmExports?: number;
  onOpenFile?: () => void;
  onSaveFile?: () => void;
  anchorRect?: StudioAnchorRect | DOMRect | null;
  cursorX?: number;
  cursorY?: number;
}

export interface StudioContextMenuOpts {
  onCopy?: () => void;
  onCut?: () => void;
  onPaste?: () => void;
  onRename?: (id: number) => void;
  onFocusCamera?: () => void;
  onSelectAll?: () => void;
  onOpenScript?: (node: { id: number; name: string; className: string }) => void;
}

export interface StudioContextMenuState {
  open?: boolean;
  target?: string;
  x?: number;
  y?: number;
  targetId?: number;
}

export interface StudioGameItem {
  placeId: number;
  name: string;
  desc?: string;
}

export interface StudioSettingItem {
  key?: string;
  label?: string;
  name?: string;
  category?: string;
  value?: boolean | string | number;
  enabled?: boolean;
  type?: string;
  options?: string[];
  desc?: string;
}

export interface StudioPluginItem {
  id?: string | number;
  name: string;
  version?: string;
  author?: string;
  enabled?: boolean;
  desc?: string;
  permissions?: {
    scriptInjection?: boolean;
    httpRequests?: boolean;
  };
}

export interface StudioPartItem {
  id: number;
  name: string;
  className?: string;
  x?: number;
  y?: number;
  z?: number;
  sx?: number;
  sy?: number;
  sz?: number;
  r?: number;
  g?: number;
  b?: number;
  material?: string;
  anchored?: boolean;
  canCollide?: boolean;
}

export type StudioModalId =
  | 'studio_settings'
  | 'game_settings'
  | 'publish_to_roblox'
  | 'open_from_roblox'
  | 'customize_shortcuts'
  | 'manage_plugins'
  | 'about_studio'
  | 'insert_object'
  | 'color_picker'
  | 'material_picker'
  | 'insert_service'
  | 'rig_builder'
  | 'collision_groups'
  | 'align_tool'
  | 'toolbox_category_menu';

export interface StudioModalState {
  activeModal?: StudioModalId | (string & {});
  contextMenu?: StudioContextMenuState;
  selectedId?: number;
  placeTitle?: string;
  user?: string;
  games?: StudioGameItem[];
  recent?: string[];
  parts?: StudioPartItem[];
  explorer?: Array<{ id: number; name: string; className?: string }>;
  studioSettings?: StudioSettingItem[] | Record<string, unknown>;
  gameSettings?: Record<string, unknown> | StudioSettingItem[];
  betaFeatures?: StudioSettingItem[] | Record<string, unknown>;
  plugins?: StudioPluginItem[];
  stats?: Record<string, unknown>;
  toolboxCategory?: ToolboxCategoryId;
  toolboxSubcategory?: string;
}

interface BrickColorSwatch {
  number: number;
  name: string;
  rgb: readonly [number, number, number];
}

// 64 canonical Roblox BrickColor swatches (names + exact RGB values).
const BRICK_COLORS: readonly BrickColorSwatch[] = [
  { number: 1, name: 'White', rgb: [242, 243, 243] },
  { number: 208, name: 'Light stone grey', rgb: [229, 228, 223] },
  { number: 194, name: 'Medium stone grey', rgb: [163, 162, 165] },
  { number: 199, name: 'Dark stone grey', rgb: [99, 95, 98] },
  { number: 26, name: 'Black', rgb: [27, 42, 53] },
  { number: 1003, name: 'Really black', rgb: [17, 17, 17] },
  { number: 1001, name: 'Institutional white', rgb: [248, 248, 248] },
  { number: 1002, name: 'Mid gray', rgb: [205, 205, 205] },
  { number: 21, name: 'Bright red', rgb: [196, 40, 28] },
  { number: 1004, name: 'Really red', rgb: [255, 0, 0] },
  { number: 101, name: 'Medium red', rgb: [218, 134, 122] },
  { number: 154, name: 'Dark red', rgb: [123, 46, 47] },
  { number: 221, name: 'Bright bluish violet', rgb: [67, 84, 147] },
  { number: 23, name: 'Bright blue', rgb: [13, 105, 172] },
  { number: 1010, name: 'Really blue', rgb: [0, 0, 255] },
  { number: 102, name: 'Medium blue', rgb: [110, 153, 202] },
  { number: 11, name: 'Pastel Blue', rgb: [128, 187, 219] },
  { number: 45, name: 'Light blue', rgb: [180, 210, 228] },
  { number: 1013, name: 'Cyan', rgb: [4, 175, 236] },
  { number: 107, name: 'Bright bluish green', rgb: [0, 143, 156] },
  { number: 1018, name: 'Teal', rgb: [18, 238, 212] },
  { number: 1019, name: 'Toothpaste', rgb: [0, 255, 255] },
  { number: 1020, name: 'Lime green', rgb: [0, 255, 0] },
  { number: 37, name: 'Bright green', rgb: [75, 151, 75] },
  { number: 28, name: 'Dark green', rgb: [40, 127, 71] },
  { number: 141, name: 'Earth green', rgb: [39, 70, 45] },
  { number: 119, name: 'Br. yellowish green', rgb: [164, 189, 71] },
  { number: 1022, name: 'Camo', rgb: [58, 125, 21] },
  { number: 1021, name: 'Shamrock', rgb: [91, 154, 76] },
  { number: 1023, name: 'Moss', rgb: [124, 156, 107] },
  { number: 24, name: 'Bright yellow', rgb: [245, 205, 48] },
  { number: 1009, name: 'New Yeller', rgb: [255, 255, 0] },
  { number: 105, name: 'Br. yellowish orange', rgb: [226, 155, 64] },
  { number: 106, name: 'Bright orange', rgb: [218, 133, 65] },
  { number: 1017, name: 'Deep orange', rgb: [255, 176, 0] },
  { number: 133, name: 'Neon orange', rgb: [213, 115, 61] },
  { number: 192, name: 'Reddish brown', rgb: [105, 64, 40] },
  { number: 217, name: 'Brown', rgb: [124, 92, 70] },
  { number: 18, name: 'Nougat', rgb: [204, 142, 105] },
  { number: 125, name: 'Light orange', rgb: [234, 184, 146] },
  { number: 5, name: 'Brick yellow', rgb: [215, 197, 154] },
  { number: 153, name: 'Sand red', rgb: [149, 121, 119] },
  { number: 135, name: 'Sand blue', rgb: [116, 134, 157] },
  { number: 136, name: 'Sand violet', rgb: [135, 124, 144] },
  { number: 151, name: 'Sand green', rgb: [120, 144, 130] },
  { number: 1016, name: 'Hot pink', rgb: [255, 0, 191] },
  { number: 1032, name: 'Magenta', rgb: [170, 0, 170] },
  { number: 222, name: 'Light reddish violet', rgb: [232, 186, 200] },
  { number: 104, name: 'Bright violet', rgb: [107, 50, 124] },
  { number: 1031, name: 'Royal purple', rgb: [98, 37, 209] },
  { number: 1025, name: 'Pastel orange', rgb: [255, 201, 201] },
  { number: 1026, name: 'Pastel violet', rgb: [177, 167, 255] },
  { number: 1027, name: 'Pastel blue-green', rgb: [159, 243, 233] },
  { number: 1028, name: 'Pastel green', rgb: [204, 255, 204] },
  { number: 1029, name: 'Pastel yellow', rgb: [255, 255, 204] },
  { number: 1030, name: 'Pastel brown', rgb: [255, 204, 153] },
  { number: 140, name: 'Earth blue', rgb: [32, 58, 86] },
  { number: 29, name: 'Medium green', rgb: [161, 196, 140] },
  { number: 38, name: 'Dark orange', rgb: [160, 95, 53] },
  { number: 127, name: 'Gold', rgb: [220, 188, 129] },
  { number: 1014, name: 'CGA brown', rgb: [170, 85, 0] },
  { number: 1015, name: 'Alder', rgb: [180, 128, 255] },
  { number: 1005, name: 'Bright bluish orange', rgb: [255, 102, 0] },
  { number: 1012, name: 'Deep blue', rgb: [33, 84, 185] },
];

interface MaterialDef {
  name: string;
  swatch: string;
  pattern: string;
  textureUrl?: string;
}

const MATERIALS: readonly MaterialDef[] = [
  { name: 'Plastic', swatch: '#b8bcc4', pattern: 'linear-gradient(135deg, #c6cad2 0%, #9ea4ae 100%)' },
  { name: 'SmoothPlastic', swatch: '#cfd5dd', pattern: 'linear-gradient(145deg, #e4e8ee 0%, #b5bcc6 100%)' },
  { name: 'Neon', swatch: '#59e5ff', pattern: 'radial-gradient(circle at 35% 35%, #b8f6ff 0%, #19c3e6 70%, #0d8fb0 100%)' },
  { name: 'Glass', swatch: '#bfe4f5', pattern: 'linear-gradient(135deg, rgba(255,255,255,0.85) 0%, rgba(155,212,238,0.55) 55%, rgba(110,175,210,0.75) 100%)' },
  { name: 'Metal', swatch: '#8f98a3', pattern: '#8f98a3', textureUrl: '/studio-textures/materials/metal.png' },
  { name: 'DiamondPlate', swatch: '#7c858f', pattern: '#7c858f', textureUrl: '/studio-textures/materials/diamondplate.png' },
  { name: 'Wood', swatch: '#9c6e44', pattern: '#9c6e44', textureUrl: '/studio-textures/materials/wood.png' },
  { name: 'WoodPlanks', swatch: '#8a5d36', pattern: '#8a5d36', textureUrl: '/studio-textures/materials/woodplanks.png' },
  { name: 'Brick', swatch: '#a95843', pattern: '#a95843', textureUrl: '/studio-textures/materials/brick.png' },
  { name: 'Cobblestone', swatch: '#86847f', pattern: '#86847f', textureUrl: '/studio-textures/materials/cobblestone.png' },
  { name: 'Concrete', swatch: '#9ea0a2', pattern: '#9ea0a2', textureUrl: '/studio-textures/materials/concrete.png' },
  { name: 'Granite', swatch: '#7f7872', pattern: '#7f7872', textureUrl: '/studio-textures/materials/granite.png' },
  { name: 'Marble', swatch: '#e5e3de', pattern: '#e5e3de', textureUrl: '/studio-textures/materials/marble.png' },
  { name: 'Slate', swatch: '#5f656e', pattern: '#5f656e', textureUrl: '/studio-textures/materials/slate.png' },
  { name: 'Fabric', swatch: '#9a7e9e', pattern: '#9a7e9e', textureUrl: '/studio-textures/materials/fabric.png' },
  { name: 'Sand', swatch: '#d9c28e', pattern: '#d9c28e', textureUrl: '/studio-textures/materials/sand.png' },
  { name: 'Grass', swatch: '#5b9445', pattern: '#5b9445', textureUrl: '/studio-textures/materials/grass.png' },
  { name: 'Ice', swatch: '#a9def5', pattern: '#a9def5', textureUrl: '/studio-textures/materials/ice.png' },
];

const CLASS_IMAGES_URL = '/studio-icons/ClassImages.PNG';
const CLASS_IMAGES_DARK_URL = '/studio-icons/ClassImages_dark.PNG';
const CLASS_IMAGES_WIDTH = 2352;
const CLASS_IMAGES_TILE = 16;

// All 206 per-class 0.578 Refresh PNGs present in /studio-icons/class-icons/{light,dark}/.
const CLASS_ICON_NAMES = new Set<string>([
  'Accessory', 'Actor', 'AdGui', 'AdPortal', 'AirController', 'AlignOrientation',
  'AlignPosition', 'AngularVelocity', 'Animation', 'AnimationConstraint',
  'AnimationController', 'Animator', 'ArcHandles', 'Atmosphere', 'Attachment', 'Backpack',
  'BallSocketConstraint', 'Beam', 'BillboardGui', 'BindableEvent', 'BindableFunction',
  'BlockMesh', 'BloomEffect', 'BlurEffect', 'BodyAngularVelocity', 'BodyColors', 'BodyForce',
  'BodyGyro', 'BodyPosition', 'BodyThrust', 'BodyVelocity', 'Bone', 'BoolValue',
  'BoxHandleAdornment', 'BrickColorValue', 'BubbleChatConfiguration', 'CFrameValue', 'Camera',
  'CanvasGroup', 'CharacterMesh', 'Chat', 'ChatInputBarConfiguration',
  'ChatWindowConfiguration', 'ChorusSoundEffect', 'ClickDetector', 'Client', 'ClimbController',
  'Clouds', 'ColorCorrectionEffect', 'CompressorSoundEffect', 'ConeHandleAdornment',
  'Configuration', 'CoreGui', 'CornerWedgePart', 'CylinderHandleAdornment',
  'CylindricalConstraint', 'Decal', 'DepthOfFieldEffect', 'Dialog', 'DialogChoice',
  'DistortionSoundEffect', 'EchoSoundEffect', 'EqualizerSoundEffect', 'Explosion',
  'FaceControls', 'Fire', 'FlangeSoundEffect', 'Folder', 'ForceField', 'Frame', 'GameSettings',
  'GroundController', 'Handles', 'Highlight', 'HingeConstraint', 'Humanoid',
  'HumanoidDescription', 'ImageButton', 'ImageHandleAdornment', 'ImageLabel', 'Lighting',
  'LineForce', 'LineHandleAdornment', 'LinearVelocity', 'LocalScript', 'LocalizationService',
  'LocalizationTable', 'MaterialService', 'MaterialVariant', 'MeshPart', 'Model',
  'ModuleScript', 'Motor6D', 'NegateOperation', 'NetworkClient', 'NoCollisionConstraint',
  'Package', 'PackageLink', 'Pants', 'Part', 'ParticleEmitter', 'PathfindingLink',
  'PathfindingModifier', 'PitchShiftSoundEffect', 'Plane', 'PlaneConstraint', 'Player',
  'Players', 'PluginGuiService', 'PointLight', 'PrismaticConstraint', 'ProximityPrompt',
  'RemoteEvent', 'RemoteFunction', 'RenderingTest', 'ReplicatedFirst', 'ReplicatedStorage',
  'ReverbSoundEffect', 'RigidConstraint', 'RobloxPluginGuiService', 'RocketPropulsion',
  'RodConstraint', 'RopeConstraint', 'ScreenGui', 'Script', 'ScrollingFrame', 'Seat',
  'SelectionBox', 'SelectionSphere', 'Server', 'ServerScriptService', 'ServerStorage',
  'Service', 'Shirt', 'ShirtGraphic', 'Sky', 'Smoke', 'Snap', 'Sound', 'SoundGroup',
  'SoundService', 'Sparkles', 'SpawnLocation', 'SpecialMesh', 'SphereHandleAdornment',
  'SpotLight', 'SpringConstraint', 'StandalonePluginScripts', 'StarterCharacterScripts',
  'StarterGui', 'StarterPack', 'StarterPlayer', 'StarterPlayerScripts', 'SunRaysEffect',
  'SurfaceAppearance', 'SurfaceGui', 'SurfaceLight', 'SurfaceSelection', 'SwimController',
  'TaskScheduler', 'Team', 'Teams', 'Terrain', 'TerrainDetail', 'TestService', 'TextBox',
  'TextButton', 'TextChannel', 'TextChatCommand', 'TextChatService', 'TextLabel', 'Texture',
  'Tool', 'Torque', 'TorsionSpringConstraint', 'Trail', 'TremoloSoundEffect', 'TrussPart',
  'UI', 'UIAspectRatioConstraint', 'UICorner', 'UIGradient', 'UIGridLayout', 'UIListLayout',
  'UIPadding', 'UIPageLayout', 'UIScale', 'UISizeConstraint', 'UIStroke', 'UITableLayout',
  'UITextSizeConstraint', 'UnionOperation', 'UniversalConstraint', 'Value', 'VectorForce',
  'VehicleSeat', 'VideoFrame', 'ViewportFrame', 'VoiceChatService', 'WedgePart', 'Weld',
  'WeldConstraint', 'Workspace', 'WorldModel', 'WrapLayer', 'WrapTarget',
]);

interface InsertableClass {
  name: string;
  category: string;
  spriteIdx: number;
  frequent?: boolean;
}

// Tile indices verified from docs/studio-0578-icon-map.json (ReflectionMetadata.xml + ClassImages.PNG).
const INSERT_CLASSES: readonly InsertableClass[] = [
  { name: 'Part', category: '3D Objects', spriteIdx: 1, frequent: true },
  { name: 'WedgePart', category: '3D Objects', spriteIdx: 1 },
  { name: 'CornerWedgePart', category: '3D Objects', spriteIdx: 1 },
  { name: 'Sphere', category: '3D Objects', spriteIdx: 1 },
  { name: 'Cylinder', category: '3D Objects', spriteIdx: 1 },
  { name: 'TrussPart', category: '3D Objects', spriteIdx: 1 },
  { name: 'MeshPart', category: '3D Objects', spriteIdx: 73 },
  { name: 'Model', category: 'Containers', spriteIdx: 2, frequent: true },
  { name: 'Folder', category: 'Containers', spriteIdx: 77, frequent: true },
  { name: 'Script', category: 'Scripting', spriteIdx: 6, frequent: true },
  { name: 'LocalScript', category: 'Scripting', spriteIdx: 18, frequent: true },
  { name: 'ModuleScript', category: 'Scripting', spriteIdx: 76 },
  { name: 'RemoteEvent', category: 'Scripting', spriteIdx: 75 },
  { name: 'RemoteFunction', category: 'Scripting', spriteIdx: 74 },
  { name: 'BindableEvent', category: 'Scripting', spriteIdx: 67 },
  { name: 'BindableFunction', category: 'Scripting', spriteIdx: 66 },
  { name: 'SpawnLocation', category: 'Gameplay', spriteIdx: 25, frequent: true },
  { name: 'Seat', category: 'Gameplay', spriteIdx: 35 },
  { name: 'VehicleSeat', category: 'Gameplay', spriteIdx: 35 },
  { name: 'Tool', category: 'Gameplay', spriteIdx: 17 },
  { name: 'ClickDetector', category: 'Gameplay', spriteIdx: 41 },
  { name: 'ProximityPrompt', category: 'Gameplay', spriteIdx: 124 },
  { name: 'Humanoid', category: 'Gameplay', spriteIdx: 9 },
  { name: 'PointLight', category: 'Lighting', spriteIdx: 13, frequent: true },
  { name: 'SpotLight', category: 'Lighting', spriteIdx: 13 },
  { name: 'SurfaceLight', category: 'Lighting', spriteIdx: 13 },
  { name: 'Sky', category: 'Lighting', spriteIdx: 28 },
  { name: 'Atmosphere', category: 'Lighting', spriteIdx: 28 },
  { name: 'BloomEffect', category: 'Lighting', spriteIdx: 83 },
  { name: 'ColorCorrectionEffect', category: 'Lighting', spriteIdx: 83 },
  { name: 'Decal', category: 'Effects', spriteIdx: 7, frequent: true },
  { name: 'Texture', category: 'Effects', spriteIdx: 10 },
  { name: 'ParticleEmitter', category: 'Effects', spriteIdx: 80 },
  { name: 'Fire', category: 'Effects', spriteIdx: 61 },
  { name: 'Smoke', category: 'Effects', spriteIdx: 59 },
  { name: 'Sparkles', category: 'Effects', spriteIdx: 42 },
  { name: 'Beam', category: 'Effects', spriteIdx: 96 },
  { name: 'Trail', category: 'Effects', spriteIdx: 93 },
  { name: 'Sound', category: 'Audio', spriteIdx: 11, frequent: true },
  { name: 'Attachment', category: 'Constraints', spriteIdx: 81 },
  { name: 'WeldConstraint', category: 'Constraints', spriteIdx: 94 },
  { name: 'ScreenGui', category: 'GUI', spriteIdx: 47, frequent: true },
  { name: 'BillboardGui', category: 'GUI', spriteIdx: 64 },
  { name: 'SurfaceGui', category: 'GUI', spriteIdx: 64 },
  { name: 'Frame', category: 'GUI', spriteIdx: 48 },
  { name: 'TextLabel', category: 'GUI', spriteIdx: 50 },
  { name: 'TextButton', category: 'GUI', spriteIdx: 51 },
  { name: 'ImageLabel', category: 'GUI', spriteIdx: 49 },
  { name: 'TextBox', category: 'GUI', spriteIdx: 51 },
  { name: 'IntValue', category: 'Values', spriteIdx: 4 },
  { name: 'NumberValue', category: 'Values', spriteIdx: 4 },
  { name: 'StringValue', category: 'Values', spriteIdx: 4 },
  { name: 'BoolValue', category: 'Values', spriteIdx: 4 },
  { name: 'ObjectValue', category: 'Values', spriteIdx: 4 },
];

const INSERT_CATEGORY_ORDER = [
  '3D Objects',
  'Containers',
  'Scripting',
  'Gameplay',
  'Lighting',
  'Effects',
  'Audio',
  'Constraints',
  'GUI',
  'Values',
] as const;

function createClassSprite(spriteIdx: number): HTMLSpanElement {
  const sp = el('span');
  const spriteUrl = isDarkStudioTheme() ? CLASS_IMAGES_DARK_URL : CLASS_IMAGES_URL;
  sp.setAttribute('aria-hidden', 'true');
  sp.style.display = 'inline-block';
  sp.style.width = `${CLASS_IMAGES_TILE}px`;
  sp.style.height = `${CLASS_IMAGES_TILE}px`;
  sp.style.flexShrink = '0';
  sp.style.backgroundImage = `url('${spriteUrl}')`;
  sp.style.backgroundRepeat = 'no-repeat';
  sp.style.backgroundSize = `${CLASS_IMAGES_WIDTH}px ${CLASS_IMAGES_TILE}px`;
  sp.style.backgroundPosition = `-${spriteIdx * CLASS_IMAGES_TILE}px 0px`;
  return sp;
}

function createClassIcon(className: string, spriteIdx: number): HTMLElement {
  if (!CLASS_ICON_NAMES.has(className)) {
    return createClassSprite(spriteIdx);
  }
  const theme = isDarkStudioTheme() ? 'dark' : 'light';
  const img = document.createElement('img');
  img.src = `/studio-icons/class-icons/${theme}/${className}.png`;
  img.alt = '';
  img.width = CLASS_IMAGES_TILE;
  img.height = CLASS_IMAGES_TILE;
  img.draggable = false;
  img.setAttribute('aria-hidden', 'true');
  img.style.display = 'inline-block';
  img.style.width = `${CLASS_IMAGES_TILE}px`;
  img.style.height = `${CLASS_IMAGES_TILE}px`;
  img.style.flexShrink = '0';
  img.style.objectFit = 'contain';
  img.addEventListener('error', () => {
    img.replaceWith(createClassSprite(spriteIdx));
  }, { once: true });
  return img;
}

interface ShortcutRow {
  action: string;
  category: string;
  shortcut: string;
}

const SHORTCUTS: readonly ShortcutRow[] = [
  { action: 'New Place / Start Page', category: 'File', shortcut: 'Ctrl+N' },
  { action: 'Open from File...', category: 'File', shortcut: 'Ctrl+O' },
  { action: 'Save to File', category: 'File', shortcut: 'Ctrl+S' },
  { action: 'Close Place', category: 'File', shortcut: 'Ctrl+W' },
  { action: 'Undo', category: 'Edit', shortcut: 'Ctrl+Z' },
  { action: 'Redo', category: 'Edit', shortcut: 'Ctrl+Y' },
  { action: 'Copy', category: 'Edit', shortcut: 'Ctrl+C' },
  { action: 'Cut', category: 'Edit', shortcut: 'Ctrl+X' },
  { action: 'Paste', category: 'Edit', shortcut: 'Ctrl+V' },
  { action: 'Duplicate', category: 'Edit', shortcut: 'Ctrl+D' },
  { action: 'Delete Selected', category: 'Edit', shortcut: 'Delete' },
  { action: 'Insert Object...', category: 'Model', shortcut: 'Ctrl+I' },
  { action: 'Select Tool', category: 'Tools', shortcut: '1' },
  { action: 'Move Tool', category: 'Tools', shortcut: '2' },
  { action: 'Scale Tool', category: 'Tools', shortcut: '3' },
  { action: 'Rotate Tool', category: 'Tools', shortcut: '4' },
  { action: 'Focus Camera', category: 'Camera', shortcut: 'F' },
  { action: 'Fly Forward / Back', category: 'Camera', shortcut: 'W / S' },
  { action: 'Fly Left / Right', category: 'Camera', shortcut: 'A / D' },
  { action: 'Fly Down / Up', category: 'Camera', shortcut: 'Q / E' },
  { action: 'Orbit Camera', category: 'Camera', shortcut: 'Right-Drag' },
  { action: 'Pan Camera', category: 'Camera', shortcut: 'Middle-Drag' },
  { action: 'Play / Stop Test', category: 'Test', shortcut: 'F5' },
  { action: 'Close Modal / Menu', category: 'UI', shortcut: 'Escape' },
];

const STUDIO_SETTINGS_CATS = [
  'Studio',
  'Rendering',
  'Physics',
  'Script Editor',
  'Audio',
  'Network',
  'Diagnostics',
] as const;

const GAME_SETTINGS_CATS = [
  'Basic Info',
  'Permissions',
  'Avatar',
  'World',
  'Options',
] as const;

const STUDIO_SETTING_CATEGORY_MAP: Record<string, (typeof STUDIO_SETTINGS_CATS)[number]> = {
  darkTheme: 'Studio',
  autoSave: 'Studio',
  autoSaveEnabled: 'Studio',
  autoSaveInterval: 'Studio',
  showGrid: 'Studio',
  snapToGrid: 'Studio',
  moveIncrement: 'Studio',
  rotateIncrement: 'Studio',
  showOutputTimestamps: 'Studio',
  clearOutputOnPlay: 'Studio',
  cameraSpeed: 'Rendering',
  graphicsMode: 'Rendering',
  qualityLevel: 'Rendering',
  showShadows: 'Rendering',
  newMaterialService: 'Rendering',
  collisionCheck: 'Physics',
  collisionsEnabled: 'Physics',
  joinSurfaces: 'Physics',
  showConstraintDetails: 'Physics',
  adaptiveTimestepping: 'Physics',
  uiDragDetectors: 'Physics',
  fontSize: 'Script Editor',
  autoIndent: 'Script Editor',
  lineNumbers: 'Script Editor',
  luauTypeSolver: 'Script Editor',
  audioApiBeta: 'Audio',
  httpEnabled: 'Network',
  replicationLag: 'Network',
  serverAuthoritative: 'Network',
  showPerfStats: 'Diagnostics',
};

const DEFAULT_STUDIO_SETTINGS: StudioSettingItem[] = [
  { key: 'darkTheme', label: 'Dark Theme', category: 'Studio', value: false, type: 'bool' },
  { key: 'showGrid', label: 'Show Grid', category: 'Studio', value: true, type: 'bool' },
  { key: 'snapToGrid', label: 'Snap to Grid', category: 'Studio', value: true, type: 'bool' },
  { key: 'moveIncrement', label: 'Move Increment (Studs)', category: 'Studio', value: 1, type: 'number' },
  { key: 'rotateIncrement', label: 'Rotate Increment (Degrees)', category: 'Studio', value: 45, type: 'number' },
  { key: 'autoSave', label: 'Auto-Recovery Enabled', category: 'Studio', value: true, type: 'bool' },
  { key: 'autoSaveInterval', label: 'Auto-Recovery Interval (Minutes)', category: 'Studio', value: 5, type: 'number' },
  { key: 'showOutputTimestamps', label: 'Show Output Timestamps', category: 'Studio', value: true, type: 'bool' },
  { key: 'cameraSpeed', label: 'Camera Speed', category: 'Rendering', value: 1.5, type: 'number' },
  { key: 'graphicsMode', label: 'Graphics Mode', category: 'Rendering', value: 'Automatic', type: 'select', options: ['Automatic', 'Direct3D11', 'Vulkan', 'OpenGL', 'Metal'] },
  { key: 'qualityLevel', label: 'Editor Quality Level', category: 'Rendering', value: 'Automatic', type: 'select', options: ['Automatic', 'Level 1', 'Level 5', 'Level 10', 'Level 21'] },
  { key: 'showShadows', label: 'Render Shadows', category: 'Rendering', value: true, type: 'bool' },
  { key: 'newMaterialService', label: 'Material Variants', category: 'Rendering', value: true, type: 'bool', desc: 'Custom PBR surface overrides in MaterialService' },
  { key: 'collisionCheck', label: 'Collisions', category: 'Physics', value: false, type: 'bool' },
  { key: 'joinSurfaces', label: 'Join Surfaces', category: 'Physics', value: false, type: 'bool' },
  { key: 'showConstraintDetails', label: 'Show Constraint Details', category: 'Physics', value: false, type: 'bool' },
  { key: 'adaptiveTimestepping', label: 'Adaptive Physics Timestepping', category: 'Physics', value: true, type: 'bool', desc: 'Variable step solver for idle assemblies' },
  { key: 'uiDragDetectors', label: 'DragDetectors', category: 'Physics', value: true, type: 'bool', desc: 'Interactive 3D drag handles on BaseParts' },
  { key: 'fontSize', label: 'Font Size', category: 'Script Editor', value: '12pt', type: 'select', options: ['10pt', '11pt', '12pt', '14pt', '16pt'] },
  { key: 'autoIndent', label: 'Auto-Indent', category: 'Script Editor', value: true, type: 'bool' },
  { key: 'lineNumbers', label: 'Show Line Numbers', category: 'Script Editor', value: true, type: 'bool' },
  { key: 'luauTypeSolver', label: 'New Luau Type Solver', category: 'Script Editor', value: true, type: 'bool', desc: 'Strict type inference across scripts' },
  { key: 'audioApiBeta', label: 'New Audio API', category: 'Audio', value: true, type: 'bool', desc: 'Graph-based AudioPlayer and AudioEmitter nodes' },
  { key: 'httpEnabled', label: 'Allow HTTP Requests', category: 'Network', value: false, type: 'bool' },
  { key: 'replicationLag', label: 'Incoming Replication Lag (ms)', category: 'Network', value: '0', type: 'select', options: ['0', '50', '100', '250'] },
  { key: 'serverAuthoritative', label: 'Server Authority', category: 'Network', value: true, type: 'bool', desc: 'Client prediction hooks for local testing' },
  { key: 'showPerfStats', label: 'Show Performance Stats', category: 'Diagnostics', value: false, type: 'bool' },
];

const GENRES = [
  'All',
  'Building',
  'Horror',
  'Town and City',
  'Military',
  'Comedy',
  'Medieval',
  'Adventure',
  'Sci-Fi',
  'Naval',
  'FPS',
  'RPG',
  'Sports',
  'Fighting',
  'Western',
] as const;

// Transient modal view state preserved across WASM re-renders of the same modal.
const viewState = {
  lastModal: '',
  studioCat: STUDIO_SETTINGS_CATS[0] as string,
  gameCat: GAME_SETTINGS_CATS[0] as string,
  gameCategoryId: 'basic_info' as GameSettingsCategoryId,
  search: '',
  selectedGameId: 0,
  selectedRecent: '',
  insertIndex: 0,
  insertTab: 'objects' as 'objects' | 'recommended',
  insertRecommendedOnly: false,
  capturingShortcutAction: '' as string,
  publishName: '',
  publishDesc: '',
  publishCreator: '',
  publishGenre: 'N/A',
  publishPublic: true,
  publishMode: 'create' as 'create' | 'overwrite',
  publishTeamCreate: false,
  publishSelectedTargetId: null as string | null,
  publishDevices: {
    Computer: true,
    Phone: true,
    Tablet: true,
    Console: false,
    VR: false,
  } as Record<PlayableDeviceId, boolean>,
  activePluginDialog: null as StudioDialogHandle | null,
  alignAxis: 'X' as 'X' | 'Y' | 'Z',
  alignMode: 'Center' as 'Min' | 'Center' | 'Max',
  escapeInstalled: false,
  lastDispatch: null as StudioUiEventFn | null,
};

function el<K extends keyof HTMLElementTagNameMap>(
  tag: K,
  className?: string,
  text?: string,
): HTMLElementTagNameMap[K] {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text !== undefined) node.textContent = text;
  return node;
}

function closeModal(dispatchEvent: StudioUiEventFn): void {
  dispatchEvent(14, 0, '');
}

function closeContextMenu(dispatchEvent: StudioUiEventFn): void {
  dispatchEvent(15, 0, '');
}

function ensureEscapeListener(dispatchEvent: StudioUiEventFn): void {
  viewState.lastDispatch = dispatchEvent;
  if (viewState.escapeInstalled) return;
  viewState.escapeInstalled = true;
  document.addEventListener('keydown', (ev: KeyboardEvent) => {
    if (ev.key !== 'Escape' || !viewState.lastDispatch) return;
    const tbTooltip = document.querySelector('.st-tb-tooltip.is-open') as HTMLElement | null;
    if (tbTooltip) {
      tbTooltip.classList.remove('is-open');
      tbTooltip.setAttribute('aria-hidden', 'true');
    }
    const modalRoot = document.querySelector('.st-modal-backdrop, .st-popover-backdrop') as HTMLElement | null;
    const ctxRoot = document.querySelector('.st-ctx-menu:not(.st-tb-cat-menu)') as HTMLElement | null;
    if (ctxRoot && !ctxRoot.hidden) {
      ev.preventDefault();
      closeContextMenu(viewState.lastDispatch);
      return;
    }
    if (modalRoot && !modalRoot.hidden) {
      ev.preventDefault();
      closeModal(viewState.lastDispatch);
    }
  });
}

function asBool(v: unknown): boolean {
  if (typeof v === 'boolean') return v;
  if (typeof v === 'number') return v !== 0;
  if (typeof v === 'string') {
    const s = v.trim().toLowerCase();
    return s === 'true' || s === '1' || s === 'yes' || s === 'on';
  }
  return false;
}

function inferSettingType(item: StudioSettingItem): 'bool' | 'number' | 'select' | 'string' {
  const raw = (item.type || '').trim().toLowerCase();
  if (raw === 'number' || raw === 'int' || raw === 'float' || raw === 'double') return 'number';
  if (raw === 'select' || raw === 'enum') return 'select';
  if (raw === 'string' || raw === 'text') return 'string';
  if (raw === 'bool' || raw === 'boolean') return 'bool';
  if (item.options && item.options.length > 0) return 'select';
  if (typeof item.value === 'number') return 'number';
  if (typeof item.value === 'boolean') return 'bool';
  if (typeof item.value === 'string') {
    const s = item.value.trim().toLowerCase();
    if (s === 'true' || s === 'false') return 'bool';
    if (s !== '' && !Number.isNaN(Number(s))) return 'number';
    return 'string';
  }
  return 'bool';
}

function normalizeStudioSettings(state: StudioModalState): Array<StudioSettingItem & { idx: number; inputType: 'bool' | 'number' | 'select' | 'string' }> {
  const raw = state.studioSettings;
  if (Array.isArray(raw) && raw.length > 0) {
    return raw.map((item, idx) => {
      const key = item.key || item.name || `setting_${idx}`;
      const inputType = inferSettingType(item);
      const category = item.category || STUDIO_SETTING_CATEGORY_MAP[key] || 'Studio';
      return {
        idx,
        key,
        label: item.label || item.name || item.key || `Setting ${idx + 1}`,
        category,
        value: item.value !== undefined ? item.value : Boolean(item.enabled),
        enabled: item.enabled !== undefined ? asBool(item.enabled) : asBool(item.value),
        type: inputType,
        inputType,
        options: item.options,
        desc: item.desc,
      };
    });
  }
  if (raw && typeof raw === 'object') {
    const rec = raw as Record<string, unknown>;
    return DEFAULT_STUDIO_SETTINGS.map((def, idx) => {
      const k = def.key || `setting_${idx}`;
      const v = k in rec ? rec[k] : def.value;
      const inputType = inferSettingType({ ...def, value: v as boolean | string | number });
      return { ...def, idx, inputType, value: v as boolean | string | number, enabled: asBool(v) };
    });
  }
  return DEFAULT_STUDIO_SETTINGS.map((def, idx) => ({ ...def, idx, inputType: inferSettingType(def) }));
}

function getGameSetting(state: StudioModalState, key: string, fallback: string): string {
  const raw = state.gameSettings;
  if (raw && !Array.isArray(raw) && typeof raw === 'object') {
    const v = (raw as Record<string, unknown>)[key];
    if (v !== undefined && v !== null) return String(v);
  }
  if (Array.isArray(raw)) {
    const hit = raw.find((r) => r.key === key || r.name === key);
    if (hit && hit.value !== undefined) return String(hit.value);
  }
  return fallback;
}

function createCloseSvg(): SVGSVGElement {
  const ns = 'http://www.w3.org/2000/svg';
  const svg = document.createElementNS(ns, 'svg');
  svg.setAttribute('viewBox', '0 0 10 10');
  svg.setAttribute('width', '10');
  svg.setAttribute('height', '10');
  svg.setAttribute('aria-hidden', 'true');
  const path = document.createElementNS(ns, 'path');
  path.setAttribute('d', 'M1 1 L9 9 M9 1 L1 9');
  path.setAttribute('stroke', 'currentColor');
  path.setAttribute('stroke-width', '1.3');
  path.setAttribute('stroke-linecap', 'round');
  svg.append(path);
  return svg;
}

function styleSectionHeading(node: HTMLElement): HTMLElement {
  node.style.fontSize = '13px';
  node.style.fontWeight = '600';
  node.style.color = 'var(--st-fg)';
  node.style.paddingBottom = '6px';
  node.style.borderBottom = '1px solid var(--st-ribbon-border)';
  return node;
}

function attachDialogContextMenuGuard(root: HTMLElement): void {
  root.addEventListener('contextmenu', (ev) => {
    ev.preventDefault();
  });
}

function isDarkStudioTheme(): boolean {
  if (typeof document === 'undefined') return false;
  return document.documentElement.getAttribute('data-studio-theme') === 'dark';
}

function buildDialogShell(
  title: string,
  dispatchEvent: StudioUiEventFn,
  widthPx: number,
  heightPx?: number,
  iconSrc?: string,
): {
  backdrop: HTMLDivElement;
  dialog: HTMLDivElement;
  body: HTMLDivElement;
  footer: HTMLDivElement;
} {
  const backdrop = el('div', 'st-modal-backdrop');
  attachDialogContextMenuGuard(backdrop);
  backdrop.addEventListener('mousedown', (ev) => {
    if (ev.target === backdrop) closeModal(dispatchEvent);
  });

  const dialog = el('div', 'st-modal');
  dialog.setAttribute('role', 'dialog');
  dialog.setAttribute('aria-modal', 'true');
  dialog.setAttribute('aria-label', title);
  dialog.style.width = `${widthPx}px`;
  dialog.style.maxWidth = 'calc(100vw - 24px)';
  dialog.style.borderRadius = '2px';
  if (heightPx) {
    dialog.style.height = `${heightPx}px`;
    dialog.style.maxHeight = 'calc(100vh - 24px)';
  }

  const header = el('div', 'st-modal-header');
  header.style.flex = '0 0 30px';
  header.style.height = '30px';
  header.style.padding = '0 4px 0 10px';

  const titleEl = el('div', 'st-modal-title');
  titleEl.style.display = 'inline-flex';
  titleEl.style.alignItems = 'center';
  titleEl.style.gap = '6px';
  titleEl.style.fontSize = '12px';
  titleEl.style.fontWeight = '600';
  if (iconSrc) {
    const ico = document.createElement('img');
    ico.src = iconSrc;
    ico.alt = '';
    ico.width = 16;
    ico.height = 16;
    ico.style.display = 'block';
    ico.style.flexShrink = '0';
    titleEl.append(ico);
  }
  titleEl.append(document.createTextNode(title));

  const closeBtn = el('button', 'st-modal-close');
  closeBtn.type = 'button';
  closeBtn.title = 'Close (Esc)';
  closeBtn.setAttribute('aria-label', 'Close');
  closeBtn.append(createCloseSvg());
  closeBtn.addEventListener('click', () => closeModal(dispatchEvent));
  header.append(titleEl, closeBtn);

  const body = el('div', 'st-modal-body');
  const footer = el('div', 'st-modal-footer');
  footer.style.flex = '0 0 40px';
  footer.style.height = '40px';
  footer.style.padding = '0 12px';
  dialog.append(header, body, footer);
  backdrop.append(dialog);
  return { backdrop, dialog, body, footer };
}

function isValidAnchorRect(
  r: StudioAnchorRect | DOMRect | null | undefined,
): r is StudioAnchorRect | DOMRect {
  if (!r) return false;
  const w = typeof r.width === 'number' ? r.width : r.right - r.left;
  const h = typeof r.height === 'number' ? r.height : r.bottom - r.top;
  return (
    Number.isFinite(r.left) &&
    Number.isFinite(r.top) &&
    Number.isFinite(r.right) &&
    Number.isFinite(r.bottom) &&
    w > 0 &&
    h > 0
  );
}

function applyAcrylicSurface(node: HTMLElement, dark = isDarkStudioTheme()): void {
  node.style.background = dark
    ? 'var(--st-acrylic-bg, rgba(46, 46, 46, 0.92))'
    : 'var(--st-acrylic-bg, rgba(249, 249, 249, 0.92))';
  node.style.backdropFilter = 'blur(30px) saturate(150%)';
  node.style.setProperty('-webkit-backdrop-filter', 'blur(30px) saturate(150%)');
  node.style.border = dark
    ? '1px solid var(--st-acrylic-border, rgba(255, 255, 255, 0.09))'
    : '1px solid var(--st-acrylic-border, rgba(0, 0, 0, 0.08))';
  node.style.boxShadow = dark
    ? 'var(--st-acrylic-shadow, 0 10px 28px rgba(0, 0, 0, 0.44))'
    : 'var(--st-acrylic-shadow, 0 8px 20px rgba(0, 0, 0, 0.14))';
}

function buildPopoverShell(
  ariaLabel: string,
  popoverClass: string,
  dispatchEvent: StudioUiEventFn,
  widthPx: number,
  maxHeightPx: number,
  opts: StudioModalOpts | undefined,
  defaultPos: { left: number; top: number },
  side: 'below' | 'left' = 'below',
): {
  backdrop: HTMLDivElement;
  popover: HTMLDivElement;
} {
  // Transparent click-outside backdrop with zero screen dim.
  const backdrop = el('div', 'st-popover-backdrop');
  attachDialogContextMenuGuard(backdrop);
  backdrop.addEventListener('mousedown', (ev) => {
    if (ev.target === backdrop) closeModal(dispatchEvent);
  });

  const popover = el('div', popoverClass);
  popover.setAttribute('role', 'dialog');
  popover.setAttribute('aria-label', ariaLabel);
  popover.style.width = `${widthPx}px`;
  popover.style.maxHeight = `${Math.min(maxHeightPx, Math.max(160, window.innerHeight - 16))}px`;

  const pad = 6;
  const effH = Math.min(maxHeightPx, Math.max(160, window.innerHeight - 16));
  let left = defaultPos.left;
  let top = defaultPos.top;

  if (isValidAnchorRect(opts?.anchorRect)) {
    const r = opts.anchorRect;
    if (side === 'left') {
      left = r.left - widthPx - 4;
      if (left < pad && r.right + 4 + widthPx <= window.innerWidth - pad) {
        left = r.right + 4;
      }
      top = r.top;
    } else {
      left = r.left;
      top = r.bottom + 2;
      if (top + effH > window.innerHeight - pad && r.top - effH - 2 >= pad) {
        top = r.top - effH - 2;
      }
    }
  } else if (
    typeof opts?.cursorX === 'number' &&
    typeof opts?.cursorY === 'number' &&
    Number.isFinite(opts.cursorX) &&
    Number.isFinite(opts.cursorY)
  ) {
    left = opts.cursorX + 4;
    top = opts.cursorY + 4;
  }

  left = Math.max(pad, Math.min(left, window.innerWidth - widthPx - pad));
  top = Math.max(pad, Math.min(top, window.innerHeight - effH - pad));
  popover.style.left = `${Math.round(left)}px`;
  popover.style.top = `${Math.round(top)}px`;
  applyAcrylicSurface(popover);

  popover.addEventListener('mousedown', (ev) => ev.stopPropagation());
  backdrop.append(popover);
  return { backdrop, popover };
}

function makeButton(
  label: string,
  primary: boolean,
  onClick: () => void,
): HTMLButtonElement {
  const b = el('button', primary ? 'st-modal-btn st-modal-btn-primary' : 'st-modal-btn', label);
  b.type = 'button';
  b.addEventListener('click', onClick);
  return b;
}

function renderStudioSettings(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  rerender: () => void,
): HTMLElement {
  const { backdrop, body, footer } = buildDialogShell(
    'Studio Settings',
    dispatchEvent,
    680,
    480,
    '/studio-icons/file_studiosettings.png',
  );
  const sidebar = el('div', 'st-modal-sidebar');
  sidebar.setAttribute('role', 'tablist');
  sidebar.style.flex = '0 0 172px';
  sidebar.style.width = '172px';
  const content = el('div', 'st-modal-content');
  content.style.padding = '12px 16px';
  const items = normalizeStudioSettings(state);

  for (const cat of STUDIO_SETTINGS_CATS) {
    const nav = el('button', 'st-modal-nav-item', cat);
    nav.type = 'button';
    nav.setAttribute('role', 'tab');
    const isActive = viewState.studioCat === cat;
    if (isActive) nav.classList.add('is-active');
    nav.style.borderLeft = isActive ? '2px solid var(--st-accent, #2f6fbf)' : '2px solid transparent';
    nav.style.padding = '7px 12px';
    nav.setAttribute('aria-selected', isActive ? 'true' : 'false');
    nav.addEventListener('click', () => {
      viewState.studioCat = cat;
      rerender();
    });
    sidebar.append(nav);
  }

  const search = el('input', 'st-modal-search');
  search.type = 'search';
  search.placeholder = 'Search settings...';
  search.setAttribute('aria-label', 'Search settings');
  search.value = viewState.search;
  search.style.marginBottom = '10px';
  content.append(search);

  const headingEl = styleSectionHeading(el('div', 'st-modal-section', viewState.studioCat));
  const listWrap = el('div');

  const renderRows = (query: string) => {
    const q = query.trim().toLowerCase();
    headingEl.textContent = q ? `Search Results (${viewState.studioCat} / All)` : viewState.studioCat;
    listWrap.innerHTML = '';

    const shown = q
      ? items.filter(
          (it) =>
            (it.label || '').toLowerCase().includes(q) ||
            (it.key || '').toLowerCase().includes(q) ||
            (it.category || '').toLowerCase().includes(q),
        )
      : items.filter((it) => it.category === viewState.studioCat);

    if (shown.length === 0) {
      const empty = el('div', 'st-modal-row');
      empty.style.color = 'var(--st-muted)';
      empty.append(el('span', undefined, q ? 'No matching settings.' : 'No settings in this category.'));
      listWrap.append(empty);
      return;
    }

    for (const item of shown) {
      const row = el('div', 'st-modal-row');
      row.style.display = 'grid';
      row.style.gridTemplateColumns = 'minmax(0, 1fr) 210px';
      row.style.alignItems = 'center';
      row.style.gap = '12px';
      row.style.padding = '6px 4px';

      const lblWrap = el('div');
      lblWrap.style.minWidth = '0';
      const ctrlId = `st-setting-${item.idx}`;
      const lbl = el('label', undefined, item.label || item.key || 'Setting');
      lbl.htmlFor = ctrlId;
      lbl.style.fontWeight = '400';
      lbl.style.display = 'block';
      lblWrap.append(lbl);
      if (item.desc) {
        const desc = el('div', undefined, item.desc);
        desc.style.fontSize = '11px';
        desc.style.color = 'var(--st-muted)';
        desc.style.marginTop = '2px';
        lblWrap.append(desc);
      }

      const key = item.key || `setting_${item.idx}`;
      const ctrlWrap = el('div');
      ctrlWrap.style.display = 'flex';
      ctrlWrap.style.alignItems = 'center';
      ctrlWrap.style.justifyContent = 'flex-end';

      if (item.inputType === 'select' && item.options && item.options.length > 0) {
        const sel = el('select', 'st-modal-select');
        sel.id = ctrlId;
        sel.style.width = '100%';
        sel.style.height = '24px';
        for (const opt of item.options) {
          const o = el('option', undefined, opt);
          o.value = opt;
          if (String(item.value) === opt) o.selected = true;
          sel.append(o);
        }
        sel.addEventListener('change', () => {
          dispatchEvent(22, item.idx, `${key}=${sel.value}`);
        });
        ctrlWrap.append(sel);
      } else if (item.inputType === 'number') {
        const inp = el('input', 'st-modal-input');
        inp.id = ctrlId;
        inp.type = 'number';
        inp.step = 'any';
        inp.style.width = '110px';
        inp.style.height = '24px';
        inp.value = item.value !== undefined && item.value !== null ? String(item.value) : '0';
        inp.addEventListener('change', () => {
          dispatchEvent(22, item.idx, `${key}=${inp.value}`);
        });
        ctrlWrap.append(inp);
      } else if (item.inputType === 'string') {
        const inp = el('input', 'st-modal-input');
        inp.id = ctrlId;
        inp.type = 'text';
        inp.style.width = '100%';
        inp.style.height = '24px';
        inp.value = item.value !== undefined && item.value !== null ? String(item.value) : '';
        inp.addEventListener('change', () => {
          dispatchEvent(22, item.idx, `${key}=${inp.value}`);
        });
        ctrlWrap.append(inp);
      } else {
        const chk = el('input');
        chk.id = ctrlId;
        chk.type = 'checkbox';
        chk.style.width = '15px';
        chk.style.height = '15px';
        chk.style.margin = '0';
        chk.style.cursor = 'pointer';
        chk.checked = asBool(item.value);
        chk.addEventListener('change', () => {
          dispatchEvent(22, item.idx, `${key}=${chk.checked ? '1' : '0'}`);
        });
        ctrlWrap.append(chk);
      }
      row.append(lblWrap, ctrlWrap);
      listWrap.append(row);
    }
  };

  search.addEventListener('input', () => {
    viewState.search = search.value;
    renderRows(viewState.search);
  });

  renderRows(viewState.search);
  content.append(headingEl, listWrap);
  body.append(sidebar, content);
  footer.append(makeButton('Close', true, () => closeModal(dispatchEvent)));
  return backdrop;
}

function normalizePlayability(raw: string): PlayabilityMode {
  const s = raw.trim().toLowerCase();
  if (s === 'public') return 'Public';
  if (s === 'friends') return 'Friends';
  return 'Private';
}

function normalizeAvatarType(raw: string): AvatarTypeMode {
  const s = raw.trim().toLowerCase();
  if (s === 'r6') return 'R6';
  if (s === 'player choice' || s === 'playerchoice') return 'PlayerChoice';
  return 'R15';
}

function normalizeAvatarCollision(raw: string): AvatarCollisionMode {
  const s = raw.trim().toLowerCase();
  if (s === 'inner box' || s === 'innerbox') return 'InnerBox';
  return 'OuterBox';
}

function normalizeAvatarAnimation(raw: string): AvatarAnimationMode {
  const s = raw.trim().toLowerCase();
  if (s === 'player choice' || s === 'playerchoice') return 'PlayerChoice';
  return 'Standard';
}

function renderGameSettings(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  _rerender: () => void,
): HTMLElement {
  const backdrop = el('div', 'st-modal-backdrop');
  attachDialogContextMenuGuard(backdrop);
  backdrop.addEventListener('mousedown', (ev) => {
    if (ev.target === backdrop) closeModal(dispatchEvent);
  });

  const dialog = el('div', 'st-modal');
  dialog.setAttribute('role', 'dialog');
  dialog.setAttribute('aria-modal', 'true');
  dialog.setAttribute('aria-label', 'Game Settings');
  dialog.style.width = '820px';
  dialog.style.maxWidth = 'calc(100vw - 24px)';
  dialog.style.height = '600px';
  dialog.style.maxHeight = 'calc(100vh - 24px)';
  dialog.style.padding = '0';
  dialog.style.borderRadius = '2px';
  dialog.style.overflow = 'hidden';

  const presetRaw = getGameSetting(state, 'worldPreset', 'classic').trim().toLowerCase();
  const worldPreset: WorldPresetId | null =
    presetRaw === 'classic' || presetRaw === 'realistic' || presetRaw === 'action'
      ? presetRaw
      : null;

  const gsState: GameSettingsState = {
    activeCategory: viewState.gameCategoryId,
    title: 'Game Settings',
    basicInfo: {
      name: getGameSetting(state, 'name', state.placeTitle || 'Untitled Place'),
      description: getGameSetting(state, 'description', ''),
      creator: getGameSetting(state, 'creator', state.user || 'Me'),
      genre: getGameSetting(state, 'genre', 'N/A'),
      playableDevices: {
        Computer: asBool(getGameSetting(state, 'deviceComputer', '1')),
        Phone: asBool(getGameSetting(state, 'devicePhone', '1')),
        Tablet: asBool(getGameSetting(state, 'deviceTablet', '1')),
        Console: asBool(getGameSetting(state, 'deviceConsole', '0')),
        VR: asBool(getGameSetting(state, 'deviceVR', '0')),
      },
    },
    permissions: {
      playability: normalizePlayability(getGameSetting(state, 'playability', 'Private')),
      collaborators: [],
    },
    monetization: {
      paidAccessEnabled: asBool(getGameSetting(state, 'paidAccessEnabled', '0')),
      paidAccessPrice: Number(getGameSetting(state, 'paidAccessPrice', '25')) || 25,
      privateServersEnabled: asBool(getGameSetting(state, 'privateServersEnabled', '0')),
      privateServerPrice: Number(getGameSetting(state, 'privateServerPrice', '100')) || 100,
      subscriptionsEnabled: asBool(getGameSetting(state, 'subscriptionsEnabled', '0')),
    },
    security: {
      allowHttpRequests: asBool(getGameSetting(state, 'httpEnabled', '0')),
      enableStudioAccessToApiServices: asBool(getGameSetting(state, 'apiAccess', '1')),
      allowThirdPartySales: asBool(getGameSetting(state, 'thirdPartySales', '0')),
      allowThirdPartyTeleports: asBool(getGameSetting(state, 'thirdPartyTeleports', '0')),
    },
    places: [
      {
        id: String(state.games?.[0]?.placeId || 0),
        name: state.placeTitle || 'Start Place',
        isStartPlace: true,
        maxPlayers: Number(getGameSetting(state, 'maxPlayers', '50')) || 50,
      },
    ],
    localization: {
      sourceLocale: getGameSetting(state, 'sourceLocale', 'en-us'),
      autoTextCapture: asBool(getGameSetting(state, 'autoTextCapture', '0')),
      autoTranslate: asBool(getGameSetting(state, 'autoTranslate', '0')),
    },
    avatar: {
      avatarType: normalizeAvatarType(getGameSetting(state, 'avatarType', 'R15')),
      animation: normalizeAvatarAnimation(getGameSetting(state, 'avatarAnimation', 'Standard')),
      collision: normalizeAvatarCollision(getGameSetting(state, 'avatarCollision', 'OuterBox')),
      scale: { height: 100, width: 100, head: 100, bodyType: 0, proportions: 0 },
    },
    world: {
      preset: worldPreset,
      gravity: Number(getGameSetting(state, 'gravity', '196.2')) || 196.2,
      useJumpPower: asBool(getGameSetting(state, 'useJumpPower', '1')),
      jumpHeight: Number(getGameSetting(state, 'jumpHeight', '7.2')) || 7.2,
      jumpPower: Number(getGameSetting(state, 'jumpPower', '50')) || 50,
      walkSpeed: Number(getGameSetting(state, 'walkSpeed', '16')) || 16,
      maxSlopeAngle: Number(getGameSetting(state, 'maxSlopeAngle', '89')) || 89,
    },
    other: {
      allowCopying: asBool(getGameSetting(state, 'allowCopying', '0')),
      collaborativeEditing: asBool(getGameSetting(state, 'collaborativeEditing', '0')),
      draftsMode: asBool(getGameSetting(state, 'draftsMode', '0')),
    },
  };

  viewState.activePluginDialog = renderGameSettingsDialog(dialog, gsState, {
    iconSrc: '/studio-icons/file_gamesettings.png',
    onClose: () => closeModal(dispatchEvent),
    onSelectCategory: (cat) => {
      viewState.gameCategoryId = cat;
    },
    onApplyWorldPreset: (preset) => {
      dispatchEvent(23, 0, `gravity=${preset.gravity}`);
      dispatchEvent(23, 0, `jumpHeight=${preset.jumpHeight}`);
      dispatchEvent(23, 0, `jumpPower=${preset.jumpPower}`);
      dispatchEvent(23, 0, `walkSpeed=${preset.walkSpeed}`);
      dispatchEvent(23, 0, `maxSlopeAngle=${preset.maxSlopeAngle}`);
    },
    onSave: (next) => {
      dispatchEvent(23, 0, `name=${next.basicInfo.name}`);
      dispatchEvent(23, 0, `description=${next.basicInfo.description}`);
      dispatchEvent(23, 0, `genre=${next.basicInfo.genre}`);
      dispatchEvent(23, 0, `playability=${next.permissions.playability}`);
      dispatchEvent(23, 0, `allowCopying=${next.other.allowCopying ? '1' : '0'}`);
      dispatchEvent(23, 0, `apiAccess=${next.security.enableStudioAccessToApiServices ? '1' : '0'}`);
      dispatchEvent(23, 0, `thirdPartySales=${next.security.allowThirdPartySales ? '1' : '0'}`);
      dispatchEvent(23, 0, `thirdPartyTeleports=${next.security.allowThirdPartyTeleports ? '1' : '0'}`);
      dispatchEvent(23, 0, `httpEnabled=${next.security.allowHttpRequests ? '1' : '0'}`);
      dispatchEvent(23, 0, `avatarType=${next.avatar.avatarType}`);
      dispatchEvent(23, 0, `avatarCollision=${next.avatar.collision}`);
      dispatchEvent(23, 0, `avatarAnimation=${next.avatar.animation}`);
      dispatchEvent(23, 0, `gravity=${next.world.gravity}`);
      dispatchEvent(23, 0, `jumpHeight=${next.world.jumpHeight}`);
      dispatchEvent(23, 0, `jumpPower=${next.world.jumpPower}`);
      dispatchEvent(23, 0, `walkSpeed=${next.world.walkSpeed}`);
      dispatchEvent(23, 0, `maxSlopeAngle=${next.world.maxSlopeAngle}`);
      dispatchEvent(23, 0, `useJumpPower=${next.world.useJumpPower ? '1' : '0'}`);
      dispatchEvent(26, 0, 'game_settings_saved');
      closeModal(dispatchEvent);
    },
    onCancel: () => closeModal(dispatchEvent),
  });

  backdrop.append(dialog);
  return backdrop;
}

function renderPublishModal(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  opts?: StudioModalOpts,
): HTMLElement {
  const backdrop = el('div', 'st-modal-backdrop');
  attachDialogContextMenuGuard(backdrop);
  backdrop.addEventListener('mousedown', (ev) => {
    if (ev.target === backdrop) closeModal(dispatchEvent);
  });

  const dialog = el('div', 'st-modal');
  dialog.setAttribute('role', 'dialog');
  dialog.setAttribute('aria-modal', 'true');
  dialog.setAttribute('aria-label', 'Publish Place As');
  dialog.style.width = '640px';
  dialog.style.maxWidth = 'calc(100vw - 24px)';
  dialog.style.height = '560px';
  dialog.style.maxHeight = 'calc(100vh - 24px)';
  dialog.style.padding = '0';
  dialog.style.borderRadius = '2px';
  dialog.style.overflow = 'hidden';

  if (!viewState.publishName) viewState.publishName = state.placeTitle || 'Untitled Place';
  if (!viewState.publishCreator) viewState.publishCreator = state.user || 'Me';

  const pubGenre = (STUDIO_GENRES as readonly string[]).includes(viewState.publishGenre)
    ? viewState.publishGenre
    : 'N/A';

  const pubState: PublishPlaceAsState = {
    mode: viewState.publishMode,
    name: viewState.publishName,
    description: viewState.publishDesc,
    creator: viewState.publishCreator,
    creators: [viewState.publishCreator],
    genre: pubGenre,
    genres: [...STUDIO_GENRES],
    playableDevices: { ...viewState.publishDevices },
    teamCreate: viewState.publishTeamCreate,
    playability: viewState.publishPublic ? 'Public' : 'Private',
    existingPlaces: (state.games || []).map((g) => ({
      id: String(g.placeId),
      name: g.name,
      creator: state.user || 'Me',
    })),
    selectedTargetId: viewState.publishSelectedTargetId,
  };

  viewState.activePluginDialog = renderPublishPlaceAsDialog(dialog, pubState, {
    iconSrc: '/studio-icons/file_publishas.png',
    onClose: () => closeModal(dispatchEvent),
    onModeChange: (mode) => {
      viewState.publishMode = mode;
    },
    onChange: (next) => {
      viewState.publishName = next.name;
      viewState.publishDesc = next.description;
      viewState.publishCreator = next.creator;
      viewState.publishGenre = next.genre;
      viewState.publishTeamCreate = next.teamCreate;
      viewState.publishDevices = { ...next.playableDevices };
      viewState.publishSelectedTargetId = next.selectedTargetId ?? null;
    },
    onCreate: (next) => {
      dispatchEvent(23, 0, `name=${next.name}`);
      dispatchEvent(23, 0, `description=${next.description}`);
      dispatchEvent(23, 0, `genre=${next.genre}`);
      dispatchEvent(23, 0, `playability=${next.playability ?? 'Public'}`);
      dispatchEvent(26, 0, `publish:${next.name}`);
      closeModal(dispatchEvent);
    },
    onOverwrite: (next, targetId) => {
      dispatchEvent(23, 0, `name=${next.name}`);
      dispatchEvent(6, Number(targetId) || 0, next.name);
      dispatchEvent(26, 0, `publish:${next.name}`);
      closeModal(dispatchEvent);
    },
    onSaveToFile: opts?.onSaveFile
      ? () => {
          opts.onSaveFile?.();
          closeModal(dispatchEvent);
        }
      : undefined,
    onCancel: () => closeModal(dispatchEvent),
  });

  backdrop.append(dialog);
  return backdrop;
}

function renderOpenFromRoblox(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  _rerender: () => void,
): HTMLElement {
  const { backdrop, body, footer } = buildDialogShell(
    'Open from Roblox',
    dispatchEvent,
    638,
    410,
    '/studio-icons/file_openroblox.png',
  );
  const content = el('div', 'st-modal-content');

  const search = el('input', 'st-modal-search');
  search.type = 'search';
  search.placeholder = 'Search My Games and Recent...';
  search.value = viewState.search;
  content.append(search);

  const gamesHeading = styleSectionHeading(el('div', 'st-modal-section', 'My Games'));
  const list = el('div', 'st-modal-list');

  const populateList = () => {
    const q = viewState.search.trim().toLowerCase();
    const games = (state.games || []).filter((g) => !q || g.name.toLowerCase().includes(q) || (g.desc || '').toLowerCase().includes(q));
    const recent = (state.recent || []).filter((r) => !q || r.toLowerCase().includes(q));
    gamesHeading.hidden = games.length === 0;
    list.innerHTML = '';

    for (const g of games) {
      const item = el('button', 'st-modal-list-item', g.name);
      item.type = 'button';
      if (viewState.selectedGameId === g.placeId) item.classList.add('is-selected');
      if (g.desc) item.title = g.desc;
      item.addEventListener('click', () => {
        viewState.selectedGameId = g.placeId;
        viewState.selectedRecent = '';
        populateList();
      });
      item.addEventListener('dblclick', () => {
        dispatchEvent(6, g.placeId, g.name);
        closeModal(dispatchEvent);
      });
      list.append(item);
    }

    for (const r of recent) {
      const item = el('button', 'st-modal-list-item', `Recent: ${r}`);
      item.type = 'button';
      if (viewState.selectedRecent === r) item.classList.add('is-selected');
      item.addEventListener('click', () => {
        viewState.selectedRecent = r;
        viewState.selectedGameId = 0;
        populateList();
      });
      item.addEventListener('dblclick', () => {
        dispatchEvent(6, 0, r);
        closeModal(dispatchEvent);
      });
      list.append(item);
    }

    if (list.children.length === 0) {
      list.append(el('div', 'st-modal-list-item', 'No matching places found.'));
    }
  };

  search.addEventListener('input', () => {
    viewState.search = search.value;
    populateList();
  });

  populateList();
  content.append(gamesHeading, list);
  body.append(content);
  footer.append(
    makeButton('Cancel', false, () => closeModal(dispatchEvent)),
    makeButton('Open', true, () => {
      if (viewState.selectedGameId > 0) {
        dispatchEvent(6, viewState.selectedGameId, '');
      } else if (viewState.selectedRecent) {
        dispatchEvent(6, 0, viewState.selectedRecent);
      }
      closeModal(dispatchEvent);
    }),
  );
  return backdrop;
}

const SHORTCUT_STORAGE_KEY = 'rbx-studio-shortcuts-v1';

export function getCustomShortcutsMap(): Record<string, string> {
  if (typeof window === 'undefined') return {};
  try {
    const raw = window.localStorage.getItem(SHORTCUT_STORAGE_KEY);
    if (!raw) return {};
    const parsed = JSON.parse(raw);
    if (!parsed || typeof parsed !== 'object' || Array.isArray(parsed)) return {};
    const out: Record<string, string> = {};
    for (const [k, v] of Object.entries(parsed)) {
      if (typeof v === 'string' && v.length > 0) {
        out[k] = v;
      }
    }
    return out;
  } catch {
    return {};
  }
}

export function getShortcutForAction(id: string, fallback: string): string {
  const map = getCustomShortcutsMap();
  return map[id] || fallback;
}

function readShortcutOverrides(): Record<string, string> {
  return getCustomShortcutsMap();
}

function writeShortcutOverrides(map: Record<string, string>): void {
  try {
    window.localStorage.setItem(SHORTCUT_STORAGE_KEY, JSON.stringify(map));
  } catch {
    // ignore storage quota errors
  }
}

function formatKeyChord(ev: KeyboardEvent): string | null {
  if (ev.key === 'Control' || ev.key === 'Shift' || ev.key === 'Alt' || ev.key === 'Meta') {
    return null;
  }
  const parts: string[] = [];
  if (ev.ctrlKey || ev.metaKey) parts.push('Ctrl');
  if (ev.altKey) parts.push('Alt');
  if (ev.shiftKey) parts.push('Shift');
  const keyName =
    ev.key === ' '
      ? 'Space'
      : ev.key.length === 1
        ? ev.key.toUpperCase()
        : ev.key;
  parts.push(keyName);
  return parts.join('+');
}

function renderCustomizeShortcuts(
  dispatchEvent: StudioUiEventFn,
  rerender: () => void,
): HTMLElement {
  const { backdrop, body, footer } = buildDialogShell(
    'Customize Shortcuts',
    dispatchEvent,
    680,
    520,
    '/studio-icons/file_shortcuts.png',
  );
  const content = el('div', 'st-modal-content');
  const overrides = readShortcutOverrides();

  const search = el('input', 'st-modal-search');
  search.type = 'search';
  search.placeholder = 'Filter actions or shortcuts...';
  search.value = viewState.search;
  content.append(search);

  const hint = el('div', undefined, 'Click a row and press a key chord to rebind. Press Escape to cancel.');
  hint.style.fontSize = '11px';
  hint.style.color = 'var(--st-muted)';
  hint.style.margin = '4px 0 6px';
  content.append(hint);

  const list = el('div', 'st-modal-list');
  const populateList = () => {
    const q = viewState.search.trim().toLowerCase();
    list.innerHTML = '';
    for (const s of SHORTCUTS) {
      const bound = overrides[s.action] ?? s.shortcut;
      if (
        q &&
        !s.action.toLowerCase().includes(q) &&
        !bound.toLowerCase().includes(q) &&
        !s.category.toLowerCase().includes(q)
      ) {
        continue;
      }
      const isCapturing = viewState.capturingShortcutAction === s.action;
      const row = el('div', 'st-modal-row');
      row.style.cursor = 'pointer';
      if (isCapturing) {
        row.style.outline = '1px solid var(--st-accent, #0078d4)';
        row.style.background = 'var(--st-dock-row-hover, rgba(0,120,212,0.12))';
      }
      const left = el('span', undefined, `[${s.category}] ${s.action}`);
      const right = el('span', 'st-ctx-shortcut', isCapturing ? 'Press key chord...' : bound);
      if (overrides[s.action] && !isCapturing) {
        right.style.color = 'var(--st-accent, #0078d4)';
        right.style.fontWeight = '600';
      }
      row.append(left, right);
      row.addEventListener('click', () => {
        viewState.capturingShortcutAction = isCapturing ? '' : s.action;
        populateList();
      });
      list.append(row);
    }
  };

  backdrop.addEventListener(
    'keydown',
    (ev: KeyboardEvent) => {
      if (!viewState.capturingShortcutAction) return;
      ev.preventDefault();
      ev.stopPropagation();
      if (ev.key === 'Escape') {
        viewState.capturingShortcutAction = '';
        populateList();
        return;
      }
      const chord = formatKeyChord(ev);
      if (!chord) return;
      const action = viewState.capturingShortcutAction;
      overrides[action] = chord;
      writeShortcutOverrides(overrides);
      window.dispatchEvent(new CustomEvent('studio-shortcuts-changed'));
      viewState.capturingShortcutAction = '';
      dispatchEvent(22, 0, `shortcut:${action}=${chord}`);
      populateList();
    },
    true,
  );

  search.addEventListener('input', () => {
    viewState.search = search.value;
    populateList();
  });

  populateList();
  content.append(list);
  body.append(content);
  footer.append(
    makeButton('Reset All', false, () => {
      viewState.capturingShortcutAction = '';
      for (const k of Object.keys(overrides)) delete overrides[k];
      writeShortcutOverrides(overrides);
      window.dispatchEvent(new CustomEvent('studio-shortcuts-changed'));
      dispatchEvent(22, 0, 'shortcut:reset_all=1');
      rerender();
    }),
    makeButton('Close', true, () => {
      viewState.capturingShortcutAction = '';
      closeModal(dispatchEvent);
    }),
  );
  return backdrop;
}

function renderManagePlugins(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
): HTMLElement {
  const dark = isDarkStudioTheme();
  const { backdrop, body, footer } = buildDialogShell(
    'Manage Plugins',
    dispatchEvent,
    560,
    408,
    '/studio-icons/file_plugins.png',
  );
  const content = el('div', 'st-modal-content');
  content.style.display = 'flex';
  content.style.flexDirection = 'column';
  content.style.gap = '10px';
  const plugins = state.plugins || [];
  const enabledCount = plugins.filter((p) => p.enabled !== false).length;

  const headingRow = styleSectionHeading(el('div', 'st-modal-section'));
  headingRow.style.display = 'flex';
  headingRow.style.alignItems = 'center';
  headingRow.style.justifyContent = 'space-between';
  headingRow.style.gap = '8px';
  headingRow.append(el('span', undefined, `Installed Plugins (${plugins.length})`));
  const summary = el(
    'span',
    undefined,
    plugins.length > 0 ? `${enabledCount} enabled` : 'None active',
  );
  summary.style.fontSize = '11px';
  summary.style.fontWeight = '400';
  summary.style.color = 'var(--st-muted)';
  headingRow.append(summary);
  content.append(headingRow);

  if (plugins.length === 0) {
    const empty = el('div');
    empty.style.display = 'flex';
    empty.style.flexDirection = 'column';
    empty.style.alignItems = 'center';
    empty.style.justifyContent = 'center';
    empty.style.gap = '6px';
    empty.style.padding = '36px 16px';
    empty.style.textAlign = 'center';
    empty.style.color = 'var(--st-muted)';
    empty.style.fontSize = '12px';
    empty.style.border = '1px dashed var(--st-ribbon-border)';
    empty.style.borderRadius = '4px';
    empty.style.background = dark ? 'rgba(255,255,255,0.02)' : 'rgba(0,0,0,0.015)';
    const emptyIco = document.createElement('img');
    emptyIco.src = '/studio-icons/file_plugins.png';
    emptyIco.alt = '';
    emptyIco.width = 24;
    emptyIco.height = 24;
    emptyIco.style.opacity = '0.55';
    if (dark) emptyIco.style.filter = 'brightness(0) invert(0.8)';
    empty.append(emptyIco, el('div', undefined, 'No plugins installed.'));
    content.append(empty);
  } else {
    const list = el('div', 'st-modal-list');
    list.style.display = 'flex';
    list.style.flexDirection = 'column';
    list.style.gap = '4px';
    plugins.forEach((p, idx) => {
      const isEnabled = p.enabled !== false;
      const row = el('div', 'st-modal-row');
      row.style.padding = '8px 10px';
      row.style.border = '1px solid var(--st-ribbon-border)';
      row.style.borderRadius = '4px';
      row.style.background = dark ? 'rgba(255,255,255,0.025)' : 'rgba(0,0,0,0.015)';
      row.style.display = 'flex';
      row.style.alignItems = 'center';
      row.style.gap = '10px';
      row.style.transition = 'background 100ms ease, border-color 100ms ease';

      const left = el('div');
      left.style.display = 'flex';
      left.style.alignItems = 'center';
      left.style.gap = '8px';
      left.style.flex = '1 1 auto';
      left.style.minWidth = '0';

      const icoWrap = el('span');
      icoWrap.style.display = 'inline-flex';
      icoWrap.style.alignItems = 'center';
      icoWrap.style.justifyContent = 'center';
      icoWrap.style.width = '26px';
      icoWrap.style.height = '26px';
      icoWrap.style.borderRadius = '4px';
      icoWrap.style.flexShrink = '0';
      icoWrap.style.background = dark ? 'rgba(255,255,255,0.06)' : 'rgba(0,0,0,0.04)';
      icoWrap.style.border = '1px solid var(--st-ribbon-border)';
      const ico = document.createElement('img');
      ico.src = '/studio-icons/file_plugins.png';
      ico.alt = '';
      ico.width = 16;
      ico.height = 16;
      ico.style.flexShrink = '0';
      if (dark) ico.style.filter = 'brightness(1.15)';
      icoWrap.append(ico);

      const textWrap = el('div');
      textWrap.style.minWidth = '0';
      textWrap.style.flex = '1 1 auto';
      const labelText = p.version ? `${p.name} (v${p.version})` : p.name;
      const lbl = el('label', undefined, labelText);
      lbl.style.display = 'block';
      lbl.style.fontWeight = '600';
      lbl.style.fontSize = '12px';
      lbl.style.color = 'var(--st-fg)';
      lbl.style.overflow = 'hidden';
      lbl.style.textOverflow = 'ellipsis';
      lbl.style.whiteSpace = 'nowrap';
      if (p.desc) lbl.title = p.desc;
      textWrap.append(lbl);
      if (p.author || p.desc) {
        const sub = el('div', undefined, p.desc || `By ${p.author}`);
        sub.style.fontSize = '11px';
        sub.style.color = 'var(--st-muted)';
        sub.style.overflow = 'hidden';
        sub.style.textOverflow = 'ellipsis';
        sub.style.whiteSpace = 'nowrap';
        textWrap.append(sub);
      }

      left.append(icoWrap, textWrap);

      const status = el('span', undefined, isEnabled ? 'Enabled' : 'Disabled');
      status.style.fontSize = '10px';
      status.style.fontWeight = '600';
      status.style.padding = '2px 6px';
      status.style.borderRadius = '3px';
      status.style.flexShrink = '0';
      status.style.border = '1px solid var(--st-ribbon-border)';
      status.style.color = isEnabled ? (dark ? '#7ee08f' : '#1f7a34') : 'var(--st-muted)';
      status.style.background = isEnabled
        ? (dark ? 'rgba(61,168,85,0.16)' : 'rgba(61,168,85,0.10)')
        : 'transparent';

      const chk = el('input');
      chk.type = 'checkbox';
      chk.style.width = '15px';
      chk.style.height = '15px';
      chk.style.margin = '0';
      chk.style.flexShrink = '0';
      chk.style.cursor = 'pointer';
      chk.style.accentColor = 'var(--st-accent, #0078d4)';
      chk.checked = isEnabled;
      chk.title = isEnabled ? 'Enabled' : 'Disabled';
      chk.setAttribute('aria-label', `Enable ${p.name}`);
      const pid = String(p.id ?? p.name);
      chk.addEventListener('change', () => {
        const next = chk.checked;
        status.textContent = next ? 'Enabled' : 'Disabled';
        status.style.color = next ? (dark ? '#7ee08f' : '#1f7a34') : 'var(--st-muted)';
        status.style.background = next
          ? (dark ? 'rgba(61,168,85,0.16)' : 'rgba(61,168,85,0.10)')
          : 'transparent';
        chk.title = next ? 'Enabled' : 'Disabled';
        dispatchEvent(22, 200 + idx, `${pid}=${next ? '1' : '0'}`);
      });
      row.append(left, status, chk);

      const permsRow = el('div');
      permsRow.style.display = 'flex';
      permsRow.style.alignItems = 'center';
      permsRow.style.justifyContent = 'space-between';
      permsRow.style.gap = '8px';
      permsRow.style.marginTop = '6px';
      permsRow.style.paddingTop = '6px';
      permsRow.style.borderTop = '1px solid var(--st-ribbon-border)';
      permsRow.style.fontSize = '11px';
      permsRow.style.color = 'var(--st-muted)';

      const permsGroup = el('div');
      permsGroup.style.display = 'flex';
      permsGroup.style.alignItems = 'center';
      permsGroup.style.gap = '10px';

      const makePermToggle = (
        labelText: string,
        permKey: 'scriptInjection' | 'httpRequests',
        initial: boolean,
      ) => {
        const lbl = el('label');
        lbl.style.display = 'inline-flex';
        lbl.style.alignItems = 'center';
        lbl.style.gap = '4px';
        lbl.style.cursor = 'pointer';
        const cb = el('input');
        cb.type = 'checkbox';
        cb.checked = initial;
        cb.style.margin = '0';
        cb.style.cursor = 'pointer';
        cb.setAttribute('aria-label', `${labelText} permission for ${p.name}`);
        cb.addEventListener('change', () => {
          dispatchEvent(22, 200 + idx, `${pid}:${permKey}=${cb.checked ? '1' : '0'}`);
        });
        lbl.append(cb, el('span', undefined, labelText));
        return lbl;
      };

      const scriptPerm = Boolean(p.permissions?.scriptInjection ?? true);
      const httpPerm = Boolean(p.permissions?.httpRequests ?? false);
      permsGroup.append(
        makePermToggle('Script Injection', 'scriptInjection', scriptPerm),
        makePermToggle('HTTP Requests', 'httpRequests', httpPerm),
      );

      const uninstallBtn = makeButton('Uninstall', false, () => {
        dispatchEvent(22, 200 + idx, `${pid}:uninstall=1`);
        wrapper.remove();
      });
      uninstallBtn.style.fontSize = '10.5px';
      uninstallBtn.style.padding = '2px 8px';
      uninstallBtn.setAttribute('aria-label', `Uninstall ${p.name}`);

      permsRow.append(permsGroup, uninstallBtn);

      const wrapper = el('div');
      wrapper.style.display = 'flex';
      wrapper.style.flexDirection = 'column';
      wrapper.style.padding = '8px 10px';
      wrapper.style.border = '1px solid var(--st-ribbon-border)';
      wrapper.style.borderRadius = '4px';
      wrapper.style.background = dark ? 'rgba(255,255,255,0.025)' : 'rgba(0,0,0,0.015)';
      row.style.padding = '0';
      row.style.border = '0';
      row.style.background = 'transparent';
      wrapper.append(row, permsRow);
      list.append(wrapper);
    });
    content.append(list);
  }

  body.append(content);
  footer.append(makeButton('Close', true, () => closeModal(dispatchEvent)));
  return backdrop;
}

function renderAboutStudio(
  _state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  _opts?: StudioModalOpts,
): HTMLElement {
  const dark = isDarkStudioTheme();
  const { backdrop, body, footer } = buildDialogShell(
    'About Roblox Studio',
    dispatchEvent,
    430,
    296,
    '/studio-icons/file_about.png',
  );
  const content = el('div', 'st-modal-content');
  content.style.display = 'flex';
  content.style.flexDirection = 'column';
  content.style.alignItems = 'center';
  content.style.justifyContent = 'center';
  content.style.textAlign = 'center';
  content.style.gap = '8px';
  content.style.padding = '20px 24px';

  const logoWrap = el('div');
  logoWrap.style.display = 'inline-flex';
  logoWrap.style.alignItems = 'center';
  logoWrap.style.justifyContent = 'center';
  logoWrap.style.width = '64px';
  logoWrap.style.height = '64px';
  logoWrap.style.borderRadius = '12px';
  logoWrap.style.background = dark ? 'rgba(255,255,255,0.06)' : 'rgba(0,0,0,0.035)';
  logoWrap.style.border = '1px solid var(--st-ribbon-border)';
  logoWrap.style.marginBottom = '2px';

  const logo = document.createElement('img');
  logo.src = '/studio-icons/studio_logo_128.png';
  logo.alt = 'Roblox Studio';
  logo.width = 48;
  logo.height = 48;
  logo.style.display = 'block';
  logoWrap.append(logo);

  const heading = el('div', undefined, 'Roblox Studio');
  heading.style.fontSize = '18px';
  heading.style.fontWeight = '600';
  heading.style.color = 'var(--st-fg)';
  heading.style.letterSpacing = '-0.01em';

  const versionBadge = el('div', undefined, 'Version 0.578.0.5780566');
  versionBadge.style.fontSize = '11px';
  versionBadge.style.fontWeight = '600';
  versionBadge.style.fontVariantNumeric = 'tabular-nums';
  versionBadge.style.color = 'var(--st-fg)';
  versionBadge.style.background = dark ? 'rgba(255,255,255,0.07)' : 'rgba(0,0,0,0.045)';
  versionBadge.style.border = '1px solid var(--st-ribbon-border)';
  versionBadge.style.borderRadius = '3px';
  versionBadge.style.padding = '3px 10px';

  const portalOrigin =
    typeof window !== 'undefined' && window.location?.origin
      ? window.location.origin
      : 'https://roblox.int.eli.gift';
  const link = el('a', undefined, portalOrigin);
  link.href = portalOrigin;
  link.target = '_blank';
  link.rel = 'noopener noreferrer';
  link.style.color = 'var(--st-input-focus, var(--st-accent, #0078d4))';
  link.style.fontSize = '12px';
  link.style.textDecoration = 'none';
  link.addEventListener('mouseenter', () => {
    link.style.textDecoration = 'underline';
  });
  link.addEventListener('mouseleave', () => {
    link.style.textDecoration = 'none';
  });

  const divider = el('div');
  divider.style.width = '100%';
  divider.style.maxWidth = '280px';
  divider.style.height = '1px';
  divider.style.background = 'var(--st-ribbon-border)';
  divider.style.margin = '4px 0 2px';

  const copyright = el(
    'div',
    undefined,
    'Copyright (c) 2023 Roblox Corporation. All rights reserved.',
  );
  copyright.style.fontSize = '11px';
  copyright.style.color = 'var(--st-muted)';

  content.append(logoWrap, heading, versionBadge, link, divider, copyright);
  body.append(content);
  footer.append(makeButton('OK', true, () => closeModal(dispatchEvent)));
  return backdrop;
}

function renderInsertObject(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  opts?: StudioModalOpts,
): HTMLElement {
  const targetId = state.selectedId || 0;
  const popoverW = 320;
  const popoverMaxH = 460;

  let defaultLeft = Math.max(6, window.innerWidth - popoverW - 296);
  let defaultTop = 136;
  const rightDock = document.querySelector('.st-right-col') as HTMLElement | null;
  if (rightDock) {
    const r = rightDock.getBoundingClientRect();
    if (r.width > 0) {
      defaultLeft = Math.max(6, r.left - popoverW - 4);
      defaultTop = Math.max(76, r.top + 28);
    }
  }

  const { backdrop, popover } = buildPopoverShell(
    'Insert Object',
    'st-insert-popover',
    dispatchEvent,
    popoverW,
    popoverMaxH,
    opts,
    { left: defaultLeft, top: defaultTop },
    'left',
  );

  const tabBar = el('div');
  tabBar.setAttribute('role', 'tablist');
  tabBar.style.display = 'grid';
  tabBar.style.gridTemplateColumns = '1fr 1fr';
  tabBar.style.borderBottom = '1px solid var(--st-ribbon-border)';
  tabBar.style.background = 'var(--st-tabstrip-bg, transparent)';

  const makeTabBtn = (id: 'objects' | 'recommended', label: string) => {
    const btn = el('button', undefined, label);
    btn.type = 'button';
    btn.setAttribute('role', 'tab');
    btn.style.height = '28px';
    btn.style.border = '0';
    btn.style.borderBottom = '2px solid transparent';
    btn.style.background = 'transparent';
    btn.style.fontSize = '11.5px';
    btn.style.cursor = 'pointer';
    btn.dataset.insertTab = id;
    return btn;
  };
  const objectsTabBtn = makeTabBtn('objects', 'Objects');
  const recommendedTabBtn = makeTabBtn('recommended', 'Recommended');
  tabBar.append(objectsTabBtn, recommendedTabBtn);

  const syncTabUi = () => {
    const onRec = viewState.insertTab === 'recommended';
    objectsTabBtn.setAttribute('aria-selected', onRec ? 'false' : 'true');
    objectsTabBtn.style.fontWeight = onRec ? '400' : '600';
    objectsTabBtn.style.color = onRec ? 'var(--st-muted)' : 'var(--st-fg)';
    objectsTabBtn.style.borderBottomColor = onRec ? 'transparent' : 'var(--st-accent, #0078d4)';

    recommendedTabBtn.setAttribute('aria-selected', onRec ? 'true' : 'false');
    recommendedTabBtn.style.fontWeight = onRec ? '600' : '400';
    recommendedTabBtn.style.color = onRec ? 'var(--st-fg)' : 'var(--st-muted)';
    recommendedTabBtn.style.borderBottomColor = onRec ? 'var(--st-accent, #0078d4)' : 'transparent';
  };

  const searchWrap = el('div', 'st-insert-popover-header');
  searchWrap.style.position = 'relative';

  const searchIcon = document.createElement('img');
  searchIcon.src = '/studio-icons/shared_search.png';
  searchIcon.alt = '';
  searchIcon.width = 13;
  searchIcon.height = 13;
  searchIcon.style.position = 'absolute';
  searchIcon.style.left = '12px';
  searchIcon.style.top = '50%';
  searchIcon.style.transform = 'translateY(-50%)';
  searchIcon.style.pointerEvents = 'none';
  searchIcon.style.opacity = '0.7';
  if (isDarkStudioTheme()) {
    searchIcon.style.filter = 'brightness(0) invert(0.85)';
  }

  const search = el('input', 'st-insert-search st-insert-popover-search');
  search.type = 'search';
  search.placeholder = 'Search Object';
  search.setAttribute('aria-label', 'Search Object');
  search.style.paddingLeft = '24px';
  search.value = viewState.search;
  searchWrap.append(searchIcon, search);

  const recFilterRow = el('label');
  recFilterRow.style.display = 'flex';
  recFilterRow.style.alignItems = 'center';
  recFilterRow.style.gap = '6px';
  recFilterRow.style.padding = '4px 10px';
  recFilterRow.style.fontSize = '11px';
  recFilterRow.style.color = 'var(--st-muted)';
  recFilterRow.style.borderBottom = '1px solid var(--st-ribbon-border)';
  recFilterRow.style.cursor = 'pointer';
  const recCheckbox = el('input');
  recCheckbox.type = 'checkbox';
  recCheckbox.checked = viewState.insertRecommendedOnly;
  recCheckbox.style.margin = '0';
  recCheckbox.setAttribute('aria-label', 'Show recommended only');
  recFilterRow.append(recCheckbox, el('span', undefined, 'Show recommended only'));

  const list = el('div', 'st-insert-popover-list');
  list.setAttribute('role', 'listbox');

  const footerBar = el('div');
  footerBar.style.display = 'flex';
  footerBar.style.alignItems = 'center';
  footerBar.style.justifyContent = 'flex-end';
  footerBar.style.gap = '6px';
  footerBar.style.padding = '6px 8px';
  footerBar.style.borderTop = '1px solid var(--st-ribbon-border)';

  const insertBtn = makeButton('Insert', true, () => {
    const chosen = rowClasses[viewState.insertIndex];
    if (!chosen) return;
    dispatchEvent(24, targetId, chosen.name);
    closeModal(dispatchEvent);
  });
  const closeBtn = makeButton('Close', false, () => closeModal(dispatchEvent));
  footerBar.append(insertBtn, closeBtn);

  let rowButtons: HTMLButtonElement[] = [];
  let rowClasses: InsertableClass[] = [];

  const applyHighlight = (idx: number, scrollIntoView: boolean) => {
    const count = rowButtons.length;
    if (count === 0) {
      viewState.insertIndex = 0;
      return;
    }
    const clamped = Math.max(0, Math.min(idx, count - 1));
    viewState.insertIndex = clamped;
    for (let i = 0; i < count; i++) {
      const btn = rowButtons[i];
      if (i === clamped) {
        btn.classList.add('is-active');
        btn.setAttribute('aria-selected', 'true');
        if (scrollIntoView) btn.scrollIntoView({ block: 'nearest' });
      } else {
        btn.classList.remove('is-active');
        btn.setAttribute('aria-selected', 'false');
      }
    }
  };

  const makeCategoryHeader = (label: string): HTMLDivElement => {
    return el('div', 'st-insert-popover-cat', label);
  };

  const makeRow = (cls: InsertableClass, idx: number): HTMLButtonElement => {
    const btn = el('button', 'st-insert-popover-item');
    btn.type = 'button';
    btn.setAttribute('role', 'option');

    const label = el('span', undefined, cls.name);
    label.style.whiteSpace = 'nowrap';
    label.style.overflow = 'hidden';
    label.style.textOverflow = 'ellipsis';
    btn.append(createClassIcon(cls.name, cls.spriteIdx), label);

    btn.addEventListener('mouseenter', () => applyHighlight(idx, false));
    btn.addEventListener('click', (ev) => {
      ev.stopPropagation();
      dispatchEvent(24, targetId, cls.name);
      closeModal(dispatchEvent);
    });
    return btn;
  };

  const rebuildList = (query: string) => {
    const q = query.trim().toLowerCase();
    const recOnly = viewState.insertTab === 'recommended' || viewState.insertRecommendedOnly;
    const pool = recOnly ? INSERT_CLASSES.filter((c) => c.frequent) : INSERT_CLASSES;
    list.innerHTML = '';
    rowButtons = [];
    rowClasses = [];

    if (!q) {
      if (recOnly) {
        if (pool.length > 0) {
          list.append(makeCategoryHeader('Recommended'));
          for (const cls of pool) {
            const idx = rowButtons.length;
            const btn = makeRow(cls, idx);
            rowButtons.push(btn);
            rowClasses.push(cls);
            list.append(btn);
          }
        }
      } else {
        const freq = pool.filter((c) => c.frequent);
        if (freq.length > 0) {
          list.append(makeCategoryHeader('Frequently Used'));
          for (const cls of freq) {
            const idx = rowButtons.length;
            const btn = makeRow(cls, idx);
            rowButtons.push(btn);
            rowClasses.push(cls);
            list.append(btn);
          }
        }
        for (const cat of INSERT_CATEGORY_ORDER) {
          const items = pool.filter((c) => c.category === cat);
          if (items.length === 0) continue;
          list.append(makeCategoryHeader(cat));
          for (const cls of items) {
            const idx = rowButtons.length;
            const btn = makeRow(cls, idx);
            rowButtons.push(btn);
            rowClasses.push(cls);
            list.append(btn);
          }
        }
      }
    } else {
      const matched = pool.filter(
        (c) => c.name.toLowerCase().includes(q) || c.category.toLowerCase().includes(q),
      ).sort((a, b) => {
        const aPre = a.name.toLowerCase().startsWith(q) ? 0 : 1;
        const bPre = b.name.toLowerCase().startsWith(q) ? 0 : 1;
        if (aPre !== bPre) return aPre - bPre;
        return a.name.localeCompare(b.name);
      });
      for (const cls of matched) {
        const idx = rowButtons.length;
        const btn = makeRow(cls, idx);
        rowButtons.push(btn);
        rowClasses.push(cls);
        list.append(btn);
      }
      if (matched.length === 0) {
        list.append(el('div', 'st-insert-popover-empty', 'No matching objects'));
      }
    }

    syncTabUi();
    insertBtn.disabled = rowClasses.length === 0;
    applyHighlight(Math.min(viewState.insertIndex, Math.max(0, rowButtons.length - 1)), false);
  };

  rebuildList(viewState.search);

  objectsTabBtn.addEventListener('click', () => {
    viewState.insertTab = 'objects';
    viewState.insertIndex = 0;
    rebuildList(viewState.search);
  });
  recommendedTabBtn.addEventListener('click', () => {
    viewState.insertTab = 'recommended';
    viewState.insertIndex = 0;
    rebuildList(viewState.search);
  });
  recCheckbox.addEventListener('change', () => {
    viewState.insertRecommendedOnly = recCheckbox.checked;
    viewState.insertIndex = 0;
    rebuildList(viewState.search);
  });

  search.addEventListener('input', () => {
    viewState.search = search.value;
    viewState.insertIndex = 0;
    rebuildList(viewState.search);
  });

  popover.addEventListener('keydown', (ev: KeyboardEvent) => {
    if (ev.key === 'ArrowDown') {
      ev.preventDefault();
      ev.stopPropagation();
      if (rowButtons.length > 0) {
        applyHighlight((viewState.insertIndex + 1) % rowButtons.length, true);
      }
    } else if (ev.key === 'ArrowUp') {
      ev.preventDefault();
      ev.stopPropagation();
      if (rowButtons.length > 0) {
        applyHighlight((viewState.insertIndex - 1 + rowButtons.length) % rowButtons.length, true);
      }
    } else if (ev.key === 'Enter') {
      ev.preventDefault();
      ev.stopPropagation();
      const chosen = rowClasses[viewState.insertIndex];
      if (chosen) {
        dispatchEvent(24, targetId, chosen.name);
        closeModal(dispatchEvent);
      }
    } else if (ev.key === 'Escape') {
      ev.preventDefault();
      ev.stopPropagation();
      closeModal(dispatchEvent);
    }
  });

  popover.append(tabBar, searchWrap, recFilterRow, list, footerBar);
  return backdrop;
}

function renderColorPicker(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  opts?: StudioModalOpts,
): HTMLElement {
  const { backdrop, popover } = buildPopoverShell(
    'BrickColor',
    'st-color-popover',
    dispatchEvent,
    248,
    280,
    opts,
    { left: 320, top: 118 },
  );

  const targetId = state.selectedId || 0;
  const activePart = (state.parts || []).find((p) => p.id === targetId);
  const curRgb = activePart && activePart.r !== undefined && activePart.g !== undefined && activePart.b !== undefined
    ? activePart.r <= 1 && activePart.g <= 1 && activePart.b <= 1
      ? [Math.round(activePart.r * 255), Math.round(activePart.g * 255), Math.round(activePart.b * 255)]
      : [Math.round(activePart.r), Math.round(activePart.g), Math.round(activePart.b)]
    : null;

  let activeColorName = 'BrickColor';
  const grid = el('div', 'st-color-popover-grid');

  const statusBar = el('div', 'st-color-popover-name', activeColorName);
  statusBar.style.borderTop = '1px solid var(--st-menu-divider)';
  statusBar.style.paddingTop = '5px';

  for (const bc of BRICK_COLORS) {
    const isMatch =
      curRgb !== null &&
      Math.abs(curRgb[0] - bc.rgb[0]) <= 2 &&
      Math.abs(curRgb[1] - bc.rgb[1]) <= 2 &&
      Math.abs(curRgb[2] - bc.rgb[2]) <= 2;
    if (isMatch) {
      activeColorName = bc.name;
      statusBar.textContent = bc.name;
    }

    const sw = el('button', isMatch ? 'st-color-popover-swatch is-selected' : 'st-color-popover-swatch');
    sw.type = 'button';
    sw.title = bc.name;
    sw.setAttribute('aria-label', bc.name);
    sw.style.backgroundColor = `rgb(${bc.rgb[0]}, ${bc.rgb[1]}, ${bc.rgb[2]})`;

    sw.addEventListener('mouseenter', () => {
      statusBar.textContent = bc.name;
    });
    sw.addEventListener('mouseleave', () => {
      statusBar.textContent = activeColorName;
    });
    sw.addEventListener('click', (ev) => {
      ev.stopPropagation();
      dispatchEvent(17, targetId, `${bc.rgb[0]},${bc.rgb[1]},${bc.rgb[2]}`);
      closeModal(dispatchEvent);
    });
    grid.append(sw);
  }

  popover.append(grid, statusBar);
  return backdrop;
}

function renderMaterialPicker(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  opts?: StudioModalOpts,
): HTMLElement {
  const { backdrop, popover } = buildPopoverShell(
    'Material',
    'st-material-popover',
    dispatchEvent,
    276,
    360,
    opts,
    { left: 376, top: 118 },
  );

  const grid = el('div', 'st-material-popover-grid');

  const targetId = state.selectedId || 0;
  const activePart = (state.parts || []).find((p) => p.id === targetId);
  const activeMat = activePart?.material || '';

  for (const mat of MATERIALS) {
    const isActive = activeMat === mat.name;
    const card = el('button', isActive ? 'st-material-popover-item is-selected' : 'st-material-popover-item');
    card.type = 'button';
    card.title = mat.name;

    const preview = el('span');
    preview.setAttribute('aria-hidden', 'true');
    preview.style.display = 'inline-block';
    preview.style.width = '20px';
    preview.style.height = '20px';
    preview.style.flex = '0 0 20px';
    preview.style.borderRadius = '2px';
    preview.style.border = '1px solid var(--st-input-border)';
    if (mat.textureUrl) {
      preview.style.backgroundImage = `url('${mat.textureUrl}')`;
      preview.style.backgroundSize = 'cover';
      preview.style.backgroundPosition = 'center';
    } else {
      preview.style.background = mat.pattern;
    }

    const label = el('span', undefined, mat.name);
    label.style.whiteSpace = 'nowrap';
    label.style.overflow = 'hidden';
    label.style.textOverflow = 'ellipsis';

    card.append(preview, label);

    card.addEventListener('click', (ev) => {
      ev.stopPropagation();
      dispatchEvent(18, targetId, mat.name);
      closeModal(dispatchEvent);
    });
    grid.append(card);
  }

  popover.append(grid);
  return backdrop;
}

const INSERT_SERVICES: ReadonlyArray<{ name: string; spriteIdx: number }> = [
  { name: 'Lighting', spriteIdx: 13 },
  { name: 'ReplicatedStorage', spriteIdx: 70 },
  { name: 'ServerScriptService', spriteIdx: 71 },
  { name: 'ServerStorage', spriteIdx: 69 },
  { name: 'StarterGui', spriteIdx: 46 },
  { name: 'StarterPack', spriteIdx: 20 },
  { name: 'StarterPlayer', spriteIdx: 79 },
  { name: 'SoundService', spriteIdx: 31 },
  { name: 'Teams', spriteIdx: 23 },
  { name: 'TextChatService', spriteIdx: 143 },
  { name: 'TweenService', spriteIdx: 0 },
  { name: 'CollectionService', spriteIdx: 0 },
];

function renderInsertService(
  dispatchEvent: StudioUiEventFn,
  opts?: StudioModalOpts,
): HTMLElement {
  const { backdrop, popover } = buildPopoverShell(
    'Insert Service',
    'st-insert-popover st-service-popover',
    dispatchEvent,
    240,
    380,
    opts,
    { left: 320, top: 118 },
  );

  const header = el('div', 'st-insert-popover-header', 'Insert Service');
  header.style.fontSize = '12px';
  header.style.fontWeight = '600';
  header.style.color = 'var(--st-fg)';
  header.style.padding = '6px 8px';
  header.style.borderBottom = '1px solid var(--st-menu-divider)';

  const list = el('div', 'st-insert-popover-list');
  list.setAttribute('role', 'listbox');

  for (const svc of INSERT_SERVICES) {
    const btn = el('button', 'st-insert-popover-item');
    btn.type = 'button';
    btn.setAttribute('role', 'option');

    const label = el('span', undefined, svc.name);
    label.style.whiteSpace = 'nowrap';
    label.style.overflow = 'hidden';
    label.style.textOverflow = 'ellipsis';
    btn.append(createClassIcon(svc.name, svc.spriteIdx), label);

    btn.addEventListener('click', (ev) => {
      ev.stopPropagation();
      dispatchEvent(24, 0, svc.name);
      window.dispatchEvent(
        new CustomEvent('rbx-studio-action', {
          detail: { type: 'insert_service', className: svc.name },
        }),
      );
      closeModal(dispatchEvent);
    });
    list.append(btn);
  }

  popover.append(header, list);
  return backdrop;
}

const COLLISION_GROUPS_KEY = 'rbx-studio-collision-groups';

interface CollisionGroupsData {
  groups: string[];
  matrix: Record<string, boolean>;
}

function collisionPairKey(a: string, b: string): string {
  return a <= b ? `${a}\0${b}` : `${b}\0${a}`;
}

function loadCollisionGroups(): CollisionGroupsData {
  try {
    const raw = window.localStorage.getItem(COLLISION_GROUPS_KEY);
    if (raw) {
      const parsed = JSON.parse(raw) as Partial<CollisionGroupsData>;
      const groups = Array.isArray(parsed.groups)
        ? parsed.groups.filter((g): g is string => typeof g === 'string' && g.trim().length > 0)
        : [];
      if (!groups.includes('Default')) groups.unshift('Default');
      const matrix: Record<string, boolean> = {};
      if (parsed.matrix && typeof parsed.matrix === 'object') {
        for (const [k, v] of Object.entries(parsed.matrix)) {
          matrix[k] = Boolean(v);
        }
      }
      return { groups, matrix };
    }
  } catch {
    // Ignore storage errors or invalid JSON and fall back to default.
  }
  return { groups: ['Default'], matrix: {} };
}

function saveCollisionGroups(data: CollisionGroupsData): void {
  try {
    window.localStorage.setItem(COLLISION_GROUPS_KEY, JSON.stringify(data));
  } catch {
    // Ignore storage quota or access errors.
  }
}

function renderCollisionGroups(
  dispatchEvent: StudioUiEventFn,
  rerender: () => void,
): HTMLElement {
  const { backdrop, body, footer } = buildDialogShell(
    'Collision Groups',
    dispatchEvent,
    580,
    420,
    '/studio-icons/ribbon_collisiongroups_16.png',
  );
  const content = el('div', 'st-modal-content');
  content.style.display = 'flex';
  content.style.flexDirection = 'column';
  content.style.gap = '10px';
  content.style.padding = '12px 14px';
  content.style.overflow = 'auto';

  const data = loadCollisionGroups();

  const addBar = el('div', 'st-cg-add-bar');
  addBar.style.display = 'flex';
  addBar.style.alignItems = 'center';
  addBar.style.gap = '8px';

  const nameInput = el('input', 'st-modal-input st-cg-input');
  nameInput.type = 'text';
  nameInput.placeholder = 'New group name...';
  nameInput.setAttribute('aria-label', 'New collision group name');
  nameInput.style.flex = '1';

  const doAddGroup = () => {
    const trimmed = nameInput.value.trim();
    if (!trimmed || data.groups.includes(trimmed)) return;
    data.groups.push(trimmed);
    saveCollisionGroups(data);
    nameInput.value = '';
    rerender();
  };

  const addBtn = makeButton('Add Group', true, doAddGroup);
  nameInput.addEventListener('keydown', (ev: KeyboardEvent) => {
    if (ev.key === 'Enter') {
      ev.preventDefault();
      doAddGroup();
    }
  });

  addBar.append(nameInput, addBtn);

  const tableWrap = el('div', 'st-cg-table-wrap');
  tableWrap.style.overflow = 'auto';
  tableWrap.style.border = '1px solid var(--st-ribbon-border, #d0d0d0)';
  tableWrap.style.borderRadius = '3px';

  const table = el('table', 'st-cg-table');
  table.style.width = '100%';
  table.style.borderCollapse = 'collapse';
  table.style.fontSize = '12px';

  const thead = el('thead');
  thead.style.background = 'var(--st-dock-title-bg, #e3e3e3)';
  thead.style.color = 'var(--st-fg, #1f1f1f)';
  const headRow = el('tr');
  const cornerTh = el('th', undefined, 'Group');
  cornerTh.style.textAlign = 'left';
  cornerTh.style.padding = '6px 8px';
  cornerTh.style.borderBottom = '1px solid var(--st-ribbon-border, #d0d0d0)';
  headRow.append(cornerTh);

  for (const colGroup of data.groups) {
    const th = el('th', undefined, colGroup);
    th.style.padding = '6px 8px';
    th.style.textAlign = 'center';
    th.style.borderBottom = '1px solid var(--st-ribbon-border, #d0d0d0)';
    th.style.whiteSpace = 'nowrap';
    headRow.append(th);
  }
  const actTh = el('th', undefined, '');
  actTh.style.borderBottom = '1px solid var(--st-ribbon-border, #d0d0d0)';
  headRow.append(actTh);
  thead.append(headRow);
  table.append(thead);

  const tbody = el('tbody');
  for (const rowGroup of data.groups) {
    const tr = el('tr');
    const rowTh = el('th', undefined, rowGroup);
    rowTh.style.textAlign = 'left';
    rowTh.style.padding = '6px 8px';
    rowTh.style.fontWeight = '500';
    rowTh.style.borderBottom = '1px solid var(--st-menu-divider, #e4e4e4)';
    rowTh.style.whiteSpace = 'nowrap';
    tr.append(rowTh);

    for (const colGroup of data.groups) {
      const td = el('td');
      td.style.padding = '6px 8px';
      td.style.textAlign = 'center';
      td.style.borderBottom = '1px solid var(--st-menu-divider, #e4e4e4)';

      const key = collisionPairKey(rowGroup, colGroup);
      const cb = el('input', 'st-cg-cb');
      cb.type = 'checkbox';
      cb.checked = data.matrix[key] !== false;
      cb.title = `${rowGroup} <-> ${colGroup}`;
      cb.setAttribute('aria-label', `Collide ${rowGroup} with ${colGroup}`);
      cb.addEventListener('change', () => {
        data.matrix[key] = cb.checked;
        saveCollisionGroups(data);
        rerender();
      });
      td.append(cb);
      tr.append(td);
    }

    const delTd = el('td');
    delTd.style.padding = '4px 6px';
    delTd.style.textAlign = 'right';
    delTd.style.borderBottom = '1px solid var(--st-menu-divider, #e4e4e4)';
    if (rowGroup !== 'Default') {
      const delBtn = el('button', 'st-modal-btn', 'Remove');
      delBtn.type = 'button';
      delBtn.style.padding = '2px 6px';
      delBtn.style.fontSize = '11px';
      delBtn.addEventListener('click', () => {
        data.groups = data.groups.filter((g) => g !== rowGroup);
        saveCollisionGroups(data);
        rerender();
      });
      delTd.append(delBtn);
    }
    tr.append(delTd);
    tbody.append(tr);
  }
  table.append(tbody);
  tableWrap.append(table);

  content.append(addBar, tableWrap);
  body.append(content);
  footer.append(makeButton('Close', true, () => closeModal(dispatchEvent)));
  return backdrop;
}

const ALIGN_AXES: ReadonlyArray<'X' | 'Y' | 'Z'> = ['X', 'Y', 'Z'];
const ALIGN_MODES: ReadonlyArray<'Min' | 'Center' | 'Max'> = ['Min', 'Center', 'Max'];

function renderAlignTool(
  dispatchEvent: StudioUiEventFn,
  _rerender: () => void,
  opts?: StudioModalOpts,
): HTMLElement {
  const dark = isDarkStudioTheme();
  const { backdrop, popover } = buildPopoverShell(
    'Align Tool',
    'st-align-popover',
    dispatchEvent,
    256,
    240,
    opts,
    { left: 420, top: 118 },
  );

  popover.style.padding = '10px 12px';
  popover.style.display = 'flex';
  popover.style.flexDirection = 'column';
  popover.style.gap = '10px';
  applyAcrylicSurface(popover, dark);
  popover.style.borderRadius = '4px';

  const headerRow = el('div');
  headerRow.style.display = 'flex';
  headerRow.style.alignItems = 'center';
  headerRow.style.justifyContent = 'space-between';
  headerRow.style.paddingBottom = '6px';
  headerRow.style.borderBottom = '1px solid var(--st-ribbon-border)';

  const heading = el('div', undefined, 'Align Tool');
  heading.style.fontSize = '12px';
  heading.style.fontWeight = '600';
  heading.style.color = 'var(--st-fg)';

  const closeBtn = el('button', 'st-modal-close');
  closeBtn.type = 'button';
  closeBtn.title = 'Close (Esc)';
  closeBtn.setAttribute('aria-label', 'Close Align Tool');
  closeBtn.append(createCloseSvg());
  closeBtn.addEventListener('click', (ev) => {
    ev.stopPropagation();
    closeModal(dispatchEvent);
  });
  headerRow.append(heading, closeBtn);

  const axisColorMap: Record<'X' | 'Y' | 'Z', string> = dark
    ? { X: '#ff6b6b', Y: '#5cd673', Z: '#5da3ff' }
    : { X: '#b91c1c', Y: '#1b7f4d', Z: '#2464a6' };
  const axisActiveBgMap: Record<'X' | 'Y' | 'Z', string> = {
    X: '#df281f',
    Y: '#1b7f4d',
    Z: '#2464a6',
  };

  const grid = el('div', 'st-align-grid');
  grid.style.display = 'grid';
  grid.style.gridTemplateColumns = '42px repeat(3, minmax(0, 1fr))';
  grid.style.gap = '6px';
  grid.style.alignItems = 'center';

  const axisLabel = el('span', undefined, 'Axis');
  axisLabel.style.fontSize = '11px';
  axisLabel.style.fontWeight = '600';
  axisLabel.style.color = 'var(--st-muted)';
  grid.append(axisLabel);

  const styleAxisBtn = (btn: HTMLButtonElement, axis: 'X' | 'Y' | 'Z', isAct: boolean) => {
    btn.className = isAct ? 'st-modal-btn st-modal-btn-primary' : 'st-modal-btn';
    btn.setAttribute('aria-pressed', isAct ? 'true' : 'false');
    btn.style.fontWeight = '600';
    btn.style.color = isAct ? '#fff' : axisColorMap[axis];
    btn.style.borderColor = isAct ? axisActiveBgMap[axis] : 'var(--st-input-border)';
    btn.style.background = isAct ? axisActiveBgMap[axis] : '';
  };

  const axisButtons = new Map<typeof ALIGN_AXES[number], HTMLButtonElement>();
  for (const axis of ALIGN_AXES) {
    const active = viewState.alignAxis === axis;
    const btn = el('button', 'st-modal-btn', axis);
    btn.type = 'button';
    btn.style.padding = '4px 0';
    btn.style.fontSize = '11px';
    styleAxisBtn(btn, axis, active);
    btn.addEventListener('click', (ev) => {
      ev.stopPropagation();
      viewState.alignAxis = axis;
      for (const [k, b] of axisButtons) {
        styleAxisBtn(b, k, k === axis);
      }
    });
    axisButtons.set(axis, btn);
    grid.append(btn);
  }

  const modeLabel = el('span', undefined, 'Mode');
  modeLabel.style.fontSize = '11px';
  modeLabel.style.fontWeight = '600';
  modeLabel.style.color = 'var(--st-muted)';
  grid.append(modeLabel);

  const modeButtons = new Map<typeof ALIGN_MODES[number], HTMLButtonElement>();
  for (const mode of ALIGN_MODES) {
    const active = viewState.alignMode === mode;
    const btn = el('button', active ? 'st-modal-btn st-modal-btn-primary' : 'st-modal-btn', mode);
    btn.type = 'button';
    btn.style.padding = '4px 0';
    btn.style.fontSize = '11px';
    btn.setAttribute('aria-pressed', active ? 'true' : 'false');
    btn.addEventListener('click', (ev) => {
      ev.stopPropagation();
      viewState.alignMode = mode;
      for (const [k, b] of modeButtons) {
        const isAct = k === mode;
        b.className = isAct ? 'st-modal-btn st-modal-btn-primary' : 'st-modal-btn';
        b.setAttribute('aria-pressed', isAct ? 'true' : 'false');
      }
    });
    modeButtons.set(mode, btn);
    grid.append(btn);
  }

  const actions = el('div');
  actions.style.display = 'flex';
  actions.style.justifyContent = 'flex-end';
  actions.style.gap = '6px';
  actions.style.paddingTop = '6px';
  actions.style.borderTop = '1px solid var(--st-ribbon-border)';

  const applyBtn = makeButton('Apply', true, () => {
    window.dispatchEvent(
      new CustomEvent('rbx-studio-action', {
        detail: {
          type: 'align',
          axis: viewState.alignAxis,
          mode: viewState.alignMode,
        },
      }),
    );
    closeModal(dispatchEvent);
  });
  const cancelBtn = makeButton('Cancel', false, () => closeModal(dispatchEvent));
  actions.append(cancelBtn, applyBtn);

  popover.append(headerRow, grid, actions);
  return backdrop;
}

function renderToolboxCategoryModal(
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  opts?: StudioModalOpts,
): HTMLElement {
  const { backdrop, popover } = buildPopoverShell(
    'Toolbox Categories',
    'st-tb-cat-menu st-ctx-menu',
    dispatchEvent,
    184,
    280,
    opts,
    { left: 16, top: 152 },
  );
  popover.setAttribute('role', 'menu');

  const activeCategory: ToolboxCategoryId = state.toolboxCategory || 'models';
  const activeSubcategory = state.toolboxSubcategory || 'all';

  let submenuEl: HTMLElement | null = null;
  let openSubTimer: number | null = null;
  let closeSubTimer: number | null = null;
  let activeCatIdx = Math.max(
    0,
    TOOLBOX_CATEGORY_TREE.findIndex((c) => c.id === activeCategory),
  );
  let activeSubIdx = -1;
  const catButtons: HTMLButtonElement[] = [];
  let subButtons: HTMLButtonElement[] = [];

  const clearTimers = () => {
    if (openSubTimer !== null) {
      window.clearTimeout(openSubTimer);
      openSubTimer = null;
    }
    if (closeSubTimer !== null) {
      window.clearTimeout(closeSubTimer);
      closeSubTimer = null;
    }
  };

  const closeSubmenu = () => {
    if (submenuEl) {
      submenuEl.remove();
      submenuEl = null;
    }
    activeSubIdx = -1;
  };

  const selectCategory = (catId: ToolboxCategoryId, subId: string) => {
    clearTimers();
    closeSubmenu();
    window.dispatchEvent(
      new CustomEvent('rbx-studio-action', {
        detail: { type: 'toolbox_category', category: catId, subcategory: subId },
      }),
    );
    closeModal(dispatchEvent);
  };

  const highlightCat = (idx: number) => {
    activeCatIdx = (idx + catButtons.length) % catButtons.length;
    catButtons.forEach((btn, i) => {
      const sel = i === activeCatIdx;
      btn.classList.toggle('is-active', sel);
      btn.setAttribute('aria-expanded', sel && submenuEl !== null ? 'true' : 'false');
    });
  };

  const highlightSub = (idx: number) => {
    if (subButtons.length === 0) return;
    activeSubIdx = (idx + subButtons.length) % subButtons.length;
    subButtons.forEach((btn, i) => btn.classList.toggle('is-active', i === activeSubIdx));
  };

  const showSubmenu = (cat: ToolboxCategoryDef, anchorBtn: HTMLElement, focusFirst = false) => {
    clearTimers();
    closeSubmenu();
    const sub = el('div', 'st-tb-cat-submenu st-ctx-submenu');
    sub.setAttribute('role', 'menu');
    sub.setAttribute('aria-label', `${cat.label} Subcategories`);
    attachDialogContextMenuGuard(sub);
    subButtons = [];

    cat.subcategories.forEach((sc, i) => {
      const item = el('button', 'st-ctx-item st-tb-cat-subitem', sc.label);
      item.type = 'button';
      item.setAttribute('role', 'menuitem');
      if (cat.id === activeCategory && activeSubcategory === sc.id) {
        item.classList.add('is-selected');
      }
      item.addEventListener('mouseenter', () => {
        clearTimers();
        highlightSub(i);
      });
      item.addEventListener('click', (ev) => {
        ev.stopPropagation();
        selectCategory(cat.id, sc.id);
      });
      subButtons.push(item);
      sub.append(item);
    });

    sub.addEventListener('mouseenter', () => clearTimers());
    sub.addEventListener('mouseleave', () => {
      clearTimers();
      closeSubTimer = window.setTimeout(() => {
        closeSubTimer = null;
        closeSubmenu();
      }, TOOLBOX_TIMINGS.SUBMENU_CLOSE_DELAY_MS);
    });
    sub.addEventListener('mousedown', (ev) => ev.stopPropagation());

    backdrop.append(sub);
    submenuEl = sub;

    const pad = TOOLBOX_TIMINGS.POPUP_VIEWPORT_MARGIN_PX;
    const rect = anchorBtn.getBoundingClientRect();
    const measured = sub.getBoundingClientRect();
    const subW = measured.width > 0 ? measured.width : 176;
    const subH = Math.min(measured.height > 0 ? measured.height : 260, window.innerHeight - pad * 2);
    let left = rect.right - 1;
    if (left + subW > window.innerWidth - pad) {
      left = rect.left - subW + 1;
    }
    left = Math.max(pad, Math.min(left, Math.max(pad, window.innerWidth - subW - pad)));
    let top = rect.top - 4;
    if (top + subH > window.innerHeight - pad) {
      top = window.innerHeight - subH - pad;
    }
    top = Math.max(pad, Math.min(top, Math.max(pad, window.innerHeight - subH - pad)));
    sub.style.left = `${Math.round(left)}px`;
    sub.style.top = `${Math.round(top)}px`;
    sub.style.maxHeight = `${Math.round(window.innerHeight - pad * 2)}px`;
    anchorBtn.setAttribute('aria-expanded', 'true');
    if (focusFirst && subButtons.length > 0) highlightSub(0);
  };

  TOOLBOX_CATEGORY_TREE.forEach((cat, idx) => {
    const btn = el('button', 'st-ctx-item st-tb-cat-item has-submenu');
    btn.type = 'button';
    btn.setAttribute('role', 'menuitem');
    btn.setAttribute('aria-haspopup', 'menu');
    btn.setAttribute('aria-expanded', 'false');
    if (cat.id === activeCategory) btn.classList.add('is-selected');
    btn.append(el('span', 'st-ctx-label', cat.label), el('span', 'st-ctx-arrow', '>'));

    btn.addEventListener('mouseenter', () => {
      clearTimers();
      highlightCat(idx);
      openSubTimer = window.setTimeout(() => {
        openSubTimer = null;
        showSubmenu(cat, btn, false);
      }, TOOLBOX_TIMINGS.SUBMENU_OPEN_DELAY_MS);
    });
    btn.addEventListener('click', (ev) => {
      ev.stopPropagation();
      highlightCat(idx);
      showSubmenu(cat, btn, true);
    });
    catButtons.push(btn);
    popover.append(btn);
  });

  popover.addEventListener('keydown', (ev: KeyboardEvent) => {
    if (ev.key === 'ArrowDown') {
      ev.preventDefault();
      ev.stopPropagation();
      if (submenuEl && subButtons.length > 0) highlightSub(activeSubIdx + 1);
      else highlightCat(activeCatIdx + 1);
    } else if (ev.key === 'ArrowUp') {
      ev.preventDefault();
      ev.stopPropagation();
      if (submenuEl && subButtons.length > 0) highlightSub(activeSubIdx - 1);
      else highlightCat(activeCatIdx - 1);
    } else if (ev.key === 'ArrowRight') {
      ev.preventDefault();
      ev.stopPropagation();
      const cat = TOOLBOX_CATEGORY_TREE[activeCatIdx];
      const btn = catButtons[activeCatIdx];
      if (cat && btn) showSubmenu(cat, btn, true);
    } else if (ev.key === 'ArrowLeft') {
      if (submenuEl) {
        ev.preventDefault();
        ev.stopPropagation();
        closeSubmenu();
      }
    } else if (ev.key === 'Enter' || ev.key === ' ') {
      ev.preventDefault();
      ev.stopPropagation();
      const cat = TOOLBOX_CATEGORY_TREE[activeCatIdx];
      if (!cat) return;
      if (submenuEl && activeSubIdx >= 0 && cat.subcategories[activeSubIdx]) {
        selectCategory(cat.id, cat.subcategories[activeSubIdx].id);
      } else {
        const btn = catButtons[activeCatIdx];
        if (btn) showSubmenu(cat, btn, true);
      }
    } else if (ev.key === 'Escape') {
      ev.preventDefault();
      ev.stopPropagation();
      clearTimers();
      closeSubmenu();
      closeModal(dispatchEvent);
    }
  });

  highlightCat(activeCatIdx);
  return backdrop;
}

export function renderStudioModal(
  container: HTMLElement,
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  opts?: StudioModalOpts,
): void {
  ensureEscapeListener(dispatchEvent);

  const modal = (state.activeModal || '').trim();
  if (!modal) {
    if (viewState.activePluginDialog) {
      viewState.activePluginDialog.destroy();
      viewState.activePluginDialog = null;
    }
    viewState.lastModal = '';
    container.innerHTML = '';
    container.hidden = true;
    return;
  }

  const isNewModal = modal !== viewState.lastModal;
  if (isNewModal) {
    viewState.lastModal = modal;
    viewState.search = '';
    viewState.insertIndex = 0;
    if (modal === 'publish_to_roblox') {
      viewState.publishName = state.placeTitle || 'Untitled Place';
      viewState.publishCreator = state.user || 'Me';
    }
  }

  if (viewState.activePluginDialog) {
    viewState.activePluginDialog.destroy();
    viewState.activePluginDialog = null;
  }

  const rerender = () => renderStudioModal(container, state, dispatchEvent, opts);
  let node: HTMLElement | null = null;

  switch (modal) {
    case 'studio_settings':
      node = renderStudioSettings(state, dispatchEvent, rerender);
      break;
    case 'game_settings':
      node = renderGameSettings(state, dispatchEvent, rerender);
      break;
    case 'publish_to_roblox':
      node = renderPublishModal(state, dispatchEvent, opts);
      break;
    case 'open_from_roblox':
      node = renderOpenFromRoblox(state, dispatchEvent, rerender);
      break;
    case 'customize_shortcuts':
      node = renderCustomizeShortcuts(dispatchEvent, rerender);
      break;
    case 'manage_plugins':
      node = renderManagePlugins(state, dispatchEvent);
      break;
    case 'about_studio':
      node = renderAboutStudio(state, dispatchEvent, opts);
      break;
    case 'insert_object':
      node = renderInsertObject(state, dispatchEvent, opts);
      break;
    case 'color_picker':
      node = renderColorPicker(state, dispatchEvent, opts);
      break;
    case 'material_picker':
      node = renderMaterialPicker(state, dispatchEvent, opts);
      break;
    case 'insert_service':
      node = renderInsertService(dispatchEvent, opts);
      break;
    case 'collision_groups':
      node = renderCollisionGroups(dispatchEvent, rerender);
      break;
    case 'align_tool':
      node = renderAlignTool(dispatchEvent, rerender, opts);
      break;
    case 'toolbox_category_menu':
      node = renderToolboxCategoryModal(state, dispatchEvent, opts);
      break;
    default:
      container.innerHTML = '';
      container.hidden = true;
      return;
  }

  const prevSearch = container.querySelector('.st-modal-search, .st-insert-search') as HTMLInputElement | null;
  const restoreFocus = prevSearch !== null && document.activeElement === prevSearch;
  const selStart = restoreFocus ? prevSearch.selectionStart : null;
  const selEnd = restoreFocus ? prevSearch.selectionEnd : null;

  container.innerHTML = '';
  container.append(node);
  container.hidden = false;

  if (restoreFocus || (isNewModal && modal === 'insert_object')) {
    const nextSearch = container.querySelector('.st-modal-search, .st-insert-search') as HTMLInputElement | null;
    if (nextSearch) {
      nextSearch.focus();
      if (restoreFocus && selStart !== null && selEnd !== null) {
        try {
          nextSearch.setSelectionRange(selStart, selEnd);
        } catch {
          // Some input types do not support setSelectionRange.
        }
      }
    }
  }
}

interface CtxMenuItemDef {
  label?: string;
  shortcut?: string;
  icon?: string;
  sep?: boolean;
  hasSubmenu?: boolean;
  disabled?: boolean;
  action?: () => void;
}

const SUBMENU_INSERT_ORDER = [
  'Part',
  'WedgePart',
  'Sphere',
  'Cylinder',
  'SpawnLocation',
  'Model',
  'Folder',
  'Script',
  'LocalScript',
  'ModuleScript',
  'PointLight',
  'SpotLight',
  'SurfaceLight',
  'Decal',
  'Texture',
  'Sound',
  'Seat',
  'Tool',
  'RemoteEvent',
  'RemoteFunction',
  'ScreenGui',
  'Frame',
  'TextLabel',
  'TextButton',
  'Sky',
  'Atmosphere',
];

let activeCtxOutsideCleanup: (() => void) | null = null;

export function renderContextMenu(
  container: HTMLElement,
  state: StudioModalState,
  dispatchEvent: StudioUiEventFn,
  opts?: StudioContextMenuOpts,
): void {
  ensureEscapeListener(dispatchEvent);

  if (activeCtxOutsideCleanup) {
    activeCtxOutsideCleanup();
    activeCtxOutsideCleanup = null;
  }

  const cm = state.contextMenu;
  if (!cm || !cm.open) {
    container.innerHTML = '';
    container.hidden = true;
    return;
  }

  const targetId = cm.targetId || state.selectedId || 0;
  const isExplorer = cm.target === 'explorer';
  const targetNode = (state.explorer || []).find((n) => n.id === targetId);
  const hasTarget = targetId > 0;
  const hasInstanceTarget = targetId >= 100;
  const isScriptNode =
    isExplorer &&
    Boolean(targetNode) &&
    (targetNode!.className === 'Script' ||
      targetNode!.className === 'LocalScript' ||
      targetNode!.className === 'ModuleScript');

  const items: CtxMenuItemDef[] = isExplorer
    ? [
        ...(isScriptNode && targetNode
          ? [
              { label: 'Open', action: () => opts?.onOpenScript?.(targetNode) },
              { sep: true },
            ]
          : []),
        { label: 'Insert Object', shortcut: 'Ctrl+I', icon: '/studio-icons/ribbon_part_block_16.png', hasSubmenu: true },
        { sep: true },
        { label: 'Copy', shortcut: 'Ctrl+C', icon: '/studio-icons/ribbon_copy_16.png', action: () => (opts?.onCopy ? opts.onCopy() : dispatchEvent(9, 1, '')) },
        { label: 'Cut', shortcut: 'Ctrl+X', icon: '/studio-icons/ribbon_cut_16.png', action: () => (opts?.onCut ? opts.onCut() : dispatchEvent(9, 2, '')) },
        { label: 'Paste Into', shortcut: 'Ctrl+Shift+V', icon: '/studio-icons/ribbon_paste_16.png', disabled: !hasTarget, action: () => dispatchEvent(9, 31, '') },
        { label: 'Duplicate', shortcut: 'Ctrl+D', icon: '/studio-icons/ribbon_duplicate_16.png', action: () => dispatchEvent(9, 27, '') },
        { label: 'Delete', shortcut: 'Del', action: () => dispatchEvent(9, 26, '') },
        { sep: true },
        {
          label: 'Rename',
          action: () => {
            if (opts?.onRename) {
              opts.onRename(targetId);
              return;
            }
            const cur = (state.explorer || []).find((n) => n.id === targetId)?.name || 'Part';
            const next = window.prompt('Rename instance:', cur);
            if (next && next.trim()) dispatchEvent(16, targetId, next.trim());
          },
        },
        { label: 'Select Children', icon: '/studio-icons/ribbon_selectchildren_16.png', disabled: !hasTarget, action: () => dispatchEvent(9, 33, '') },
        { sep: true },
        { label: 'Group', shortcut: 'Ctrl+G', icon: '/studio-icons/ribbon_group_16.png', disabled: !hasInstanceTarget, action: () => dispatchEvent(9, 5, '') },
        { label: 'Ungroup', shortcut: 'Ctrl+U', icon: '/studio-icons/ribbon_ungroup_16.png', disabled: !hasInstanceTarget, action: () => dispatchEvent(9, 6, '') },
        { sep: true },
        { label: 'Toggle Lock', shortcut: 'Alt+L', icon: '/studio-icons/ribbon_lock_16.png', disabled: !hasInstanceTarget, action: () => dispatchEvent(9, 34, '') },
        { label: 'Toggle Anchor', shortcut: 'Alt+A', icon: '/studio-icons/ribbon_anchor_16.png', disabled: !hasInstanceTarget, action: () => dispatchEvent(9, 35, '') },
      ]
    : [
        { label: 'Insert Part Here', icon: '/studio-icons/ribbon_part_block_16.png', action: () => dispatchEvent(24, 0, 'Part') },
        { label: 'Paste', shortcut: 'Ctrl+V', icon: '/studio-icons/ribbon_paste_16.png', action: () => (opts?.onPaste ? opts.onPaste() : dispatchEvent(9, 30, '')) },
        { label: 'Paste Into', shortcut: 'Ctrl+Shift+V', icon: '/studio-icons/ribbon_paste_16.png', disabled: !hasTarget, action: () => dispatchEvent(9, 31, '') },
        { sep: true },
        { label: 'Focus Camera', shortcut: 'F', icon: '/studio-icons/ctx_zoomto.png', action: () => opts?.onFocusCamera?.() },
        { label: 'Select All', shortcut: 'Ctrl+A', icon: '/studio-icons/ribbon_selectall_16.png', action: () => (opts?.onSelectAll ? opts.onSelectAll() : dispatchEvent(9, 36, '')) },
        { label: 'Select Children', icon: '/studio-icons/ribbon_selectchildren_16.png', disabled: !hasTarget, action: () => dispatchEvent(9, 33, '') },
        { sep: true },
        { label: 'Toggle Lock', shortcut: 'Alt+L', icon: '/studio-icons/ribbon_lock_16.png', disabled: !hasInstanceTarget, action: () => dispatchEvent(9, 34, '') },
        { label: 'Toggle Anchor', shortcut: 'Alt+A', icon: '/studio-icons/ribbon_anchor_16.png', disabled: !hasInstanceTarget, action: () => dispatchEvent(9, 35, '') },
        { sep: true },
        { label: 'Delete Selected', shortcut: 'Del', icon: '/studio-icons/ctx_delete.png', disabled: !hasInstanceTarget, action: () => dispatchEvent(9, 26, '') },
      ];

  const menu = el('div', 'st-ctx-menu');
  menu.setAttribute('role', 'menu');
  attachDialogContextMenuGuard(menu);
  const maxX = Math.max(8, window.innerWidth - 220);
  const maxY = Math.max(8, window.innerHeight - 280);
  menu.style.left = `${Math.min(Math.max(4, cm.x || 0), maxX)}px`;
  menu.style.top = `${Math.min(Math.max(4, cm.y || 0), maxY)}px`;

  let activeSubmenu: HTMLElement | null = null;
  const closeSubmenu = () => {
    if (activeSubmenu) {
      activeSubmenu.remove();
      activeSubmenu = null;
    }
  };

  const openInsertSubmenu = (anchorBtn: HTMLElement) => {
    closeSubmenu();
    const sub = el('div', 'st-ctx-submenu');
    sub.setAttribute('role', 'menu');
    sub.setAttribute('aria-label', 'Insert Object');
    attachDialogContextMenuGuard(sub);

    const filterWrap = el('div', 'st-ctx-submenu-filter');
    const filterInput = el('input', 'st-ctx-submenu-input');
    filterInput.type = 'search';
    filterInput.placeholder = 'Filter objects...';
    filterInput.setAttribute('aria-label', 'Filter objects');
    filterWrap.append(filterInput);
    sub.append(filterWrap);

    const listEl = el('div', 'st-ctx-submenu-list');
    sub.append(listEl);

    const classByName = new Map(INSERT_CLASSES.map((c) => [c.name, c]));
    const orderedClasses = SUBMENU_INSERT_ORDER.map((name) => ({
      name,
      spriteIdx: classByName.get(name)?.spriteIdx ?? 0,
    }));

    const renderList = (query: string) => {
      const q = query.trim().toLowerCase();
      listEl.innerHTML = '';
      for (const cls of orderedClasses) {
        if (q && !cls.name.toLowerCase().includes(q)) continue;
        const row = el('button', 'st-ctx-item');
        row.type = 'button';
        row.setAttribute('role', 'menuitem');
        const iconWrap = el('span', 'st-ctx-icon');
        iconWrap.append(createClassIcon(cls.name, cls.spriteIdx));
        row.append(iconWrap, el('span', 'st-ctx-label', cls.name));
        row.addEventListener('click', (ev) => {
          ev.stopPropagation();
          closeSubmenu();
          closeContextMenu(dispatchEvent);
          dispatchEvent(24, targetId, cls.name);
        });
        listEl.append(row);
      }
      if (!listEl.childElementCount) {
        const empty = el('div', 'st-ctx-empty', 'No matching objects');
        listEl.append(empty);
      }
    };

    renderList('');
    filterInput.addEventListener('input', () => renderList(filterInput.value));
    filterInput.addEventListener('keydown', (ev) => {
      ev.stopPropagation();
      if (ev.key === 'Escape') {
        closeSubmenu();
        closeContextMenu(dispatchEvent);
      }
    });
    sub.addEventListener('mousedown', (ev) => ev.stopPropagation());

    const pad = 6;
    const maxSubH = Math.min(340, Math.max(120, window.innerHeight - pad * 2));
    sub.style.maxHeight = `${Math.round(maxSubH)}px`;
    container.append(sub);
    activeSubmenu = sub;

    const rect = anchorBtn.getBoundingClientRect();
    const measured = sub.getBoundingClientRect();
    const subW = measured.width > 0 ? measured.width : 220;
    const subH = Math.min(measured.height > 0 ? measured.height : maxSubH, maxSubH);
    let left = rect.right - 1;
    if (left + subW > window.innerWidth - pad) {
      left = rect.left - subW + 1;
    }
    left = Math.max(pad, Math.min(left, Math.max(pad, window.innerWidth - subW - pad)));
    let top = rect.top - 4;
    if (top + subH > window.innerHeight - pad) {
      top = window.innerHeight - subH - pad;
    }
    top = Math.max(pad, Math.min(top, Math.max(pad, window.innerHeight - subH - pad)));
    sub.style.left = `${Math.round(left)}px`;
    sub.style.top = `${Math.round(top)}px`;
  };

  for (const item of items) {
    if (item.sep) {
      menu.append(el('div', 'st-ctx-sep'));
      continue;
    }
    const btn = el('button', 'st-ctx-item');
    btn.type = 'button';
    btn.setAttribute('role', 'menuitem');
    if (item.disabled) {
      btn.disabled = true;
      btn.style.cursor = 'default';
    }
    if (item.hasSubmenu) {
      btn.setAttribute('aria-haspopup', 'menu');
      btn.classList.add('has-submenu');
    }
    const iconWrap = el('span', 'st-ctx-icon');
    if (item.icon) {
      const ico = document.createElement('img');
      ico.src = item.icon;
      ico.alt = '';
      ico.width = 16;
      ico.height = 16;
      iconWrap.append(ico);
    }
    btn.append(iconWrap);
    btn.append(el('span', 'st-ctx-label', item.label || ''));
    if (item.shortcut) btn.append(el('span', 'st-ctx-shortcut', item.shortcut));
    if (item.hasSubmenu) {
      btn.append(el('span', 'st-ctx-arrow', '>'));
      btn.addEventListener('mouseenter', () => openInsertSubmenu(btn));
      btn.addEventListener('click', (ev) => {
        ev.stopPropagation();
        openInsertSubmenu(btn);
      });
    } else if (!item.disabled) {
      btn.addEventListener('mouseenter', () => closeSubmenu());
      btn.addEventListener('click', (ev) => {
        ev.stopPropagation();
        closeSubmenu();
        closeContextMenu(dispatchEvent);
        item.action?.();
      });
    }
    menu.append(btn);
  }

  const onOutside = (ev: MouseEvent) => {
    const t = ev.target as Node;
    if (!menu.contains(t) && (!activeSubmenu || !activeSubmenu.contains(t))) {
      closeSubmenu();
      closeContextMenu(dispatchEvent);
      if (activeCtxOutsideCleanup) {
        activeCtxOutsideCleanup();
        activeCtxOutsideCleanup = null;
      }
    }
  };
  const cleanupOutside = () => {
    document.removeEventListener('mousedown', onOutside, true);
  };
  activeCtxOutsideCleanup = cleanupOutside;
  document.addEventListener('mousedown', onOutside, true);

  container.innerHTML = '';
  container.append(menu);
  container.hidden = false;

  const menuRect = menu.getBoundingClientRect();
  const clampedX = Math.max(4, Math.min(cm.x || 0, Math.max(4, window.innerWidth - menuRect.width - 4)));
  const clampedY = Math.max(4, Math.min(cm.y || 0, Math.max(4, window.innerHeight - menuRect.height - 4)));
  menu.style.left = `${Math.round(clampedX)}px`;
  menu.style.top = `${Math.round(clampedY)}px`;
}
