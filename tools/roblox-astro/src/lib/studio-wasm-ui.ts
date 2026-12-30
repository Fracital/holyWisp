/* Roblox Studio 0.578.0.5780566 Web Shell + 3D Viewport Renderer */
import './studio-ui-shell.css';
import './studio-menus.css';
import {
  openStudioContextMenu,
  closeStudioContextMenu,
  buildScriptEditorContextMenu,
  buildPropertiesContextMenu,
  buildOutputContextMenu,
  buildDocTabContextMenu,
  buildCommandBarContextMenu,
} from './studio-menus';
import iconMapRaw from '../../../../docs/studio-0578-icon-map.json';
import {
  renderStudioModal,
  renderContextMenu,
  type StudioUiEventFn,
  type StudioAnchorRect,
} from './studio-modals';
import {
  mountStudioToolbox,
  rewriteToolboxThumbUrl,
  fetchToolboxAsset,
  isToolboxAssetUnavailable,
  type StudioToolboxController,
  type ToolboxItem,
} from './studio-toolbox';
import {
  installStudioNativeInput,
  type StudioNativeInputHandle,
} from './studio-native-input';
import {
  createStudioWebGLViewport,
  type StudioConstraintLink,
  type StudioDecalFace,
  type StudioPartDecalSpec,
  type StudioSceneLight,
  type StudioWebGLViewportHandle,
  type TerrainBrushState,
} from './studio-webgl-viewport';
import type { StudioLightingOverrides } from './studio-lighting-fx';
import { BRICK_COLOR_PALETTE } from './avatar_renderer';
import {
  STARTER_ACCESSORY_SPECS,
  STARTER_CLOTHING_SPECS,
} from './roblox_mesh';
import { StudioTerrainEngine } from './studio-terrain-engine';
import { loadTerrainFromRbxl, loadTerrainFromRbxlx, lz4BlockDecompress } from './studio-terrain-rbxl';
import { extractRbxlPartMeshes } from './studio-rbxl-meshes';
import {
  createStudioViewRegistry,
  resetTerrainBrushUiState,
  type StudioViewRegistry,
  type StudioViewContext,
} from './studio-views';
import {
  formatOutputTimestamp,
  normalizeOutputMessage,
} from './studio-runtime';
import {
  buildRibbonGroupsByTab,
  NEXTGEN_TAB_ORDER,
  NEXTGEN_RIBBON_TABS,
  type NextGenTabName,
  type NextGenRibbonControl,
  type StudioRibbonDispatchContext,
} from './studio-ribbon-registry';
import {
  getNextGenRibbonIcon,
  getNextGenClassIcon,
  getNextGenStartPageIcon,
  getNextGenWidgetIcon,
  getNextGenClipboardIcon,
  type NextGenTheme,
} from './studio-nextgen-icons';
import {
  toggleLuauCommentSelection,
  formatLuauDocument,
  formatLuauSelection,
  findLuauDeclaration,
  computeGoToLineOffset,
  indentLuauSelection,
  outdentLuauSelection,
  moveLuauLines,
  duplicateLuauLines,
  joinLuauLines,
  toggleLuauBlockComment,
  renameLuauSymbol,
  extractLuauDocumentSymbols,
} from './studio-script-actions';
import { parseRbxlxToPlace, serializePlaceToRbxlx } from './studio-rbxlx';
import { sortExplorerChildren } from './studio-explorer';
import {
  SELECTION_RENDER_MODES,
  DEFAULT_SELECTION_RENDER_MODE,
  applySelectionRenderMode,
  type SelectionRenderMode,
} from './studio-selection-rendering';
import {
  STUDIO_CONTEXTUAL_TABS,
  getActiveContextualTabs,
  type StudioContextualTabDef,
  type StudioContextualTabId,
} from './studio-contextual-tabs';
import {
  defaultCsgRegistry,
  unionParts,
  negatePart,
  intersectParts,
  separateOperation,
} from './studio-csg';
import {
  ConstraintToolController,
  AlignToolEngine,
  CONSTRAINT_METADATA,
  type ConstraintClassName,
} from './studio-dragger-qol';
import {
  installStudioWindowManager,
  type StudioWindowManager,
} from './studio-window-mgmt';
import {
  analyzeLuau,
  getLspCompletions,
  getHoverDoc,
  findAndReplaceAll,
  type LuauDiagnostic,
  type LspCompletionItem,
} from './studio-lsp';
import { VisualizationModeManager } from './studio-viz-modes';
import {
  renderAssetImporterDialog,
  type AssetImporterHandle,
} from './studio-plugin-asset-importer';
import {
  renderRigGeneratorDialog,
  type RigInsertPayload,
} from './studio-plugin-tools';
import { renderAssetManagerView, renderManageCollaboratorsDialog } from './studio-plugin-asset-manager';
import {
  renderGameSettingsDialog,
  renderPublishPlaceAsDialog,
  type GameSettingsCategory,
  type GameSettingsState,
  type PublishPlaceAsState,
  type StudioDialogHandle,
} from './studio-plugin-game-settings';

interface IconMapShape {
  classImages: {
    url: string;
    tileSize: number;
    indices: Record<string, number>;
  };
  logo: Record<string, string>;
  startSidebar: Record<string, string>;
  fileMenu: Record<string, string>;
  qab: Record<string, { icon16?: string; icon32?: string }>;
  ribbon: Record<string, { icon16?: string; icon32?: string }>;
  sharedUI: Record<string, string>;
}

const ICON_MAP = iconMapRaw as IconMapShape;

const WASM_URL = '/studio-wasm/studio_decomp.wasm';
const STR_SCRATCH_CAP = 4096;

interface WasmExports {
  memory: WebAssembly.Memory;
  rbx_studio_wasm_init: () => number;
  rbx_studio_wasm_step: (dt: number) => void;
  rbx_studio_wasm_render_frame: (w: number, h: number) => void;
  rbx_studio_wasm_render_ui_json: () => number;
  rbx_studio_wasm_ui_event: (kind: number, id: number, argPtr: number) => number;
  rbx_studio_wasm_set_user: (ptr: number) => void;
  rbx_studio_wasm_clear_games: () => void;
  rbx_studio_wasm_add_game: (placeId: number, namePtr: number, descPtr: number) => void;
  rbx_studio_wasm_add_game_str?: (placeIdPtr: number, namePtr: number, descPtr: number) => void;
  rbx_studio_wasm_camera_orbit: (dyaw: number, dpitch: number) => void;
  rbx_studio_wasm_camera_move: (fwd: number, right: number, up: number) => void;
  rbx_studio_wasm_camera_zoom: (delta: number) => void;
  rbx_studio_wasm_open_rbxl: (ptr: number, len: number) => number;
  rbx_studio_wasm_insert_rbxm: (ptr: number, len: number, dropX: number, dropY: number, dropZ: number) => number;
  rbx_studio_wasm_get_frame_count: () => number;
  rbx_studio_wasm_get_title: () => number;
  rbx_studio_wasm_get_last_error: () => number;
  rbx_studio_wasm_get_last_skybox_json?: () => number;
  rbx_studio_wasm_get_run_state: () => number;
  rbx_studio_wasm_get_instance_count: () => number;
  rbx_studio_wasm_get_part_count: () => number;
  rbx_wasm_alloc: (size: number) => number;
  rbx_wasm_reset_arena: () => void;
  rbx_wasm_arena_used: () => number;
  rbx_wasm_arena_cap: () => number;
}

interface StudioTemplate {
  id: number;
  name: string;
  category: string;
  desc: string;
  accent: string;
}

interface StudioGame {
  placeId: number;
  name: string;
  desc: string;
}

interface StudioRibbonBtn {
  id: string;
  action?: string;
  label: string;
  size?: 'large' | 'small';
  verb: number;
  active: boolean;
  capabilityGated?: boolean;
  requiredCapability?: string;
  gatedReason?: string;
}

const RIBBON_REGISTRY_BY_TAB = buildRibbonGroupsByTab();
const PRIMARY_RIBBON_TABS = ['HOME', 'MODEL', 'AVATAR', 'TEST', 'VIEW', 'PLUGINS'] as const;

interface StudioRibbonGroup {
  name: string;
  buttons: StudioRibbonBtn[];
}

interface StudioExplorerNode {
  id: number;
  parentId: number;
  name: string;
  className: string;
  icon: string;
}

interface StudioPropItem {
  name: string;
  value: string;
}

interface StudioPart {
  id: number;
  name: string;
  className: string;
  x: number;
  y: number;
  z: number;
  sx: number;
  sy: number;
  sz: number;
  rx?: number;
  ry?: number;
  rz?: number;
  r: number;
  g: number;
  b: number;
  anchored: boolean;
  canCollide: boolean;
  locked?: boolean;
  material?: string;
  transparency?: number;
  reflectance?: number;
  castShadow?: boolean;
  massless?: boolean;
  shape?: string;
  collisionGroup?: string;
  archivable?: boolean;
  canTouch?: boolean;
  canQuery?: boolean;
  topSurface?: string;
  bottomSurface?: string;
  frontSurface?: string;
  backSurface?: string;
  leftSurface?: string;
  rightSurface?: string;
  pivotOffset?: [number, number, number];
  mass?: number;
  tags?: string[];
  materialVariant?: string;
  parentId?: number;
}

interface StudioUiState {
  screen: number;
  theme: 'light' | 'dark';
  user: string;
  fileMenuOpen: boolean;
  accountMenuOpen: boolean;
  startNav: number;
  startSubtab: number;
  search: string;
  placeTitle: string;
  templates: StudioTemplate[];
  games: StudioGame[];
  recent: string[];
  activeTab: number;
  tabs: string[];
  ribbonGroups: StudioRibbonGroup[][];
  sysMenu: { action: string; label: string; kind: number }[];
  docks: {
    explorer: boolean;
    properties: boolean;
    output: boolean;
    commandBar: boolean;
  };
  explorer: StudioExplorerNode[];
  selectedId: number;
  selectedIds?: number[];
  properties: StudioPropItem[];
  output: string[];
  camera: { x: number; y: number; z: number; yaw: number; pitch: number; fovY: number };
  parts: StudioPart[];
  activeModal?: string;
  contextMenu?: { open: boolean; target: string; x: number; y: number; targetId: number };
  canUndo?: boolean;
  canRedo?: boolean;
  undoCount?: number;
  redoCount?: number;
  dirty?: boolean;
  running?: boolean;
  gizmoTool?: number;
  studioSettings?: any[];
  gameSettings?: any;
  betaFeatures?: any[];
  plugins?: any[];
}

/* ---- Real extracted Roblox Studio 0.578 PNG icons & ClassImages.PNG sprites ---- */
const NO_DARK_ICON_FILES = new Set<string>([
  'file_about.png',
  'file_publishas.png',
  'file_shortcuts.png',
  'ribbon_avatarsettings_32.png',
  'ribbon_character_32.png',
  'ribbon_checkbox_checked_16.png',
  'ribbon_checkbox_off_16.png',
  'ribbon_collisions_16.png',
  'ribbon_collisions_32.png',
  'ribbon_draggermode_16.png',
  'ribbon_draggermode_32.png',
  'ribbon_grid_16_16.png',
  'ribbon_grid_2_16.png',
  'ribbon_grid_4_16.png',
  'ribbon_import_16.png',
  'ribbon_joinsurfaces_16.png',
  'ribbon_joinsurfaces_32.png',
  'ribbon_layout_manager_32.png',
  'ribbon_material_manager_32.png',
  'ribbon_pivot_snap_16.png',
  'ribbon_remote_debugger_16.png',
  'ribbon_snap_move_16.png',
  'ribbon_snap_rotate_16.png',
  'ribbon_stats_16.png',
  'ribbon_stats_network_16.png',
  'ribbon_stats_physics_16.png',
  'ribbon_stats_render_16.png',
  'ribbon_stats_summary_16.png',
]);

let studioThemeIconObserver: MutationObserver | null = null;

const STARTPAGE_LIGHT_ICON_FALLBACK: Record<string, string> = {
  '/ArchiveFilled.png': '/Archive.png',
  '/Experience.png': '/Experiences.png',
  '/ExperienceFilled.png': '/Experiences.png',
  '/HomeFilled.png': '/Home.png',
  '/Recent.png': '/Recents.png',
  '/RecentFilled.png': '/Recents.png',
  '/TemplateFill.png': '/Template.png',
};

function themedStudioIconUrl(src: string, isDark: boolean): string {
  const qIdx = src.indexOf('?');
  const path = qIdx >= 0 ? src.slice(0, qIdx) : src;
  const query = qIdx >= 0 ? src.slice(qIdx) : '';
  const nextGenMatch = /^(\/studio-icons\/nextgen\/.+?\/)(?:dark|light)(\/.+\.png)$/.exec(path);
  if (nextGenMatch) {
    let file = nextGenMatch[2];
    if (!isDark && nextGenMatch[1] === '/studio-icons/nextgen/startpage/' && STARTPAGE_LIGHT_ICON_FALLBACK[file]) {
      file = STARTPAGE_LIGHT_ICON_FALLBACK[file];
    }
    return `${nextGenMatch[1]}${isDark ? 'dark' : 'light'}${file}${query}`;
  }
  const classIconMatch = /^(\/studio-icons\/class-icons\/)(?:dark|light)(\/.+\.png)$/.exec(path);
  if (classIconMatch) {
    return `${classIconMatch[1]}${isDark ? 'dark' : 'light'}${classIconMatch[2]}${query}`;
  }
  const suffixMatch = /^(\/studio-icons\/.+?)(?:_light|_dark)(\.png)$/.exec(path);
  if (suffixMatch) {
    return `${suffixMatch[1]}${isDark ? '_dark' : '_light'}${suffixMatch[2]}${query}`;
  }
  const m = /^\/studio-icons\/(?:dark\/)?((?:ctx|file|qab|ribbon)_.+\.png)$/.exec(path);
  if (!m) return src;
  const file = m[1];
  if (isDark && !NO_DARK_ICON_FILES.has(file)) {
    return `/studio-icons/dark/${file}${query}`;
  }
  return `/studio-icons/${file}${query}`;
}

function syncThemedStudioIcons(isDark: boolean): void {
  const imgs = document.querySelectorAll<HTMLImageElement>('img[src*="/studio-icons/"]');
  for (const img of imgs) {
    const raw = img.getAttribute('src') || '';
    const next = themedStudioIconUrl(raw, isDark);
    if (next !== raw) img.setAttribute('src', next);
  }
}

function bustStudioIconUrl(src: string): string {
  if (
    !src.includes('?') &&
    src.endsWith('.png') &&
    (src.startsWith('/studio-icons/ribbon_') ||
      src.startsWith('/studio-icons/qab_') ||
      src.startsWith('/studio-icons/file_') ||
      src.startsWith('/studio-icons/ctx_') ||
      src.startsWith('/studio-icons/dark/'))
  ) {
    return `${src}?v=6`;
  }
  return src;
}

function imgIcon(src: string | undefined, size: number, cls = ''): string {
  if (!src) {
    return `<span class="st-rib-icon-fallback" aria-hidden="true"></span>`;
  }
  const isDark = typeof document !== 'undefined' && document.documentElement.dataset.studioTheme === 'dark';
  const resolved = bustStudioIconUrl(themedStudioIconUrl(src, isDark));
  return `<img src="${resolved}" width="${size}" height="${size}" alt="" draggable="false"${cls ? ` class="${cls}"` : ''} />`;
}

const CLASS_IMAGE_INDICES_LOWER: Record<string, number> = Object.fromEntries(
  Object.entries(ICON_MAP.classImages.indices).map(([k, v]) => [k.toLowerCase(), v]),
);

const CLASS_ICON_ALIAS: Record<string, string> = {
  workspace: 'Workspace',
  camera: 'Camera',
  terrain: 'Terrain',
  players: 'Players',
  player: 'Player',
  playergui: 'PlayerGui',
  playerscripts: 'PlayerScripts',
  startergear: 'StarterGear',
  backpack: 'Backpack',
  lighting: 'Lighting',
  sky: 'Sky',
  atmosphere: 'Atmosphere',
  clouds: 'Clouds',
  script: 'Script',
  localscript: 'LocalScript',
  modulescript: 'ModuleScript',
  sound: 'Sound',
  soundservice: 'SoundService',
  gui: 'StarterGui',
  startergui: 'StarterGui',
  starterpack: 'StarterPack',
  starterplayer: 'StarterPlayer',
  starterplayerscripts: 'StarterPlayerScripts',
  startercharacterscripts: 'StarterCharacterScripts',
  replicatedstorage: 'ReplicatedStorage',
  replicatedfirst: 'ReplicatedFirst',
  serverscriptservice: 'ServerScriptService',
  serverstorage: 'ServerStorage',
  teams: 'Teams',
  textchatservice: 'TextChatService',
  screengui: 'ScreenGui',
  frame: 'Frame',
  textlabel: 'TextLabel',
  textbutton: 'TextButton',
  imagelabel: 'ImageLabel',
  imagebutton: 'ImageButton',
  spawn: 'SpawnLocation',
  spawnlocation: 'SpawnLocation',
  material: 'MaterialService',
  materialservice: 'MaterialService',
  chat: 'Chat',
  part: 'Part',
  basepart: 'Part',
  wedgepart: 'WedgePart',
  cornerwedgepart: 'CornerWedgePart',
  trusspart: 'TrussPart',
  meshpart: 'MeshPart',
  unionoperation: 'UnionOperation',
  seat: 'Seat',
  vehicleseat: 'VehicleSeat',
  decal: 'Decal',
  texture: 'Texture',
  surfaceappearance: 'SurfaceAppearance',
  humanoid: 'Humanoid',
  tool: 'Tool',
  animation: 'Animation',
  animationcontroller: 'AnimationController',
  pointlight: 'PointLight',
  spotlight: 'SpotLight',
  surfacelight: 'SurfaceLight',
  particleemitter: 'ParticleEmitter',
  fire: 'Fire',
  smoke: 'Smoke',
  sparkles: 'Sparkles',
  beam: 'Beam',
  trail: 'Trail',
  explosion: 'Explosion',
  attachment: 'Attachment',
  constraint: 'Constraint',
  weldconstraint: 'WeldConstraint',
  weld: 'Weld',
  remoteevent: 'RemoteEvent',
  remotefunction: 'RemoteFunction',
  bindableevent: 'BindableEvent',
  bindablefunction: 'BindableFunction',
  highlight: 'Highlight',
  configuration: 'Configuration',
  value: 'ValueBase',
  folder: 'Folder',
  model: 'Model',
};

/* Exact 206 per-class Studio 0.578 Refresh PNGs in /studio-icons/class-icons/{light,dark}/ */
const REFRESH_CLASS_ICONS: readonly string[] = [
  'Accessory', 'Actor', 'AdGui', 'AdPortal', 'AirController', 'AlignOrientation', 'AlignPosition',
  'AngularVelocity', 'Animation', 'AnimationConstraint', 'AnimationController', 'Animator', 'ArcHandles',
  'Atmosphere', 'Attachment', 'Backpack', 'BallSocketConstraint', 'Beam', 'BillboardGui', 'BindableEvent',
  'BindableFunction', 'BlockMesh', 'BloomEffect', 'BlurEffect', 'BodyAngularVelocity', 'BodyColors',
  'BodyForce', 'BodyGyro', 'BodyPosition', 'BodyThrust', 'BodyVelocity', 'Bone', 'BoolValue',
  'BoxHandleAdornment', 'BrickColorValue', 'BubbleChatConfiguration', 'CFrameValue', 'Camera',
  'CanvasGroup', 'CharacterMesh', 'Chat', 'ChatInputBarConfiguration', 'ChatWindowConfiguration',
  'ChorusSoundEffect', 'ClickDetector', 'Client', 'ClimbController', 'Clouds', 'ColorCorrectionEffect',
  'CompressorSoundEffect', 'ConeHandleAdornment', 'Configuration', 'CoreGui', 'CornerWedgePart',
  'CylinderHandleAdornment', 'CylindricalConstraint', 'Decal', 'DepthOfFieldEffect', 'Dialog',
  'DialogChoice', 'DistortionSoundEffect', 'EchoSoundEffect', 'EqualizerSoundEffect', 'Explosion',
  'FaceControls', 'Fire', 'FlangeSoundEffect', 'Folder', 'ForceField', 'Frame', 'GameSettings',
  'GroundController', 'Handles', 'Highlight', 'HingeConstraint', 'Humanoid', 'HumanoidDescription',
  'ImageButton', 'ImageHandleAdornment', 'ImageLabel', 'Lighting', 'LineForce', 'LineHandleAdornment',
  'LinearVelocity', 'LocalScript', 'LocalizationService', 'LocalizationTable', 'MaterialService',
  'MaterialVariant', 'MeshPart', 'Model', 'ModuleScript', 'Motor6D', 'NegateOperation', 'NetworkClient',
  'NoCollisionConstraint', 'Package', 'PackageLink', 'Pants', 'Part', 'ParticleEmitter', 'PathfindingLink',
  'PathfindingModifier', 'PitchShiftSoundEffect', 'Plane', 'PlaneConstraint', 'Player', 'Players',
  'PluginGuiService', 'PointLight', 'PrismaticConstraint', 'ProximityPrompt', 'RemoteEvent',
  'RemoteFunction', 'RenderingTest', 'ReplicatedFirst', 'ReplicatedStorage', 'ReverbSoundEffect',
  'RigidConstraint', 'RobloxPluginGuiService', 'RocketPropulsion', 'RodConstraint', 'RopeConstraint',
  'ScreenGui', 'Script', 'ScrollingFrame', 'Seat', 'SelectionBox', 'SelectionSphere', 'Server',
  'ServerScriptService', 'ServerStorage', 'Service', 'Shirt', 'ShirtGraphic', 'Sky', 'Smoke',
  'Snap', 'Sound', 'SoundGroup', 'SoundService', 'Sparkles', 'SpawnLocation', 'SpecialMesh',
  'SphereHandleAdornment', 'SpotLight', 'SpringConstraint', 'StandalonePluginScripts', 'StarterCharacterScripts',
  'StarterGui', 'StarterPack', 'StarterPlayer', 'StarterPlayerScripts', 'SunRaysEffect', 'SurfaceAppearance',
  'SurfaceGui', 'SurfaceLight', 'SurfaceSelection', 'SwimController', 'TaskScheduler', 'Team',
  'Teams', 'Terrain', 'TerrainDetail', 'TestService', 'TextBox', 'TextButton', 'TextChannel',
  'TextChatCommand', 'TextChatService', 'TextLabel', 'Texture', 'Tool', 'Torque', 'TorsionSpringConstraint',
  'Trail', 'TremoloSoundEffect', 'TrussPart', 'UI', 'UIAspectRatioConstraint', 'UICorner', 'UIGradient',
  'UIGridLayout', 'UIListLayout', 'UIPadding', 'UIPageLayout', 'UIScale', 'UISizeConstraint',
  'UIStroke', 'UITableLayout', 'UITextSizeConstraint', 'UnionOperation', 'UniversalConstraint',
  'Value', 'VectorForce', 'VehicleSeat', 'VideoFrame', 'ViewportFrame', 'VoiceChatService', 'WedgePart',
  'Weld', 'WeldConstraint', 'Workspace', 'WorldModel', 'WrapLayer', 'WrapTarget',
];

const REFRESH_CLASS_ICONS_SET = new Set<string>(REFRESH_CLASS_ICONS);
const REFRESH_CLASS_ICONS_LOWER = new Map<string, string>(
  REFRESH_CLASS_ICONS.map((n) => [n.toLowerCase(), n]),
);

function resolveRefreshClassIcon(className: string, fallbackIcon = ''): string | null {
  if (className && REFRESH_CLASS_ICONS_SET.has(className)) return className;
  const classLower = (className || '').trim().toLowerCase();
  if (classLower) {
    const hit = REFRESH_CLASS_ICONS_LOWER.get(classLower);
    if (hit) return hit;
  }
  const key = (fallbackIcon || '').trim().toLowerCase();
  if (key) {
    const mapped = CLASS_ICON_ALIAS[key];
    if (mapped && REFRESH_CLASS_ICONS_SET.has(mapped)) return mapped;
    const hit = REFRESH_CLASS_ICONS_LOWER.get(key);
    if (hit) return hit;
  }
  return null;
}

function classSpriteIndex(className: string, fallbackIcon = ''): number {
  const idx = ICON_MAP.classImages.indices;
  if (className && Object.prototype.hasOwnProperty.call(idx, className)) {
    return idx[className];
  }
  const classLower = (className || '').trim().toLowerCase();
  if (classLower && Object.prototype.hasOwnProperty.call(CLASS_IMAGE_INDICES_LOWER, classLower)) {
    return CLASS_IMAGE_INDICES_LOWER[classLower];
  }
  const key = (fallbackIcon || '').toLowerCase();
  const mapped = CLASS_ICON_ALIAS[key];
  if (mapped && Object.prototype.hasOwnProperty.call(idx, mapped)) {
    return idx[mapped];
  }
  return idx.Folder ?? 77;
}

function currentThemeKey(): NextGenTheme {
  if (typeof document !== 'undefined' && document.documentElement.dataset.studioTheme === 'light') {
    return 'light';
  }
  return 'dark';
}

function classSpriteHtml(className: string, fallbackIcon = '', extraCls = 'st-exp-icon'): string {
  const theme = currentThemeKey();
  const ngIcon = getNextGenClassIcon(className, theme) || (fallbackIcon ? getNextGenClassIcon(fallbackIcon, theme) : null);
  if (ngIcon) {
    return `<img class="${extraCls} st-class-ng-icon" src="${escapeHtml(ngIcon)}" width="16" height="16" alt="" draggable="false" />`;
  }
  const pngName = resolveRefreshClassIcon(className, fallbackIcon);
  if (pngName) {
    const safe = escapeHtml(pngName);
    return `<span class="${extraCls} st-class-png" style="--st-ci-light:url('/studio-icons/class-icons/light/${safe}.png');--st-ci-dark:url('/studio-icons/class-icons/dark/${safe}.png')" aria-hidden="true"></span>`;
  }
  const tile = ICON_MAP.classImages.tileSize || 16;
  const i = classSpriteIndex(className, fallbackIcon);
  return `<span class="${extraCls}" style="background-position:-${i * tile}px 0" aria-hidden="true"></span>`;
}

const ACTION_LABEL_ALIASES: Record<string, string> = {
  paste: 'pasteAction',
  copy: 'copyAction',
  cut: 'cutAction',
  duplicate: 'duplicateSelectionAction',
  select: 'advArrowToolAction',
  move: 'advTranslateAction',
  scale: 'resizeAction',
  rotate: 'advRotateAction',
  transform: 'Transform',
  part: 'placePartAction',
  block: 'PartLargeAction',
  sphere: 'SphereLargeAction',
  wedge: 'WedgeLargeAction',
  cylinder: 'CylinderLargeAction',
  cornerwedge: 'CornerWedgeLargeAction',
  color: 'actionColorSelector',
  material: 'materialManagerAction',
  group: 'groupSelectionAction',
  ungroup: 'ungroupSelectionAction',
  lock: 'lockAction',
  unlock: 'unlockAllAction',
  anchor: 'anchorAction',
  play: 'simulationPlayAction',
  run: 'simulationRunAction',
  pause: 'simulationPauseActionV2',
  stop: 'simulationResetAction',
  'game settings': 'luaGameSettingsAction',
  'team test': 'startTeamTestAction',
  toolbox: 'luaToolboxAction',
  terrain: 'toggleTerrainToolsDockAction',
  'insert object': 'toggleBasicObjectsDockAction',
  explorer: 'toggleObjectExplorerDockAction',
  properties: 'togglePropertiesDockAction',
  output: 'toggleOutputWindowDockAction',
  'command bar': 'viewCommandBarAction',
  'asset manager': 'toggleAssetManagerDockAction',
  'object browser': 'objectBrowserAction',
  'script analysis': 'toggleScriptAnalysisDockAction',
  'find all': 'toggleFindReplaceWidgetAction',
  'manage plugins': 'managePluginsAction',
  'plugins folder': 'openPluginsFolderAction',
  'build rig': 'rigBuilderAction',
  'rig builder': 'rigBuilderAction',
  'animation editor': 'animationEditorAction',
  device: 'deviceEmulatorToggleAction',
  mute: 'audioToggleAction',
  union: 'unionSelectionAction',
  negate: 'negateSelectionAction',
  separate: 'separateSelectionAction',
  intersect: 'intersectSelectionAction',
  spawn: 'startLocationAction',
  ui: 'toggleUIMenuAction',
  effects: 'actionParticleEffects',
  attachment: 'createAttachmentAction',
  constraint: 'createConstraintAction',
  'view selector': 'viewSelectorAction',
  'full screen': 'actionFullScreen',
  screenshot: 'screenShotAction',
  'wireframe': 'toggleWireframeRenderingAction',
  'grid': 'toggle3DGridAction',
  layouts: 'layoutMenu',
  collisions: 'toggleCollisionCheckAction',
  'join surfaces': 'toggleJointCreationAction',
  'dragger mode': 'draggerMode',
  dragger: 'draggerMode',
};

/* Override broken/placeholder qrc icons with verified PNGs from public/studio-icons/ */
const RIBBON_ICON_OVERRIDES: Record<string, { icon16?: string; icon32?: string }> = {
  layoutMenu: {
    icon16: '/studio-icons/ribbon_layout_manager_32.png',
    icon32: '/studio-icons/ribbon_layout_manager_32.png',
  },
  toggleCodeSnippetsDockAction: {
    icon16: '/studio-icons/ribbon_codesnippets_32.png',
    icon32: '/studio-icons/ribbon_codesnippets_32.png',
  },
  toggleScriptRecoveryDockAction: {
    icon16: '/studio-icons/ribbon_scriptrecovery_16.png',
    icon32: '/studio-icons/ribbon_scriptrecovery_16.png',
  },
  meshImporterAction: {
    icon16: '/studio-icons/ribbon_3dimport_32.png',
    icon32: '/studio-icons/ribbon_3dimport_32.png',
  },
  playGameActionGroup: {
    icon16: '/studio-icons/ribbon_play_16.png',
    icon32: '/studio-icons/ribbon_play_32.png',
  },
  draggerMode: {
    icon16: '/studio-icons/ribbon_draggermode_16.png',
    icon32: '/studio-icons/ribbon_draggermode_32.png',
  },
  toggleCollisionCheckAction: {
    icon16: '/studio-icons/ribbon_collisions_16.png',
    icon32: '/studio-icons/ribbon_collisions_32.png',
  },
  toggleJointCreationAction: {
    icon16: '/studio-icons/ribbon_joinsurfaces_16.png',
    icon32: '/studio-icons/ribbon_joinsurfaces_32.png',
  },
  toggleRotateGridAction: {
    icon16: '/studio-icons/ribbon_snap_rotate_16.png',
    icon32: '/studio-icons/ribbon_snap_rotate_16.png',
  },
  toggleDragGridAction: {
    icon16: '/studio-icons/ribbon_snap_move_16.png?v=5',
    icon32: '/studio-icons/ribbon_snap_move_16.png?v=5',
  },
  togglePivotSnapAction: {
    icon16: '/studio-icons/ribbon_pivot_snap_16.png?v=5',
    icon32: '/studio-icons/ribbon_pivot_snap_16.png?v=5',
  },
  remoteDebugDockWidgetAction: {
    icon16: '/studio-icons/ribbon_remote_debugger_16.png?v=5',
    icon32: '/studio-icons/ribbon_remote_debugger_16.png?v=5',
  },
  gridSizeToTwoAction: {
    icon16: '/studio-icons/ribbon_grid_2_16.png?v=5',
    icon32: '/studio-icons/ribbon_grid_2_16.png?v=5',
  },
  gridSizeToFourAction: {
    icon16: '/studio-icons/ribbon_grid_4_16.png?v=5',
    icon32: '/studio-icons/ribbon_grid_4_16.png?v=5',
  },
  gridSizeToSixteenAction: {
    icon16: '/studio-icons/ribbon_grid_16_16.png?v=5',
    icon32: '/studio-icons/ribbon_grid_16_16.png?v=5',
  },
  testStatsAction: {
    icon16: '/studio-icons/ribbon_stats_16.png?v=5',
    icon32: '/studio-icons/ribbon_stats_16.png?v=5',
  },
  testRenderStatsAction: {
    icon16: '/studio-icons/ribbon_stats_render_16.png?v=5',
    icon32: '/studio-icons/ribbon_stats_render_16.png?v=5',
  },
  testPhysicsStatsAction: {
    icon16: '/studio-icons/ribbon_stats_physics_16.png?v=5',
    icon32: '/studio-icons/ribbon_stats_physics_16.png?v=5',
  },
  testNetworkStatsAction: {
    icon16: '/studio-icons/ribbon_stats_network_16.png?v=5',
    icon32: '/studio-icons/ribbon_stats_network_16.png?v=5',
  },
  testSummaryStatsAction: {
    icon16: '/studio-icons/ribbon_stats_summary_16.png?v=5',
    icon32: '/studio-icons/ribbon_stats_summary_16.png?v=5',
  },
  serverMode: {
    icon16: '/studio-icons/ribbon_server_16.png?v=5',
    icon32: '/studio-icons/ribbon_server_16.png?v=5',
  },
  playersMode: {
    icon16: '/studio-icons/ribbon_player_16.png?v=5',
    icon32: '/studio-icons/ribbon_player_32.png?v=5',
  },
  playerEmulatorToggleAction: {
    icon16: '/studio-icons/ribbon_player_16.png?v=5',
    icon32: '/studio-icons/ribbon_player_32.png?v=5',
  },
  r15migratorAction: {
    icon16: '/studio-icons/ribbon_character_32.png?v=5',
    icon32: '/studio-icons/ribbon_character_32.png?v=5',
  },
  robloxClassicAction: {
    icon16: '/studio-icons/ribbon_avatarsettings_32.png?v=5',
    icon32: '/studio-icons/ribbon_avatarsettings_32.png?v=5',
  },
};

function ribbonIconUrl(btn: StudioRibbonBtn, wantSize: 16 | 32): string | undefined {
  const ngSize = wantSize === 32 ? 'medium' : 'standard';
  const theme = currentThemeKey();
  const candidates = [btn.action, btn.id];
  for (const key of candidates) {
    if (!key) continue;
    const ng = getNextGenRibbonIcon(key, theme, ngSize);
    if (ng) return ng;
    const ov = RIBBON_ICON_OVERRIDES[key];
    if (ov) {
      return wantSize === 32 ? ov.icon32 || ov.icon16 : ov.icon16 || ov.icon32;
    }
    const entry = ICON_MAP.ribbon[key] || ICON_MAP.qab[key];
    if (entry) {
      return wantSize === 32 ? entry.icon32 || entry.icon16 : entry.icon16 || entry.icon32;
    }
  }
  const lbl = (btn.label || '').toLowerCase();
  for (const [kw, act] of Object.entries(ACTION_LABEL_ALIASES)) {
    if (lbl.includes(kw)) {
      const ng = getNextGenRibbonIcon(act, theme, ngSize);
      if (ng) return ng;
      const ov = RIBBON_ICON_OVERRIDES[act];
      if (ov) {
        return wantSize === 32 ? ov.icon32 || ov.icon16 : ov.icon16 || ov.icon32;
      }
      const entry = ICON_MAP.ribbon[act] || ICON_MAP.qab[act];
      if (entry) {
        return wantSize === 32 ? entry.icon32 || entry.icon16 : entry.icon16 || entry.icon32;
      }
    }
  }
  return wantSize === 32
    ? ICON_MAP.ribbon.placePartAction?.icon32
    : ICON_MAP.ribbon.placePartAction?.icon16;
}

function escapeHtml(s: string): string {
  return String(s)
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;');
}

const TEMPLATE_PLACE_IDS: Record<string, number> = {
  baseplate: 95206881,
  'classic baseplate': 6560363541,
  'flat terrain': 95206192,
  platformer: 18636963376,
  'laser tag': 17823019220,
  '[studio beta] boneheads': 84442400172515,
  boneheads: 84442400172515,
  'ugc homestore': 110446511895848,
  'fps system': 17823017290,
  racing: 16078915506,
  'classic obby': 203812057,
  village: 520390648,
  castle: 203810088,
  suburban: 366130569,
  'pirate island': 264719325,
  'starting place': 379736082,
  'modern city': 13165709401,
};

const placeThumbCache = new Map<number, string>();
const placeThumbInflight = new Set<number>();
const placeThumbFailed = new Set<number>();

function templatePlaceId(t: StudioTemplate): number {
  const key = (t.name || '').trim().toLowerCase();
  const stripped = key.replace(/^\[studio beta\]\s*/i, '');
  return TEMPLATE_PLACE_IDS[key] || TEMPLATE_PLACE_IDS[stripped] || 0;
}

function startPagePlaceholderIcon(theme?: string): string {
  const isDark =
    theme === 'dark' ||
    (theme === undefined &&
      document.documentElement.dataset.studioTheme === 'dark');
  return isDark
    ? '/studio-icons/startpage_placeholder_dark.png'
    : '/studio-icons/startpage_placeholder_light.png';
}

function placeThumbHtml(placeId: number, fallbackIcon: string): string {
  const cached = placeId > 0 ? placeThumbCache.get(placeId) : undefined;
  if (cached) {
    return `<div class="st-card-thumb" data-place-thumb="${placeId}"><img class="st-card-thumb-real" src="${escapeHtml(cached)}" alt="" decoding="async" loading="lazy" /></div>`;
  }
  return `<div class="st-card-thumb" data-place-thumb="${placeId}">${imgIcon(fallbackIcon, 64)}</div>`;
}

function templateThumbHtml(t: StudioTemplate, theme?: string): string {
  return placeThumbHtml(templatePlaceId(t), startPagePlaceholderIcon(theme));
}

/* ---- 3D Math & Viewport Renderer ---- */
interface Vec3 { x: number; y: number; z: number; }
interface ScreenPt { x: number; y: number; depth: number; }

function dot3(a: Vec3, b: Vec3): number {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}

function cross3(a: Vec3, b: Vec3): Vec3 {
  return {
    x: a.y * b.z - a.z * b.y,
    y: a.z * b.x - a.x * b.z,
    z: a.x * b.y - a.y * b.x,
  };
}

function norm3(v: Vec3): Vec3 {
  const len = Math.hypot(v.x, v.y, v.z) || 1;
  return { x: v.x / len, y: v.y / len, z: v.z / len };
}

function makeCameraBasis(cam: StudioUiState['camera']) {
  const cp = Math.cos(cam.pitch);
  const sp = Math.sin(cam.pitch);
  const cy = Math.cos(cam.yaw);
  const sy = Math.sin(cam.yaw);
  // Camera sits along (cp*sy, sp, cp*cy) from target, looking back at target.
  const back: Vec3 = norm3({ x: cp * sy, y: sp, z: cp * cy });
  const worldUp: Vec3 = { x: 0, y: 1, z: 0 };
  const right: Vec3 = norm3(cross3(worldUp, back));
  const up: Vec3 = cross3(back, right);
  const forward: Vec3 = { x: -back.x, y: -back.y, z: -back.z };
  return { pos: { x: cam.x, y: cam.y, z: cam.z }, right, up, forward };
}

function shadeRgb(r: number, g: number, b: number, f: number): string {
  const c = (v: number) => Math.max(0, Math.min(255, Math.round(v * f)));
  return `rgb(${c(r)},${c(g)},${c(b)})`;
}

export function bootStudioWasmUi(): void {
  const loaderEl = document.getElementById('studio-loader');
  const loaderStatus = document.getElementById('stl-status-text');
  const appEl = document.getElementById('studio-app');
  if (!appEl) return;

  // Apply default dark theme immediately before shell mount to prevent white flash
  let initialTheme: NextGenTheme = 'dark';
  try {
    if (window.localStorage.getItem('rbx-theme') === 'light') {
      initialTheme = 'light';
    }
  } catch {
    // ignore storage restrictions
  }
  document.documentElement.dataset.studioTheme = initialTheme;
  document.documentElement.style.colorScheme = initialTheme;

  // Next Gen 0.751 shell state (persisted preferences)
  let activeNextGenTab: NextGenTabName = 'Home';
  let ribbonDensity: 'default' | 'compact' = 'default';
  let ribbonShowLabels = true;
  let ribbonCollapsedPref = false;
  let activePropsTab: 'all' | 'appearance' | 'data' | 'transform' = 'all';
  let startViewMode: 'grid' | 'list' = 'grid';
  let activeSysMenu: string | null = null;
  let footerQueueOpen = false;
  let footerQueueAnchor: 'footer' | 'notif' | 'start-notif' = 'footer';
  let footerStatusText = 'Ready';
  const footerTaskLog: Array<{ ts: string; msg: string }> = [];
  let customVisibleNgTabs: Set<NextGenTabName> = new Set(NEXTGEN_TAB_ORDER);
  try {
    const d = window.localStorage.getItem('rbx-ng-ribbon-density');
    if (d === 'compact' || d === 'default') ribbonDensity = d;
    const lbl = window.localStorage.getItem('rbx-ng-ribbon-labels');
    if (lbl === '0') ribbonShowLabels = false;
    const col = window.localStorage.getItem('rbx-ng-ribbon-collapsed');
    if (col === '1') ribbonCollapsedPref = true;
    const vm = window.localStorage.getItem('rbx-start-view');
    if (vm === 'list' || vm === 'grid') startViewMode = vm;
  } catch {
    // ignore storage restrictions
  }

  let exp: WasmExports | null = null;
  let mem: WebAssembly.Memory | null = null;
  let scratchPtr = 0;
  let wasmByteLength = 0;
  let bootMs = 0;
  let state: StudioUiState | null = null;
  let lastRenderKey = '';
  let lastTs = performance.now();
  let nativeInput: StudioNativeInputHandle | null = null;
  let cmdHistory: string[] = [];
  let cmdHistIdx = -1;
  let expandedNodes = new Set<number>([1]);
  let lastAutoExpandedSelId = 0;
  let explorerFilter = '';
  let lastExpClickId = 0;
  let lastExpClickTs = 0;
  let leftDockWidth = 308;
  let rightDockWidth = 256;
  let explorerPct = 50;

  // Toolbox and Terrain Editor left dock state (Toolbox open by default on Place Editor)
  let toolboxOpen = true;
  let terrainEditorOpen = false;
  let toolboxCtrl: StudioToolboxController | null = null;
  let modalAnchorRect: { modalName: string; rect: StudioAnchorRect } | null = null;

  function setModalAnchor(modalName: string, el: Element | null | undefined): void {
    if (!el || typeof el.getBoundingClientRect !== 'function') {
      modalAnchorRect = null;
      return;
    }
    const r = el.getBoundingClientRect();
    modalAnchorRect = {
      modalName,
      rect: {
        left: r.left,
        top: r.top,
        right: r.right,
        bottom: r.bottom,
        width: r.width,
        height: r.height,
      },
    };
  }

  function clearModalAnchor(onlyModal?: string): void {
    if (!onlyModal || modalAnchorRect?.modalName === onlyModal) {
      modalAnchorRect = null;
    }
  }

  // MODEL/AVATAR Snap to Grid inline controls state (Studio 0.578 defaults: ON, 1 stud / 45 deg)
  let snapRotateEnabled = true;
  let snapRotateStep = 45;
  let snapMoveEnabled = true;
  let snapMoveStep = 1;
  let localSpaceMode = false;
  function findCachedHeadshot(acctHint?: string | number): string {
    try {
      const acctKey = acctHint ? `rbx-avatar-headshot:${String(acctHint)}:` : '';
      const stores = [window.localStorage, window.sessionStorage];
      for (const st of stores) {
        if (acctKey) {
          for (let i = 0; i < st.length; i++) {
            const k = st.key(i);
            if (k && k.startsWith(acctKey)) {
              const val = st.getItem(k);
              if (val && val.startsWith('data:image/png;base64,')) return val;
            }
          }
        }
      }
      for (const st of stores) {
        for (let i = 0; i < st.length; i++) {
          const k = st.key(i);
          if (k && k.startsWith('rbx-avatar-headshot:')) {
            const val = st.getItem(k);
            if (val && val.startsWith('data:image/png;base64,')) return val;
          }
        }
      }
    } catch {
      // storage unavailable
    }
    return '';
  }

  function rewriteAvatarUrl(raw: string): string {
    let s = raw.trim();
    if (!s) return '';
    if (s.startsWith('//')) s = `https:${s}`;
    if (s.startsWith('data:') || (s.startsWith('/') && !s.startsWith('//'))) return s;
    try {
      const u = new URL(s);
      const host = u.hostname.toLowerCase();
      if (host === 'tr.rbxcdn.com' || /^t\d+\.rbxcdn\.com$/.test(host)) {
        return `/stomp/up/tr${u.pathname}${u.search}${u.hash}`;
      }
      if (host === 'thumbnails.rbxcdn.com') {
        return `/stomp/up/thumb${u.pathname}${u.search}${u.hash}`;
      }
    } catch {
      // keep raw
    }
    return s;
  }

  function resolveAvatarUrl(rawThumb: string | undefined | null, acctHint?: string | number): string {
    const t = String(rawThumb || '').trim();
    if (t && !t.includes('avatar-default.png')) return rewriteAvatarUrl(t);
    const cached = findCachedHeadshot(acctHint);
    if (cached) return cached;
    return '/studio-icons/shared_default_user.png';
  }

  function bindAvatarFallback(img: HTMLImageElement | null): void {
    if (!img || img.dataset.avFallbackBound === '1') return;
    img.dataset.avFallbackBound = '1';
    img.addEventListener('error', () => {
      const cur = img.getAttribute('src') || '';
      if (cur.includes('shared_default_user.png')) return;
      const cached = findCachedHeadshot(authenticatedUserId || authenticatedUserName);
      if (cached && cur !== cached) {
        img.src = cached;
      } else {
        img.src = '/studio-icons/shared_default_user.png';
      }
    });
  }

  const ssrSess = (window as unknown as { __RBX_SSR_SESSION__?: Record<string, unknown> }).__RBX_SSR_SESSION__;
  let authenticatedUserName =
    ssrSess && (ssrSess.username || ssrSess.displayName)
      ? String(ssrSess.username || ssrSess.displayName).trim()
      : '';
  let authenticatedUserId = ssrSess ? Number(ssrSess.accountId || ssrSess.userId || 0) || 0 : 0;
  let authenticatedAvatarUrl = resolveAvatarUrl(
    ssrSess?.thumbnail as string | undefined,
    ssrSess ? (ssrSess.accountId || ssrSess.userId || ssrSess.username) as string | number : undefined,
  );

  // Local modal fallback for Studio modals/popovers not yet in WASM's k_valid_modals
  let localActiveModal = '';

  // Ribbon action state & toggles (default false to match Vinegar 0.578 and studio-modals.ts)
  let collisionsEnabled = false;
  let joinSurfacesEnabled = false;
  let nextLocalInstanceId = 50000;
  const localInstances: StudioExplorerNode[] = [];
  let draggerModePhysical = false;
  let activeLocalFileName: string | null = null;
  let ribbonMinimized = false;
  let lockModeActive = false;
  const lockedPartIds = new Set<number>();
  const autoLockedBaseplateIds = new Set<number>();
  const lastWasmLockedById = new Map<number, boolean>();
  const undoSourceStack: Array<'wasm' | 'prop'> = [];
  const redoSourceStack: Array<'wasm' | 'prop'> = [];
  let pivotEditActive = false;
  let pivotSnapActive = false;
  let audioMuted = false;
  let showGridActive = false;
  let gridMaterialActive = false;
  let gridSizeStuds = 4;
  let wireframeActive = false;
  let boundingBoxesActive = false;
  let showWeldsActive = false;
  let constraintDetailsActive = false;
  let constraintDrawOnTop = false;
  let constraintGizmoScale = 1;
  let selectionStyle: SelectionRenderMode = DEFAULT_SELECTION_RENDER_MODE;
  let serverModeLocal = true;
  let testPlayersCount = 1;
  let deviceEmulatorPreset: 'off' | 'iphone14' | 'ipad' | 'hd1080' = 'off';
  let playerEmulatorActive = false;
  let uiVisibilityActive = true;
  let viewSelectorActive = true;
  let globalWindVec: [number, number, number] = [0, 0, 0];
  let playState: 'stopped' | 'running' | 'paused' = 'stopped';
  let playContextMode: 'Client' | 'Server' = 'Client';
  type UtilityDockKind =
    | 'asset_manager'
    | 'object_browser'
    | 'script_analysis'
    | 'find_replace'
    | 'diagnostics'
    | 'task_scheduler'
    | 'script_performance'
    | 'tag_editor'
    | 'code_snippets'
    | 'global_wind'
    | 'terrain_editor'
    | 'material_manager'
    | 'team_create'
    | 'video_recorder'
    | 'mesh_importer'
    | 'r15_migrator'
    | 'layered_clothing_editor'
    | 'animation_editor'
    | 'style_editor'
    | 'avatar_setup'
    | 'script_recovery'
    | 'drafts'
    | 'team_chat'
    | 'internal_debugger'
    | 'player_emulator';
  let activeUtilityDock: UtilityDockKind | null = null;
  const instanceTagsMap = new Map<number, Set<string>>();
  let localPlaceDirty = false;
  let propFilterText = '';
  const collapsedPropCats = new Set<string>();
  const propOverlayStore = new Map<number, Record<string, unknown>>();
  interface PropUndoEntry {
    id: number;
    key: string;
    prev: unknown;
    next: unknown;
  }
  const propUndoStack: PropUndoEntry[] = [];
  const propRedoStack: PropUndoEntry[] = [];
  let lastFrameMs = 16.6;
  let smoothedFps = 60;

  interface CsgPartSnapshot {
    id: number;
    name: string;
    className: string;
    x: number;
    y: number;
    z: number;
    sx: number;
    sy: number;
    sz: number;
    r: number;
    g: number;
    b: number;
    transparency: number;
    anchored: boolean;
    canCollide: boolean;
  }
  interface CsgHistoryEntry {
    kind: 'negate' | 'union' | 'intersect';
    originals: CsgPartSnapshot[];
  }
  const csgHistory = new Map<number, CsgHistoryEntry>();
  const csgOpIdsByPart = new Map<number, number>();
  const constraintTool = new ConstraintToolController();
  let wmRef: StudioWindowManager | null = null;
  let updateConstraintHintFn: (() => void) | null = null;
  let scheduleLspDiagnosticsFn: ((immediate?: boolean) => void) | null = null;
  let dismissLspPopupsFn: (() => void) | null = null;
  const vizModes = new VisualizationModeManager();
  let placeLoadSeq = 0;
  const DEFAULT_SKYBOX_FACES = {
    rt: '/studio-textures/sky512_rt.jpg?v=2',
    lf: '/studio-textures/sky512_lf.jpg?v=2',
    up: '/studio-textures/sky512_up.jpg?v=2',
    dn: '/studio-textures/sky512_dn.jpg?v=2',
    bk: '/studio-textures/sky512_bk.jpg?v=2',
    ft: '/studio-textures/sky512_ft.jpg?v=2',
  };
  let currentSkyboxFaces: Record<string, string> | null = null;
  const skyboxFacesById = new Map<number, Record<string, string>>();

  // Authentic Roblox Studio 0.578 Output dock state
  type OutputLevel = 'print' | 'info' | 'warning' | 'error';
  type OutputContext = 'Edit' | 'Client' | 'Server';
  interface OutputEntry {
    ts: string;
    level: OutputLevel;
    context: OutputContext;
    text: string;
  }
  let outputEntries: OutputEntry[] = [];
  let outputFilterText = '';
  const outputEnabledLevels = new Set<OutputLevel>(['print', 'info', 'warning', 'error']);
  const outputEnabledContexts = new Set<OutputContext>(['Edit', 'Client', 'Server']);
  let outputShowTimestamp = true;
  let outputShowContext = false;
  let outputClearOnPlay = false;
  let outputWordWrap = false;
  let lastPropClipboardValue = '';
  let lastSeenWasmOutput: string[] = [];

  function classifyOutputLevel(text: string): OutputLevel {
    const low = text.toLowerCase();
    if (
      /\b(error|failed|failure|invalid|exception|cannot|returned http [45]\d\d|returned empty)\b/.test(low) ||
      low.startsWith('lua error')
    ) {
      return 'error';
    }
    if (/\b(warn|warning|truncated|deprecated|timeout)\b/.test(low)) {
      return 'warning';
    }
    if (/\b(loaded|synced|inserted|spawned|deleted|rotated|copied|initialized|connected|ready)\b/.test(low)) {
      return 'info';
    }
    return 'print';
  }

  function currentOutputContext(): OutputContext {
    return playMode ? (playContextMode === 'Server' ? 'Server' : 'Client') : 'Edit';
  }

  function emitOutputDivider(ctx: OutputContext): void {
    const last = outputEntries[outputEntries.length - 1];
    if (last && /^\s*-\s+(Edit|Client|Server)\s*$/.test(last.text) && last.text.trim().endsWith(ctx)) {
      return;
    }
    outputEntries.push({
      ts: formatOutputTimestamp(),
      level: 'info',
      context: ctx,
      text: `  -  ${ctx}`,
    });
    if (outputEntries.length > 1000) {
      outputEntries = outputEntries.slice(outputEntries.length - 1000);
    }
    renderOutputDock();
  }

  function syncWasmOutputLines(lines: string[]): void {
    if (lines.length === 0) {
      lastSeenWasmOutput = [];
      return;
    }
    const prev = lastSeenWasmOutput;
    if (prev.length === lines.length && prev.every((v, i) => lines[i] === v)) {
      return;
    }
    let startIdx = 0;
    if (prev.length > 0) {
      const maxOverlap = Math.min(prev.length, lines.length);
      let overlap = 0;
      for (let k = maxOverlap; k >= 1; k--) {
        let match = true;
        for (let i = 0; i < k; i++) {
          if (prev[prev.length - k + i] !== lines[i]) {
            match = false;
            break;
          }
        }
        if (match) {
          overlap = k;
          break;
        }
      }
      startIdx = overlap;
    }
    for (let i = startIdx; i < lines.length; i++) {
      const cleaned = normalizeOutputMessage(String(lines[i] ?? ''));
      if (!cleaned) continue;
      if (/^\s*-\s+(Edit|Client|Server)\s*$/.test(cleaned)) {
        const last = outputEntries[outputEntries.length - 1];
        if (last && last.text.trim() === cleaned.trim()) continue;
      }
      outputEntries.push({
        ts: formatOutputTimestamp(),
        level: classifyOutputLevel(cleaned),
        context: currentOutputContext(),
        text: cleaned,
      });
    }
    if (outputEntries.length > 1000) {
      outputEntries = outputEntries.slice(outputEntries.length - 1000);
    }
    lastSeenWasmOutput = lines.slice();
  }

  function renderOutputDock(): void {
    const q = outputFilterText.trim().toLowerCase();
    const filtered = outputEntries.filter((entry) => {
      if (!outputEnabledLevels.has(entry.level)) return false;
      if (!outputEnabledContexts.has(entry.context)) return false;
      if (q && !entry.text.toLowerCase().includes(q) && !entry.context.toLowerCase().includes(q)) return false;
      return true;
    });
    const wasPinnedBottom = outputList.scrollHeight - outputList.scrollTop - outputList.clientHeight <= 24;
    const prevScrollTop = outputList.scrollTop;
    outputList.classList.toggle('is-wrap', outputWordWrap);
    outputList.innerHTML = filtered
      .map((entry) => {
        const divMatch = entry.text.match(/^\s*-\s+(Edit|Client|Server)\s*$/);
        const isDivider = Boolean(divMatch);
        const displayText = divMatch ? `- ${divMatch[1]}` : entry.text;
        const tsHtml = outputShowTimestamp ? `<span class="st-output-ts">${escapeHtml(entry.ts)} </span>` : '';
        const ctxHtml = outputShowContext ? `<span class="st-output-ctx">${escapeHtml(entry.context)}</span> ` : '';
        return `<div class="st-output-line is-${entry.level}${isDivider ? ' is-divider' : ''}" data-out-level="${entry.level}">${tsHtml}${ctxHtml}<span class="st-output-msg">${escapeHtml(displayText)}</span></div>`;
      })
      .join('');
    if (wasPinnedBottom) {
      outputList.scrollTop = outputList.scrollHeight;
    } else {
      outputList.scrollTop = prevScrollTop;
    }
  }

  function clearOutputEntries(): void {
    outputEntries = [];
    if (exp) {
      exp.rbx_studio_wasm_ui_event(9, 69, 0);
      wasmStateDirty = true;
    }
    lastSeenWasmOutput = [];
    renderOutputDock();
  }

  // Real WebClient.wasm Play / Engine Viewport iframe state
  let playMode = false;
  let activePlaceId = (() => {
    try {
      const p = new URL(window.location.href).searchParams.get('placeId');
      return p && Number(p) > 0 ? p : '1818';
    } catch {
      return '1818';
    }
  })();
  type StudioPlayMode = 'play' | 'playHere' | 'run';
  interface StudioCameraCFrame {
    x: number;
    y: number;
    z: number;
    yaw: number;
    pitch: number;
  }
  type StudioBridgeMsgType =
    | 'init_mode'
    | 'spawn_part'
    | 'insert_rbxm'
    | 'set_prop'
    | 'drag'
    | 'camera_cframe'
    | 'snapshot'
    | 'log'
    | 'ack';
  interface StudioBridgeEnvelope {
    bus: 'rbx-studio-live';
    seq: number;
    type: StudioBridgeMsgType;
    placeId: string;
    roomId?: string;
    mode?: StudioPlayMode;
    cameraCFrame?: StudioCameraCFrame;
    parts?: Array<Record<string, unknown>>;
    part?: Record<string, unknown>;
    item?: Record<string, unknown>;
    assetId?: number;
    name?: string;
    u?: number;
    v?: number;
    partId?: number;
    patch?: Record<string, unknown>;
    pos?: [number, number, number];
    players?: unknown[];
    dynParts?: unknown[];
    message?: string;
    level?: OutputLevel;
    serverApplied?: boolean;
    ok?: boolean;
    action?: string;
    error?: string;
  }

  let selectedPlayMode: StudioPlayMode = 'play';
  let activePlayMode: StudioPlayMode = 'play';
  let mezLocalServerSelected = false;
  let ribbonSplitMenuEl: HTMLElement | null = null;
  let toolboxDragBypassActive = false;
  let bridgeSeq = 0;
  const seenBridgeSeqs = new Set<string>();
  let playIframe: HTMLIFrameElement | null = null;
  let liveRoomId = '';
  let liveRoomOwnedByMe = false;
  let teamTestRoomId = '';
  let syncedRoomId = '';
  let initModeSentForRoom = '';
  let terrainSyncTimer: number | null = null;
  let livePollSeq = 0;
  let lastServerConsoleSeq = 0;
  let serverConsolePollInFlight = false;
  let lastServerConsolePollAt = 0;
  const avatarAppearanceFailUntil = new Map<string, number>();
  interface LiveUndoEntry {
    kind: 'spawn' | 'update' | 'delete';
    partId: number;
    prev?: Record<string, unknown>;
    next?: Record<string, unknown>;
  }
  const liveUndoStack: LiveUndoEntry[] = [];
  const liveRedoStack: LiveUndoEntry[] = [];
  interface LiveDynPart {
    id: number;
    name: string;
    className: string;
    x: number;
    y: number;
    z: number;
    sx: number;
    sy: number;
    sz: number;
    r: number;
    g: number;
    b: number;
    anchored: boolean;
    canCollide: boolean;
    shape: number;
    yaw?: number;
    material?: string;
    transparency?: number;
  }
  interface LivePlayer {
    label: string;
    sessionId?: number;
    accountId?: number;
    slot?: number;
    x: number;
    y: number;
    z: number;
    yaw?: number;
    walkPhase?: number;
    moving?: boolean;
    forceField?: boolean;
    swordSwing?: boolean;
    health?: number;
    equippedTool: string;
    isProvisional?: boolean;
  }
  interface ResolvedAvatarAsset {
    assetId: number;
    assetTypeId: number;
    name: string;
  }
  interface ResolvedAvatarAppearance {
    key: string;
    rigType: 'R6' | 'R15';
    bodyColors: {
      headColorId: number;
      torsoColorId: number;
      rightArmColorId: number;
      leftArmColorId: number;
      rightLegColorId: number;
      leftLegColorId: number;
    };
    assets: ResolvedAvatarAsset[];
    shirtId: number;
    pantsId: number;
    tshirtId: number;
    faceId: number;
    headMeshId: number;
    torsoMeshId: number;
    leftArmMeshId: number;
    rightArmMeshId: number;
    leftLegMeshId: number;
    rightLegMeshId: number;
    accessories: ResolvedAvatarAsset[];
  }
  interface LivePlayerInterp {
    x: number;
    y: number;
    z: number;
    yaw: number;
    tx: number;
    ty: number;
    tz: number;
    tyaw: number;
    vx: number;
    vy: number;
    vz: number;
    speed: number;
    walkPhase: number;
    moving: boolean;
    airborne: boolean;
    lastUpdateTs: number;
    lastTs: number;
  }
  interface LiveDynPartInterp {
    x: number;
    y: number;
    z: number;
    yaw: number;
    tx: number;
    ty: number;
    tz: number;
    tyaw: number;
    lastTs: number;
  }
  let livePlayers: LivePlayer[] = [];
  let liveDynParts: LiveDynPart[] = [];
  const livePlayerInterpMap = new Map<string, LivePlayerInterp>();
  const liveDynPartInterpMap = new Map<number, LiveDynPartInterp>();
  const swordSwingStartMs = new Map<string, number>();
  let lastBridgeSnapshotAt = 0;
  let serverCameraFramedForSession = false;
  interface ExtraTestClientTab {
    index: number;
    label: string;
    iframe: HTMLIFrameElement;
  }
  const extraTestClients: ExtraTestClientTab[] = [];
  let activeExtraClientIdx: number | null = null;
  const avatarAppearanceCache = new Map<string, ResolvedAvatarAppearance>();
  const avatarAppearanceInflight = new Set<string>();
  const appliedAvatarPartIds = new Set<number>();
  const appliedAvatarDecalIds = new Set<number>();
  interface ResolvedAvatarAssetUrls {
    meshUrl?: string;
    textureUrl?: string;
  }
  const avatarAssetUrlCache = new Map<string, ResolvedAvatarAssetUrls>();
  const avatarAssetUrlInflight = new Set<string>();
  const avatarAssetUrlFailUntil = new Map<string, number>();
  const MAX_ASSET_INSPECT_BYTES = 2 * 1024 * 1024;
  const ASSET_RETRY_COOLDOWN_MS = 15000;
  const ASSET_TEXT_SAMPLE_BYTES = 16384;

  type ClothingUvMap = ReadonlyArray<{
    face: StudioDecalFace;
    uvRect: [number, number, number, number];
  }>;
  const pxRect = (x: number, y: number, w: number, h: number): [number, number, number, number] => {
    const inset = 1.5;
    return [
      (x + inset) / 585,
      (y + inset) / 559,
      Math.max(1, w - inset * 2) / 585,
      Math.max(1, h - inset * 2) / 559,
    ];
  };
  const R6_TORSO_UVS: ClothingUvMap = [
    { face: 'Front', uvRect: pxRect(231, 74, 128, 128) },
    { face: 'Back', uvRect: pxRect(427, 74, 128, 128) },
    { face: 'Right', uvRect: pxRect(165, 74, 64, 128) },
    { face: 'Left', uvRect: pxRect(361, 74, 64, 128) },
    { face: 'Top', uvRect: pxRect(231, 8, 128, 64) },
    { face: 'Bottom', uvRect: pxRect(231, 204, 128, 64) },
  ];
  const R6_RIGHT_LIMB_UVS: ClothingUvMap = [
    { face: 'Front', uvRect: pxRect(217, 355, 64, 128) },
    { face: 'Right', uvRect: pxRect(151, 355, 64, 128) },
    { face: 'Back', uvRect: pxRect(85, 355, 64, 128) },
    { face: 'Left', uvRect: pxRect(19, 355, 64, 128) },
    { face: 'Top', uvRect: pxRect(217, 289, 64, 64) },
    { face: 'Bottom', uvRect: pxRect(217, 485, 64, 64) },
  ];
  const R6_LEFT_LIMB_UVS: ClothingUvMap = [
    { face: 'Front', uvRect: pxRect(308, 355, 64, 128) },
    { face: 'Left', uvRect: pxRect(374, 355, 64, 128) },
    { face: 'Back', uvRect: pxRect(440, 355, 64, 128) },
    { face: 'Right', uvRect: pxRect(506, 355, 64, 128) },
    { face: 'Top', uvRect: pxRect(308, 289, 64, 64) },
    { face: 'Bottom', uvRect: pxRect(308, 485, 64, 64) },
  ];

  function extractAssetIdFromText(text: string): number {
    const m1 = /rbxassetid:\/\/(\d{5,})/i.exec(text);
    if (m1) return Number(m1[1]);
    const m2 = /asset\/\?id=(\d{5,})/i.exec(text);
    if (m2) return Number(m2[1]);
    return 0;
  }

  function extractNamedAssetId(sample: string, names: string[]): number {
    for (const name of names) {
      const re = new RegExp(`name=["']${name}["'][^>]*>[\\s\\S]{0,160}?(?:rbxassetid://|asset/\\?id=)(\\d{5,})`, 'i');
      const m = re.exec(sample);
      if (m) return Number(m[1]);
    }
    return 0;
  }

  function isDirectImageBytes(bytes: Uint8Array, contentType: string): boolean {
    if (contentType.startsWith('image/')) return true;
    if (bytes.length >= 8 && bytes[0] === 0x89 && bytes[1] === 0x50 && bytes[2] === 0x4e && bytes[3] === 0x47) {
      return true;
    }
    if (bytes.length >= 3 && bytes[0] === 0xff && bytes[1] === 0xd8 && bytes[2] === 0xff) {
      return true;
    }
    if (bytes.length >= 4 && bytes[0] === 0x47 && bytes[1] === 0x49 && bytes[2] === 0x46 && bytes[3] === 0x38) {
      return true;
    }
    if (bytes.length >= 12 && bytes[0] === 0x52 && bytes[1] === 0x49 && bytes[2] === 0x46 && bytes[3] === 0x46) {
      return true;
    }
    return false;
  }

  function isDirectMeshBytes(bytes: Uint8Array): boolean {
    if (bytes.length < 12) return false;
    // Roblox .mesh starts with ASCII "version "
    return (
      bytes[0] === 0x76 &&
      bytes[1] === 0x65 &&
      bytes[2] === 0x72 &&
      bytes[3] === 0x73 &&
      bytes[4] === 0x69 &&
      bytes[5] === 0x6f &&
      bytes[6] === 0x6e &&
      bytes[7] === 0x20
    );
  }

  function isBinaryRbxmBytes(bytes: Uint8Array): boolean {
    if (bytes.length < 32) return false;
    return (
      bytes[0] === 0x3c &&
      bytes[1] === 0x72 &&
      bytes[2] === 0x6f &&
      bytes[3] === 0x62 &&
      bytes[4] === 0x6c &&
      bytes[5] === 0x6f &&
      bytes[6] === 0x78 &&
      bytes[7] === 0x21
    );
  }

  function decodeRbxmInterleavedInt64First(payload: Uint8Array, count: number): number {
    if (count <= 0 || payload.length < count * 8) return 0;
    let u = 0n;
    for (let bi = 0; bi < 8; bi++) {
      u = (u << 8n) | BigInt(payload[bi * count]);
    }
    const s = (u >> 1n) ^ -(u & 1n);
    if (s <= 0n || s > BigInt(Number.MAX_SAFE_INTEGER)) return 0;
    return Number(s);
  }

  function decodeRbxmFirstString(payload: Uint8Array): string {
    if (payload.length < 4) return '';
    const len =
      (payload[0] | (payload[1] << 8) | (payload[2] << 16) | (payload[3] << 24)) >>> 0;
    if (len === 0 || 4 + len > payload.length) return '';
    return new TextDecoder('latin1').decode(payload.subarray(4, 4 + len));
  }

  function decodeRbxmFirstContentUri(payload: Uint8Array): string {
    // PROP type 0x22 (Content): interleaved zigzag source types, then uri count + strings.
    const text = new TextDecoder('latin1').decode(payload.subarray(0, Math.min(payload.length, 4096)));
    const id = extractAssetIdFromText(text);
    return id > 0 ? `rbxassetid://${id}` : '';
  }

  function extractAvatarUrlsFromBinaryRbxm(
    bytes: Uint8Array,
    kind: 'texture' | 'mesh' | 'accessory',
  ): ResolvedAvatarAssetUrls {
    const out: ResolvedAvatarAssetUrls = {};
    let cmMeshId = 0;
    let cmTexId = 0;
    let specialMeshId = 0;
    let specialTexId = 0;
    let meshPartId = 0;
    let meshPartTexId = 0;
    let clothingTexId = 0;
    const classes = new Map<number, { name: string; count: number }>();
    const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    let off = 32;
    while (off + 16 <= bytes.length) {
      const tag = String.fromCharCode(bytes[off], bytes[off + 1], bytes[off + 2], bytes[off + 3]);
      const compLen = dv.getUint32(off + 4, true);
      const uncompLen = dv.getUint32(off + 8, true);
      off += 16;
      if (tag === 'END\0') break;
      const chunkBytes = compLen === 0 ? uncompLen : compLen;
      if (chunkBytes > bytes.length - off || uncompLen > MAX_ASSET_INSPECT_BYTES) break;
      let raw: Uint8Array | null;
      if (compLen === 0) {
        raw = bytes.subarray(off, off + uncompLen);
      } else {
        const src = bytes.subarray(off, off + compLen);
        // Zstd magic 0xFD2FB528 is not supported by pure-TS lz4BlockDecompress; skip safely.
        if (
          src.length >= 4 &&
          src[0] === 0x28 &&
          src[1] === 0xb5 &&
          src[2] === 0x2f &&
          src[3] === 0xfd
        ) {
          raw = null;
        } else {
          raw = lz4BlockDecompress(src, uncompLen);
        }
      }
      off += chunkBytes;
      if (!raw || raw.length < 9) continue;
      const rdv = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
      if (tag === 'INST') {
        const cid = rdv.getInt32(0, true);
        const nlen = rdv.getUint32(4, true);
        if (8 + nlen + 5 > raw.length) continue;
        const cname = new TextDecoder('latin1').decode(raw.subarray(8, 8 + nlen));
        const count = rdv.getUint32(8 + nlen + 1, true);
        classes.set(cid, { name: cname, count });
      } else if (tag === 'PROP') {
        const cid = rdv.getInt32(0, true);
        const cls = classes.get(cid);
        if (!cls) continue;
        const nlen = rdv.getUint32(4, true);
        if (8 + nlen + 1 > raw.length) continue;
        const pname = new TextDecoder('latin1').decode(raw.subarray(8, 8 + nlen));
        const ptype = raw[8 + nlen];
        const payload = raw.subarray(9 + nlen);
        const cn = cls.name;
        if (cn === 'CharacterMesh') {
          if (pname === 'MeshId' && ptype === 0x1b) {
            const v = decodeRbxmInterleavedInt64First(payload, cls.count);
            if (v > 0) cmMeshId = v;
          } else if (
            (pname === 'OverlayTextureId' || pname === 'BaseTextureId') &&
            ptype === 0x1b &&
            !cmTexId
          ) {
            const v = decodeRbxmInterleavedInt64First(payload, cls.count);
            if (v > 0) cmTexId = v;
          }
        } else if (cn === 'SpecialMesh' || cn === 'FileMesh') {
          if (pname === 'MeshId' && (ptype === 0x01 || ptype === 0x22) && !specialMeshId) {
            const s = ptype === 0x01 ? decodeRbxmFirstString(payload) : decodeRbxmFirstContentUri(payload);
            const v = extractAssetIdFromText(s);
            if (v > 0) specialMeshId = v;
          } else if (
            (pname === 'TextureId' || pname === 'TextureID') &&
            (ptype === 0x01 || ptype === 0x22) &&
            !specialTexId
          ) {
            const s = ptype === 0x01 ? decodeRbxmFirstString(payload) : decodeRbxmFirstContentUri(payload);
            const v = extractAssetIdFromText(s);
            if (v > 0) specialTexId = v;
          }
        } else if (cn === 'MeshPart') {
          if ((pname === 'MeshId' || pname === 'MeshID') && (ptype === 0x01 || ptype === 0x22) && !meshPartId) {
            const s = ptype === 0x01 ? decodeRbxmFirstString(payload) : decodeRbxmFirstContentUri(payload);
            const v = extractAssetIdFromText(s);
            if (v > 0) meshPartId = v;
          } else if (
            (pname === 'TextureID' || pname === 'TextureId') &&
            (ptype === 0x01 || ptype === 0x22) &&
            !meshPartTexId
          ) {
            const s = ptype === 0x01 ? decodeRbxmFirstString(payload) : decodeRbxmFirstContentUri(payload);
            const v = extractAssetIdFromText(s);
            if (v > 0) meshPartTexId = v;
          }
        } else if (
          (cn === 'Shirt' && pname === 'ShirtTemplate') ||
          (cn === 'Pants' && pname === 'PantsTemplate') ||
          (cn === 'ShirtGraphic' && pname === 'Graphic') ||
          (cn === 'Decal' && pname === 'Texture')
        ) {
          if ((ptype === 0x01 || ptype === 0x22) && !clothingTexId) {
            const s = ptype === 0x01 ? decodeRbxmFirstString(payload) : decodeRbxmFirstContentUri(payload);
            const v = extractAssetIdFromText(s);
            if (v > 0) clothingTexId = v;
          }
        }
      }
    }
    if (kind === 'texture') {
      const tex = clothingTexId || cmTexId || specialTexId || meshPartTexId;
      if (tex > 0) out.textureUrl = `/asset/?id=${tex}`;
    } else if (kind === 'mesh') {
      const m = cmMeshId || specialMeshId || meshPartId;
      const t = cmTexId || specialTexId || meshPartTexId;
      if (m > 0) out.meshUrl = `/asset/?id=${m}`;
      if (t > 0) out.textureUrl = `/asset/?id=${t}`;
    } else {
      const m = specialMeshId || meshPartId || cmMeshId;
      const t = specialTexId || meshPartTexId || cmTexId || clothingTexId;
      if (m > 0) out.meshUrl = `/asset/?id=${m}`;
      if (t > 0) out.textureUrl = `/asset/?id=${t}`;
    }
    return out;
  }

  function resolveAvatarAssetUrls(
    assetId: number,
    kind: 'texture' | 'mesh' | 'accessory',
  ): ResolvedAvatarAssetUrls {
    if (!Number.isFinite(assetId) || assetId <= 0) return {};
    const key = String(assetId);
    if (kind === 'accessory') {
      const accSpec = STARTER_ACCESSORY_SPECS[key];
      if (accSpec) {
        return {
          meshUrl: `/asset/?id=${accSpec.meshId}`,
          textureUrl: `/asset/?id=${accSpec.textureId}`,
        };
      }
    } else if (kind === 'texture') {
      const clothSpec = STARTER_CLOTHING_SPECS[key];
      if (clothSpec) {
        return { textureUrl: `/asset/?id=${clothSpec.templateId}` };
      }
    }
    const cacheKey = `${kind}:${assetId}`;
    const cached = avatarAssetUrlCache.get(cacheKey);
    if (cached) return cached;
    const failUntil = avatarAssetUrlFailUntil.get(cacheKey) || 0;
    if (failUntil > Date.now()) return {};
    if (!avatarAssetUrlInflight.has(cacheKey)) {
      avatarAssetUrlInflight.add(cacheKey);
      void (async () => {
        const result: ResolvedAvatarAssetUrls = {};
        let succeeded = false;
        try {
          const resp = await fetch(`/asset/?id=${assetId}`, { credentials: 'same-origin' });
          if (resp.ok) {
            const ct = (resp.headers.get('content-type') || '').toLowerCase();
            let bytes: Uint8Array;
            let truncated = false;
            if (resp.body) {
              const reader = resp.body.getReader();
              const chunks: Uint8Array[] = [];
              let total = 0;
              try {
                while (total < MAX_ASSET_INSPECT_BYTES) {
                  const { value, done } = await reader.read();
                  if (done || !value) break;
                  const remain = MAX_ASSET_INSPECT_BYTES - total;
                  const take = Math.min(value.byteLength, remain);
                  chunks.push(take === value.byteLength ? value : value.subarray(0, take));
                  total += take;
                  if (value.byteLength > remain) {
                    truncated = true;
                    break;
                  }
                }
              } finally {
                if (truncated) {
                  try {
                    await reader.cancel();
                  } catch {}
                }
              }
              bytes = new Uint8Array(total);
              let off = 0;
              for (const c of chunks) {
                bytes.set(c, off);
                off += c.byteLength;
              }
            } else {
              const buf = await resp.arrayBuffer();
              bytes = new Uint8Array(buf.byteLength > MAX_ASSET_INSPECT_BYTES ? buf.slice(0, MAX_ASSET_INSPECT_BYTES) : buf);
            }
            if (isDirectImageBytes(bytes, ct)) {
              result.textureUrl = `/asset/?id=${assetId}`;
            } else if (isDirectMeshBytes(bytes)) {
              result.meshUrl = `/asset/?id=${assetId}`;
            } else if (isBinaryRbxmBytes(bytes)) {
              const extracted = extractAvatarUrlsFromBinaryRbxm(bytes, kind);
              if (extracted.meshUrl) result.meshUrl = extracted.meshUrl;
              if (extracted.textureUrl) result.textureUrl = extracted.textureUrl;
            } else {
              const sample = new TextDecoder('latin1').decode(
                bytes.subarray(0, Math.min(bytes.length, ASSET_TEXT_SAMPLE_BYTES)),
              );
              const meshId = extractNamedAssetId(sample, ['MeshId', 'meshId']);
              const texId = extractNamedAssetId(sample, [
                'TextureId',
                'TextureID',
                'ShirtTemplate',
                'PantsTemplate',
                'Graphic',
                'Texture',
              ]);
              if (meshId > 0) result.meshUrl = `/asset/?id=${meshId}`;
              if (texId > 0) result.textureUrl = `/asset/?id=${texId}`;
              if (!result.meshUrl && !result.textureUrl) {
                const nestedId = extractAssetIdFromText(sample);
                if (nestedId > 0 && nestedId !== assetId) {
                  if (kind === 'mesh') result.meshUrl = `/asset/?id=${nestedId}`;
                  else if (kind === 'texture') result.textureUrl = `/asset/?id=${nestedId}`;
                  else result.meshUrl = `/asset/?id=${nestedId}`;
                }
              }
            }
            succeeded = Boolean(result.meshUrl || result.textureUrl);
          }
        } catch {
          succeeded = false;
        } finally {
          if (succeeded) {
            avatarAssetUrlCache.set(cacheKey, result);
            avatarAssetUrlFailUntil.delete(cacheKey);
          } else {
            avatarAssetUrlFailUntil.set(cacheKey, Date.now() + ASSET_RETRY_COOLDOWN_MS);
          }
          avatarAssetUrlInflight.delete(cacheKey);
          viewportDirty = true;
          glViewport.markDirty();
        }
      })();
    }
    return {};
  }

  function buildClothingUvDecals(
    limbName: string,
    textureUrl: string,
  ): StudioPartDecalSpec[] {
    let uvMap: ClothingUvMap | null = null;
    if (limbName === 'Torso') uvMap = R6_TORSO_UVS;
    else if (limbName === 'Right Arm' || limbName === 'Right Leg') uvMap = R6_RIGHT_LIMB_UVS;
    else if (limbName === 'Left Arm' || limbName === 'Left Leg') uvMap = R6_LEFT_LIMB_UVS;
    if (!uvMap) return [];
    return uvMap.map((entry) => ({
      face: entry.face,
      textureUrl,
      transparency: 0,
      uvRect: entry.uvRect,
    }));
  }
  const brickColorHexById = new Map<number, string>(
    BRICK_COLOR_PALETTE.map((c) => [c.id, c.hex]),
  );
  const DEFAULT_BODY_COLORS = {
    headColorId: 194,
    torsoColorId: 23,
    rightArmColorId: 194,
    leftArmColorId: 194,
    rightLegColorId: 199,
    leftLegColorId: 199,
  };
  const KNOWN_AVATAR_ASSET_NAMES: Record<number, string> = {
    62724852: 'Chestnut Bun',
    62234425: 'Brown Hair',
    63690008: 'Pal Hair',
    48474294: 'ROBLOX Girl Hair',
    48474313: 'ROBLOX Baseball Cap',
    144076358: 'Blue and Black Motorcycle Shirt',
    144076436: 'Purple and Teal Top',
    8561741: 'Blue Shirt',
    144076511: 'Pink Jeans',
    144076760: 'Dark Green Jeans',
  };
  let selectedLivePartId: number | null = null;
  let selectedLiveNodeKey: string | null = null;
  const expandedLiveNodes = new Set<string>();
  let playAutoExpandedPlayers = false;
  let livePollTimer: number | null = null;
  let livePollInFlight = false;
  let viewportRafId = 0;
  let pageTornDown = false;
  let copiedLivePart: LiveDynPart | null = null;
  let liveChan: BroadcastChannel | null = null;
  let liveTelemetryDpr: number | null = null;
  let liveTelemetryW = 0;
  let liveTelemetryH = 0;
  let liveTelemetryDrsOff = true;
  let liveTelemetryStage = 'idle';

  function formatTelemetryDpr(dpr: number): string {
    return Number.isInteger(dpr) ? String(dpr) : dpr.toFixed(2).replace(/\.?0+$/, '');
  }

  function updateTelemetryPill(): void {
    // Removed non-Studio telemetry pill from Command Bar for native 0.578 parity.
  }

  function resetTelemetryPill(): void {
    liveTelemetryDpr = null;
    liveTelemetryW = 0;
    liveTelemetryH = 0;
    liveTelemetryDrsOff = true;
    liveTelemetryStage = 'idle';
    updateTelemetryPill();
  }

  const EDIT_SYNC_EXCLUDED_NAMES = new Set([
    'Baseplate',
    'SpawnLocation',
    'Camera',
    'Terrain',
  ]);
  const EDIT_SYNC_PART_CLASSES = new Set([
    'Part',
    'WedgePart',
    'CornerWedgePart',
    'TrussPart',
    'MeshPart',
    'Seat',
    'VehicleSeat',
    'UnionOperation',
    'NegateOperation',
    'Sphere',
    'Ball',
    'Cylinder',
  ]);

  function partShapeCode(className: string): number {
    if (className === 'Sphere' || className === 'Ball') return 0;
    if (className === 'Cylinder') return 2;
    if (className === 'WedgePart') return 3;
    return 1;
  }

  function isUserEditPart(p: StudioPart): boolean {
    if (!EDIT_SYNC_PART_CLASSES.has(p.className)) return false;
    if (EDIT_SYNC_EXCLUDED_NAMES.has(p.name)) return false;
    return true;
  }

  async function syncEditPartsToLiveRoom(roomId: string): Promise<void> {
    if (!playMode || !roomId || syncedRoomId === roomId) return;
    syncedRoomId = roomId;
    const userParts = (state?.parts || []).filter(isUserEditPart);
    if (userParts.length === 0) {
      await pollLiveRoom();
      return;
    }
    let okCount = 0;
    for (const p of userParts) {
      const payload = {
        name: p.name,
        className: p.className,
        x: p.x,
        y: p.y,
        z: p.z,
        sx: p.sx,
        sy: p.sy,
        sz: p.sz,
        r: p.r,
        g: p.g,
        b: p.b,
        anchored: Boolean(p.anchored),
        canCollide: p.canCollide === undefined ? true : Boolean(p.canCollide),
        material: p.material || 'Plastic',
        transparency: typeof p.transparency === 'number' ? p.transparency : 0,
        yaw: typeof p.ry === 'number' ? (p.ry * Math.PI) / 180 : 0,
        shape: partShapeCode(p.className),
      };
      try {
        const resp = await fetch(`/rcc/rooms/${encodeURIComponent(roomId)}/spawn`, {
          method: 'POST',
          credentials: 'include',
          headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
          body: JSON.stringify(payload),
        });
        if (resp.ok) {
          // synced
        } else {
          const body = await resp.text().catch(() => '');
          const detail = body.trim().slice(0, 100);
          logOutput(`Edit->Play sync failed for ${p.name}: HTTP ${resp.status}${detail ? ` ${detail}` : ''}`);
        }
      } catch (err) {
        const msg = err instanceof Error ? err.message : String(err);
        logOutput(`Edit->Play sync error for ${p.name}: ${msg}`);
      }
    }
    await pollLiveRoom();
    if (state) {
      renderExplorer(state);
      renderProperties(state);
    }
  }

  async function syncTerrainToLiveRoom(rid: string): Promise<void> {
    if (!playMode || !rid) return;
    const blocks = terrainEngine.exportTerrainBlocks(384);
    try {
      const resp = await fetch(`/rcc/rooms/${encodeURIComponent(rid)}/terrain`, {
        method: blocks.length > 0 ? 'PUT' : 'DELETE',
        credentials: 'include',
        ...(blocks.length > 0
          ? {
              headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
              body: JSON.stringify({ blocks }),
            }
          : { headers: { Accept: 'application/json' } }),
      });
      if (!resp.ok) {
        const body = await resp.text().catch(() => '');
        const detail = body.trim().slice(0, 100);
        logOutput(`Terrain sync failed: HTTP ${resp.status}${detail ? ` ${detail}` : ''}`);
      }
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      logOutput(`Terrain sync error: ${msg}`);
    }
  }

  function scheduleTerrainSync(rid: string, immediate = false): void {
    if (terrainSyncTimer !== null) {
      window.clearTimeout(terrainSyncTimer);
      terrainSyncTimer = null;
    }
    if (immediate) {
      void syncTerrainToLiveRoom(rid);
      return;
    }
    terrainSyncTimer = window.setTimeout(() => {
      terrainSyncTimer = null;
      if (playMode && liveRoomId === rid) {
        void syncTerrainToLiveRoom(rid);
      }
    }, 200);
  }

  function serializeEditParts(): Array<Record<string, unknown>> {
    return (state?.parts || []).filter(isUserEditPart).map((p) => ({
      id: p.id,
      name: p.name,
      className: p.className,
      x: p.x,
      y: p.y,
      z: p.z,
      sx: p.sx,
      sy: p.sy,
      sz: p.sz,
      r: p.r,
      g: p.g,
      b: p.b,
      anchored: Boolean(p.anchored),
      canCollide: p.canCollide === undefined ? true : Boolean(p.canCollide),
      shape: partShapeCode(p.className),
    }));
  }

  function sendBridgeMessage(
    type: StudioBridgeMsgType,
    extra?: Omit<StudioBridgeEnvelope, 'bus' | 'seq' | 'type' | 'placeId'>,
  ): StudioBridgeEnvelope {
    ensureLiveChannel();
    const pid = Number(activePlaceId) > 0 ? activePlaceId : '1818';
    const env: StudioBridgeEnvelope = {
      bus: 'rbx-studio-live',
      seq: ++bridgeSeq,
      type,
      placeId: String(pid),
      ...(liveRoomId ? { roomId: liveRoomId } : {}),
      mode: activePlayMode,
      ...(extra || {}),
    };
    const iframeWin = playIframe?.contentWindow;
    if (iframeWin) {
      try {
        iframeWin.postMessage(env, window.location.origin);
      } catch {
        // ignore cross-origin or detached iframe
      }
    } else if (liveChan) {
      try {
        liveChan.postMessage(env);
      } catch {
        // ignore channel close race
      }
    }
    return env;
  }

  function sendInitModeEnvelope(mode: StudioPlayMode = activePlayMode): void {
    const cam = mode === 'playHere' ? glViewport.getCameraState() : undefined;
    sendBridgeMessage('init_mode', {
      mode,
      ...(cam ? { cameraCFrame: cam } : {}),
      parts: serializeEditParts(),
    });
  }

  function resolveLivePlayerStableKey(lp: LivePlayer, idx: number): string {
    if (lp.sessionId !== undefined && lp.sessionId > 0) return `s:${lp.sessionId}`;
    if (lp.accountId !== undefined && lp.accountId !== 0) return `a:${lp.accountId}`;
    if (lp.slot !== undefined) return `l:${lp.slot}`;
    return `n:${lp.label}-${idx}`;
  }

  function brickColorIdToRgb(id: number, fallback: [number, number, number]): [number, number, number] {
    const hex = brickColorHexById.get(id);
    if (!hex) return fallback;
    const parsed = parseHexColor(hex);
    return parsed ? [parsed.r, parsed.g, parsed.b] : fallback;
  }

  function getDefaultSpawnCenter(): [number, number, number] {
    const parts = state?.parts || [];
    const spawn = parts.find((p) => p.className === 'SpawnLocation' || p.name === 'SpawnLocation');
    if (spawn) {
      return [spawn.x, spawn.y + spawn.sy * 0.5 + 3.0, spawn.z];
    }
    const base = parts.find((p) => p.name === 'Baseplate');
    if (base) {
      return [base.x, base.y + base.sy * 0.5 + 3.0, base.z];
    }
    return [0, 3.0, 0];
  }

  function seedProvisionalPlayerIfEmpty(): void {
    if (!playMode || livePlayers.length > 0) return;
    const [sx, sy, sz] = getDefaultSpawnCenter();
    const label = authenticatedUserName && authenticatedUserName.trim() ? authenticatedUserName.trim() : 'Player1';
    const provisional: LivePlayer = {
      label,
      accountId: authenticatedUserId > 0 ? authenticatedUserId : undefined,
      slot: 1,
      x: sx,
      y: sy,
      z: sz,
      yaw: 0,
      equippedTool: '',
      isProvisional: true,
    };
    livePlayers = [provisional];
    ensureAvatarAppearance(provisional);
  }

  function parseAvatarAppearancePayload(key: string, data: Record<string, unknown>): ResolvedAvatarAppearance {
    const rawBc = (data.bodyColors && typeof data.bodyColors === 'object' ? data.bodyColors : {}) as Record<string, unknown>;
    const bcNum = (k: string, fb: number): number => {
      const v = Number(rawBc[k]);
      return Number.isFinite(v) && v > 0 ? v : fb;
    };
    const bodyColors = {
      headColorId: bcNum('headColorId', DEFAULT_BODY_COLORS.headColorId),
      torsoColorId: bcNum('torsoColorId', DEFAULT_BODY_COLORS.torsoColorId),
      rightArmColorId: bcNum('rightArmColorId', DEFAULT_BODY_COLORS.rightArmColorId),
      leftArmColorId: bcNum('leftArmColorId', DEFAULT_BODY_COLORS.leftArmColorId),
      rightLegColorId: bcNum('rightLegColorId', DEFAULT_BODY_COLORS.rightLegColorId),
      leftLegColorId: bcNum('leftLegColorId', DEFAULT_BODY_COLORS.leftLegColorId),
    };
    const rigRaw = String(data.resolvedAvatarType || data.playerAvatarType || 'R6');
    const rigType: 'R6' | 'R15' = rigRaw === 'R15' ? 'R15' : 'R6';
    const rawAssets = Array.isArray(data.assetAndAssetTypeIds)
      ? data.assetAndAssetTypeIds
      : Array.isArray(data.assets)
        ? data.assets
        : [];
    const assets: ResolvedAvatarAsset[] = [];
    let shirtId = 0;
    let pantsId = 0;
    let tshirtId = 0;
    let faceId = 0;
    let headMeshId = 0;
    let torsoMeshId = 0;
    let leftArmMeshId = 0;
    let rightArmMeshId = 0;
    let leftLegMeshId = 0;
    let rightLegMeshId = 0;
    const accessories: ResolvedAvatarAsset[] = [];
    const accessoryTypes = new Set([8, 41, 42, 43, 44, 45, 46, 47]);
    for (const item of rawAssets) {
      if (!item || typeof item !== 'object') continue;
      const obj = item as Record<string, unknown>;
      const assetId = Number(obj.assetId ?? obj.id ?? 0);
      if (!Number.isFinite(assetId) || assetId <= 0) continue;
      let assetTypeId = Number(obj.assetTypeId ?? 0);
      if (!assetTypeId && obj.assetType && typeof obj.assetType === 'object') {
        assetTypeId = Number((obj.assetType as Record<string, unknown>).id ?? 0);
      }
      const name = String(obj.name || KNOWN_AVATAR_ASSET_NAMES[assetId] || `Asset_${assetId}`);
      const rec: ResolvedAvatarAsset = { assetId, assetTypeId, name };
      assets.push(rec);
      const pkgSlot = BODY_PART_ID_TO_SLOT[assetId];
      if (pkgSlot) {
        if (pkgSlot === 'torso' && !torsoMeshId) torsoMeshId = assetId;
        else if (pkgSlot === 'leftArm' && !leftArmMeshId) leftArmMeshId = assetId;
        else if (pkgSlot === 'rightArm' && !rightArmMeshId) rightArmMeshId = assetId;
        else if (pkgSlot === 'leftLeg' && !leftLegMeshId) leftLegMeshId = assetId;
        else if (pkgSlot === 'rightLeg' && !rightLegMeshId) rightLegMeshId = assetId;
        else if (pkgSlot === 'head' && !headMeshId) headMeshId = assetId;
      } else if (assetTypeId === 11 && !shirtId) shirtId = assetId;
      else if (assetTypeId === 12 && !pantsId) pantsId = assetId;
      else if (assetTypeId === 2 && !tshirtId) tshirtId = assetId;
      else if (assetTypeId === 18 && !faceId) faceId = assetId;
      else if (assetTypeId === 17 && !headMeshId) headMeshId = assetId;
      else if (assetTypeId === 27 && !torsoMeshId) torsoMeshId = assetId;
      else if (assetTypeId === 29 && !leftArmMeshId) leftArmMeshId = assetId;
      else if (assetTypeId === 28 && !rightArmMeshId) rightArmMeshId = assetId;
      else if (assetTypeId === 30 && !leftLegMeshId) leftLegMeshId = assetId;
      else if (assetTypeId === 31 && !rightLegMeshId) rightLegMeshId = assetId;
      else if (accessoryTypes.has(assetTypeId)) accessories.push(rec);
    }
    return {
      key,
      rigType,
      bodyColors,
      assets,
      shirtId,
      pantsId,
      tshirtId,
      faceId,
      headMeshId,
      torsoMeshId,
      leftArmMeshId,
      rightArmMeshId,
      leftLegMeshId,
      rightLegMeshId,
      accessories,
    };
  }

  const BODY_PACKAGE_SPECS: Record<string, {
    torso?: number;
    leftArm?: number;
    rightArm?: number;
    leftLeg?: number;
    rightLeg?: number;
    head?: number;
  }> = {
    woman: { torso: 86499666, rightArm: 86499698, leftArm: 86499716, rightLeg: 86499753, leftLeg: 86499793 },
    'roblox-girl': { torso: 48474356, rightArm: 48474375, leftArm: 48474392, rightLeg: 48474410, leftLeg: 48474434 },
    man: { torso: 86500008, rightArm: 86500036, leftArm: 86500054, rightLeg: 86500064, leftLeg: 86500078 },
    boy: { torso: 376530220, rightArm: 376531012, leftArm: 376531300, rightLeg: 376531703, leftLeg: 376532000 },
    'robloxian-2-0': { torso: 27112025, rightArm: 27112039, leftArm: 27112052, rightLeg: 27112056, leftLeg: 27112068 },
  };
  const BODY_PART_ID_TO_SLOT: Record<number, 'torso' | 'leftArm' | 'rightArm' | 'leftLeg' | 'rightLeg' | 'head'> = {};
  for (const spec of Object.values(BODY_PACKAGE_SPECS)) {
    if (spec.torso) BODY_PART_ID_TO_SLOT[spec.torso] = 'torso';
    if (spec.leftArm) BODY_PART_ID_TO_SLOT[spec.leftArm] = 'leftArm';
    if (spec.rightArm) BODY_PART_ID_TO_SLOT[spec.rightArm] = 'rightArm';
    if (spec.leftLeg) BODY_PART_ID_TO_SLOT[spec.leftLeg] = 'leftLeg';
    if (spec.rightLeg) BODY_PART_ID_TO_SLOT[spec.rightLeg] = 'rightLeg';
    if (spec.head) BODY_PART_ID_TO_SLOT[spec.head] = 'head';
  }

  function avatarCacheKeyForPlayer(lp: LivePlayer): string {
    if (lp.accountId && lp.accountId > 0) return `u:${lp.accountId}`;
    return `l:${lp.label}`;
  }

  function matchBodyPackageKey(raw: string): keyof typeof BODY_PACKAGE_SPECS | null {
    const s = raw.trim().toLowerCase();
    if (!s) return null;
    if (s === 'woman' || /\bwoman\b/.test(s)) return 'woman';
    if (s === 'roblox-girl' || /roblox[\s-]*girl/.test(s)) return 'roblox-girl';
    if (s === 'robloxian-2-0' || /robloxian[\s-]*2\.?0/.test(s)) return 'robloxian-2-0';
    if (s === 'boy' || /\bboy\b/.test(s)) return 'boy';
    if (s === 'man' || /\bman\b/.test(s)) return 'man';
    return null;
  }

  function applyPackageEntryToAppearance(
    parsed: ResolvedAvatarAppearance,
    entry: unknown,
  ): void {
    const applyPkg = (pkgKey: keyof typeof BODY_PACKAGE_SPECS | null) => {
      if (!pkgKey) return;
      const pkg = BODY_PACKAGE_SPECS[pkgKey];
      if (!pkg) return;
      if (pkg.head && !parsed.headMeshId) parsed.headMeshId = pkg.head;
      if (pkg.torso && !parsed.torsoMeshId) parsed.torsoMeshId = pkg.torso;
      if (pkg.leftArm && !parsed.leftArmMeshId) parsed.leftArmMeshId = pkg.leftArm;
      if (pkg.rightArm && !parsed.rightArmMeshId) parsed.rightArmMeshId = pkg.rightArm;
      if (pkg.leftLeg && !parsed.leftLegMeshId) parsed.leftLegMeshId = pkg.leftLeg;
      if (pkg.rightLeg && !parsed.rightLegMeshId) parsed.rightLegMeshId = pkg.rightLeg;
    };
    const applyId = (sid: number) => {
      if (!Number.isFinite(sid) || sid <= 0) return;
      const slot = BODY_PART_ID_TO_SLOT[sid];
      if (!slot) return;
      if (slot === 'head' && !parsed.headMeshId) parsed.headMeshId = sid;
      else if (slot === 'torso' && !parsed.torsoMeshId) parsed.torsoMeshId = sid;
      else if (slot === 'leftArm' && !parsed.leftArmMeshId) parsed.leftArmMeshId = sid;
      else if (slot === 'rightArm' && !parsed.rightArmMeshId) parsed.rightArmMeshId = sid;
      else if (slot === 'leftLeg' && !parsed.leftLegMeshId) parsed.leftLegMeshId = sid;
      else if (slot === 'rightLeg' && !parsed.rightLegMeshId) parsed.rightLegMeshId = sid;
    };
    if (typeof entry === 'string') {
      applyPkg(matchBodyPackageKey(entry));
      const num = Number(entry);
      if (Number.isFinite(num) && num > 0) applyId(num);
      return;
    }
    if (!entry || typeof entry !== 'object') return;
    const obj = entry as Record<string, unknown>;
    applyId(Number(obj.id ?? obj.assetId ?? 0));
    const candidates = [obj.itemKey, obj.name, obj.title, obj.slug];
    for (const c of candidates) {
      if (typeof c === 'string') applyPkg(matchBodyPackageKey(c));
    }
    const numId = Number(obj.id ?? obj.assetId ?? 0);
    const cat = String(obj.category || obj.assetType || '').toLowerCase();
    if (numId > 0) {
      if (!parsed.shirtId && cat.includes('shirt') && !cat.includes('t-shirt') && !cat.includes('tshirt')) {
        parsed.shirtId = numId;
      } else if (!parsed.pantsId && cat.includes('pant')) {
        parsed.pantsId = numId;
      } else if (!parsed.tshirtId && (cat.includes('t-shirt') || cat.includes('tshirt'))) {
        parsed.tshirtId = numId;
      } else if (!parsed.faceId && cat.includes('face')) {
        parsed.faceId = numId;
      }
    }
  }

  function ensureAvatarAppearance(lp: LivePlayer): ResolvedAvatarAppearance | null {
    const key = avatarCacheKeyForPlayer(lp);
    const cached = avatarAppearanceCache.get(key);
    if (cached) return cached;
    const failUntil = avatarAppearanceFailUntil.get(key) || 0;
    if (failUntil > Date.now()) return null;
    if (avatarAppearanceInflight.has(key)) return null;
    avatarAppearanceInflight.add(key);
    const pid = Number(activePlaceId) > 0 ? activePlaceId : '1818';
    const uid = lp.accountId && lp.accountId > 0 ? lp.accountId : authenticatedUserId > 0 ? authenticatedUserId : 0;
    const isSelf = uid > 0 && (uid === authenticatedUserId || lp.isProvisional);
    void (async () => {
      try {
        let data: Record<string, unknown> | null = null;
        if (uid > 0) {
          const resp = await fetch(
            `/v1/avatar-fetch/?placeId=${encodeURIComponent(String(pid))}&userId=${encodeURIComponent(String(uid))}`,
            { credentials: 'include', headers: { Accept: 'application/json' } },
          );
          if (resp.ok) {
            const json = await resp.json().catch(() => null);
            if (json && typeof json === 'object') data = json as Record<string, unknown>;
          }
        }
        if (!data && isSelf) {
          const resp = await fetch('/api/avatar', {
            credentials: 'include',
            headers: { Accept: 'application/json' },
          });
          if (resp.ok) {
            const json = await resp.json().catch(() => null);
            if (json && typeof json === 'object') data = json as Record<string, unknown>;
          }
        }
        if (data) {
          const parsed = parseAvatarAppearancePayload(key, data);
          const hasAllBodyMeshes = () =>
            Boolean(
              parsed.torsoMeshId &&
                parsed.leftArmMeshId &&
                parsed.rightArmMeshId &&
                parsed.leftLegMeshId &&
                parsed.rightLegMeshId,
            );
          const enrichUrls: string[] = [];
          if (authenticatedUserId > 0 && isSelf) enrichUrls.push('/roblox/avatar/me');
          if (isSelf) enrichUrls.push('/v1/avatar');
          if (uid > 0) enrichUrls.push(`/roblox/avatar/users/${encodeURIComponent(String(uid))}`);
          for (const url of enrichUrls) {
            if (hasAllBodyMeshes()) break;
            try {
              const eResp = await fetch(url, {
                credentials: 'include',
                headers: { Accept: 'application/json' },
              });
              if (!eResp.ok) continue;
              const eJson = (await eResp.json().catch(() => null)) as Record<string, unknown> | null;
              if (!eJson || typeof eJson !== 'object') continue;
              const nestedAvatar =
                eJson.avatar && typeof eJson.avatar === 'object'
                  ? (eJson.avatar as Record<string, unknown>)
                  : eJson;
              const wearingList = Array.isArray(nestedAvatar.wearing)
                ? nestedAvatar.wearing
                : Array.isArray(eJson.wearing)
                  ? eJson.wearing
                  : [];
              for (const w of wearingList) applyPackageEntryToAppearance(parsed, w);
              const assetsList = Array.isArray(nestedAvatar.assets)
                ? nestedAvatar.assets
                : Array.isArray(eJson.assets)
                  ? eJson.assets
                  : [];
              for (const sa of assetsList) applyPackageEntryToAppearance(parsed, sa);
            } catch {
              // ignore optional package enrichment error
            }
          }
          if (
            !parsed.torsoMeshId &&
            !parsed.leftArmMeshId &&
            !parsed.rightArmMeshId &&
            !parsed.leftLegMeshId &&
            !parsed.rightLegMeshId
          ) {
            const hasWomanStarter =
              parsed.accessories.some((a) => a.assetId === 62234425 || a.assetId === 62724852) ||
              parsed.shirtId === 144076436;
            const hasManStarter =
              parsed.accessories.some((a) => a.assetId === 63690008) ||
              parsed.shirtId === 144076358;
            if (hasWomanStarter) {
              applyPackageEntryToAppearance(parsed, 'woman');
            } else if (hasManStarter) {
              applyPackageEntryToAppearance(parsed, 'man');
            }
          }
          const assignedBodyIds = new Set(
            [
              parsed.headMeshId,
              parsed.torsoMeshId,
              parsed.leftArmMeshId,
              parsed.rightArmMeshId,
              parsed.leftLegMeshId,
              parsed.rightLegMeshId,
            ].filter((id) => id > 0),
          );
          if (assignedBodyIds.size > 0) {
            parsed.accessories = parsed.accessories.filter(
              (acc) => !assignedBodyIds.has(acc.assetId) && !BODY_PART_ID_TO_SLOT[acc.assetId],
            );
          }
          avatarAppearanceCache.set(key, parsed);
          avatarAppearanceFailUntil.delete(key);
          viewportDirty = true;
          glViewport.markDirty();
          if (state && playMode) {
            renderExplorer(state);
          }
        } else {
          avatarAppearanceFailUntil.set(key, Date.now() + 15000);
        }
      } catch {
        avatarAppearanceFailUntil.set(key, Date.now() + 15000);
      } finally {
        avatarAppearanceInflight.delete(key);
      }
    })();
    return null;
  }

  function shortestAngleDelta(from: number, to: number): number {
    let diff = ((to - from + Math.PI) % (Math.PI * 2)) - Math.PI;
    if (diff < -Math.PI) diff += Math.PI * 2;
    return diff;
  }

  function syncLivePlayerInterpTargets(players: LivePlayer[]): void {
    const now = performance.now();
    const activeKeys = new Set<string>();
    for (let i = 0; i < players.length; i++) {
      const lp = players[i];
      const key = resolveLivePlayerStableKey(lp, i);
      activeKeys.add(key);
      const hasYaw = lp.yaw !== undefined && Number.isFinite(lp.yaw);
      const incomingYaw = hasYaw ? (lp.yaw as number) : 0;
      const cur = livePlayerInterpMap.get(key);
      if (!cur) {
        livePlayerInterpMap.set(key, {
          x: lp.x,
          y: lp.y,
          z: lp.z,
          yaw: incomingYaw,
          tx: lp.x,
          ty: lp.y,
          tz: lp.z,
          tyaw: incomingYaw,
          vx: 0,
          vy: 0,
          vz: 0,
          speed: 0,
          walkPhase: lp.walkPhase !== undefined && Number.isFinite(lp.walkPhase) ? lp.walkPhase : 0,
          moving: Boolean(lp.moving),
          airborne: false,
          lastUpdateTs: now,
          lastTs: now,
        });
      } else {
        const dt = Math.max(0.016, Math.min(0.5, (now - cur.lastUpdateTs) / 1000));
        const dx = lp.x - cur.tx;
        const dy = lp.y - cur.ty;
        const dz = lp.z - cur.tz;
        const horizDist = Math.hypot(dx, dz);
        if (horizDist < 40 && Math.abs(dy) < 40) {
          cur.vx = dx / dt;
          cur.vy = dy / dt;
          cur.vz = dz / dt;
          const instSpeed = Math.hypot(cur.vx, cur.vz);
          cur.speed = cur.speed * 0.35 + instSpeed * 0.65;
          cur.airborne = Math.abs(cur.vy) > 1.8;
        } else {
          cur.vx = 0;
          cur.vy = 0;
          cur.vz = 0;
          cur.speed = 0;
          cur.airborne = false;
        }
        cur.moving = Boolean(lp.moving) || cur.speed > 0.35;
        if (lp.walkPhase !== undefined && Number.isFinite(lp.walkPhase)) {
          cur.walkPhase = lp.walkPhase;
        }
        cur.tx = lp.x;
        cur.ty = lp.y;
        cur.tz = lp.z;
        if (hasYaw && (Math.abs(incomingYaw) > 1e-4 || horizDist <= 0.04)) {
          cur.tyaw = incomingYaw;
        } else if (horizDist > 0.04) {
          cur.tyaw = Math.atan2(-dx, -dz);
        }
        cur.lastUpdateTs = now;
      }
    }
    for (const k of livePlayerInterpMap.keys()) {
      if (!activeKeys.has(k)) livePlayerInterpMap.delete(k);
    }
  }

  function syncLiveDynPartInterpTargets(parts: LiveDynPart[]): void {
    const now = performance.now();
    const activeIds = new Set<number>();
    for (let i = 0; i < parts.length; i++) {
      const dp = parts[i];
      activeIds.add(dp.id);
      const yaw = dp.yaw !== undefined && Number.isFinite(dp.yaw) ? dp.yaw : 0;
      const cur = liveDynPartInterpMap.get(dp.id);
      if (!cur) {
        liveDynPartInterpMap.set(dp.id, {
          x: dp.x,
          y: dp.y,
          z: dp.z,
          yaw,
          tx: dp.x,
          ty: dp.y,
          tz: dp.z,
          tyaw: yaw,
          lastTs: now,
        });
      } else {
        cur.tx = dp.x;
        cur.ty = dp.y;
        cur.tz = dp.z;
        cur.tyaw = yaw;
      }
    }
    for (const id of liveDynPartInterpMap.keys()) {
      if (!activeIds.has(id)) liveDynPartInterpMap.delete(id);
    }
  }

  function stepLivePlayerInterpolation(nowTs: number): boolean {
    let moving = false;
    for (const interp of livePlayerInterpMap.values()) {
      const dt = Math.min(0.1, Math.max(0.001, (nowTs - interp.lastTs) / 1000));
      interp.lastTs = nowTs;
      const alpha = 1 - Math.exp(-18 * dt);
      const dx = interp.tx - interp.x;
      const dy = interp.ty - interp.y;
      const dz = interp.tz - interp.z;
      const dyaw = shortestAngleDelta(interp.yaw, interp.tyaw);
      if (Math.abs(dx) > 0.003 || Math.abs(dy) > 0.003 || Math.abs(dz) > 0.003 || Math.abs(dyaw) > 0.002) {
        interp.x += dx * alpha;
        interp.y += dy * alpha;
        interp.z += dz * alpha;
        interp.yaw += dyaw * alpha;
        moving = true;
      } else {
        interp.x = interp.tx;
        interp.y = interp.ty;
        interp.z = interp.tz;
        interp.yaw = interp.tyaw;
      }
      if (nowTs - interp.lastUpdateTs > 260) {
        interp.speed *= Math.exp(-8 * dt);
        if (interp.speed < 0.1) {
          interp.speed = 0;
          interp.moving = false;
        }
        interp.vy *= Math.exp(-6 * dt);
        if (Math.abs(interp.vy) < 0.5) interp.airborne = false;
      }
      if (interp.moving && interp.speed > 0.25) {
        interp.walkPhase += Math.min(24, interp.speed) * dt * 0.72;
        if (interp.walkPhase > Math.PI * 200) interp.walkPhase -= Math.PI * 200;
        moving = true;
      }
    }
    for (const dp of liveDynPartInterpMap.values()) {
      const dt = Math.min(0.1, Math.max(0.001, (nowTs - dp.lastTs) / 1000));
      dp.lastTs = nowTs;
      const alpha = 1 - Math.exp(-18 * dt);
      const dx = dp.tx - dp.x;
      const dy = dp.ty - dp.y;
      const dz = dp.tz - dp.z;
      const dyaw = shortestAngleDelta(dp.yaw, dp.tyaw);
      if (Math.abs(dx) > 0.003 || Math.abs(dy) > 0.003 || Math.abs(dz) > 0.003 || Math.abs(dyaw) > 0.002) {
        dp.x += dx * alpha;
        dp.y += dy * alpha;
        dp.z += dz * alpha;
        dp.yaw += dyaw * alpha;
        moving = true;
      } else {
        dp.x = dp.tx;
        dp.y = dp.ty;
        dp.z = dp.tz;
        dp.yaw = dp.tyaw;
      }
    }
    return moving;
  }

  function getInterpolatedLivePlayer(
    lp: LivePlayer,
    idx: number,
  ): { x: number; y: number; z: number; yaw: number; speed: number; walkPhase: number; moving: boolean; airborne: boolean } {
    const key = resolveLivePlayerStableKey(lp, idx);
    const interp = livePlayerInterpMap.get(key);
    if (interp) {
      return {
        x: interp.x,
        y: interp.y,
        z: interp.z,
        yaw: interp.yaw,
        speed: interp.speed,
        walkPhase: interp.walkPhase,
        moving: interp.moving,
        airborne: interp.airborne,
      };
    }
    return {
      x: lp.x,
      y: lp.y,
      z: lp.z,
      yaw: lp.yaw ?? 0,
      speed: 0,
      walkPhase: lp.walkPhase ?? 0,
      moving: Boolean(lp.moving),
      airborne: false,
    };
  }

  function applyLivePlayerStateDelta(raw: Record<string, unknown>): void {
    const rawPlayers = raw.players;
    const rawPlayer = raw.player;
    if (Array.isArray(rawPlayers)) {
      applyIncomingSnapshot(rawPlayers, undefined);
      return;
    }
    const obj = rawPlayer && typeof rawPlayer === 'object' ? (rawPlayer as Record<string, unknown>) : raw;
    let x = Number(obj.x);
    let y = Number(obj.y);
    let z = Number(obj.z);
    if (!Number.isFinite(x) || !Number.isFinite(y) || !Number.isFinite(z)) return;
    if (Math.abs(x) < 1e-4 && Math.abs(y) < 1e-4 && Math.abs(z) < 1e-4) {
      [x, y, z] = getDefaultSpawnCenter();
    }
    const aid = Number(obj.accountId ?? obj.userId ?? 0);
    const sid = Number(obj.sessionId ?? obj.id ?? 0);
    const slot = obj.slot !== undefined ? Number(obj.slot) : undefined;
    const yaw = obj.yaw !== undefined && Number.isFinite(Number(obj.yaw)) ? Number(obj.yaw) : undefined;
    const walkPhase =
      obj.walkPhase !== undefined && Number.isFinite(Number(obj.walkPhase)) ? Number(obj.walkPhase) : undefined;
    const moving = typeof obj.moving === 'boolean' ? obj.moving : undefined;
    const forceField = typeof obj.forceField === 'boolean' ? obj.forceField : undefined;
    const swordSwing = typeof obj.swordSwing === 'boolean' ? obj.swordSwing : undefined;
    const health = obj.health !== undefined && Number.isFinite(Number(obj.health)) ? Number(obj.health) : undefined;
    const equippedTool = typeof obj.equippedTool === 'string' ? obj.equippedTool.trim() : undefined;
    const rawName = String(obj.username || obj.displayName || obj.name || '').trim();
    const matchIdx = livePlayers.findIndex((p) => {
      if (aid !== 0 && p.accountId === aid) return true;
      if (sid > 0 && p.sessionId === sid) return true;
      if (slot !== undefined && p.slot === slot) return true;
      if (p.isProvisional && (livePlayers.length === 1 || (aid !== 0 && aid === authenticatedUserId))) return true;
      return false;
    });
    if (matchIdx >= 0) {
      const cur = livePlayers[matchIdx];
      const dx = x - cur.x;
      const dz = z - cur.z;
      const derivedYaw =
        yaw !== undefined
          ? yaw
          : Math.hypot(dx, dz) > 0.04
            ? Math.atan2(-dx, -dz)
            : cur.yaw;
      const updated: LivePlayer = {
        ...cur,
        label: rawName || cur.label,
        accountId: aid !== 0 ? aid : cur.accountId,
        sessionId: sid > 0 ? sid : cur.sessionId,
        slot: slot !== undefined ? slot : cur.slot,
        x,
        y,
        z,
        yaw: derivedYaw,
        walkPhase: walkPhase !== undefined ? walkPhase : cur.walkPhase,
        moving: moving !== undefined ? moving : cur.moving,
        forceField: forceField !== undefined ? forceField : cur.forceField,
        swordSwing: swordSwing !== undefined ? swordSwing : cur.swordSwing,
        health: health !== undefined ? health : cur.health,
        equippedTool: equippedTool !== undefined ? equippedTool : cur.equippedTool,
        isProvisional: false,
      };
      livePlayers = livePlayers.map((p, i) => (i === matchIdx ? updated : p));
      ensureAvatarAppearance(updated);
    } else {
      const created: LivePlayer = {
        label: rawName || (authenticatedUserName ? authenticatedUserName : `Player${livePlayers.length + 1}`),
        accountId: aid !== 0 ? aid : undefined,
        sessionId: sid > 0 ? sid : undefined,
        slot,
        x,
        y,
        z,
        yaw: yaw ?? 0,
        walkPhase,
        moving,
        forceField,
        swordSwing,
        health,
        equippedTool: equippedTool ?? '',
        isProvisional: false,
      };
      livePlayers = [...livePlayers.filter((p) => !p.isProvisional), created];
      ensureAvatarAppearance(created);
    }
    syncLivePlayerInterpTargets(livePlayers);
    if (playMode && playContextMode === 'Server') {
      viewportDirty = true;
      glViewport.markDirty();
    }
  }

  function applyIncomingSnapshot(rawPlayers: unknown, rawDynParts: unknown): void {
    const incomingPlayers = rawPlayers !== undefined ? normalizeLivePlayers(rawPlayers) : livePlayers;
    const nextPlayers =
      incomingPlayers.length > 0
        ? incomingPlayers
        : playMode && livePlayers.some((p) => p.isProvisional)
          ? livePlayers
          : incomingPlayers;
    const nextDynParts = rawDynParts !== undefined ? normalizeLiveDynParts(rawDynParts) : liveDynParts;
    const changed =
      JSON.stringify(nextPlayers) !== JSON.stringify(livePlayers) ||
      JSON.stringify(nextDynParts) !== JSON.stringify(liveDynParts);
    if (!changed) return;
    livePlayers = nextPlayers;
    liveDynParts = nextDynParts;
    syncLivePlayerInterpTargets(livePlayers);
    syncLiveDynPartInterpTargets(liveDynParts);
    for (const lp of livePlayers) ensureAvatarAppearance(lp);
    if (playMode && livePlayers.length > 0 && !playAutoExpandedPlayers && state) {
      const playersNode = (state.explorer || []).find((n) => n.className === 'Players' || n.name === 'Players');
      if (playersNode) {
        expandedNodes.add(playersNode.id);
        playAutoExpandedPlayers = true;
      }
    }
    if (selectedLivePartId !== null && !liveDynParts.some((p) => p.id === selectedLivePartId)) {
      selectedLivePartId = null;
    }
    if (playMode && playContextMode === 'Server') {
      viewportDirty = true;
      glViewport.markDirty();
    }
    if (state) {
      renderExplorer(state);
      const active = document.activeElement;
      const isEditableProp =
        active instanceof HTMLElement &&
        propsBody.contains(active) &&
        (active.tagName === 'INPUT' || active.tagName === 'SELECT' || active.tagName === 'TEXTAREA');
      if (!isEditableProp) {
        renderProperties(state);
      }
    }
  }

  function handleIncomingBridgeMessage(raw: unknown): void {
    if (!raw || typeof raw !== 'object') return;
    const msg = raw as Record<string, unknown>;
    if (typeof msg.seq === 'number' && Number.isFinite(msg.seq)) {
      const seqKey = `${String(msg.instanceId || msg.roomId || '')}:${msg.seq}`;
      if (seenBridgeSeqs.has(seqKey)) return;
      seenBridgeSeqs.add(seqKey);
      if (seenBridgeSeqs.size > 256) {
        const oldest = seenBridgeSeqs.values().next().value;
        if (oldest !== undefined) seenBridgeSeqs.delete(oldest);
      }
    }
    const source = typeof msg.source === 'string' ? msg.source : '';
    const type = typeof msg.type === 'string' ? msg.type : '';
    if (source === 'rbx-play-frame') {
      if (type === 'exit' && playMode) {
        stopPlayViewport();
        dispatchEvent(9, 25);
        return;
      }
      if (type === 'crash') {
        const rawReason = msg.detail || msg.reason || msg.error || msg.message;
        const reason =
          typeof rawReason === 'string' && rawReason.trim()
            ? rawReason.trim()
            : 'Play frame crashed';
        logOutput(`Play frame error: ${reason}`);
        return;
      }
    }
    if (type === 'play_frame_room' || type === 'play_frame_ready') {
      const rid = String(msg.roomId || '').trim();
      if (rid) {
        const isNew = rid !== liveRoomId;
        liveRoomId = rid;
        if (isNew) {
          lastServerConsoleSeq = 0;
          lastServerConsolePollAt = 0;
        }
        if (playMode) {
          if (type === 'play_frame_ready' && initModeSentForRoom !== rid) {
            initModeSentForRoom = rid;
            sendInitModeEnvelope(activePlayMode);
          }
          if (syncedRoomId !== rid) {
            void syncEditPartsToLiveRoom(rid);
            void syncTerrainToLiveRoom(rid);
          } else if (isNew) {
            void pollLiveRoom();
          }
        }
      }
    } else if (type === 'play_frame_stage' && playMode) {
      const stage = typeof msg.stage === 'string' ? msg.stage.trim() : '';
      if (stage === 'display_metrics') {
        const dpr = Number(msg.dpr);
        const cw = Number(msg.canvasW);
        const ch = Number(msg.canvasH);
        if (Number.isFinite(dpr) && dpr > 0) liveTelemetryDpr = dpr;
        if (Number.isFinite(cw) && cw > 0) liveTelemetryW = Math.round(cw);
        if (Number.isFinite(ch) && ch > 0) liveTelemetryH = Math.round(ch);
        if (typeof msg.drsDisabled === 'boolean') liveTelemetryDrsOff = msg.drsDisabled;
        updateTelemetryPill();
      } else if (stage) {
        liveTelemetryStage = stage;
        updateTelemetryPill();
      }
    } else if (type === 'snapshot' && playMode) {
      lastBridgeSnapshotAt = performance.now();
      applyIncomingSnapshot(msg.players, msg.dynParts);
    } else if (type === 'live_player_state' && playMode) {
      lastBridgeSnapshotAt = performance.now();
      applyLivePlayerStateDelta(msg);
    } else if (type === 'live_room_delta' && playMode) {
      lastBridgeSnapshotAt = performance.now();
      if (msg.players !== undefined || msg.dynParts !== undefined) {
        applyIncomingSnapshot(msg.players, msg.dynParts);
      } else {
        applyLivePlayerStateDelta(msg);
      }
    } else if (type === 'log' && playMode) {
      const text = typeof msg.message === 'string' ? msg.message.trim() : '';
      if (text) logOutput(text);
    } else if (type === 'ack' && playMode) {
      if (msg.ok === false && typeof msg.error === 'string' && msg.error.trim()) {
        logOutput(`Play bridge ${String(msg.action || 'op')} failed: ${msg.error.trim()}`);
      } else if (msg.dynParts !== undefined || msg.players !== undefined) {
        applyIncomingSnapshot(msg.players, msg.dynParts);
      }
    }
  }

  let liveWindowMsgBound = false;

  function ensureLiveChannel(): void {
    if (!liveChan && typeof BroadcastChannel !== 'undefined') {
      liveChan = new BroadcastChannel('rbx-studio-live');
      liveChan.addEventListener('message', (ev) => {
        const data = ev?.data as Record<string, unknown> | undefined;
        if (playIframe && playIframe.contentWindow) return;
        const msgRid = typeof data?.roomId === 'string' ? data.roomId.trim() : '';
        if (liveRoomId && msgRid && msgRid !== liveRoomId) return;
        handleIncomingBridgeMessage(data);
      });
    }
    if (!liveWindowMsgBound) {
      liveWindowMsgBound = true;
      window.addEventListener('message', (ev) => {
        if (ev.origin !== window.location.origin) return;
        handleIncomingBridgeMessage(ev.data);
      });
    }
  }

  function clearLiveRoomState(): void {
    if (livePollTimer !== null) {
      window.clearInterval(livePollTimer);
      livePollTimer = null;
    }
    if (terrainSyncTimer !== null) {
      window.clearTimeout(terrainSyncTimer);
      terrainSyncTimer = null;
    }
    livePollSeq++;
    seenBridgeSeqs.clear();
    liveRoomId = '';
    liveRoomOwnedByMe = false;
    lastServerConsoleSeq = 0;
    serverConsolePollInFlight = false;
    lastServerConsolePollAt = 0;
    syncedRoomId = '';
    initModeSentForRoom = '';
    liveUndoStack.length = 0;
    liveRedoStack.length = 0;
    livePlayers = [];
    liveDynParts = [];
    livePlayerInterpMap.clear();
    for (const pid of appliedAvatarPartIds) {
      glViewport.setPartMesh?.(pid, null);
    }
    appliedAvatarPartIds.clear();
    for (const did of appliedAvatarDecalIds) {
      glViewport.setPartDecals?.(did, []);
    }
    appliedAvatarDecalIds.clear();
    selectedLivePartId = null;
    selectedLiveNodeKey = null;
    expandedLiveNodes.clear();
    playAutoExpandedPlayers = false;
    copiedLivePart = null;
  }

  function normalizeLivePlayers(raw: unknown): LivePlayer[] {
    if (!Array.isArray(raw)) return [];
    const out: LivePlayer[] = [];
    for (let i = 0; i < raw.length; i++) {
      const p = raw[i];
      if (typeof p === 'string' && p.trim()) {
        out.push({ label: p.trim(), x: 0, y: 0, z: 0, equippedTool: '' });
      } else if (p && typeof p === 'object') {
        const obj = p as Record<string, unknown>;
        const name = String(obj.username || obj.displayName || obj.name || '').trim();
        const sid = Number(obj.sessionId || obj.id || 0);
        const aid = Number(obj.accountId || obj.userId || 0);
        const slot = obj.slot !== undefined ? Number(obj.slot) : undefined;
        let x = Number(obj.x ?? 0);
        let y = Number(obj.y ?? 0);
        let z = Number(obj.z ?? 0);
        if (!Number.isFinite(x)) x = 0;
        if (!Number.isFinite(y)) y = 0;
        if (!Number.isFinite(z)) z = 0;
        if (Math.abs(x) < 1e-4 && Math.abs(y) < 1e-4 && Math.abs(z) < 1e-4) {
          [x, y, z] = getDefaultSpawnCenter();
        }
        const yaw = obj.yaw !== undefined ? Number(obj.yaw) : undefined;
        const walkPhase = obj.walkPhase !== undefined ? Number(obj.walkPhase) : undefined;
        const moving = typeof obj.moving === 'boolean' ? obj.moving : undefined;
        const forceField = typeof obj.forceField === 'boolean' ? obj.forceField : undefined;
        const swordSwing = typeof obj.swordSwing === 'boolean' ? obj.swordSwing : undefined;
        const health = obj.health !== undefined ? Number(obj.health) : undefined;
        const equippedTool = String(obj.equippedTool || '').trim();
        const isGeneric = !name || /^(?:Player|Guest)\s*#?\d+$/i.test(name);
        const useAuthName =
          isGeneric &&
          Boolean(authenticatedUserName) &&
          ((authenticatedUserId > 0 && aid === authenticatedUserId) || raw.length === 1);
        const label = useAuthName
          ? authenticatedUserName
          : name ||
            (aid !== 0 && Number.isFinite(aid)
              ? `Player ${aid}`
              : sid > 0 && Number.isFinite(sid)
                ? `Player #${sid}`
                : `Player ${i + 1}`);
        out.push({
          label,
          sessionId: sid > 0 ? sid : undefined,
          accountId: aid !== 0 ? aid : undefined,
          slot: slot !== undefined && Number.isFinite(slot) ? slot : undefined,
          x,
          y,
          z,
          yaw: yaw !== undefined && Number.isFinite(yaw) ? yaw : undefined,
          walkPhase: walkPhase !== undefined && Number.isFinite(walkPhase) ? walkPhase : undefined,
          moving,
          forceField,
          swordSwing,
          health: health !== undefined && Number.isFinite(health) ? health : undefined,
          equippedTool: equippedTool && equippedTool.toLowerCase() !== 'none' ? equippedTool : '',
        });
      }
    }
    return out;
  }

  function normalizeLiveDynParts(raw: unknown): LiveDynPart[] {
    if (!Array.isArray(raw)) return [];
    const out: LiveDynPart[] = [];
    for (let i = 0; i < raw.length; i++) {
      const p = raw[i];
      if (p && typeof p === 'object') {
        const obj = p as Record<string, unknown>;
        const id = Number(obj.id || i + 1);
        const name = String(obj.name || '').trim() || `Part${id > 0 ? ` #${id}` : ''}`;
        const className = obj.className ? String(obj.className) : '';
        const rgbArr = Array.isArray(obj.rgb) ? obj.rgb : null;
        const r = rgbArr && rgbArr.length >= 3 ? Number(rgbArr[0]) : Number(obj.r ?? 163);
        const g = rgbArr && rgbArr.length >= 3 ? Number(rgbArr[1]) : Number(obj.g ?? 162);
        const b = rgbArr && rgbArr.length >= 3 ? Number(rgbArr[2]) : Number(obj.b ?? 165);
        const prevYaw =
          typeof obj.yaw === 'number' && Number.isFinite(obj.yaw)
            ? obj.yaw
            : (liveDynParts.find((lp) => lp.id === id)?.yaw ?? 0);
        out.push({
          id,
          name,
          className,
          x: Number(obj.x ?? 0),
          y: Number(obj.y ?? 0),
          z: Number(obj.z ?? 0),
          sx: Number(obj.sx ?? 4),
          sy: Number(obj.sy ?? 1),
          sz: Number(obj.sz ?? 2),
          r: Number.isFinite(r) ? Math.max(0, Math.min(255, Math.round(r))) : 163,
          g: Number.isFinite(g) ? Math.max(0, Math.min(255, Math.round(g))) : 162,
          b: Number.isFinite(b) ? Math.max(0, Math.min(255, Math.round(b))) : 165,
          anchored: Boolean(obj.anchored),
          canCollide: obj.canCollide === undefined ? true : Boolean(obj.canCollide),
          shape: Number(obj.shape ?? 1),
          yaw: prevYaw,
          material: typeof obj.material === 'string' && obj.material ? obj.material : undefined,
          transparency:
            typeof obj.transparency === 'number' && Number.isFinite(obj.transparency)
              ? Math.max(0, Math.min(1, obj.transparency))
              : undefined,
        });
      }
    }
    return out;
  }

  function rgbToHex(r: number, g: number, b: number): string {
    const h = (v: number) => Math.max(0, Math.min(255, Math.round(v))).toString(16).padStart(2, '0');
    return `#${h(r)}${h(g)}${h(b)}`;
  }

  function hexToRgb(hex: string): { r: number; g: number; b: number } | null {
    const m = /^#?([0-9a-f]{6})$/i.exec(hex.trim());
    if (!m) return null;
    const n = parseInt(m[1], 16);
    return { r: (n >> 16) & 255, g: (n >> 8) & 255, b: n & 255 };
  }

  function fmtNum(v: number): string {
    if (!Number.isFinite(v)) return '0';
    return Number(v.toFixed(2)).toString();
  }

  function parseVec3(raw: string): [number, number, number] | null {
    const parts = raw
      .split(/[,\s]+/)
      .map((s) => s.trim())
      .filter(Boolean)
      .map(Number);
    if (parts.length !== 3 || parts.some((n) => !Number.isFinite(n))) return null;
    return [parts[0], parts[1], parts[2]];
  }

  async function pollLiveRoom(): Promise<void> {
    if (!playMode || !liveRoomId || livePollInFlight) return;
    const bridgeAgeMs = lastBridgeSnapshotAt > 0 ? performance.now() - lastBridgeSnapshotAt : Infinity;
    if (playContextMode === 'Client' && bridgeAgeMs < 500) return;
    if (bridgeAgeMs < 250) return;
    livePollInFlight = true;
    const roomId = liveRoomId;
    const seq = ++livePollSeq;
    const t0 = performance.now();
    try {
      const resp = await fetch(`/rcc/rooms/${encodeURIComponent(roomId)}`, {
        credentials: 'include',
        headers: { Accept: 'application/json' },
      });
      if (!resp.ok || !playMode || seq !== livePollSeq || roomId !== liveRoomId) return;
      lastPollRttMs = Math.max(0, Math.round(performance.now() - t0));
      const data = await resp.json();
      if (!playMode || seq !== livePollSeq || roomId !== liveRoomId) return;
      const nextPlayers = normalizeLivePlayers(data?.players);
      const nextDynParts = normalizeLiveDynParts(data?.dynParts);
      applyIncomingSnapshot(nextPlayers, nextDynParts);
      if (debuggerOpen && debuggerTab === 'remote') renderDebuggerDock();
    } catch {
      // ignore transient network errors during snapshot fetch
    } finally {
      livePollInFlight = false;
    }
  }

  async function pollServerConsole(): Promise<void> {
    if (!playMode || !liveRoomId || serverConsolePollInFlight) return;
    const now = performance.now();
    if (now - lastServerConsolePollAt < 400) return;
    lastServerConsolePollAt = now;
    serverConsolePollInFlight = true;
    const roomId = liveRoomId;
    const seq = livePollSeq;
    const since = lastServerConsoleSeq;
    try {
      const resp = await fetch(
        `/rcc/rooms/${encodeURIComponent(roomId)}/console?since=${encodeURIComponent(String(since))}`,
        {
          credentials: 'same-origin',
          headers: { Accept: 'application/json' },
        },
      );
      if (!resp.ok || !playMode || seq !== livePollSeq || roomId !== liveRoomId) return;
      const data = await resp.json().catch(() => null);
      if (!playMode || seq !== livePollSeq || roomId !== liveRoomId || !data) return;
      const lines: unknown[] = Array.isArray(data)
        ? data
        : Array.isArray(data.lines)
          ? data.lines
          : [];
      for (const raw of lines) {
        if (!raw || typeof raw !== 'object') continue;
        const item = raw as { seq?: unknown; level?: unknown; msg?: unknown };
        const lineSeq = Number(item.seq);
        if (Number.isFinite(lineSeq) && lineSeq > lastServerConsoleSeq) {
          lastServerConsoleSeq = lineSeq;
        }
        const msg = typeof item.msg === 'string' ? item.msg : String(item.msg ?? '');
        if (!msg) continue;
        const lvl = String(item.level || 'info').toLowerCase();
        const prefix =
          lvl === 'error'
            ? '[Server:ERROR]'
            : lvl === 'warn' || lvl === 'warning'
              ? '[Server:WARN]'
              : '[Server]';
        logOutput(`${prefix} ${msg}`);
      }
      const nextSeq = Number(data?.nextSeq ?? data?.lastSeq);
      if (Number.isFinite(nextSeq) && nextSeq > lastServerConsoleSeq) {
        lastServerConsoleSeq = nextSeq;
      }
    } catch {
      // ignore transient network errors during console polling
    } finally {
      serverConsolePollInFlight = false;
    }
  }

  async function ensureLiveRoomForSpawn(): Promise<string> {
    if (liveRoomId) return liveRoomId;
    const placeTitle = state?.placeTitle || 'Baseplate';
    try {
      const resp = await fetch('/rcc/rooms', {
        method: 'POST',
        credentials: 'include',
        headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
        body: JSON.stringify({ place: placeTitle, title: placeTitle, isPrivate: true }),
      });
      if (resp.ok) {
        const j = await resp.json().catch(() => null);
        const rid = String(j?.id || j?.roomId || '').trim();
        if (rid) {
          liveRoomId = rid;
          lastServerConsoleSeq = 0;
          lastServerConsolePollAt = 0;
          return rid;
        }
      }
    } catch {
      // handled by caller fallback
    }
    return '';
  }

  async function spawnLivePart(opts?: {
    name?: string;
    x?: number;
    y?: number;
    z?: number;
    sx?: number;
    sy?: number;
    sz?: number;
    r?: number;
    g?: number;
    b?: number;
    anchored?: boolean;
    shape?: number;
    nearPlayer?: boolean;
    material?: string;
    transparency?: number;
    recordUndo?: boolean;
  }): Promise<void> {
    let roomId = await ensureLiveRoomForSpawn();
    const payload: Record<string, unknown> = {
      name: opts?.name ?? 'Part',
      sx: opts?.sx ?? 4,
      sy: opts?.sy ?? 1,
      sz: opts?.sz ?? 2,
      r: opts?.r ?? 163,
      g: opts?.g ?? 162,
      b: opts?.b ?? 165,
      anchored: opts?.anchored ?? false,
      shape: opts?.shape ?? 1,
      nearPlayer: opts?.nearPlayer ?? true,
    };
    if (opts?.x !== undefined) payload.x = opts.x;
    if (opts?.y !== undefined) payload.y = opts.y;
    if (opts?.z !== undefined) payload.z = opts.z;
    if (opts?.material !== undefined) payload.material = opts.material;
    if (opts?.transparency !== undefined) payload.transparency = opts.transparency;
    if (!roomId) {
      dispatchEvent(24, 0, String(payload.name || 'Part'));
      logOutput(`Spawned "${String(payload.name || 'Part')}" locally (no active RCC room).`);
      return;
    }
    try {
      let resp = await fetch(`/rcc/rooms/${encodeURIComponent(roomId)}/spawn`, {
        method: 'POST',
        credentials: 'include',
        headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
        body: JSON.stringify(payload),
      });
      if (resp.status === 404) {
        liveRoomId = '';
        const freshRoomId = await ensureLiveRoomForSpawn();
        if (freshRoomId) {
          roomId = freshRoomId;
          resp = await fetch(`/rcc/rooms/${encodeURIComponent(roomId)}/spawn`, {
            method: 'POST',
            credentials: 'include',
            headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
            body: JSON.stringify(payload),
          });
        }
      }
      if (!resp.ok) {
        const body = await resp.text().catch(() => '');
        const detail = body.trim().slice(0, 100);
        dispatchEvent(24, 0, String(payload.name || 'Part'));
        logOutput(`Spawn Part fallback (HTTP ${resp.status}${detail ? ` ${detail}` : ''}): created locally.`);
        return;
      }
      const resJson = await resp.json().catch(() => null);
      const newId = Number(resJson?.id ?? resJson?.partId ?? 0);
      if (newId > 0 && Number.isFinite(newId)) {
        selectedLivePartId = newId;
        if (opts?.recordUndo !== false) {
          liveUndoStack.push({ kind: 'spawn', partId: newId, next: { ...payload } });
          if (liveUndoStack.length > 64) liveUndoStack.shift();
          liveRedoStack.length = 0;
        }
      }
      sendBridgeMessage('spawn_part', {
        partId: newId > 0 ? newId : undefined,
        part: { ...payload, ...(newId > 0 ? { id: newId } : {}) },
      });
      await pollLiveRoom();
      if (state) {
        renderExplorer(state);
        renderProperties(state);
      }
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      logOutput(`Spawn Part error: ${msg}`);
    }
  }

  async function updateLivePart(
    partId: number,
    patch: Record<string, unknown>,
    recordUndo = true,
  ): Promise<void> {
    if (!liveRoomId) return;
    const roomId = liveRoomId;
    const existingForUndo = liveDynParts.find((p) => p.id === partId);
    const prevSnapshot: Record<string, unknown> | undefined = existingForUndo
      ? {
          name: existingForUndo.name,
          x: existingForUndo.x,
          y: existingForUndo.y,
          z: existingForUndo.z,
          sx: existingForUndo.sx,
          sy: existingForUndo.sy,
          sz: existingForUndo.sz,
          r: existingForUndo.r,
          g: existingForUndo.g,
          b: existingForUndo.b,
          anchored: existingForUndo.anchored,
          canCollide: existingForUndo.canCollide,
          yaw: existingForUndo.yaw,
          material: existingForUndo.material,
          transparency: existingForUndo.transparency,
        }
      : undefined;
    try {
      const resp = await fetch(
        `/rcc/rooms/${encodeURIComponent(roomId)}/parts/${encodeURIComponent(String(partId))}`,
        {
          method: 'POST',
          credentials: 'include',
          headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
          body: JSON.stringify(patch),
        },
      );
      if (!resp.ok) {
        const body = await resp.text().catch(() => '');
        const detail = body.trim().slice(0, 100);
        logOutput(`Update Part #${partId} failed: HTTP ${resp.status}${detail ? ` ${detail}` : ''}`);
        return;
      }
      if (recordUndo && prevSnapshot) {
        const prevDiff: Record<string, unknown> = {};
        for (const k of Object.keys(patch)) {
          if (k in prevSnapshot) prevDiff[k] = prevSnapshot[k];
        }
        liveUndoStack.push({ kind: 'update', partId, prev: prevDiff, next: { ...patch } });
        if (liveUndoStack.length > 64) liveUndoStack.shift();
        liveRedoStack.length = 0;
      }
      const idx = liveDynParts.findIndex((p) => p.id === partId);
      if (idx >= 0) {
        const cur = liveDynParts[idx];
        liveDynParts[idx] = {
          ...cur,
          name: typeof patch.name === 'string' ? patch.name : cur.name,
          x: typeof patch.x === 'number' ? patch.x : cur.x,
          y: typeof patch.y === 'number' ? patch.y : cur.y,
          z: typeof patch.z === 'number' ? patch.z : cur.z,
          sx: typeof patch.sx === 'number' ? patch.sx : cur.sx,
          sy: typeof patch.sy === 'number' ? patch.sy : cur.sy,
          sz: typeof patch.sz === 'number' ? patch.sz : cur.sz,
          r: typeof patch.r === 'number' ? patch.r : cur.r,
          g: typeof patch.g === 'number' ? patch.g : cur.g,
          b: typeof patch.b === 'number' ? patch.b : cur.b,
          anchored: typeof patch.anchored === 'boolean' ? patch.anchored : cur.anchored,
          canCollide: typeof patch.canCollide === 'boolean' ? patch.canCollide : cur.canCollide,
          yaw: typeof patch.yaw === 'number' ? patch.yaw : cur.yaw,
          material: typeof patch.material === 'string' ? patch.material : cur.material,
          transparency: typeof patch.transparency === 'number' ? Math.max(0, Math.min(1, patch.transparency)) : cur.transparency,
        };
      }
      viewportDirty = true;
      glViewport.markDirty();
      sendBridgeMessage('set_prop', { partId, patch, serverApplied: true });
      if (state) {
        renderExplorer(state);
        renderProperties(state);
      }
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      logOutput(`Update Part #${partId} error: ${msg}`);
    }
  }

  let liveDragFlushTimer: number | null = null;
  const pendingLiveDragPatches = new Map<number, Record<string, unknown>>();

  function scheduleLivePartUpdate(partId: number, patch: Record<string, unknown>): void {
    const prev = pendingLiveDragPatches.get(partId) || {};
    pendingLiveDragPatches.set(partId, { ...prev, ...patch });
    if (liveDragFlushTimer !== null) return;
    liveDragFlushTimer = window.setTimeout(() => {
      liveDragFlushTimer = null;
      const entries = Array.from(pendingLiveDragPatches.entries());
      pendingLiveDragPatches.clear();
      for (const [id, mergedPatch] of entries) {
        void updateLivePart(id, mergedPatch);
      }
    }, 50);
  }

  let sceneOverlayVersion = 0;
  let lastSceneOverlayKey = '';
  const lastSyncedDecalPartIds = new Set<number>();

  function parseOverlayVec3(raw: unknown): [number, number, number] | undefined {
    if (Array.isArray(raw) && raw.length >= 3) {
      const a = Number(raw[0]);
      const b = Number(raw[1]);
      const c = Number(raw[2]);
      if (Number.isFinite(a) && Number.isFinite(b) && Number.isFinite(c)) return [a, b, c];
    }
    if (typeof raw === 'string') {
      const nums = raw
        .split(',')
        .map((s) => Number(s.trim()))
        .filter((n) => Number.isFinite(n));
      if (nums.length >= 3) return [nums[0], nums[1], nums[2]];
    }
    return undefined;
  }

  function normalizeDecalFaceName(raw: unknown): StudioDecalFace {
    const s = String(raw ?? 'Front').trim().toLowerCase();
    if (s === 'back' || s === '2') return 'Back';
    if (s === 'left' || s === '3') return 'Left';
    if (s === 'right' || s === '0') return 'Right';
    if (s === 'top' || s === '1') return 'Top';
    if (s === 'bottom' || s === '4') return 'Bottom';
    return 'Front';
  }

  function faceToDirection(face: StudioDecalFace): [number, number, number] {
    switch (face) {
      case 'Back': return [0, 0, 1];
      case 'Left': return [-1, 0, 0];
      case 'Right': return [1, 0, 0];
      case 'Top': return [0, 1, 0];
      case 'Bottom': return [0, -1, 0];
      default: return [0, 0, -1];
    }
  }

  function normalizeTextureAssetUrl(raw: unknown): string {
    const s = String(raw ?? '').trim();
    if (!s) return '';
    const m = /^rbxassetid:\/\/(\d+)/i.exec(s);
    if (m) return `/v1/asset/?id=${m[1]}`;
    if (/^(https?:\/\/|\/|data:)/i.test(s)) return s;
    if (/^\d+$/.test(s)) return `/v1/asset/?id=${s}`;
    return '';
  }

  function isConstraintExplorerClass(className: string): boolean {
    return (
      className === 'Weld' ||
      className === 'WeldConstraint' ||
      className === 'Motor6D' ||
      className === 'Snap' ||
      className === 'Attachment' ||
      className.endsWith('Constraint')
    );
  }

  function syncSceneOverlaysToViewport(st: StudioUiState): void {
    const explorer = Array.isArray(st.explorer) ? st.explorer : [];
    const parts = Array.isArray(st.parts) ? st.parts : [];
    const key = `${sceneOverlayVersion}|${explorer.length}|${parts.length}`;
    if (key === lastSceneOverlayKey) return;
    lastSceneOverlayKey = key;

    const partById = new Map<number, StudioPart>();
    const partByName = new Map<string, StudioPart>();
    for (const p of parts) {
      partById.set(p.id, p);
      if (p.name && !partByName.has(p.name)) partByName.set(p.name, p);
    }
    const parentById = new Map<number, number>();
    for (const n of explorer) {
      parentById.set(n.id, n.parentId);
    }

    const findAncestorPart = (startId: number): StudioPart | null => {
      let cur = startId;
      let guard = 0;
      while (cur > 0 && guard++ < 16) {
        const hit = partById.get(cur);
        if (hit) return hit;
        cur = parentById.get(cur) || 0;
      }
      return null;
    };

    const resolvePartRef = (ref: unknown): number => {
      if (typeof ref === 'number' && Number.isFinite(ref) && partById.has(ref)) return ref;
      if (typeof ref === 'string') {
        const trimmed = ref.trim();
        if (!trimmed) return 0;
        const asNum = Number(trimmed);
        if (Number.isFinite(asNum) && partById.has(asNum)) return asNum;
        const byName = partByName.get(trimmed);
        if (byName) return byName.id;
      }
      return 0;
    };

    const lights: StudioSceneLight[] = [];
    const constraints: StudioConstraintLink[] = [];
    const decalsByPart = new Map<number, StudioPartDecalSpec[]>();

    for (const node of explorer) {
      const cls = node.className || '';
      const rec = propOverlayStore.get(node.id);
      const anyNode = node as unknown as Record<string, unknown>;

      if (cls === 'PointLight' || cls === 'SpotLight') {
        const host = findAncestorPart(node.parentId);
        const colorRaw = rec?.Color ?? '#ffffff';
        const rgb = typeof colorRaw === 'string' ? parseHexColor(colorRaw) : null;
        const brightness = Number(rec?.Brightness ?? 1);
        const range = Number(rec?.Range ?? (cls === 'SpotLight' ? 16 : 8));
        const enabled = rec?.Disabled === true ? false : rec?.Enabled !== false;
        const light: StudioSceneLight = {
          kind: cls,
          x: host ? host.x : 0,
          y: host ? host.y : 8,
          z: host ? host.z : 0,
          r: rgb ? rgb.r / 255 : 1,
          g: rgb ? rgb.g / 255 : 1,
          b: rgb ? rgb.b / 255 : 1,
          brightness: Number.isFinite(brightness) ? brightness : 1,
          range: Number.isFinite(range) ? range : cls === 'SpotLight' ? 16 : 8,
          enabled,
        };
        if (cls === 'SpotLight') {
          const [dx, dy, dz] = faceToDirection(normalizeDecalFaceName(rec?.Face ?? 'Front'));
          light.dx = dx;
          light.dy = dy;
          light.dz = dz;
          const angle = Number(rec?.Angle ?? 90);
          light.angleDeg = Number.isFinite(angle) ? angle : 90;
        }
        lights.push(light);
      } else if (isConstraintExplorerClass(cls)) {
        const p0 =
          resolvePartRef(rec?.Part0 ?? anyNode.part0Id ?? anyNode.Part0) ||
          (partById.has(node.parentId) ? node.parentId : 0);
        const p1 = resolvePartRef(rec?.Part1 ?? anyNode.part1Id ?? anyNode.Part1);
        if (p0 > 0) {
          constraints.push({
            id: node.id,
            kind: cls,
            part0Id: p0,
            part1Id: p1 > 0 ? p1 : undefined,
            c0: parseOverlayVec3(rec?.C0 ?? anyNode.c0),
            c1: parseOverlayVec3(rec?.C1 ?? anyNode.c1),
            enabled: rec?.Disabled === true ? false : rec?.Enabled !== false,
          });
        }
      } else if (cls === 'Decal' || cls === 'Texture') {
        const host = partById.get(node.parentId);
        if (!host) continue;
        const textureUrl = normalizeTextureAssetUrl(rec?.Texture ?? rec?.texture ?? anyNode.texture);
        if (!textureUrl) continue;
        const face = normalizeDecalFaceName(rec?.Face ?? rec?.face ?? anyNode.face);
        const trans = Number(rec?.Transparency ?? rec?.transparency ?? 0);
        const spec: StudioPartDecalSpec = {
          face,
          textureUrl,
          transparency: Number.isFinite(trans) ? Math.max(0, Math.min(1, trans)) : 0,
          isTexture: cls === 'Texture',
        };
        if (cls === 'Texture' || rec?.StudsPerTileU !== undefined || rec?.StudsPerTileV !== undefined || rec?.StudsPerTile !== undefined) {
          let tileU = Number(rec?.StudsPerTileU);
          let tileV = Number(rec?.StudsPerTileV);
          if ((!Number.isFinite(tileU) || !Number.isFinite(tileV)) && typeof rec?.StudsPerTile === 'string') {
            const nums = rec.StudsPerTile.split(',').map((s) => Number(s.trim()));
            if (!Number.isFinite(tileU) && Number.isFinite(nums[0])) tileU = nums[0];
            if (!Number.isFinite(tileV) && Number.isFinite(nums[1])) tileV = nums[1];
          }
          spec.studsPerTileU = Number.isFinite(tileU) && tileU > 0 ? tileU : 2;
          spec.studsPerTileV = Number.isFinite(tileV) && tileV > 0 ? tileV : 2;
          const offU = Number(rec?.OffsetStudsU ?? 0);
          const offV = Number(rec?.OffsetStudsV ?? 0);
          spec.offsetStudsU = Number.isFinite(offU) ? offU : 0;
          spec.offsetStudsV = Number.isFinite(offV) ? offV : 0;
        }
        let list = decalsByPart.get(host.id);
        if (!list) {
          list = [];
          decalsByPart.set(host.id, list);
        }
        list.push(spec);
      }
    }

    glViewport.setSceneLights?.(lights);
    glViewport.setConstraintLinks?.(constraints);
    glViewport.setLightingOverrides?.(buildLightingOverridesFromState(st));

    for (const oldId of lastSyncedDecalPartIds) {
      if (!decalsByPart.has(oldId)) {
        glViewport.setPartDecals?.(oldId, []);
      }
    }
    lastSyncedDecalPartIds.clear();
    for (const [partId, specs] of decalsByPart.entries()) {
      glViewport.setPartDecals?.(partId, specs);
      lastSyncedDecalPartIds.add(partId);
    }
  }

  function buildLightingOverridesFromState(st: StudioUiState): StudioLightingOverrides | null {
    const explorer = st.explorer || [];
    const lightingNode = explorer.find((n) => n.className === 'Lighting');
    if (!lightingNode) return null;
    const numFrom = (r: Record<string, unknown> | undefined, k: string): number | undefined => {
      if (!r) return undefined;
      const v = r[k];
      if (v === undefined || v === null || v === '') return undefined;
      const n = Number(v);
      return Number.isFinite(n) ? n : undefined;
    };
    const colorFrom = (r: Record<string, unknown> | undefined, k: string): [number, number, number] | undefined => {
      if (!r) return undefined;
      const v = r[k];
      if (typeof v === 'string') {
        const parsed = parseHexColor(v);
        if (parsed) return [parsed.r / 255, parsed.g / 255, parsed.b / 255];
      } else if (Array.isArray(v) && v.length === 3) {
        const cr = Number(v[0]);
        const cg = Number(v[1]);
        const cb = Number(v[2]);
        if (Number.isFinite(cr) && Number.isFinite(cg) && Number.isFinite(cb)) {
          const scale = cr > 1 || cg > 1 || cb > 1 ? 1 / 255 : 1;
          return [cr * scale, cg * scale, cb * scale];
        }
      }
      return undefined;
    };
    const overrides: StudioLightingOverrides = {};
    const rec = propOverlayStore.get(lightingNode.id);
    if (rec) {
      const lightingPatch: NonNullable<StudioLightingOverrides['lighting']> = {};
      const brightness = numFrom(rec, 'Brightness');
      if (brightness !== undefined) lightingPatch.brightness = brightness;
      const clockTime = numFrom(rec, 'ClockTime');
      if (clockTime !== undefined) lightingPatch.clockTime = clockTime;
      const ambient = colorFrom(rec, 'Ambient');
      if (ambient) lightingPatch.ambient = ambient;
      const outdoorAmbient = colorFrom(rec, 'OutdoorAmbient');
      if (outdoorAmbient) lightingPatch.outdoorAmbient = outdoorAmbient;
      if (typeof rec.GlobalShadows === 'boolean') lightingPatch.globalShadows = rec.GlobalShadows;
      const shadowSoftness = numFrom(rec, 'ShadowSoftness');
      if (shadowSoftness !== undefined) lightingPatch.shadowSoftness = shadowSoftness;
      const fogStart = numFrom(rec, 'FogStart');
      if (fogStart !== undefined) lightingPatch.fogStart = fogStart;
      const fogEnd = numFrom(rec, 'FogEnd');
      if (fogEnd !== undefined) lightingPatch.fogEnd = fogEnd;
      const fogColor = colorFrom(rec, 'FogColor');
      if (fogColor) lightingPatch.fogColor = fogColor;
      const exposureCompensation = numFrom(rec, 'ExposureCompensation');
      if (exposureCompensation !== undefined) lightingPatch.exposureCompensation = exposureCompensation;
      const geographicLatitude = numFrom(rec, 'GeographicLatitude');
      if (geographicLatitude !== undefined) lightingPatch.geographicLatitude = geographicLatitude;
      const envDiffuse = numFrom(rec, 'EnvironmentDiffuseScale');
      if (envDiffuse !== undefined) lightingPatch.environmentDiffuseScale = envDiffuse;
      const envSpecular = numFrom(rec, 'EnvironmentSpecularScale');
      if (envSpecular !== undefined) lightingPatch.environmentSpecularScale = envSpecular;
      const colorShiftTop = colorFrom(rec, 'ColorShift_Top');
      if (colorShiftTop) lightingPatch.colorShiftTop = colorShiftTop;
      const colorShiftBottom = colorFrom(rec, 'ColorShift_Bottom');
      if (colorShiftBottom) lightingPatch.colorShiftBottom = colorShiftBottom;
      if (typeof rec.Technology === 'string' && rec.Technology.length > 0) {
        lightingPatch.technology = rec.Technology as NonNullable<StudioLightingOverrides['lighting']>['technology'];
      }
      if (Object.keys(lightingPatch).length > 0) overrides.lighting = lightingPatch;
    }

    for (const child of explorer) {
      if (child.parentId !== lightingNode.id) continue;
      const cr = propOverlayStore.get(child.id);
      if (child.className === 'Atmosphere' && !overrides.atmosphere) {
        const atmo: NonNullable<StudioLightingOverrides['atmosphere']> = { enabled: true };
        const density = numFrom(cr, 'Density');
        if (density !== undefined) atmo.density = density;
        const offset = numFrom(cr, 'Offset');
        if (offset !== undefined) atmo.offset = offset;
        const glare = numFrom(cr, 'Glare');
        if (glare !== undefined) atmo.glare = glare;
        const haze = numFrom(cr, 'Haze');
        if (haze !== undefined) atmo.haze = haze;
        const col = colorFrom(cr, 'Color');
        if (col) atmo.color = col;
        const decay = colorFrom(cr, 'Decay');
        if (decay) atmo.decay = decay;
        overrides.atmosphere = atmo;
      } else if (child.className === 'BloomEffect' && !overrides.bloom) {
        overrides.bloom = {
          enabled: typeof cr?.Enabled === 'boolean' ? cr.Enabled : true,
          ...(numFrom(cr, 'Intensity') !== undefined ? { intensity: numFrom(cr, 'Intensity') } : {}),
          ...(numFrom(cr, 'Size') !== undefined ? { size: numFrom(cr, 'Size') } : {}),
          ...(numFrom(cr, 'Threshold') !== undefined ? { threshold: numFrom(cr, 'Threshold') } : {}),
        };
      } else if (child.className === 'BlurEffect' && !overrides.blur) {
        overrides.blur = {
          enabled: typeof cr?.Enabled === 'boolean' ? cr.Enabled : true,
          ...(numFrom(cr, 'Size') !== undefined ? { size: numFrom(cr, 'Size') } : {}),
        };
      } else if (child.className === 'ColorCorrectionEffect' && !overrides.colorCorrection) {
        const tint = colorFrom(cr, 'TintColor');
        overrides.colorCorrection = {
          enabled: typeof cr?.Enabled === 'boolean' ? cr.Enabled : true,
          ...(numFrom(cr, 'Brightness') !== undefined ? { brightness: numFrom(cr, 'Brightness') } : {}),
          ...(numFrom(cr, 'Contrast') !== undefined ? { contrast: numFrom(cr, 'Contrast') } : {}),
          ...(numFrom(cr, 'Saturation') !== undefined ? { saturation: numFrom(cr, 'Saturation') } : {}),
          ...(tint ? { tintColor: tint } : {}),
        };
      } else if (child.className === 'DepthOfFieldEffect' && !overrides.depthOfField) {
        overrides.depthOfField = {
          enabled: typeof cr?.Enabled === 'boolean' ? cr.Enabled : true,
          ...(numFrom(cr, 'FocusDistance') !== undefined ? { focusDistance: numFrom(cr, 'FocusDistance') } : {}),
          ...(numFrom(cr, 'InFocusRadius') !== undefined ? { inFocusRadius: numFrom(cr, 'InFocusRadius') } : {}),
          ...(numFrom(cr, 'NearIntensity') !== undefined ? { nearIntensity: numFrom(cr, 'NearIntensity') } : {}),
          ...(numFrom(cr, 'FarIntensity') !== undefined ? { farIntensity: numFrom(cr, 'FarIntensity') } : {}),
        };
      } else if (child.className === 'SunRaysEffect' && !overrides.sunRays) {
        overrides.sunRays = {
          enabled: typeof cr?.Enabled === 'boolean' ? cr.Enabled : true,
          ...(numFrom(cr, 'Intensity') !== undefined ? { intensity: numFrom(cr, 'Intensity') } : {}),
          ...(numFrom(cr, 'Spread') !== undefined ? { spread: numFrom(cr, 'Spread') } : {}),
        };
      }
    }
    return Object.keys(overrides).length > 0 ? overrides : null;
  }

  let transformGizmoActive = false;
  const r6CompositTexCache = new Map<string, string>();
  const r6CompositTexInflight = new Set<string>();

  function loadCorsImage(url: string): Promise<HTMLImageElement | null> {
    return new Promise((resolve) => {
      const img = new Image();
      img.crossOrigin = 'anonymous';
      img.onload = () => resolve(img);
      img.onerror = () => resolve(null);
      img.src = url;
    });
  }

  function resolveR6CompositTextureUrl(
    partName: string,
    templateUrl: string | undefined,
    bodyRgb: [number, number, number],
    tshirtUrl?: string,
    pantsUrl?: string,
  ): string | undefined {
    if (!templateUrl && !tshirtUrl && !pantsUrl) return undefined;
    const key = `v2|${partName}|${templateUrl || ''}|${tshirtUrl || ''}|${pantsUrl || ''}|${bodyRgb[0]},${bodyRgb[1]},${bodyRgb[2]}`;
    const cached = r6CompositTexCache.get(key);
    if (cached) return cached;
    if (r6CompositTexInflight.has(key)) return undefined;
    r6CompositTexInflight.add(key);
    void (async () => {
      try {
        const [tplImg, tsImg, pantsImg] = await Promise.all([
          templateUrl ? loadCorsImage(templateUrl) : Promise.resolve(null),
          tshirtUrl ? loadCorsImage(tshirtUrl) : Promise.resolve(null),
          pantsUrl ? loadCorsImage(pantsUrl) : Promise.resolve(null),
        ]);
        const expectedAny = Boolean(templateUrl || tshirtUrl || pantsUrl);
        const loadedAny = Boolean(tplImg || tsImg || pantsImg);
        if (expectedAny && !loadedAny) {
          return;
        }
        const W = 1024;
        const H = 512;
        const c = document.createElement('canvas');
        c.width = W;
        c.height = H;
        const ctx = c.getContext('2d');
        if (!ctx) return;
        ctx.fillStyle = `rgb(${bodyRgb[0]}, ${bodyRgb[1]}, ${bodyRgb[2]})`;
        ctx.fillRect(0, 0, W, H);

        // Fill full 1024x512 sheet seamlessly (no narrow 12% columns or 2px template gaps).
        const drawTorsoSheet = (img: HTMLImageElement): void => {
          ctx.drawImage(img, 231, 74, 128, 128, 0, 0, 512, 256);
          ctx.drawImage(img, 427, 74, 128, 128, 0, 256, 512, 256);
          ctx.drawImage(img, 165, 74, 64, 128, 512, 0, 256, 256);
          ctx.drawImage(img, 361, 74, 64, 128, 768, 0, 256, 256);
          ctx.drawImage(img, 165, 74, 64, 128, 512, 256, 256, 256);
          ctx.drawImage(img, 361, 74, 64, 128, 768, 256, 256, 256);
        };

        if (partName === 'Torso') {
          if (pantsImg && pantsImg.naturalWidth >= 300 && pantsImg.naturalHeight >= 300) {
            drawTorsoSheet(pantsImg);
          }
          if (tplImg && tplImg.naturalWidth >= 300 && tplImg.naturalHeight >= 300) {
            drawTorsoSheet(tplImg);
          }
          if (tsImg && tsImg.naturalWidth > 0) {
            ctx.drawImage(tsImg, 64, 32, 384, 192);
          }
        } else if (tplImg && tplImg.naturalWidth >= 300 && tplImg.naturalHeight >= 300) {
          const isLeft = partName.startsWith('Left');
          const xs = isLeft ? [308, 374, 440, 506] : [19, 85, 151, 217];
          for (let fi = 0; fi < 4; fi++) {
            ctx.drawImage(tplImg, xs[fi], 355, 64, 128, fi * 256, 0, 256, 256);
            ctx.drawImage(tplImg, xs[fi], 355, 64, 128, fi * 256, 256, 256, 256);
          }
        }
        const dataUrl = c.toDataURL('image/png');
        r6CompositTexCache.set(key, dataUrl);
        viewportDirty = true;
        glViewport.markDirty();
      } catch {
        // leave uncached so next update can retry
      } finally {
        r6CompositTexInflight.delete(key);
      }
    })();
    return undefined;
  }

  function mapDynShapeToClassName(shape: number | undefined, fallback: string): string {
    if (shape === 0) return 'Sphere';
    if (shape === 2) return 'Cylinder';
    if (shape === 3) return 'WedgePart';
    if (shape === 4) return 'CornerWedgePart';
    return fallback || 'Part';
  }

  function buildRenderStateForViewport(st: StudioUiState): StudioUiState {
    syncSceneOverlaysToViewport(st);
    const baseState = transformGizmoActive ? { ...st, gizmoTool: 4 } : st;
    if (!playMode || playContextMode !== 'Server') {
      return baseState;
    }
    if (livePlayers.length === 0) {
      seedProvisionalPlayerIfEmpty();
    }
    if (liveDynParts.length === 0 && livePlayers.length === 0) {
      return baseState;
    }
    const baseParts = Array.isArray(baseState.parts) ? baseState.parts : [];
    const merged: StudioPart[] = baseParts.map((p) => ({ ...p }));
    const idxById = new Map<number, number>();
    for (let i = 0; i < merged.length; i++) idxById.set(merged[i].id, i);
    for (const lp of liveDynParts) {
      const dpInterp = liveDynPartInterpMap.get(lp.id);
      const px = dpInterp ? dpInterp.x : lp.x;
      const py = dpInterp ? dpInterp.y : lp.y;
      const pz = dpInterp ? dpInterp.z : lp.z;
      const pyaw = dpInterp ? dpInterp.yaw : lp.yaw;
      const existingIdx = idxById.get(lp.id);
      const isLiveSpawn = lp.className === 'SpawnLocation' || (!lp.className && lp.name === 'SpawnLocation');
      const dupSpawnIdx =
        existingIdx === undefined && isLiveSpawn
          ? merged.findIndex((p) => p.className === 'SpawnLocation')
          : -1;
      const targetIdx = existingIdx !== undefined ? existingIdx : dupSpawnIdx;
      const mappedClassName = isLiveSpawn
        ? 'SpawnLocation'
        : mapDynShapeToClassName(lp.shape, lp.className || 'Part');
      if (targetIdx >= 0) {
        const cur = merged[targetIdx];
        merged[targetIdx] = {
          ...cur,
          name: lp.name || cur.name,
          className:
            cur.className === 'SpawnLocation' || isLiveSpawn
              ? 'SpawnLocation'
              : mappedClassName || cur.className,
          x: px,
          y: py,
          z: pz,
          sx: lp.sx,
          sy: lp.sy,
          sz: lp.sz,
          ry: pyaw !== undefined ? (pyaw * 180) / Math.PI : cur.ry,
          r: lp.r,
          g: lp.g,
          b: lp.b,
          anchored: lp.anchored,
          canCollide: lp.canCollide,
          material: lp.material ?? cur.material,
          transparency: lp.transparency ?? cur.transparency,
        };
      } else {
        idxById.set(lp.id, merged.length);
        merged.push({
          id: lp.id,
          name: lp.name || `Part_${lp.id}`,
          className: mappedClassName,
          x: px,
          y: py,
          z: pz,
          sx: lp.sx,
          sy: lp.sy,
          sz: lp.sz,
          ry: pyaw !== undefined ? (pyaw * 180) / Math.PI : 0,
          r: lp.r,
          g: lp.g,
          b: lp.b,
          anchored: lp.anchored,
          canCollide: lp.canCollide,
          material: lp.material,
          transparency: lp.transparency,
        });
      }
    }
    const nextAvatarPartIds = new Set<number>();
    const nextAvatarDecalIds = new Set<number>();
    const usedPlayerSlots = new Set<number>();
    for (let idx = 0; idx < livePlayers.length; idx++) {
      const lp = livePlayers[idx];
      const app = ensureAvatarAppearance(lp);
      const bc = app ? app.bodyColors : DEFAULT_BODY_COLORS;
      const headRgb = brickColorIdToRgb(bc.headColorId, [163, 162, 165]);
      const torsoRgb = brickColorIdToRgb(bc.torsoColorId, [13, 105, 172]);
      const lArmRgb = brickColorIdToRgb(bc.leftArmColorId, headRgb);
      const rArmRgb = brickColorIdToRgb(bc.rightArmColorId, headRgb);
      const lLegRgb = brickColorIdToRgb(bc.leftLegColorId, [99, 95, 98]);
      const rLegRgb = brickColorIdToRgb(bc.rightLegColorId, [99, 95, 98]);

      const stableKey =
        lp.sessionId !== undefined
          ? `s:${lp.sessionId}`
          : lp.accountId !== undefined
            ? `a:${lp.accountId}`
            : lp.slot !== undefined
              ? `l:${lp.slot}`
              : `n:${lp.label}`;
      let hash = 2166136261;
      for (let i = 0; i < stableKey.length; i++) {
        hash ^= stableKey.charCodeAt(i);
        hash = Math.imul(hash, 16777619);
      }
      let slotIdx = (hash >>> 0) % 30000;
      while (usedPlayerSlots.has(slotIdx)) {
        slotIdx = (slotIdx + 1) % 30000;
      }
      usedPlayerSlots.add(slotIdx);
      const basePlayerPartId = 900000 + slotIdx * 28;
      const interp = getInterpolatedLivePlayer(lp, idx);
      const yaw = interp.yaw;
      const yawDeg = (yaw * 180) / Math.PI;
      const cosY = Math.cos(yaw);
      const sinY = Math.sin(yaw);

      // Clamp renderY smoothly for surfaces strictly below the torso center (no ceiling lifts).
      let renderY = interp.y;
      let highestSurfY: number | null = null;
      for (let bi = 0; bi < baseParts.length; bi++) {
        const bp = baseParts[bi];
        if (bp.id >= 900000 || bp.canCollide === false) continue;
        const hx = bp.sx * 0.5 + 0.5;
        const hz = bp.sz * 0.5 + 0.5;
        if (Math.abs(interp.x - bp.x) <= hx && Math.abs(interp.z - bp.z) <= hz) {
          const surfY = bp.y + bp.sy * 0.5;
          const gap = interp.y - surfY;
          if (gap >= 0.25 && gap < 3.0) {
            if (highestSurfY === null || surfY > highestSurfY) highestSurfY = surfY;
          }
        }
      }
      if (highestSurfY !== null) {
        renderY = Math.max(renderY, highestSurfY + 3.0);
      }

      // rcc_rooms.c uses standing HumanoidRootPart center Y = spawn_surface_y + 3.0f.
      // Left/Right Leg are at dy=-2.0 with sy=2.0, so feet sit flush at renderY - 3.0.
      const nowSec = performance.now() / 1000;
      const idleSway = Math.sin(nowSec * 1.9 + idx) * 0.045;
      const idleBob = Math.sin(nowSec * 2.2 + idx) * 0.025;
      const walkAmp = interp.moving ? Math.min(1, Math.max(0.18, interp.speed / 16)) * 0.78 : 0;
      const walkSin = Math.sin(interp.walkPhase);
      const lLegRx = interp.airborne ? 0.25 : -walkSin * walkAmp;
      const rLegRx = interp.airborne ? -0.25 : walkSin * walkAmp;
      const lArmRx = interp.airborne ? 2.85 : walkSin * walkAmp + idleSway;
      const nowMs = performance.now();
      const swingKey = stableKey;
      let swingDeltaRad = 0;
      if (lp.swordSwing) {
        let startMs = swordSwingStartMs.get(swingKey);
        if (startMs === undefined || nowMs - startMs > 320) {
          startMs = nowMs;
          swordSwingStartMs.set(swingKey, startMs);
        }
        const t = Math.max(0, Math.min(1, (nowMs - startMs) / 260));
        swingDeltaRad = -Math.sin(t * Math.PI) * 1.15;
      } else {
        swordSwingStartMs.delete(swingKey);
      }
      const rArmRx = lp.equippedTool
        ? Math.PI * 0.5 + swingDeltaRad
        : interp.airborne
          ? 2.85
          : -walkSin * walkAmp - idleSway;
      const pivotOffset = (dy: number, rx: number, pivotY: number): { oy: number; oz: number } => {
        if (Math.abs(rx) < 1e-4) return { oy: dy, oz: 0 };
        const ry = dy - pivotY;
        return { oy: pivotY + ry * Math.cos(rx), oz: ry * Math.sin(rx) };
      };
      const torsoMeshId = app?.torsoMeshId || 0;
      const isWomanPkg = torsoMeshId === 86499666;
      const isGirlPkg = torsoMeshId === 48474356;
      const isManPkg = torsoMeshId === 86500008;
      const isBoyPkg = torsoMeshId === 376530220;
      const isR20Pkg = torsoMeshId === 27112025;
      const armOx = isWomanPkg ? 0.96 : isGirlPkg ? 1.18 : isManPkg ? 1.48 : isBoyPkg ? 1.24 : isR20Pkg ? 1.38 : 1.5;
      const armPivotY = isWomanPkg ? 0.45 : isGirlPkg ? 0.46 : isBoyPkg ? 0.46 : 0.5;
      const legOx = isWomanPkg ? 0.34 : isGirlPkg ? 0.44 : isManPkg ? 0.52 : isBoyPkg ? 0.46 : isR20Pkg ? 0.50 : 0.5;
      const legDy = isWomanPkg ? -1.62 : isGirlPkg ? -1.78 : isBoyPkg ? -1.84 : isR20Pkg ? -1.92 : -2.0;
      const legPivotY = isWomanPkg ? -0.80 : isGirlPkg ? -0.88 : isBoyPkg ? -0.92 : isR20Pkg ? -0.96 : -1.0;
      const footClearance = isWomanPkg ? 0.38 : isGirlPkg ? 0.22 : isBoyPkg ? 0.16 : isR20Pkg ? 0.08 : 0;
      const charRenderY = renderY - footClearance;
      const lArmP = pivotOffset(0, lArmRx, armPivotY);
      const rArmP = pivotOffset(0, rArmRx, armPivotY);
      const lLegP = pivotOffset(legDy, lLegRx, legPivotY);
      const rLegP = pivotOffset(legDy, rLegRx, legPivotY);

      const limbDefs: Array<{
        name: string;
        ox: number;
        oy: number;
        oz: number;
        rx: number;
        sx: number;
        sy: number;
        sz: number;
        rgb: [number, number, number];
        meshId?: number;
        texId?: number;
        tshirtId?: number;
      }> = [
        { name: 'Head', ox: 0, oy: 1.5 + idleBob, oz: 0, rx: 0, sx: 1.2, sy: 1.2, sz: 1.2, rgb: headRgb, meshId: app?.headMeshId },
        { name: 'Torso', ox: 0, oy: idleBob * 0.5, oz: 0, rx: 0, sx: 2, sy: 2, sz: 1, rgb: torsoRgb, meshId: app?.torsoMeshId, texId: app?.shirtId, tshirtId: app?.tshirtId },
        { name: 'Left Arm', ox: -armOx, oy: lArmP.oy + idleBob * 0.5, oz: lArmP.oz, rx: lArmRx, sx: 1, sy: 2, sz: 1, rgb: lArmRgb, meshId: app?.leftArmMeshId, texId: app?.shirtId },
        { name: 'Right Arm', ox: armOx, oy: rArmP.oy + idleBob * 0.5, oz: rArmP.oz, rx: rArmRx, sx: 1, sy: 2, sz: 1, rgb: rArmRgb, meshId: app?.rightArmMeshId, texId: app?.shirtId },
        { name: 'Left Leg', ox: -legOx, oy: lLegP.oy, oz: lLegP.oz, rx: lLegRx, sx: 1, sy: 2, sz: 1, rgb: lLegRgb, meshId: app?.leftLegMeshId, texId: app?.pantsId },
        { name: 'Right Leg', ox: legOx, oy: rLegP.oy, oz: rLegP.oz, rx: rLegRx, sx: 1, sy: 2, sz: 1, rgb: rLegRgb, meshId: app?.rightLegMeshId, texId: app?.pantsId },
      ];
      for (let limb = 0; limb < limbDefs.length; limb++) {
        const def = limbDefs[limb];
        const partId = basePlayerPartId + limb;
        merged.push({
          id: partId,
          name: `${lp.label}.${def.name}`,
          className: 'Part',
          x: interp.x + def.ox * cosY + def.oz * sinY,
          y: charRenderY + def.oy,
          z: interp.z - def.ox * sinY + def.oz * cosY,
          sx: def.sx,
          sy: def.sy,
          sz: def.sz,
          rx: (def.rx * 180) / Math.PI,
          ry: yawDeg,
          rz: 0,
          r: def.rgb[0],
          g: def.rgb[1],
          b: def.rgb[2],
          anchored: true,
          canCollide: false,
        });
        const resolvedMesh = def.meshId && def.meshId > 0
          ? resolveAvatarAssetUrls(def.meshId, 'mesh')
          : {};
        const resolvedTex = def.texId && def.texId > 0
          ? resolveAvatarAssetUrls(def.texId, 'texture')
          : {};
        if (def.name === 'Head') {
          const resolvedFace = app && app.faceId > 0
            ? resolveAvatarAssetUrls(app.faceId, 'texture')
            : {};
          const faceUrl = resolvedFace.textureUrl || '/rbx/cdn/content/textures/face.png';
          const headMeshUrl = resolvedMesh.meshUrl || '/rbx/cdn/content/avatar/heads/head.mesh';
          glViewport.setPartMesh?.(partId, {
            meshUrl: headMeshUrl,
            textureUrl: faceUrl,
            scale: [1, 1, 1],
            fitToPartSize: false,
            blendOverBaseColor: true,
          });
          glViewport.setPartDecals?.(partId, []);
          nextAvatarPartIds.add(partId);
        } else if (resolvedMesh.meshUrl) {
          const resolvedTshirt =
            def.name === 'Torso' && def.tshirtId && def.tshirtId > 0
              ? resolveAvatarAssetUrls(def.tshirtId, 'texture')
              : {};
          const resolvedPants =
            def.name === 'Torso' && app && app.pantsId > 0
              ? resolveAvatarAssetUrls(app.pantsId, 'texture')
              : {};
          const compositUrl = resolveR6CompositTextureUrl(
            def.name,
            resolvedTex.textureUrl,
            def.rgb,
            resolvedTshirt.textureUrl,
            resolvedPants.textureUrl,
          );
          glViewport.setPartMesh?.(partId, {
            meshUrl: resolvedMesh.meshUrl,
            textureUrl: compositUrl || undefined,
            scale: [1, 1, 1],
            fitToPartSize: false,
            blendOverBaseColor: false,
          });
          nextAvatarPartIds.add(partId);
          glViewport.setPartDecals?.(partId, []);
        } else {
          const decals: StudioPartDecalSpec[] = [];
          if (def.name === 'Torso' && app && app.pantsId > 0) {
            const resolvedPants = resolveAvatarAssetUrls(app.pantsId, 'texture');
            if (resolvedPants.textureUrl) {
              decals.push(...buildClothingUvDecals('Torso', resolvedPants.textureUrl));
            }
          }
          if (resolvedTex.textureUrl) {
            decals.push(...buildClothingUvDecals(def.name, resolvedTex.textureUrl));
          }
          if (def.name === 'Torso' && def.tshirtId && def.tshirtId > 0) {
            const resolvedTshirt = resolveAvatarAssetUrls(def.tshirtId, 'texture');
            if (resolvedTshirt.textureUrl) {
              decals.push({ face: 'Front', textureUrl: resolvedTshirt.textureUrl, transparency: 0 });
            }
          }
          if (decals.length > 0) {
            glViewport.setPartDecals?.(partId, decals);
            nextAvatarDecalIds.add(partId);
          }
        }
      }

      const accessories = app?.accessories || [];
      const maxAcc = Math.min(accessories.length, 16);
      for (let ai = 0; ai < maxAcc; ai++) {
        const acc = accessories[ai];
        const partId = basePlayerPartId + 6 + ai;
        const starterId = String(acc.assetId);
        const starterSpec = STARTER_ACCESSORY_SPECS[starterId];
        let ox = 0;
        let oy = 1.5 + 0.5 + idleBob;
        let oz = 0;
        let sx = 1.5;
        let sy = 1.0;
        let sz = 1.5;
        let accScale: [number, number, number] = [1, 1, 1];
        let fitToPart = false;
        // Use rcc_rooms.c:7477-7498 exact stud crown offsets for starter hair.
        if (starterId === '62724852' || starterId === '62234425') {
          ox = 0;
          oy = 1.5 + 0.46 + idleBob;
          oz = 0;
          accScale = [1, 1, 1];
          fitToPart = false;
        } else if (starterId === '63690008') {
          ox = 0;
          oy = 1.5 + 0.48 + idleBob;
          oz = -0.02;
          accScale = [1, 1, 1];
          fitToPart = false;
        } else if (starterSpec) {
          ox = starterSpec.offset[0];
          oy = 1.5 + starterSpec.offset[1] + idleBob;
          oz = starterSpec.offset[2];
          accScale = [starterSpec.scale[0], starterSpec.scale[1], starterSpec.scale[2]];
          fitToPart = false;
        } else if (acc.assetTypeId === 8 || acc.assetTypeId === 41) {
          oy = 1.5 + 0.5 + idleBob;
          oz = 0;
          fitToPart = false;
        } else if (acc.assetTypeId === 42) {
          oy = 1.5 + idleBob;
          oz = -0.55;
          sx = 1.2;
          sy = 0.6;
          sz = 0.6;
          fitToPart = true;
        } else if (acc.assetTypeId === 43) {
          oy = 1.0 + idleBob * 0.5;
          sx = 1.2;
          sy = 0.5;
          sz = 1.2;
          fitToPart = true;
        } else if (acc.assetTypeId === 44) {
          ox = 1.3;
          oy = 1.0 + idleBob * 0.5;
          sx = 0.8;
          sy = 0.8;
          sz = 0.8;
          fitToPart = true;
        } else if (acc.assetTypeId === 45) {
          oy = 0.2 + idleBob * 0.5;
          oz = -0.7;
          sx = 1.4;
          sy = 0.8;
          sz = 0.6;
          fitToPart = true;
        } else if (acc.assetTypeId === 46) {
          oy = 0.2 + idleBob * 0.5;
          oz = 0.85;
          sx = 1.6;
          sy = 1.8;
          sz = 0.8;
          fitToPart = true;
        } else if (acc.assetTypeId === 47) {
          oy = -0.9;
          sx = 2.2;
          sy = 0.6;
          sz = 1.2;
          fitToPart = true;
        }
        merged.push({
          id: partId,
          name: `${lp.label}.${acc.name}`,
          className: 'Part',
          x: interp.x + ox * cosY + oz * sinY,
          y: renderY + oy,
          z: interp.z - ox * sinY + oz * cosY,
          sx,
          sy,
          sz,
          ry: yawDeg,
          r: 210,
          g: 210,
          b: 210,
          anchored: true,
          canCollide: false,
        });
        const resolvedAcc = resolveAvatarAssetUrls(acc.assetId, 'accessory');
        if (resolvedAcc.meshUrl) {
          glViewport.setPartMesh?.(partId, {
            meshUrl: resolvedAcc.meshUrl,
            textureUrl: resolvedAcc.textureUrl || undefined,
            scale: accScale,
            fitToPartSize: fitToPart,
            hideUntilLoaded: true,
          });
          nextAvatarPartIds.add(partId);
        }
      }
      if (lp.forceField) {
        merged.push({
          id: basePlayerPartId + 22,
          name: `${lp.label}.ForceField`,
          className: 'Sphere',
          x: interp.x,
          y: renderY + 0.1,
          z: interp.z,
          sx: 6.5,
          sy: 6.5,
          sz: 6.5,
          ry: yawDeg,
          r: 0,
          g: 220,
          b: 255,
          transparency: 0.65,
          material: 'ForceField',
          anchored: true,
          canCollide: false,
        });
      }
      if (lp.equippedTool) {
        const handOx = armOx;
        const handOy = rArmP.oy - 0.85 * Math.cos(rArmRx) + idleBob * 0.5;
        const handOz = rArmP.oz - 0.85 * Math.sin(rArmRx);
        const bladeLocalZ = -1.6;
        const handleLocalZ = -0.35;
        const handleOy = handOy + handleLocalZ * Math.sin(rArmRx);
        const handleOz = handOz + handleLocalZ * Math.cos(rArmRx);
        const bladeOy = handOy + bladeLocalZ * Math.sin(rArmRx);
        const bladeOz = handOz + bladeLocalZ * Math.cos(rArmRx);
        const toolRxDeg = (rArmRx * 180) / Math.PI;
        merged.push({
          id: basePlayerPartId + 23,
          name: `${lp.label}.${lp.equippedTool}.Handle`,
          className: 'Part',
          x: interp.x + handOx * cosY + handleOz * sinY,
          y: renderY + handleOy,
          z: interp.z - handOx * sinY + handleOz * cosY,
          sx: 0.25,
          sy: 0.25,
          sz: 1.0,
          rx: toolRxDeg,
          ry: yawDeg,
          rz: 0,
          r: 90,
          g: 70,
          b: 55,
          anchored: true,
          canCollide: false,
        });
        merged.push({
          id: basePlayerPartId + 24,
          name: `${lp.label}.${lp.equippedTool}.Blade`,
          className: 'Part',
          x: interp.x + handOx * cosY + bladeOz * sinY,
          y: renderY + bladeOy,
          z: interp.z - handOx * sinY + bladeOz * cosY,
          sx: 0.14,
          sy: 0.36,
          sz: 2.8,
          rx: toolRxDeg,
          ry: yawDeg,
          rz: 0,
          r: 195,
          g: 205,
          b: 215,
          material: 'Metal',
          anchored: true,
          canCollide: false,
        });
      }
    }
    for (const oldId of appliedAvatarPartIds) {
      if (!nextAvatarPartIds.has(oldId)) {
        glViewport.setPartMesh?.(oldId, null);
      }
    }
    appliedAvatarPartIds.clear();
    for (const id of nextAvatarPartIds) appliedAvatarPartIds.add(id);
    for (const oldId of appliedAvatarDecalIds) {
      if (!nextAvatarDecalIds.has(oldId)) {
        glViewport.setPartDecals?.(oldId, []);
      }
    }
    appliedAvatarDecalIds.clear();
    for (const id of nextAvatarDecalIds) appliedAvatarDecalIds.add(id);
    return {
      ...baseState,
      selectedId: selectedLivePartId ?? baseState.selectedId,
      parts: merged,
    };
  }

  function deleteSelectedItems(): void {
    if (playMode) {
      if (selectedLiveNodeKey !== null) return;
      if (selectedLivePartId !== null) {
        void deleteLivePart(selectedLivePartId);
        return;
      }
    }
    const ids = (
      selectedIds.size > 0
        ? Array.from(selectedIds)
        : state?.selectedId
          ? [state.selectedId]
          : []
    ).filter((did) => did >= 100);
    if (ids.length === 0) return;
    const explorerById = new Map<number, StudioExplorerNode>();
    for (const node of state?.explorer || []) {
      explorerById.set(node.id, node);
    }
    const deletedSet = new Set(ids);
    let deletedSky = false;
    for (const did of ids) {
      if (explorerById.get(did)?.className === 'Sky' || skyboxFacesById.has(did)) {
        deletedSky = true;
      }
      skyboxFacesById.delete(did);
    }
    selectedIds.clear();
    selectedLiveNodeKey = null;
    exp?.rbx_studio_wasm_ui_event(28, 1, 0);
    try {
      for (const did of ids) {
        dispatchEvent(10, did);
        dispatchEvent(9, 26, '');
        if (playMode && liveRoomId) {
          sendBridgeMessage('delete_part', { partId: did });
        }
      }
    } finally {
      exp?.rbx_studio_wasm_ui_event(28, 0, 0);
    }
    if (deletedSky) {
      const vpSky = glViewport as unknown as {
        setSkyboxFaces?: (faces: Record<string, string> | null) => void;
      };
      const st = syncState() || state;
      const remainingSky = (st?.explorer || []).find(
        (n) => !deletedSet.has(n.id) && n.className === 'Sky',
      );
      const nextFaces = remainingSky ? skyboxFacesById.get(remainingSky.id) : undefined;
      if (nextFaces && Object.keys(nextFaces).length > 0) {
        currentSkyboxFaces = { ...nextFaces };
        vpSky.setSkyboxFaces?.(nextFaces);
      } else {
        currentSkyboxFaces = null;
        vpSky.setSkyboxFaces?.(DEFAULT_SKYBOX_FACES);
      }
      viewportDirty = true;
      glViewport.markDirty();
    }
  }

  async function deleteLivePart(partId: number, recordUndo = true): Promise<void> {
    if (!liveRoomId) return;
    const roomId = liveRoomId;
    const existingForUndo = liveDynParts.find((p) => p.id === partId);
    const prevSnapshot: Record<string, unknown> | undefined = existingForUndo
      ? {
          name: existingForUndo.name,
          x: existingForUndo.x,
          y: existingForUndo.y,
          z: existingForUndo.z,
          sx: existingForUndo.sx,
          sy: existingForUndo.sy,
          sz: existingForUndo.sz,
          r: existingForUndo.r,
          g: existingForUndo.g,
          b: existingForUndo.b,
          anchored: existingForUndo.anchored,
          shape: existingForUndo.shape,
          material: existingForUndo.material,
          transparency: existingForUndo.transparency,
          nearPlayer: false,
        }
      : undefined;
    try {
      const resp = await fetch(
        `/rcc/rooms/${encodeURIComponent(roomId)}/parts/${encodeURIComponent(String(partId))}`,
        {
          method: 'DELETE',
          credentials: 'include',
          headers: { Accept: 'application/json' },
        },
      );
      if (!resp.ok) {
        const body = await resp.text().catch(() => '');
        const detail = body.trim().slice(0, 100);
        logOutput(`Delete Part #${partId} failed: HTTP ${resp.status}${detail ? ` ${detail}` : ''}`);
        return;
      }
      if (recordUndo && prevSnapshot) {
        liveUndoStack.push({ kind: 'delete', partId, prev: prevSnapshot });
        if (liveUndoStack.length > 64) liveUndoStack.shift();
        liveRedoStack.length = 0;
      }
      liveDynParts = liveDynParts.filter((p) => p.id !== partId);
      if (selectedLivePartId === partId) selectedLivePartId = null;
      viewportDirty = true;
      glViewport.markDirty();
      sendBridgeMessage('delete_part', { partId, serverApplied: true });
      if (state) {
        renderExplorer(state);
        renderProperties(state);
      }
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      logOutput(`Delete Part #${partId} error: ${msg}`);
    }
  }

  async function duplicateLivePart(src: LiveDynPart): Promise<void> {
    await spawnLivePart({
      name: src.name,
      x: src.x + Math.max(1, src.sx * 0.5 + 1),
      y: src.y,
      z: src.z,
      sx: src.sx,
      sy: src.sy,
      sz: src.sz,
      r: src.r,
      g: src.g,
      b: src.b,
      anchored: src.anchored,
      shape: src.shape,
      nearPlayer: false,
      ...(src.material ? { material: src.material } : {}),
      ...(src.transparency !== undefined ? { transparency: src.transparency } : {}),
    });
  }

  const enc = new TextEncoder();
  const dec = new TextDecoder('utf-8');

  function readCString(ptr: number): string {
    if (!ptr || !mem) return '';
    const u8 = new Uint8Array(mem.buffer);
    let end = ptr;
    while (end < u8.length && u8[end] !== 0) end++;
    return dec.decode(u8.subarray(ptr, end));
  }

  function writeScratchString(s: string): number {
    if (!exp || !mem) return 0;
    if (!scratchPtr) scratchPtr = exp.rbx_wasm_alloc(STR_SCRATCH_CAP);
    if (!scratchPtr) return 0;
    const bytes = enc.encode(s);
    const n = Math.min(bytes.length, STR_SCRATCH_CAP - 1);
    const u8 = new Uint8Array(mem.buffer);
    u8.set(bytes.subarray(0, n), scratchPtr);
    u8[scratchPtr + n] = 0;
    return scratchPtr;
  }

  function writeTempString(s: string, offsetBytes: number): number {
    if (!exp || !mem) return 0;
    if (!scratchPtr) scratchPtr = exp.rbx_wasm_alloc(STR_SCRATCH_CAP);
    if (!scratchPtr) return 0;
    const maxLen = Math.max(1, STR_SCRATCH_CAP - offsetBytes - 1);
    const bytes = enc.encode(s);
    const n = Math.min(bytes.length, maxLen);
    const u8 = new Uint8Array(mem.buffer);
    u8.set(bytes.subarray(0, n), scratchPtr + offsetBytes);
    u8[scratchPtr + offsetBytes + n] = 0;
    return scratchPtr + offsetBytes;
  }

  let lastRawStateJson = '';
  let viewportDirty = true;
  let wasmStateDirty = true;
  let accountMenuAnchor: 'top' | 'sidebar' = 'top';
  let pendingAssetImportFile: File | null = null;
  let lastRibbonKey = '';
  let lastPropsKey = '';
  let lastPropsSelKey = '';

  function syncState(): StudioUiState | null {
    if (!exp) return null;
    wasmStateDirty = false;
    const ptr = exp.rbx_studio_wasm_render_ui_json();
    const raw = readCString(ptr);
    if (!raw) return state;
    if (raw !== lastRawStateJson) {
      lastRawStateJson = raw;
      viewportDirty = true;
    }
    try {
      state = JSON.parse(raw) as StudioUiState;
    } catch {
      return state;
    }
    if (state && localInstances.length > 0) {
      const existing = new Set((state.explorer || []).map((n) => n.id));
      const merged = [...(state.explorer || [])];
      for (const li of localInstances) {
        if (!existing.has(li.id)) {
          merged.push(li);
          existing.add(li.id);
        }
      }
      state.explorer = merged;
    }
    if (Array.isArray(state?.parts)) {
      const livePartIds = new Set<number>();
      for (const p of state.parts) {
        if (!p) continue;
        livePartIds.add(p.id);
        if (p.name === 'Baseplate' && !autoLockedBaseplateIds.has(p.id)) {
          autoLockedBaseplateIds.add(p.id);
          lockedPartIds.add(p.id);
        }
        if (p.locked !== undefined) {
          const wasmLocked = Boolean(p.locked);
          const prevWasmLocked = lastWasmLockedById.get(p.id);
          if (wasmLocked) {
            lockedPartIds.add(p.id);
          } else if (prevWasmLocked === true) {
            lockedPartIds.delete(p.id);
          }
          lastWasmLockedById.set(p.id, wasmLocked);
        }
      }
      for (const pid of Array.from(lastWasmLockedById.keys())) {
        if (!livePartIds.has(pid)) lastWasmLockedById.delete(pid);
      }
    }
    const domTheme =
      document.documentElement.dataset.studioTheme === 'dark' ||
      document.documentElement.dataset.studioTheme === 'light'
        ? document.documentElement.dataset.studioTheme
        : null;
    let storedTheme: NextGenTheme | null = null;
    try {
      const rawStored = window.localStorage.getItem('rbx-theme');
      if (rawStored === 'dark' || rawStored === 'light') storedTheme = rawStored;
    } catch {
      // ignore storage restrictions
    }
    const wasmTheme: NextGenTheme = state.theme === 'dark' ? 'dark' : 'light';
    const theme: NextGenTheme = domTheme || storedTheme || wasmTheme;
    state.theme = theme;
    if (document.documentElement.dataset.studioTheme !== theme) {
      document.documentElement.dataset.studioTheme = theme;
      document.documentElement.style.colorScheme = theme;
    }
    if (!storedTheme && !domTheme) {
      try {
        window.localStorage.setItem('rbx-theme', theme);
      } catch {
        // ignore storage restrictions
      }
    }
    return state;
  }

  function buildShellHtml(): string {
    const t = currentThemeKey();
    const undoIcon = getNextGenClipboardIcon('Undo', t);
    const redoIcon = getNextGenClipboardIcon('Redo', t);
    const playIcon = getNextGenRibbonIcon('playGameActionGroup', t, 'standard') || ICON_MAP.qab.simulationPlayAction?.icon16;
    const pauseIcon = getNextGenRibbonIcon('simulationPauseActionV2', t, 'standard') || ICON_MAP.ribbon.simulationPauseActionV2?.icon16;
    const stopIcon = getNextGenRibbonIcon('simulationResetAction', t, 'standard') || ICON_MAP.qab.simulationStopAction?.icon16;
    const publishIcon = getNextGenRibbonIcon('filePublishToRobloxAsAction', t, 'standard') || ICON_MAP.fileMenu.publish;
    const assistantIcon = getNextGenWidgetIcon('Assistant', t) || getNextGenRibbonIcon('assistantAction', t, 'standard') || '/studio-icons/ribbon_codesnippets_32.png';
    const notifIcon = getNextGenWidgetIcon('Notifications', t) || getNextGenRibbonIcon('notificationsAction', t, 'standard') || '/studio-icons/shared_menu.png';
    return `
      <nav class="st-sysmenu" id="st-sysmenu" role="menubar" aria-label="System Menu">
        <button type="button" class="st-sysmenu-btn st-file-tab" id="st-file-btn" data-sysmenu="File" role="menuitem" aria-haspopup="true" aria-expanded="false">File</button>
        <button type="button" class="st-sysmenu-btn" data-sysmenu="Edit" data-sysmenu-editor-only="1" role="menuitem" aria-haspopup="true" aria-expanded="false">Edit</button>
        <button type="button" class="st-sysmenu-btn" data-sysmenu="View" data-sysmenu-editor-only="1" role="menuitem" aria-haspopup="true" aria-expanded="false">View</button>
        <button type="button" class="st-sysmenu-btn" data-sysmenu="Plugins" role="menuitem" aria-haspopup="true" aria-expanded="false">Plugins</button>
        <button type="button" class="st-sysmenu-btn" data-sysmenu="Test" data-sysmenu-editor-only="1" role="menuitem" aria-haspopup="true" aria-expanded="false">Test</button>
        <button type="button" class="st-sysmenu-btn" data-sysmenu="Window" data-sysmenu-editor-only="1" role="menuitem" aria-haspopup="true" aria-expanded="false">Window</button>
        <button type="button" class="st-sysmenu-btn" data-sysmenu="Help" role="menuitem" aria-haspopup="true" aria-expanded="false">Help</button>
      </nav>
      <div id="st-sysmenu-popup" class="st-sysmenu-popup-layer" hidden></div>

      <header class="st-topbar st-mezzanine" id="st-mezzanine">
        <div class="st-mez-left">
          <div class="st-qab" id="st-qab" aria-label="Play Controls" hidden>
            <select class="st-mez-testmode" id="st-mez-testmode" aria-label="Test mode" title="Test Mode">
              <option value="play">Play</option>
              <option value="playHere">Play Here</option>
              <option value="run">Run</option>
              <option value="server">Server &amp; Clients</option>
            </select>
            <button type="button" class="st-qab-btn st-mez-play-btn" data-qab="play" title="Play (F5)">${imgIcon(playIcon, 16)}</button>
            <button type="button" class="st-qab-btn" data-qab="pause" title="Pause" disabled>${imgIcon(pauseIcon, 16)}</button>
            <button type="button" class="st-qab-btn" data-qab="stop" title="Stop (Shift+F5)">${imgIcon(stopIcon, 16)}</button>
            <button type="button" class="st-qab-btn st-mez-ctx-btn" id="st-mez-ctx-btn" data-qab="sim-context" title="Toggle Client / Server context">Client</button>
            <span class="st-mez-sep" aria-hidden="true"></span>
            <button type="button" class="st-qab-btn" data-qab="undo" title="Undo (Ctrl+Z)">${imgIcon(undoIcon, 16)}</button>
            <button type="button" class="st-qab-btn" data-qab="redo" title="Redo (Ctrl+Y)">${imgIcon(redoIcon, 16)}</button>
          </div>
        </div>
        <div class="st-mez-center">
          <nav class="st-tabs st-ng-tabs" id="st-tabs" role="tablist" aria-label="Ribbon Tabs"></nav>
          <button type="button" class="st-ng-tabs-add" id="st-ng-tabs-add" title="Manage Tabs" aria-label="Manage Tabs">+</button>
          <button type="button" class="st-ribbon-min-btn" id="st-ribbon-min-btn" title="Collapse Ribbon (Ctrl+F1)" aria-label="Collapse Ribbon" aria-expanded="true"><img class="st-ribbon-min-img" id="st-ribbon-min-img" src="/studio-icons/dropdown_arrow_${t}.png" width="10" height="10" alt="" draggable="false" /></button>
        </div>
        <div class="st-mez-right">
          <button type="button" class="st-collab-btn st-mez-collab-btn" id="st-collab-btn" title="Collaborate / Team Create">Collaborate</button>
          <button type="button" class="st-mez-icon-btn" id="st-mez-save-btn" title="Save / Publish to Roblox" aria-label="Publish">${imgIcon(publishIcon, 16)}</button>
          <span class="st-mez-sep" aria-hidden="true"></span>
          <button type="button" class="st-mez-icon-btn" id="st-mez-assistant-btn" title="Assistant" aria-label="Assistant">${imgIcon(assistantIcon, 16)}</button>
          <span class="st-mez-sep" aria-hidden="true"></span>
          <button type="button" class="st-mez-icon-btn st-mez-notif-btn" id="st-mez-notif-btn" title="Notifications" aria-label="Notifications" aria-haspopup="true" aria-expanded="false">${imgIcon(notifIcon, 16)}</button>
          <button type="button" class="st-account-btn st-mez-account-btn" id="st-account-btn" title="Roblox" aria-label="Account" aria-haspopup="true" aria-expanded="false">
            <img class="st-mez-avatar" src="/studio-icons/shared_default_user.png" width="22" height="22" alt="" draggable="false" />
            <span id="st-account-label" hidden>Roblox</span>
          </button>
          <button type="button" class="st-help-btn" id="st-help-btn" title="Help" aria-label="Help" hidden>?</button>
        </div>
      </header>

      <div id="st-file-menu-layer" hidden></div>
      <div id="st-account-menu-layer" hidden></div>
      <div id="st-ribbon-ctx-layer" hidden></div>
      <div class="st-opening-overlay" id="st-opening-overlay" hidden>
        <div class="st-opening-bar">
          <span class="st-opening-label" id="st-opening-label">Opening Place</span>
          <div class="st-opening-track">
            <div class="st-opening-fill" id="st-opening-fill"></div>
          </div>
          <span class="st-opening-pct" id="st-opening-pct">0%</span>
          <span class="st-opening-grip" aria-hidden="true"></span>
        </div>
      </div>

      <section id="studio-start" hidden>
        <header class="st-start-topbar" id="st-start-topbar">
          <div class="st-start-topbar-spacer"></div>
          <div class="st-start-topbar-right">
            <button type="button" class="st-start-top-icon" id="st-start-notif-btn" title="Notifications" aria-label="Notifications">
              <svg width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.9" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M18 8A6 6 0 0 0 6 8c0 7-3 9-3 9h18s-3-2-3-9"/><path d="M13.73 21a2 2 0 0 1-3.46 0"/></svg>
            </button>
            <button type="button" class="st-start-top-avatar-btn" id="st-start-avatar-btn" title="Account" aria-label="Account" aria-haspopup="true" aria-expanded="false">
              <img class="st-start-top-avatar" id="st-start-top-avatar" src="${escapeHtml(authenticatedAvatarUrl)}" width="26" height="26" alt="" draggable="false" />
            </button>
          </div>
        </header>
        <div class="st-start-body">
          <aside class="st-start-sidebar" id="st-start-sidebar"></aside>
          <main class="st-start-main">
            <div class="st-start-header" id="st-start-header">
              <h1 class="st-start-title" id="st-start-title">Home</h1>
              <div class="st-start-header-right">
                <input type="search" class="st-start-search" id="st-start-search" placeholder="Search experiences &amp; templates..." autocomplete="off" />
                <div class="st-start-view-toggle" id="st-start-view-toggle" role="group" aria-label="View mode">
                  <button type="button" class="st-start-vt-btn is-active" data-start-view="grid" title="Grid View">Grid</button>
                  <button type="button" class="st-start-vt-btn" data-start-view="list" title="List View">List</button>
                </div>
              </div>
            </div>
            <div class="st-start-subtabs" id="st-start-subtabs"></div>
            <div class="st-start-grid-wrap">
              <div class="st-card-grid" id="st-start-grid"></div>
            </div>
          </main>
        </div>
      </section>

      <section id="studio-editor" hidden>
        <div class="st-ribbon-body st-ng-ribbon" id="st-ribbon-body" data-density="${ribbonDensity}" data-show-labels="${ribbonShowLabels ? '1' : '0'}"></div>
        <div class="st-workspace" id="st-workspace">
          <aside class="st-left-col" id="st-left-col" hidden>
            <section class="st-dock-panel st-dock-toolbox" id="st-dock-toolbox">
              <div class="st-dock-titlebar">
                <span>Toolbox</span>
                <button type="button" class="st-dock-close" data-close-dock="toolbox" title="Close Toolbox"><img class="st-dock-close-img" src="/studio-icons/shared_close.png" width="12" height="12" alt="" draggable="false" /></button>
              </div>
              <div class="st-tb-mount" id="st-tb-mount" style="flex:1 1 auto;min-height:0;display:flex;flex-direction:column;"></div>
            </section>
            <section class="st-dock-panel st-dock-terrain" id="st-dock-terrain" hidden>
              <div class="st-dock-titlebar">
                <span>Terrain Editor</span>
                <button type="button" class="st-dock-close" data-close-dock="terrain" title="Close Terrain Editor"><img class="st-dock-close-img" src="/studio-icons/shared_close.png" width="12" height="12" alt="" draggable="false" /></button>
              </div>
              <div id="st-view-terrain-editor" class="st-view-host" style="flex:1 1 auto;min-height:0;overflow:auto;"></div>
            </section>
          </aside>
          <div class="st-split-v" id="st-split-left" hidden></div>
          <div class="st-center-col">
            <div class="st-docstrip" id="st-docstrip">
              <div class="st-doctab is-active" data-doctab="place">
                <span class="st-doctab-title" id="st-doctab-title">Place1</span>
                <button type="button" class="st-doctab-close" id="st-doctab-close" title="Close Place (Ctrl+W)"><img class="st-doctab-close-img" src="/studio-icons/shared_close.png" width="10" height="10" alt="" draggable="false" /></button>
              </div>
              <div class="st-docstrip-spacer" id="st-docstrip-spacer"></div>
            </div>
            <div class="st-viewport-wrap" id="st-viewport-wrap">
              <div class="st-view-selector" id="st-view-selector" hidden title="Click an axis to orient camera">
                <button type="button" data-vs-axis="top">Top</button>
                <button type="button" data-vs-axis="front">Front</button>
                <button type="button" data-vs-axis="right">Right</button>
                <button type="button" data-vs-axis="iso">Iso</button>
              </div>
              <canvas id="studio-canvas" tabindex="0"></canvas>
              <div class="st-script-editor" id="st-script-editor" hidden>
                <div class="st-script-gutter" id="st-script-gutter" aria-hidden="true">1</div>
                <div class="st-script-code-wrap" id="st-script-code-wrap">
                  <pre class="st-script-highlight" id="st-script-highlight" aria-hidden="true"></pre>
                  <textarea class="st-script-textarea" id="st-script-textarea" spellcheck="false" autocomplete="off" autocapitalize="off" aria-label="Script Editor"></textarea>
                </div>
              </div>
            </div>
            <div class="st-split-h" id="st-split-output" hidden></div>
            <section class="st-dock-panel st-dock-output" id="st-dock-output" hidden>
              <div class="st-dock-titlebar">
                <span>Output</span>
                <button type="button" class="st-dock-close" data-close-dock="output" title="Close Output"><img class="st-dock-close-img" src="/studio-icons/shared_close.png" width="12" height="12" alt="" draggable="false" /></button>
              </div>
              <div class="st-output-toolbar" id="st-output-toolbar">
                <div class="st-output-filter-wrap">
                  <img class="st-output-filter-icon" src="/studio-icons/shared_search.png" width="12" height="12" alt="" draggable="false" />
                  <input type="search" class="st-output-filter" id="st-output-filter" placeholder="Filter" autocomplete="off" aria-label="Filter Output" />
                </div>
                <div class="st-output-dd-wrap">
                  <button type="button" class="st-output-dd-btn" id="st-output-msg-btn" aria-haspopup="menu" aria-expanded="false" title="Filter message types">
                    <span id="st-output-msg-label">All Messages</span>
                    <img class="st-output-dd-caret" src="/studio-icons/dropdown_arrow_${t}.png" width="8" height="8" alt="" draggable="false" />
                  </button>
                  <div class="st-output-dd-menu" id="st-output-msg-menu" role="menu" hidden>
                    <label class="st-output-opt-item"><input type="checkbox" data-out-lvl="print" checked />Output</label>
                    <label class="st-output-opt-item"><input type="checkbox" data-out-lvl="info" checked />Information</label>
                    <label class="st-output-opt-item"><input type="checkbox" data-out-lvl="warning" checked />Warning</label>
                    <label class="st-output-opt-item"><input type="checkbox" data-out-lvl="error" checked />Error</label>
                  </div>
                </div>
                <div class="st-output-dd-wrap">
                  <button type="button" class="st-output-dd-btn" id="st-output-ctx-btn" aria-haspopup="menu" aria-expanded="false" title="Filter message contexts">
                    <span id="st-output-ctx-label">All Contexts</span>
                    <img class="st-output-dd-caret" src="/studio-icons/dropdown_arrow_${t}.png" width="8" height="8" alt="" draggable="false" />
                  </button>
                  <div class="st-output-dd-menu" id="st-output-ctx-menu" role="menu" hidden>
                    <label class="st-output-opt-item"><input type="checkbox" data-out-ctx="Edit" checked />Edit</label>
                    <label class="st-output-opt-item"><input type="checkbox" data-out-ctx="Client" checked />Client</label>
                    <label class="st-output-opt-item"><input type="checkbox" data-out-ctx="Server" checked />Server</label>
                  </div>
                </div>
                <div class="st-output-actions">
                  <div class="st-output-opts-wrap">
                    <button type="button" class="st-output-opts-btn" id="st-output-opts-btn" title="Output Options" aria-haspopup="menu" aria-expanded="false"><img class="st-output-opts-img" src="/studio-icons/shared_menu.png" width="14" height="14" alt="" draggable="false" /></button>
                    <div class="st-output-opts-menu" id="st-output-opts-menu" role="menu" hidden>
                      <button type="button" class="st-output-menu-action" id="st-output-clear">Clear Output</button>
                      <div class="st-output-menu-sep"></div>
                      <label class="st-output-opt-item"><input type="checkbox" id="st-output-opt-ts" checked />Show Timestamp</label>
                      <label class="st-output-opt-item"><input type="checkbox" id="st-output-opt-ctx" />Show Context</label>
                      <label class="st-output-opt-item"><input type="checkbox" id="st-output-opt-clear-play" />Clear Output on Play</label>
                    </div>
                  </div>
                </div>
              </div>
              <div class="st-dock-body st-output-list" id="st-output-list"></div>
            </section>
            <section class="st-dock-panel st-dock-debugger" id="st-dock-debugger" hidden>
              <div class="st-dock-titlebar">
                <span id="st-dbg-title">Debugger</span>
                <button type="button" class="st-dock-close" data-close-dock="debugger" title="Close Debugger"><img class="st-dock-close-img" src="/studio-icons/shared_close.png" width="12" height="12" alt="" draggable="false" /></button>
              </div>
              <div class="st-dbg-tabs" role="tablist" aria-label="Debugger views">
                <button type="button" class="st-dbg-tab is-active" role="tab" data-dbg-tab="callstack">Call Stack</button>
                <button type="button" class="st-dbg-tab" role="tab" data-dbg-tab="watch">Watch</button>
                <button type="button" class="st-dbg-tab" role="tab" data-dbg-tab="breakpoints">Breakpoints</button>
                <button type="button" class="st-dbg-tab" role="tab" data-dbg-tab="remote">Remote Debugger</button>
              </div>
              <div class="st-dbg-toolbar" id="st-dbg-toolbar"></div>
              <div class="st-dbg-body" id="st-dbg-body"></div>
            </section>
            <section class="st-dock-panel st-dock-utility" id="st-dock-utility" hidden>
              <div class="st-dock-titlebar">
                <span id="st-util-title">Utility</span>
                <button type="button" class="st-dock-close" data-close-dock="utility" title="Close Panel"><img class="st-dock-close-img" src="/studio-icons/shared_close.png" width="12" height="12" alt="" draggable="false" /></button>
              </div>
              <div class="st-dock-body st-util-body" id="st-util-body"></div>
            </section>
          </div>
          <div class="st-split-v" id="st-split-right"></div>
          <aside class="st-right-col" id="st-right-col">
            <section class="st-dock-panel st-dock-explorer" id="st-dock-explorer">
              <div class="st-dock-titlebar">
                <span class="st-dock-title-text" title="Explorer" style="flex:1 1 auto;min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;">Explorer</span>
                <button type="button" class="st-dock-close" data-close-dock="explorer" title="Close Explorer"><img class="st-dock-close-img" src="/studio-icons/shared_close.png" width="12" height="12" alt="" draggable="false" /></button>
              </div>
              <div class="st-exp-filter-wrap">
                <input type="search" class="st-exp-filter" id="st-explorer-filter" placeholder="Filter workspace (Ctrl+Shift+X)" autocomplete="off" aria-label="Filter Explorer" />
              </div>
              <div class="st-dock-body" id="st-explorer-tree" tabindex="0"></div>
            </section>
            <div class="st-split-h" id="st-split-props"></div>
            <section class="st-dock-panel st-dock-properties" id="st-dock-properties">
              <div class="st-dock-titlebar">
                <span class="st-dock-title-text" title="Properties" style="flex:1 1 auto;min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;">Properties</span>
                <button type="button" class="st-dock-close" data-close-dock="properties" title="Close Properties"><img class="st-dock-close-img" src="/studio-icons/shared_close.png" width="12" height="12" alt="" draggable="false" /></button>
              </div>
              <div class="st-props-titlebar" id="st-props-titlebar"></div>
              <div class="st-props-tabbar" id="st-props-tabbar" role="tablist" aria-label="Properties filter">
                <button type="button" class="st-props-tab is-active" role="tab" data-props-tab="all" aria-selected="true">All</button>
                <button type="button" class="st-props-tab" role="tab" data-props-tab="appearance" aria-selected="false">Appearance</button>
                <button type="button" class="st-props-tab" role="tab" data-props-tab="data" aria-selected="false">Data</button>
                <button type="button" class="st-props-tab" role="tab" data-props-tab="transform" aria-selected="false">Transform</button>
                <input type="search" class="st-prop-filter-input st-props-tab-search-input" id="st-prop-filter" placeholder="Filter..." value="" autocomplete="off" aria-label="Filter Properties" hidden />
                <button type="button" class="st-props-tab-search-btn" id="st-props-tab-search-btn" title="Filter Properties (Ctrl+Shift+P)" aria-label="Filter Properties">&#x2315;</button>
              </div>
              <div class="st-dock-body" id="st-properties-body"></div>
            </section>
          </aside>
        </div>
        <div class="st-cmdbar" id="st-cmdbar">
          <span class="st-cmdbar-grip" aria-hidden="true"></span>
          <input type="text" class="st-cmdbar-input" id="st-cmdbar-input" placeholder="Run a command" autocomplete="off" />
          <button type="button" class="st-cmdbar-chevron" id="st-cmdbar-chevron" aria-label="Command history" title="Command history"></button>
        </div>
      </section>

      <footer class="st-footer" id="st-footer" aria-label="Status Footer">
        <div class="st-footer-left">
          <span class="st-footer-conn" id="st-footer-conn" title="Studio connection status">
            <span class="st-footer-dot is-success" id="st-footer-dot" aria-hidden="true"></span>
            <span id="st-footer-status">Ready</span>
          </span>
        </div>
        <div class="st-footer-right">
          <button type="button" class="st-footer-queue-btn" id="st-footer-queue-btn" aria-haspopup="true" aria-expanded="false" title="Task Queue">
            <span id="st-footer-queue-label">Tasks: Idle</span>
          </button>
        </div>
      </footer>
      <div class="st-footer-queue-popup" id="st-footer-queue-popup" hidden></div>

      <div id="st-modal-layer" hidden></div>
      <div id="st-ctx-layer" hidden></div>
    `;
  }

  appEl.innerHTML = buildShellHtml();

  if (!studioThemeIconObserver && typeof MutationObserver !== 'undefined') {
    studioThemeIconObserver = new MutationObserver(() => {
      syncThemedStudioIcons(document.documentElement.dataset.studioTheme === 'dark');
    });
    studioThemeIconObserver.observe(document.documentElement, {
      attributes: true,
      attributeFilter: ['data-studio-theme'],
    });
  }
  syncThemedStudioIcons(document.documentElement.dataset.studioTheme === 'dark');

  if (!document.getElementById('st-overhaul-styles')) {
    const styleEl = document.createElement('style');
    styleEl.id = 'st-overhaul-styles';
    styleEl.textContent = `
      /* Legacy HTML view selector hidden: WebGL2 ViewSelector cube renders in canvas */
      .st-view-selector { display: none !important; position: absolute; top: 34px; right: 10px; z-index: 15; grid-template-columns: repeat(2, 40px); gap: 3px; padding: 4px; border-radius: 4px; background: rgba(30, 34, 42, 0.84); border: 1px solid rgba(255,255,255,0.18); }
      .st-view-selector[hidden] { display: none; }
      .st-view-selector button { height: 22px; border: 1px solid rgba(255,255,255,0.2); border-radius: 2px; background: rgba(255,255,255,0.08); color: #eef3fa; font-size: 10px; cursor: pointer; }
      .st-view-selector button:hover { background: var(--st-accent, #2f6fbf); }

      /* Script editor syntax highlighting overlay */
      .st-script-code-wrap { position: relative; flex: 1 1 auto; min-width: 0; height: 100%; overflow: hidden; }
      .st-script-highlight { position: absolute; inset: 0; margin: 0; padding: 8px 10px; font-family: var(--st-mono); font-size: 13px; line-height: 20px; tab-size: 4; white-space: pre; overflow: hidden; pointer-events: none; box-sizing: border-box; color: var(--st-fg); }
      .st-script-code-wrap .st-script-textarea { position: relative; z-index: 1; width: 100%; height: 100%; background: transparent !important; }
      .st-script-code-wrap.has-hl .st-script-textarea { color: transparent !important; caret-color: var(--st-fg); -webkit-text-fill-color: transparent; }
      .st-script-highlight .tok-kw { color: #0000ff; font-weight: 600; }
      .st-script-highlight .tok-str { color: #a31515; }
      .st-script-highlight .tok-num { color: #098658; }
      .st-script-highlight .tok-com { color: #008000; font-style: italic; }
      .st-script-highlight .tok-builtin { color: #795e26; }
      .st-script-highlight .tok-global { color: #267f99; font-weight: 500; }
      .st-script-highlight .tok-op { color: #555555; }
      html[data-studio-theme="dark"] .st-script-highlight .tok-kw { color: #f86d7c; font-weight: 600; }
      html[data-studio-theme="dark"] .st-script-highlight .tok-str { color: #adf195; }
      html[data-studio-theme="dark"] .st-script-highlight .tok-num { color: #ffc600; }
      html[data-studio-theme="dark"] .st-script-highlight .tok-com { color: #666666; font-style: italic; }
      html[data-studio-theme="dark"] .st-script-highlight .tok-builtin { color: #84d6f7; }
      html[data-studio-theme="dark"] .st-script-highlight .tok-global { color: #61aeee; font-weight: 500; }
      html[data-studio-theme="dark"] .st-script-highlight .tok-op { color: #cccccc; }
      .st-lsp-statusbar { position: absolute; left: 0; right: 0; bottom: 0; height: 22px; z-index: 4; display: flex; align-items: center; justify-content: space-between; gap: 8px; padding: 0 8px; background: var(--st-dock-bg, #f3f3f3); border-top: 1px solid var(--st-ribbon-border, #d4d4d4); font-size: 11px; color: var(--st-muted, #555); user-select: none; box-sizing: border-box; }
      .st-lsp-badge { border: 0; background: transparent; color: inherit; font: inherit; padding: 1px 6px; border-radius: 3px; cursor: pointer; display: inline-flex; align-items: center; gap: 6px; }
      .st-lsp-badge:hover { background: var(--st-selection-fill, rgba(47,111,191,0.14)); }
      .st-lsp-badge.has-errors { color: #c53030; font-weight: 600; }
      .st-lsp-badge.has-warnings { color: #b7791f; font-weight: 600; }
      html[data-studio-theme="dark"] .st-lsp-badge.has-errors { color: #fc8181; }
      html[data-studio-theme="dark"] .st-lsp-badge.has-warnings { color: #f6e05e; }
      .st-lsp-diag-panel { position: absolute; left: 0; right: 0; bottom: 22px; max-height: 140px; overflow: auto; z-index: 5; background: var(--st-dock-bg, #fff); border-top: 1px solid var(--st-ribbon-border, #ccc); box-shadow: 0 -4px 12px rgba(0,0,0,0.12); font-size: 11.5px; }
      .st-lsp-diag-panel[hidden] { display: none; }
      .st-lsp-diag-row { display: flex; align-items: center; gap: 8px; width: 100%; border: 0; background: transparent; color: var(--st-fg, #1f1f1f); text-align: left; padding: 3px 10px; cursor: pointer; font-family: var(--st-mono); font-size: 11.5px; border-bottom: 1px solid var(--st-ribbon-border, #eee); }
      .st-lsp-diag-row:hover { background: var(--st-selection-fill, rgba(47,111,191,0.14)); }
      .st-lsp-diag-sev { font-weight: 600; flex: 0 0 54px; text-transform: uppercase; font-size: 10px; }
      .st-lsp-diag-sev.is-error { color: #c53030; }
      .st-lsp-diag-sev.is-warning { color: #b7791f; }
      .st-lsp-diag-sev.is-info { color: #2b6cb0; }
      html[data-studio-theme="dark"] .st-lsp-diag-sev.is-error { color: #fc8181; }
      html[data-studio-theme="dark"] .st-lsp-diag-sev.is-warning { color: #f6e05e; }
      html[data-studio-theme="dark"] .st-lsp-diag-sev.is-info { color: #63b3ed; }
      .st-lsp-ac { position: absolute; z-index: 8; min-width: 220px; max-width: 380px; max-height: 210px; overflow: auto; background: var(--st-dock-bg, #fff); color: var(--st-fg, #1f1f1f); border: 1px solid var(--st-input-border, #b8b8b8); border-radius: 3px; box-shadow: 0 6px 18px rgba(0,0,0,0.22); font-family: var(--st-mono); font-size: 12px; }
      .st-lsp-ac[hidden] { display: none; }
      .st-lsp-ac-item { display: flex; align-items: center; justify-content: space-between; gap: 8px; padding: 3px 8px; cursor: pointer; white-space: nowrap; }
      .st-lsp-ac-item.is-active, .st-lsp-ac-item:hover { background: #2f6fbf; color: #fff; }
      .st-lsp-ac-kind { font-size: 10px; opacity: 0.72; text-transform: lowercase; }
      .st-lsp-hover { position: absolute; z-index: 7; max-width: 420px; padding: 5px 8px; background: var(--st-dock-bg, #fff); color: var(--st-fg, #1f1f1f); border: 1px solid var(--st-input-border, #b8b8b8); border-radius: 3px; box-shadow: 0 4px 14px rgba(0,0,0,0.2); font-size: 11.5px; line-height: 1.35; pointer-events: none; }
      .st-lsp-hover[hidden] { display: none; }
      .st-lsp-hover-sig { font-family: var(--st-mono); font-weight: 600; margin-bottom: 2px; }
      .st-lsp-hover-doc { color: var(--st-muted, #555); }
      .st-lsp-hover-dep { color: #b7791f; font-size: 10.5px; margin-top: 2px; }
      .st-constraint-hint { position: absolute; top: 8px; left: 50%; transform: translateX(-50%); z-index: 12; display: flex; align-items: center; gap: 8px; padding: 4px 10px; border-radius: 4px; background: rgba(24, 34, 48, 0.9); color: #f5f7fa; border: 1px solid rgba(99, 179, 237, 0.55); font-size: 12px; box-shadow: 0 4px 14px rgba(0,0,0,0.28); pointer-events: auto; }
      .st-constraint-hint[hidden] { display: none; }
      .st-constraint-hint button { border: 1px solid rgba(255,255,255,0.28); background: transparent; color: #f5f7fa; border-radius: 3px; padding: 1px 6px; font-size: 11px; cursor: pointer; }
      .st-constraint-hint button:hover { background: rgba(255,255,255,0.14); }

      /* Properties panel overhaul widgets */
      .st-prop-cat-btn { width: 100%; border: 0; text-align: left; cursor: pointer; display: flex; align-items: center; gap: 5px; height: 23px; padding: 0 6px; font-size: 12px; }
      .st-prop-readonly { color: var(--st-muted); font-style: italic; font-size: 12px; padding: 0 4px; line-height: 20px; user-select: text; cursor: default; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
      .st-prop-select { width: 100%; height: 20px; border: 1px solid var(--st-input-border); border-radius: 2px; background: var(--st-input-bg); color: var(--st-fg); font-size: 12px; padding: 0 4px; outline: none; white-space: nowrap; box-sizing: border-box; }
      .st-prop-select:focus { border-color: var(--st-input-focus); }
      .st-prop-color-row { display: flex; align-items: center; gap: 6px; width: 100%; min-width: 0; }
      .st-prop-swatch-btn { width: 20px; height: 20px; flex: 0 0 20px; padding: 1px; border: 1px solid var(--st-input-border); border-radius: 2px; background: var(--st-input-bg); cursor: pointer; display: inline-flex; align-items: center; justify-content: center; }
      .st-prop-swatch-btn > span { width: 100%; height: 100%; display: block; border-radius: 1px; }
      .st-prop-hex-input { flex: 1 1 auto; min-width: 0; font-family: var(--st-font); font-variant-numeric: tabular-nums; font-size: 11px; padding: 0 4px; height: 20px; }
      .st-prop-range-pair { display: flex; align-items: center; gap: 6px; width: 100%; min-width: 0; }
      .st-prop-range-pair input[type="range"] { flex: 1 1 auto; min-width: 48px; height: 16px; }
      .st-prop-range-pair input[type="number"], .st-prop-range-pair span { flex: 0 0 42px; text-align: right; font-variant-numeric: tabular-nums; font-size: 12.5px; }
      .st-prop-udim-wrap { display: flex; flex-direction: column; gap: 4px; width: 100%; padding: 2px 0; }
      .st-prop-udim-top { display: flex; align-items: center; gap: 4px; font-size: 12.5px; }
      .st-prop-udim-grid { display: grid; grid-template-columns: repeat(4, 1fr); gap: 2px; width: 100%; }
      .st-prop-udim-cell { height: 22px; border: 1px solid var(--st-input-border); border-radius: 2px; background: var(--st-input-bg); color: var(--st-fg); font-size: 11.5px; padding: 0; cursor: pointer; text-align: center; }
      .st-prop-udim-cell:hover { border-color: var(--st-accent, #2f6fbf); }
      .st-prop-udim-cell.is-active { background: var(--st-accent, #2f6fbf); color: #fff; border-color: var(--st-accent, #2f6fbf); font-weight: 600; }
      .st-spectrum-pop { position: fixed; z-index: 1500; width: 224px; padding: 8px; border-radius: 4px; background: var(--st-dock-bg, #fff); color: var(--st-fg, #1f1f1f); border: 1px solid var(--st-doctab-border, #b6b6b6); box-shadow: 0 6px 20px rgba(0,0,0,0.28); display: flex; flex-direction: column; gap: 6px; font-size: 11px; }
      .st-spectrum-canvas { width: 206px; height: 126px; border: 1px solid var(--st-input-border); border-radius: 2px; cursor: crosshair; display: block; }
      .st-spectrum-hue { width: 100%; height: 12px; cursor: pointer; }
      .st-spectrum-swatches { display: grid; grid-template-columns: repeat(8, 1fr); gap: 3px; }
      .st-spectrum-sw { height: 16px; border: 1px solid rgba(0,0,0,0.3); border-radius: 2px; cursor: pointer; padding: 0; }
      .st-dirty-dialog-backdrop { position: fixed; inset: 0; z-index: 2000; background: rgba(0,0,0,0.45); display: flex; align-items: center; justify-content: center; }
      .st-dirty-dialog { width: 360px; max-width: 92vw; background: var(--st-dock-bg, #fff); color: var(--st-fg, #1f1f1f); border: 1px solid var(--st-doctab-border, #888); border-radius: 4px; box-shadow: 0 8px 28px rgba(0,0,0,0.35); padding: 14px 16px; display: flex; flex-direction: column; gap: 12px; }
      .st-dirty-dialog-title { font-size: 13px; font-weight: 600; }
      .st-dirty-dialog-msg { font-size: 12px; line-height: 1.45; color: var(--st-muted); }
      .st-dirty-dialog-btns { display: flex; justify-content: flex-end; gap: 6px; }
      .st-dock-utility { flex: 0 0 248px; height: 248px; min-height: 180px; border-top: 1px solid var(--st-ribbon-border); }
      .st-dock-utility[hidden] { display: none; }
      .st-util-body { padding: 0; display: flex; flex-direction: column; flex: 1 1 auto; min-height: 0; overflow: hidden; }
      .st-util-row { display: flex; align-items: center; justify-content: space-between; gap: 8px; padding: 3px 4px; border-bottom: 1px solid var(--st-ribbon-border); }
      .st-util-row:hover { background: var(--st-selection-fill, rgba(47,111,191,0.12)); }
    `;
    document.head.appendChild(styleEl);
  }

  const fileBtn = document.getElementById('st-file-btn') as HTMLButtonElement;
  const qabEl = document.getElementById('st-qab') as HTMLElement;
  const tabsEl = document.getElementById('st-tabs') as HTMLElement;
  const ribbonMinBtn = document.getElementById('st-ribbon-min-btn') as HTMLButtonElement | null;
  const collabBtn = document.getElementById('st-collab-btn') as HTMLButtonElement;
  const helpBtn = document.getElementById('st-help-btn') as HTMLButtonElement | null;
  const accountBtn = document.getElementById('st-account-btn') as HTMLButtonElement;
  const accountLabel = document.getElementById('st-account-label') as HTMLElement;
  const fileMenuLayer = document.getElementById('st-file-menu-layer') as HTMLElement;
  const accountMenuLayer = document.getElementById('st-account-menu-layer') as HTMLElement;
  const openingOverlay = document.getElementById('st-opening-overlay') as HTMLElement;
  const openingLabel = document.getElementById('st-opening-label') as HTMLElement;
  const openingFill = document.getElementById('st-opening-fill') as HTMLElement;
  const openingPct = document.getElementById('st-opening-pct') as HTMLElement;
  const startSection = document.getElementById('studio-start') as HTMLElement;
  const startSidebar = document.getElementById('st-start-sidebar') as HTMLElement;
  const startHeader = document.getElementById('st-start-header') as HTMLElement;
  const startTitle = document.getElementById('st-start-title') as HTMLElement;
  const startSearch = document.getElementById('st-start-search') as HTMLInputElement;
  const startSubtabs = document.getElementById('st-start-subtabs') as HTMLElement;
  const startGrid = document.getElementById('st-start-grid') as HTMLElement;
  const editorSection = document.getElementById('studio-editor') as HTMLElement;
  const ribbonBody = document.getElementById('st-ribbon-body') as HTMLElement;
  const sysMenuEl = document.getElementById('st-sysmenu') as HTMLElement | null;
  const sysMenuPopup = document.getElementById('st-sysmenu-popup') as HTMLElement | null;
  const mezzanineEl = document.getElementById('st-mezzanine') as HTMLElement | null;
  const mezTestModeSel = document.getElementById('st-mez-testmode') as HTMLSelectElement | null;
  const mezCtxBtn = document.getElementById('st-mez-ctx-btn') as HTMLButtonElement | null;
  const mezSaveBtn = document.getElementById('st-mez-save-btn') as HTMLButtonElement | null;
  const mezAssistantBtn = document.getElementById('st-mez-assistant-btn') as HTMLButtonElement | null;
  const mezNotifBtn = document.getElementById('st-mez-notif-btn') as HTMLButtonElement | null;
  const ngTabsAddBtn = document.getElementById('st-ng-tabs-add') as HTMLButtonElement | null;
  const ribbonCtxLayer = document.getElementById('st-ribbon-ctx-layer') as HTMLElement | null;
  const propsTitlebarEl = document.getElementById('st-props-titlebar') as HTMLElement | null;
  const propsTabbarEl = document.getElementById('st-props-tabbar') as HTMLElement | null;
  const startViewToggleEl = document.getElementById('st-start-view-toggle') as HTMLElement | null;
  const footerStatusEl = document.getElementById('st-footer-status') as HTMLElement | null;
  const footerDotEl = document.getElementById('st-footer-dot') as HTMLElement | null;
  const footerQueueBtn = document.getElementById('st-footer-queue-btn') as HTMLButtonElement | null;
  const footerQueueLabel = document.getElementById('st-footer-queue-label') as HTMLElement | null;
  const footerQueuePopup = document.getElementById('st-footer-queue-popup') as HTMLElement | null;
  const docStripEl = document.getElementById('st-docstrip') as HTMLElement;
  const docStripSpacer = document.getElementById('st-docstrip-spacer') as HTMLElement;
  const docTabTitle = document.getElementById('st-doctab-title') as HTMLElement;
  const docTabClose = document.getElementById('st-doctab-close') as HTMLButtonElement;
  const viewSelectorEl = document.getElementById('st-view-selector') as HTMLElement;
  const scriptEditorEl = document.getElementById('st-script-editor') as HTMLElement;
  const scriptGutterEl = document.getElementById('st-script-gutter') as HTMLElement;
  const scriptCodeWrapEl = document.getElementById('st-script-code-wrap') as HTMLElement;
  const scriptHighlightEl = document.getElementById('st-script-highlight') as HTMLElement;
  const scriptTextareaEl = document.getElementById('st-script-textarea') as HTMLTextAreaElement;
  const dockUtility = document.getElementById('st-dock-utility') as HTMLElement;
  const utilTitleEl = document.getElementById('st-util-title') as HTMLElement;
  const utilBodyEl = document.getElementById('st-util-body') as HTMLElement;

  let applyLuauHighlightFn: ((c: HTMLElement, code: string, diagnostics?: readonly LuauDiagnostic[]) => void) | null = null;
  let luauHighlightLoaded = false;
  let luauHighlightFound = false;

  async function ensureLuauHighlighter(): Promise<void> {
    if (luauHighlightLoaded) return;
    luauHighlightLoaded = true;
    let hl: ((c: HTMLElement, code: string, diagnostics?: readonly LuauDiagnostic[]) => void) | null = null;
    try {
      hl = (await import('./studio-syntax-highlight')).applyLuauHighlight;
    } catch {
      hl = null;
    }
    applyLuauHighlightFn = typeof hl === 'function' ? hl : null;
    luauHighlightFound = applyLuauHighlightFn !== null;
    renderScriptHighlight();
  }

  // Guarded dynamic imports for sibling lane modules (studio-explorer, studio-ribbon, studio-views)
  interface StudioExplorerControllerHandle {
    render: (force?: boolean) => unknown;
    updateSubtree: (parentId: number) => unknown;
    updateRowName: (id: number, name: string) => boolean;
    setSelection: (ids: number[], opts?: { scrollIntoView?: boolean; expandParents?: boolean; syncHost?: boolean }) => void;
    selectInstance: (id: number, opts?: { scrollIntoView?: boolean; expandParents?: boolean; syncHost?: boolean; focusTree?: boolean }) => void;
    syncCursorFromMouse: (id: number, opts?: { focusTree?: boolean }) => void;
    installKeyboardNav?: () => () => void;
  }
  interface StudioExplorerModule {
    bindExplorerHost?: (host: Record<string, unknown>) => StudioExplorerControllerHandle;
    selectExplorerInstance?: (id: number, opts?: { scrollIntoView?: boolean; expandParents?: boolean; syncHost?: boolean }) => void;
    explorerSetSelection?: (ids: number[], opts?: { scrollIntoView?: boolean; expandParents?: boolean; syncHost?: boolean }) => void;
    explorerRefresh?: (opts?: { parentId?: number; force?: boolean }) => void;
  }
  let explorerMod: StudioExplorerModule | null = null;
  let explorerCtrl: StudioExplorerControllerHandle | null = null;
  let explorerModLoaded = false;
  let skipExplorerInRenderUi = false;
  let lastThemeChromeKey = '';
  let ribbonModItems: unknown[] | null = null;
  let viewsMod: Record<string, unknown> | null = null;

  async function ensureSiblingModules(): Promise<void> {
    if (explorerModLoaded) return;
    explorerModLoaded = true;
    try {
      explorerMod = (await import('./studio-explorer')) as StudioExplorerModule;
      if (typeof explorerMod.bindExplorerHost === 'function') {
        explorerCtrl = explorerMod.bindExplorerHost({
          treeEl: explorerTree,
          propsEl: propsBody,
          filterInputEl: explorerFilterInput,
          getNodes: () => sortExplorerChildren(state?.explorer || []),
          getSelectedId: () => state?.selectedId || 0,
          getSelectedIds: () => selectedIds,
          getExpandedNodes: () => expandedNodes,
          getThemeKey: () => (state?.theme === 'dark' ? 'dark' : 'light'),
          getFilterQuery: () => explorerFilter,
          clearLiveSelection: () => {
            selectedLivePartId = null;
            selectedLiveNodeKey = null;
          },
          renderClassIconHtml: (cls: string, icon: string, extraCls: string) =>
            classSpriteHtml(cls, icon, extraCls),
          onSelectPrimary: (primaryId: number, selList?: number[]) => {
            if (exp && state) {
              const csv =
                Array.isArray(selList) && selList.length > 1
                  ? selList.join(',')
                  : selectedIds.size > 1
                    ? Array.from(selectedIds).join(',')
                    : '';
              exp.rbx_studio_wasm_ui_event(10, primaryId, writeScratchString(csv));
              wasmStateDirty = true;
              state = syncState() || state;
            }
          },
          onRenderProperties: () => {
            if (state) renderProperties(state);
          },
          onRenderRibbon: () => {
            if (state) renderRibbon(state);
          },
          onActivateNode: (id: number) => activateExplorerNode(id),
          onBeginRename: (id: number) => beginInlineRename(id),
          onDeleteSelected: () => deleteSelectedItems(),
        });
        explorerCtrl.installKeyboardNav?.();
      }
    } catch {
      explorerMod = null;
      explorerCtrl = null;
    }
    try {
      const ribMod = await import('./studio-ribbon');
      ribbonModItems = Array.isArray((ribMod as Record<string, unknown>).STUDIO_RIBBON_ITEMS)
        ? ((ribMod as Record<string, unknown>).STUDIO_RIBBON_ITEMS as unknown[])
        : null;
    } catch {
      ribbonModItems = null;
    }
    try {
      viewsMod = (await import('./studio-views')) as Record<string, unknown>;
    } catch {
      viewsMod = null;
    }
  }

  function fastSyncExplorerSelectionClasses(ids: Set<number>): void {
    explorerTree.querySelectorAll<HTMLElement>('.st-exp-row.is-selected[data-exp-id]').forEach((el) => {
      const rid = Number(el.dataset.expId || 0);
      if (!ids.has(rid)) el.classList.remove('is-selected');
    });
    for (const sid of ids) {
      const el = explorerTree.querySelector<HTMLElement>(`.st-exp-row[data-exp-id="${sid}"]`);
      if (el) el.classList.add('is-selected');
    }
  }

  function notifyExplorerInserted(insertedId: number): void {
    if (!insertedId || insertedId <= 0) return;
    const st = syncState();
    if (st && st.explorer) {
      const byId = new Map<number, StudioExplorerNode>();
      for (const n of st.explorer) byId.set(n.id, n);
      let cur = byId.get(insertedId);
      while (cur && cur.parentId > 0) {
        expandedNodes.add(cur.parentId);
        cur = byId.get(cur.parentId);
      }
      selectedIds.clear();
      selectedIds.add(insertedId);
      if (st.selectedId !== insertedId && exp) {
        exp.rbx_studio_wasm_ui_event(10, insertedId, writeScratchString(''));
      }
      lastRenderKey = '';
      renderUi();
    }
    if (explorerMod?.selectExplorerInstance) {
      explorerMod.selectExplorerInstance(insertedId, {
        scrollIntoView: true,
        expandParents: true,
        syncHost: false,
      });
    } else if (explorerMod?.explorerSetSelection) {
      explorerMod.explorerSetSelection([insertedId], {
        scrollIntoView: true,
        expandParents: true,
        syncHost: false,
      });
      explorerMod.explorerRefresh?.();
    } else {
      const rowEl = explorerTree.querySelector(`.st-exp-row[data-exp-id="${insertedId}"]`) as HTMLElement | null;
      if (rowEl) {
        const treeRect = explorerTree.getBoundingClientRect();
        const rowRect = rowEl.getBoundingClientRect();
        if (rowRect.top < treeRect.top || rowRect.bottom > treeRect.bottom) {
          rowEl.scrollIntoView({ block: 'nearest' });
        }
      }
    }
  }

  function renderScriptHighlight(): void {
    const code = scriptTextareaEl.value || '';
    if (applyLuauHighlightFn) {
      scriptCodeWrapEl.classList.add('has-hl');
      applyLuauHighlightFn(scriptHighlightEl, code, lspLastDiags);
      if (code.endsWith('\n')) {
        scriptHighlightEl.appendChild(document.createTextNode(' '));
      }
    } else {
      scriptCodeWrapEl.classList.remove('has-hl');
      scriptHighlightEl.textContent = code;
    }
    scriptHighlightEl.scrollTop = scriptTextareaEl.scrollTop;
    scriptHighlightEl.scrollLeft = scriptTextareaEl.scrollLeft;
  }

  interface OpenScriptTab {
    id: number;
    name: string;
    className: string;
    source: string;
    savedSource: string;
    dirty: boolean;
  }
  const SCRIPT_CLASSES = new Set(['Script', 'LocalScript', 'ModuleScript']);
  const scriptSourceStore = new Map<number, string>();
  const scriptSavedSourceStore = new Map<number, string>();
  const openScriptTabs: OpenScriptTab[] = [];
  let activeDocTab: 'place' | number = 'place';
  let activeContextualTabId: StudioContextualTabId | null = null;
  let diffModeActive = false;
  const CONTEXTUAL_TAB_BY_ID = new Map<StudioContextualTabId, StudioContextualTabDef>(
    STUDIO_CONTEXTUAL_TABS.map((t) => [t.id, t]),
  );

  function getSelectedClassName(st: StudioUiState | null | undefined): string | null {
    if (!st || !st.selectedId) return null;
    const exp = (st.explorer || []).find((n) => n.id === st.selectedId);
    if (exp?.className) return exp.className;
    const part = (st.parts || []).find((p) => p.id === st.selectedId);
    return part?.className || null;
  }

  function getContextualTabsForState(st: StudioUiState): StudioContextualTabDef[] {
    return getActiveContextualTabs({
      selectedClassName: getSelectedClassName(st),
      activeScriptTab: activeDocTab !== 'place' ? activeDocTab : null,
      diffMode: diffModeActive,
    });
  }

  function renderRibbonTabs(st: StudioUiState): void {
    const permNamesLower = new Set(NEXTGEN_TAB_ORDER.map((n) => n.toLowerCase()));
    const activeCtxTabs = getContextualTabsForState(st).filter(
      (ct) => !permNamesLower.has((ct.label || ct.id).trim().toLowerCase()),
    );
    if (activeContextualTabId && !activeCtxTabs.some((t) => t.id === activeContextualTabId)) {
      activeContextualTabId = null;
      if (activeDocTab !== 'place') {
        activeNextGenTab = 'Script';
      }
    }
    const visibleTabs = NEXTGEN_TAB_ORDER.filter((t) => customVisibleNgTabs.has(t));
    const tabToLegacyIdx: Record<NextGenTabName, number> = {
      Home: 0,
      Model: 1,
      Avatar: 2,
      UI: 4,
      Script: 4,
      Plugins: 5,
    };
    const primaryHtml = visibleTabs
      .map(
        (name, idx) =>
          `<button type="button" class="st-tab st-ng-tab${activeContextualTabId === null && name === activeNextGenTab ? ' is-active' : ''}" role="tab" aria-selected="${activeContextualTabId === null && name === activeNextGenTab ? 'true' : 'false'}" data-ng-tab="${escapeHtml(name)}" data-tab-idx="${tabToLegacyIdx[name] ?? idx}" title="${escapeHtml(name)} (Alt+${idx + 1})">${escapeHtml(name)}</button>`,
      )
      .join('');
    const ctxHtml = activeCtxTabs
      .map(
        (ct) =>
          `<button type="button" class="st-tab st-ng-tab st-tab-contextual${ct.id === activeContextualTabId ? ' is-active' : ''}" role="tab" aria-selected="${ct.id === activeContextualTabId ? 'true' : 'false'}" data-contextual-tab-id="${escapeHtml(ct.id)}" title="${escapeHtml(ct.activationTrigger)}">${escapeHtml(ct.label)}</button>`,
      )
      .join('');
    tabsEl.innerHTML = primaryHtml + ctxHtml;
    tabsEl.querySelectorAll('[data-ng-tab]').forEach((el) => {
      el.addEventListener('click', () => {
        activeContextualTabId = null;
        const ngName = (el as HTMLElement).dataset.ngTab as NextGenTabName | undefined;
        if (ngName && NEXTGEN_TAB_ORDER.includes(ngName)) {
          activeNextGenTab = ngName;
        }
        if (state?.fileMenuOpen) {
          state.fileMenuOpen = false;
          fileMenuLayer.hidden = true;
          fileMenuLayer.innerHTML = '';
          fileBtn.setAttribute('aria-expanded', 'false');
          dispatchEvent(1, 0, '0');
        }
        if (state?.accountMenuOpen) {
          state.accountMenuOpen = false;
          accountMenuLayer.hidden = true;
          accountMenuLayer.innerHTML = '';
          accountBtn.setAttribute('aria-expanded', 'false');
          dispatchEvent(2, 0, '0');
        }
        closeSysMenu();
        const legacyIdx = Number((el as HTMLElement).dataset.tabIdx || 0);
        if (state) {
          renderRibbonTabs(state);
          lastRibbonKey = '';
          renderRibbon(state);
        }
        dispatchEvent(8, legacyIdx);
      });
    });
    tabsEl.querySelectorAll('[data-contextual-tab-id]').forEach((el) => {
      el.addEventListener('click', () => {
        const ctId = (el as HTMLElement).dataset.contextualTabId as StudioContextualTabId | undefined;
        if (!ctId || !CONTEXTUAL_TAB_BY_ID.has(ctId)) return;
        if (state?.fileMenuOpen) {
          state.fileMenuOpen = false;
          fileMenuLayer.hidden = true;
          fileMenuLayer.innerHTML = '';
          fileBtn.setAttribute('aria-expanded', 'false');
          dispatchEvent(1, 0, '0');
        }
        if (state?.accountMenuOpen) {
          state.accountMenuOpen = false;
          accountMenuLayer.hidden = true;
          accountMenuLayer.innerHTML = '';
          accountBtn.setAttribute('aria-expanded', 'false');
          dispatchEvent(2, 0, '0');
        }
        closeSysMenu();
        activeContextualTabId = ctId;
        if (state) {
          renderRibbonTabs(state);
          lastRibbonKey = '';
          renderRibbon(state);
        }
      });
    });
  }

  function isPlaceDirty(): boolean {
    return Boolean(state?.dirty || localPlaceDirty);
  }

  function hasAnyDirtyDocument(): boolean {
    return isPlaceDirty() || openScriptTabs.some((t) => t.dirty);
  }

  function saveScriptTab(id: number): boolean {
    const tab = openScriptTabs.find((t) => t.id === id);
    if (!tab) return false;
    tab.savedSource = tab.source;
    tab.dirty = false;
    scriptSavedSourceStore.set(id, tab.source);
    scriptSourceStore.set(id, tab.source);
    renderDocTabs();
    return true;
  }

  function confirmDirtyDocument(
    docName: string,
    actionLabel: string,
    onSave: () => void,
    onDiscard: () => void,
  ): void {
    document.getElementById('st-dirty-dialog-backdrop')?.remove();
    const backdrop = document.createElement('div');
    backdrop.id = 'st-dirty-dialog-backdrop';
    backdrop.className = 'st-dirty-dialog-backdrop';
    backdrop.innerHTML = `
      <div class="st-dirty-dialog" role="dialog" aria-modal="true" aria-label="Unsaved Changes">
        <div class="st-dirty-dialog-title">Unsaved Changes</div>
        <div class="st-dirty-dialog-msg">"${escapeHtml(docName)}" has unsaved changes. Do you want to save before ${escapeHtml(actionLabel)}?</div>
        <div class="st-dirty-dialog-btns">
          <button type="button" class="st-modal-btn st-modal-btn-primary" data-dirty-act="save">Save</button>
          <button type="button" class="st-modal-btn" data-dirty-act="discard">Don't Save</button>
          <button type="button" class="st-modal-btn" data-dirty-act="cancel">Cancel</button>
        </div>
      </div>
    `;
    const close = () => backdrop.remove();
    backdrop.addEventListener('click', (ev) => {
      if (ev.target === backdrop) close();
    });
    backdrop.querySelector('[data-dirty-act="save"]')?.addEventListener('click', () => {
      close();
      onSave();
    });
    backdrop.querySelector('[data-dirty-act="discard"]')?.addEventListener('click', () => {
      close();
      onDiscard();
    });
    backdrop.querySelector('[data-dirty-act="cancel"]')?.addEventListener('click', () => {
      close();
    });
    document.body.appendChild(backdrop);
  }

  function defaultScriptSource(className: string): string {
    if (className === 'ModuleScript') {
      return 'local module = {}\n\nreturn module\n';
    }
    return 'print("Hello world!")\n';
  }

  function syncScriptGutter(): void {
    const lines = Math.max(1, scriptTextareaEl.value.split('\n').length);
    const scriptId = Number(scriptTextareaEl.dataset.scriptId || 0);
    const bpByLine = new Map<number, boolean>();
    if (scriptId > 0) {
      for (const bp of debuggerBreakpoints) {
        if (bp.scriptId === scriptId) bpByLine.set(bp.line, bp.enabled);
      }
    }
    const html: string[] = [];
    for (let i = 1; i <= lines; i++) {
      const enabled = bpByLine.get(i);
      const cls =
        enabled === undefined
          ? 'st-script-gutter-line'
          : enabled
            ? 'st-script-gutter-line is-bp'
            : 'st-script-gutter-line is-bp-disabled';
      html.push(`<div class="${cls}" data-line="${i}">${i}</div>`);
    }
    scriptGutterEl.innerHTML = html.join('');
    scriptGutterEl.scrollTop = scriptTextareaEl.scrollTop;
    renderScriptHighlight();
  }

  function clearExtraTestClients(): void {
    for (const c of extraTestClients) {
      c.iframe.remove();
    }
    extraTestClients.length = 0;
    activeExtraClientIdx = null;
    docStripEl.querySelectorAll('[data-extra-client-idx]').forEach((el) => el.remove());
  }

  function selectExtraTestClient(idx: number | null): void {
    activeExtraClientIdx = idx;
    if (idx === null) {
      for (const c of extraTestClients) {
        c.iframe.style.visibility = 'visible';
        c.iframe.style.pointerEvents = 'none';
        c.iframe.style.zIndex = '0';
      }
      if (playContextMode === 'Server') {
        canvas.hidden = false;
        canvas.style.display = '';
        canvas.style.position = 'relative';
        canvas.style.zIndex = '2';
        if (playIframe) {
          playIframe.style.visibility = 'visible';
          playIframe.style.opacity = '1';
          playIframe.style.pointerEvents = 'none';
          playIframe.style.zIndex = '0';
        }
      } else if (playIframe) {
        canvas.hidden = true;
        canvas.style.display = 'none';
        playIframe.style.visibility = 'visible';
        playIframe.style.opacity = '1';
        playIframe.style.pointerEvents = toolboxDragBypassActive ? 'none' : '';
        playIframe.style.zIndex = '5';
        playIframe.focus();
      }
      renderDocTabs();
      return;
    }
    canvas.hidden = true;
    canvas.style.display = 'none';
    if (playIframe) {
      playIframe.style.visibility = 'visible';
      playIframe.style.opacity = '1';
      playIframe.style.pointerEvents = 'none';
      playIframe.style.zIndex = '0';
    }
    for (const c of extraTestClients) {
      const active = c.index === idx;
      c.iframe.style.visibility = 'visible';
      c.iframe.style.opacity = '1';
      c.iframe.style.pointerEvents = active ? '' : 'none';
      c.iframe.style.zIndex = active ? '6' : '0';
      if (active) c.iframe.focus();
    }
    renderDocTabs();
  }

  async function resolveRccPlaceName(preferredTitle: string): Promise<string> {
    const norm = (s: string) => s.trim().toLowerCase().replace(/[^a-z0-9]+/g, '');
    const wanted = norm(preferredTitle || 'Baseplate');
    try {
      const resp = await fetch('/rcc/places', {
        credentials: 'include',
        headers: { Accept: 'application/json' },
      });
      if (resp.ok) {
        const j = (await resp.json().catch(() => null)) as unknown;
        const list = Array.isArray(j)
          ? j
          : j && typeof j === 'object' && Array.isArray((j as Record<string, unknown>).places)
            ? ((j as Record<string, unknown>).places as unknown[])
            : j && typeof j === 'object' && Array.isArray((j as Record<string, unknown>).data)
              ? ((j as Record<string, unknown>).data as unknown[])
              : [];
        const getName = (item: unknown): string => {
          if (!item || typeof item !== 'object') return '';
          const o = item as Record<string, unknown>;
          return String(o.name || o.title || '').trim();
        };
        const exact = list.map(getName).find((n) => n && norm(n) === wanted);
        if (exact) return exact;
        const partial = list.map(getName).find((n) => n && wanted && norm(n).includes(wanted));
        if (partial) return partial;
        const first = list.map(getName).find((n) => n.length > 0);
        if (first) return first;
      }
    } catch {
      // fall through to title default
    }
    return preferredTitle.trim() || 'Baseplate';
  }

  async function startLocalServerAndPlayers(): Promise<void> {
    if (isSimulationRunning(state)) return;
    const pid = Number(activePlaceId) > 0 ? String(activePlaceId) : '1818';
    const placeName = state?.placeTitle || 'Baseplate';
    const rccPlace = await resolveRccPlaceName(placeName);
    let roomId = '';
    try {
      const roomResp = await fetch('/rcc/rooms', {
        method: 'POST',
        credentials: 'include',
        headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
        body: JSON.stringify({
          place: rccPlace,
          title: placeName,
          placeId: Number(pid) || pid,
          isPrivate: false,
          maxPlayers: Math.max(testPlayersCount, 8),
        }),
      });
      if (roomResp.ok) {
        const rJson = (await roomResp.json().catch(() => null)) as Record<string, unknown> | null;
        roomId = String(rJson?.roomId || rJson?.id || '').trim();
      } else {
        logOutput(`Local Server: failed to create room (HTTP ${roomResp.status})`);
      }
    } catch (err) {
      logOutput(`Local Server: room creation error (${err instanceof Error ? err.message : String(err)})`);
    }
    if (!roomId) {
      launchPlayMode(serverModeLocal ? 'run' : 'play');
      return;
    }
    launchPlayMode(serverModeLocal ? 'run' : 'play', { roomId, owned: true });
    clearExtraTestClients();
    const extraCount = serverModeLocal ? Math.max(0, testPlayersCount) : Math.max(0, testPlayersCount - 1);
    for (let i = 1; i <= extraCount; i++) {
      const iframe = document.createElement('iframe');
      iframe.className = 'st-play-iframe';
      iframe.dataset.extraClientIframe = String(i);
      iframe.src = `/play-frame?placeId=${encodeURIComponent(pid)}&placeName=${encodeURIComponent(placeName)}&roomId=${encodeURIComponent(roomId)}&embed=studio&studioMode=play&clientSlot=${i}`;
      iframe.tabIndex = 0;
      iframe.setAttribute(
        'allow',
        'fullscreen; gamepad; autoplay; microphone; screen-wake-lock; keyboard-lock; clipboard-read; clipboard-write',
      );
      iframe.allowFullscreen = true;
      iframe.style.visibility = 'visible';
      iframe.style.opacity = '1';
      iframe.style.pointerEvents = 'none';
      iframe.style.zIndex = '0';
      viewportWrap.appendChild(iframe);
      extraTestClients.push({ index: i, label: `Player ${i}`, iframe });
    }
    if (extraCount > 0) {
      logOutput(`Local Server + ${extraCount} Player(s) started (room ${roomId})`);
      renderDocTabs();
    }
  }

  function renderDocTabs(): void {
    const placeTab = docStripEl.querySelector('[data-doctab="place"]') as HTMLElement | null;
    if (placeTab) {
      placeTab.classList.toggle('is-active', activeDocTab === 'place' && activeExtraClientIdx === null);
      placeTab.classList.toggle('is-playing', playMode);
    }
    docStripEl.querySelectorAll('[data-script-tab-id], [data-extra-client-idx]').forEach((el) => el.remove());
    for (const c of extraTestClients) {
      const btn = document.createElement('div');
      btn.className = `st-doctab${activeExtraClientIdx === c.index ? ' is-active' : ''} is-playing`;
      btn.dataset.extraClientIdx = String(c.index);
      btn.title = `${c.label} (Live Client)`;
      btn.innerHTML = `<span class="st-doctab-title">${escapeHtml(c.label)}</span>`;
      docStripEl.insertBefore(btn, docStripSpacer);
    }
    for (const tab of openScriptTabs) {
      const btn = document.createElement('div');
      btn.className = `st-doctab${activeDocTab === tab.id ? ' is-active' : ''}${tab.dirty ? ' is-dirty' : ''}`;
      btn.dataset.scriptTabId = String(tab.id);
      const iconClass =
        tab.className === 'LocalScript' || tab.className === 'ModuleScript' || tab.className === 'Script'
          ? tab.className
          : 'Script';
      const iconKey =
        iconClass === 'LocalScript' ? 'localscript' : iconClass === 'ModuleScript' ? 'modulescript' : 'script';
      btn.title = `${tab.name} (${iconClass})`;
      btn.innerHTML = `${classSpriteHtml(iconClass, iconKey, 'st-doctab-icon')}<span class="st-doctab-title">${escapeHtml(tab.name)}${tab.dirty ? ' *' : ''}</span><button type="button" class="st-doctab-close" data-close-script-tab="${tab.id}" title="Close Script"><img class="st-doctab-close-img" src="/studio-icons/shared_close.png" width="10" height="10" alt="" draggable="false" /></button>`;
      docStripEl.insertBefore(btn, docStripSpacer);
    }
    const showingScript = activeDocTab !== 'place';
    const activeTab = showingScript ? openScriptTabs.find((t) => t.id === activeDocTab) : undefined;
    if (showingScript && activeTab) {
      canvas.hidden = true;
      scriptEditorEl.hidden = false;
      void ensureLuauHighlighter();
      if (document.activeElement !== scriptTextareaEl || scriptTextareaEl.dataset.scriptId !== String(activeTab.id)) {
        scriptTextareaEl.dataset.scriptId = String(activeTab.id);
        scriptTextareaEl.value = activeTab.source;
        syncScriptGutter();
      }
      scheduleLspDiagnosticsFn?.(true);
    } else {
      activeDocTab = 'place';
      if (placeTab) placeTab.classList.add('is-active');
      dismissLspPopupsFn?.();
      scriptEditorEl.hidden = true;
      canvas.hidden = playMode && playContextMode !== 'Server';
      if (!canvas.hidden) {
        canvas.style.display = '';
      }
      viewportDirty = true;
      glViewport.markDirty();
    }
    if (state && state.screen !== 0) {
      const prevCtxTab = activeContextualTabId;
      renderRibbonTabs(state);
      if (prevCtxTab !== activeContextualTabId) {
        renderRibbon(state);
      }
    }
  }

  function requestSwitchDocTab(target: 'place' | number): void {
    if (activeDocTab === target) return;
    if (typeof activeDocTab === 'number') {
      const curTab = openScriptTabs.find((t) => t.id === activeDocTab);
      if (curTab && curTab.dirty) {
        confirmDirtyDocument(
          curTab.name,
          'switching tabs',
          () => {
            saveScriptTab(curTab.id);
            activeDocTab = target;
            renderDocTabs();
          },
          () => {
            activeDocTab = target;
            renderDocTabs();
          },
        );
        return;
      }
    }
    activeDocTab = target;
    renderDocTabs();
  }

  function openScriptTab(node: { id: number; name: string; className: string }): void {
    let tab = openScriptTabs.find((t) => t.id === node.id);
    if (!tab) {
      const existingSource = scriptSourceStore.get(node.id) ?? defaultScriptSource(node.className);
      const savedSource = scriptSavedSourceStore.get(node.id) ?? existingSource;
      scriptSourceStore.set(node.id, existingSource);
      scriptSavedSourceStore.set(node.id, savedSource);
      tab = {
        id: node.id,
        name: node.name,
        className: node.className,
        source: existingSource,
        savedSource,
        dirty: existingSource !== savedSource,
      };
      openScriptTabs.push(tab);
    } else {
      tab.name = node.name;
    }
    activeDocTab = tab.id;
    renderDocTabs();
    scriptTextareaEl.focus();
  }

  function closeScriptTab(id: number, force = false): boolean {
    const idx = openScriptTabs.findIndex((t) => t.id === id);
    if (idx === -1) return false;
    const tab = openScriptTabs[idx];
    if (!force && tab.dirty) {
      confirmDirtyDocument(
        tab.name,
        'closing',
        () => {
          saveScriptTab(id);
          closeScriptTab(id, true);
        },
        () => {
          tab.source = tab.savedSource;
          tab.dirty = false;
          scriptSourceStore.set(id, tab.savedSource);
          closeScriptTab(id, true);
        },
      );
      return false;
    }
    openScriptTabs.splice(idx, 1);
    if (activeDocTab === id) {
      const fallback = openScriptTabs[Math.min(idx, openScriptTabs.length - 1)];
      activeDocTab = fallback ? fallback.id : 'place';
    }
    renderDocTabs();
    return true;
  }

  function requestClosePlaceTab(force = false): boolean {
    const doClose = () => {
      stopPlayViewport();
      pluginGameSettingsDraft = null;
      localPlaceDirty = false;
      openScriptTabs.length = 0;
      activeDocTab = 'place';
      dispatchEvent(7);
    };
    if (!force && hasAnyDirtyDocument()) {
      const placeName = `${state?.placeTitle || 'Baseplate'}.rbxl`;
      confirmDirtyDocument(
        placeName,
        'closing the place',
        () => {
          for (const t of openScriptTabs) {
            if (t.dirty) saveScriptTab(t.id);
          }
          localPlaceDirty = false;
          void nativeInput?.saveFile(false).then(() => {
            dispatchEvent(26, 0, state?.placeTitle || 'Baseplate');
            doClose();
          });
        },
        doClose,
      );
      return false;
    }
    doClose();
    return true;
  }

  function closeDocumentTab(target: 'place' | number, force = false): boolean {
    if (target === 'place') return requestClosePlaceTab(force);
    return closeScriptTab(target, force);
  }

  function closeTabAtPoint(clientX: number, clientY: number): boolean {
    const el = document.elementFromPoint(clientX, clientY) as HTMLElement | null;
    if (!el) return false;
    const scriptTabEl = el.closest('[data-script-tab-id]') as HTMLElement | null;
    if (scriptTabEl) {
      return closeScriptTab(Number(scriptTabEl.dataset.scriptTabId || 0));
    }
    const placeTabEl = el.closest('[data-doctab="place"]') as HTMLElement | null;
    if (placeTabEl) {
      return requestClosePlaceTab();
    }
    return false;
  }

  docStripEl.addEventListener('mousedown', (ev) => {
    if (ev.button === 1 && (ev.target as HTMLElement).closest('.st-doctab')) {
      ev.preventDefault();
    }
  });
  docStripEl.addEventListener('auxclick', (ev) => {
    if (ev.button !== 1) return;
    const target = ev.target as HTMLElement;
    const scriptTabEl = target.closest('[data-script-tab-id]') as HTMLElement | null;
    if (scriptTabEl) {
      ev.preventDefault();
      ev.stopPropagation();
      closeScriptTab(Number(scriptTabEl.dataset.scriptTabId || 0));
      return;
    }
    if (target.closest('[data-doctab="place"]')) {
      ev.preventDefault();
      ev.stopPropagation();
      requestClosePlaceTab();
    }
  });

  docStripEl.addEventListener('click', (ev) => {
    const target = ev.target as HTMLElement;
    const closeBtn = target.closest('[data-close-script-tab]') as HTMLElement | null;
    if (closeBtn) {
      ev.stopPropagation();
      closeScriptTab(Number(closeBtn.dataset.closeScriptTab || 0));
      return;
    }
    if (target.closest('[data-doctab="place"]') && !target.closest('#st-doctab-close')) {
      if (activeExtraClientIdx !== null) selectExtraTestClient(null);
      requestSwitchDocTab('place');
      return;
    }
    const extraClientTab = target.closest('[data-extra-client-idx]') as HTMLElement | null;
    if (extraClientTab) {
      activeDocTab = 'place';
      selectExtraTestClient(Number(extraClientTab.dataset.extraClientIdx || 0));
      return;
    }
    const scriptTabEl = target.closest('[data-script-tab-id]') as HTMLElement | null;
    if (scriptTabEl) {
      if (activeExtraClientIdx !== null) selectExtraTestClient(null);
      requestSwitchDocTab(Number(scriptTabEl.dataset.scriptTabId || 0));
    }
  });

  function syncScriptSourceLengthProp(scriptId: number, src: string): void {
    if (!state || state.selectedId !== scriptId) return;
    const text = `${src.length} chars (${src.split('\n').length} lines)`;
    const row = propsBody.querySelector('.st-prop-row[data-prop="SourceLength"], .st-prop-row[data-prop-key="SourceLength"]') as HTMLElement | null;
    if (row) {
      const val = row.querySelector('.st-prop-val, .st-prop-readonly, td:last-child, span:last-child') as HTMLElement | null;
      if (val) {
        val.textContent = text;
        return;
      }
    }
    for (const r of propsBody.querySelectorAll('.st-prop-row')) {
      const lbl = r.querySelector('.st-prop-name, .st-prop-label, td:first-child, span:first-child');
      if (lbl && (lbl.textContent || '').trim() === 'SourceLength') {
        const val = r.querySelector('.st-prop-val, .st-prop-readonly, td:last-child, span:last-child') as HTMLElement | null;
        if (val) val.textContent = text;
        return;
      }
    }
  }

  scriptTextareaEl.addEventListener('input', () => {
    const id = Number(scriptTextareaEl.dataset.scriptId || 0);
    const tab = openScriptTabs.find((t) => t.id === id);
    if (tab) {
      tab.source = scriptTextareaEl.value;
      scriptSourceStore.set(id, scriptTextareaEl.value);
      const nextDirty = tab.source !== tab.savedSource;
      if (tab.dirty !== nextDirty) {
        tab.dirty = nextDirty;
        renderDocTabs();
      }
    }
    syncScriptGutter();
    if (id > 0) syncScriptSourceLengthProp(id, scriptTextareaEl.value);
    scheduleLspDiagnosticsFn?.();
  });
  scriptTextareaEl.addEventListener('scroll', () => {
    scriptGutterEl.scrollTop = scriptTextareaEl.scrollTop;
    scriptHighlightEl.scrollTop = scriptTextareaEl.scrollTop;
    scriptHighlightEl.scrollLeft = scriptTextareaEl.scrollLeft;
  });
  scriptGutterEl.addEventListener('click', (ev) => {
    const id = Number(scriptTextareaEl.dataset.scriptId || 0);
    const tab = openScriptTabs.find((t) => t.id === id);
    if (!tab) return;
    const totalLines = Math.max(1, tab.source.split('\n').length);
    const lineEl = (ev.target as HTMLElement | null)?.closest('[data-line]') as HTMLElement | null;
    let line = lineEl ? Number(lineEl.dataset.line || 0) : 0;
    if (!line || Number.isNaN(line)) {
      const rect = scriptGutterEl.getBoundingClientRect();
      const cs = window.getComputedStyle(scriptGutterEl);
      const lineH = Math.max(12, parseFloat(cs.lineHeight) || 20);
      const padTop = parseFloat(cs.paddingTop) || 0;
      const relY = ev.clientY - rect.top - padTop + scriptGutterEl.scrollTop;
      line = Math.floor(relY / lineH) + 1;
    }
    line = Math.max(1, Math.min(totalLines, line));
    toggleBreakpoint(tab.id, tab.name, line);
  });
  function applyScriptEdit(nextText: string, selStart?: number, selEnd?: number): void {
    const id = Number(scriptTextareaEl.dataset.scriptId || 0);
    scriptTextareaEl.value = nextText;
    if (selStart !== undefined) {
      const end = selEnd !== undefined ? selEnd : selStart;
      scriptTextareaEl.selectionStart = selStart;
      scriptTextareaEl.selectionEnd = end;
    }
    const tab = openScriptTabs.find((t) => t.id === id);
    if (tab) {
      tab.source = nextText;
      scriptSourceStore.set(id, nextText);
      const nextDirty = tab.source !== tab.savedSource;
      if (tab.dirty !== nextDirty) {
        tab.dirty = nextDirty;
        renderDocTabs();
      }
    }
    syncScriptGutter();
    scriptTextareaEl.focus();
  }

  let goToLineBarEl: HTMLElement | null = null;
  function scriptGoToLine(): void {
    if (activeDocTab === 'place' || scriptEditorEl.hidden) {
      if (openScriptTabs.length > 0) {
        requestSwitchDocTab(openScriptTabs[0].id);
      } else {
        return;
      }
    }
    const totalLines = Math.max(1, (scriptTextareaEl.value || '').split('\n').length);
    if (!goToLineBarEl) {
      const bar = document.createElement('div');
      bar.className = 'st-script-gotoline';
      bar.id = 'st-script-gotoline';
      bar.innerHTML = `<span>Line</span><input type="number" min="1" step="1" value="1" aria-label="Go to line number" /><button type="button" data-gtl-go="1">Go</button><button type="button" data-gtl-close="1" title="Close">x</button>`;
      scriptEditorEl.appendChild(bar);
      const inp = bar.querySelector('input') as HTMLInputElement;
      const runJump = () => {
        const lineNum = Number(inp.value);
        if (Number.isFinite(lineNum) && lineNum >= 1) {
          const res = computeGoToLineOffset(scriptTextareaEl.value, lineNum);
          scriptTextareaEl.focus();
          scriptTextareaEl.setSelectionRange(res.startOffset, res.endOffset);
          const cs = window.getComputedStyle(scriptTextareaEl);
          const lineH = Math.max(12, parseFloat(cs.lineHeight) || 20);
          scriptTextareaEl.scrollTop = Math.max(0, (res.line - 3) * lineH);
          scriptGutterEl.scrollTop = scriptTextareaEl.scrollTop;
          scriptHighlightEl.scrollTop = scriptTextareaEl.scrollTop;
        }
        bar.hidden = true;
      };
      inp.addEventListener('keydown', (ev) => {
        ev.stopPropagation();
        if (ev.key === 'Enter') {
          ev.preventDefault();
          runJump();
        } else if (ev.key === 'Escape') {
          ev.preventDefault();
          bar.hidden = true;
          scriptTextareaEl.focus();
        }
      });
      bar.querySelector('[data-gtl-go]')?.addEventListener('click', runJump);
      bar.querySelector('[data-gtl-close]')?.addEventListener('click', () => {
        bar.hidden = true;
        scriptTextareaEl.focus();
      });
      goToLineBarEl = bar;
    }
    goToLineBarEl.hidden = false;
    const inp = goToLineBarEl.querySelector('input') as HTMLInputElement;
    const curLine = Math.max(1, (scriptTextareaEl.value.slice(0, scriptTextareaEl.selectionStart || 0)).split('\n').length);
    inp.max = String(totalLines);
    inp.value = String(curLine);
    inp.focus();
    inp.select();
  }

  function scriptCommentSelection(): void {
    if (activeDocTab === 'place' || scriptEditorEl.hidden) {
      return;
    }
    const res = toggleLuauCommentSelection(
      scriptTextareaEl.value,
      scriptTextareaEl.selectionStart || 0,
      scriptTextareaEl.selectionEnd || 0,
    );
    applyScriptEdit(res.text, res.selStart, res.selEnd);
  }

  function scriptFormatDocument(): void {
    if (activeDocTab === 'place' || scriptEditorEl.hidden) {
      return;
    }
    const curStart = scriptTextareaEl.selectionStart || 0;
    const formatted = formatLuauDocument(scriptTextareaEl.value);
    const clampedPos = Math.min(curStart, formatted.length);
    applyScriptEdit(formatted, clampedPos, clampedPos);
  }

  function downloadPlaceCopy(): void {
    const st = state || syncState();
    const xml = serializePlaceToRbxlx(st, scriptSourceStore, propOverlayStore);
    const rawTitle = (st?.placeTitle || 'Baseplate').replace(/[^\w.-]+/g, '_');
    const filename = rawTitle.endsWith('.rbxlx') ? rawTitle : `${rawTitle}.rbxlx`;
    const blob = new Blob([xml], { type: 'application/xml;charset=utf-8' });
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = filename;
    document.body.appendChild(a);
    a.click();
    a.remove();
    window.setTimeout(() => URL.revokeObjectURL(url), 1000);
    dispatchEvent(26, 0, st?.placeTitle || 'Baseplate');
  }

  /* ---- Live Luau LSP Diagnostics, Autocomplete & Hover Docs ---- */
  const lspStatusBarEl = document.createElement('div');
  lspStatusBarEl.className = 'st-lsp-statusbar';
  lspStatusBarEl.id = 'st-lsp-statusbar';
  lspStatusBarEl.innerHTML = `<button type="button" class="st-lsp-badge" id="st-lsp-badge" title="Toggle Luau diagnostics">0 errors, 0 warnings</button><span id="st-lsp-cursor">Ln 1, Col 1</span>`;
  scriptEditorEl.appendChild(lspStatusBarEl);

  const lspBadgeEl = lspStatusBarEl.querySelector('#st-lsp-badge') as HTMLButtonElement;
  const lspCursorEl = lspStatusBarEl.querySelector('#st-lsp-cursor') as HTMLElement;

  const lspDiagPanelEl = document.createElement('div');
  lspDiagPanelEl.className = 'st-lsp-diag-panel';
  lspDiagPanelEl.id = 'st-lsp-diag-panel';
  lspDiagPanelEl.hidden = true;
  scriptEditorEl.appendChild(lspDiagPanelEl);

  const lspAcEl = document.createElement('div');
  lspAcEl.className = 'st-lsp-ac';
  lspAcEl.id = 'st-lsp-ac';
  lspAcEl.hidden = true;
  scriptCodeWrapEl.appendChild(lspAcEl);

  const lspHoverEl = document.createElement('div');
  lspHoverEl.className = 'st-lsp-hover';
  lspHoverEl.id = 'st-lsp-hover';
  lspHoverEl.hidden = true;
  scriptCodeWrapEl.appendChild(lspHoverEl);

  let lspDiagTimer: number | null = null;
  let lspLastDiags: LuauDiagnostic[] = [];
  let lspAcItems: LspCompletionItem[] = [];
  let lspAcIndex = 0;

  function updateLspCursorInfo(): void {
    const pos = scriptTextareaEl.selectionStart || 0;
    const before = scriptTextareaEl.value.slice(0, pos);
    const lines = before.split('\n');
    const ln = lines.length;
    const col = lines[lines.length - 1].length + 1;
    lspCursorEl.textContent = `Ln ${ln}, Col ${col}`;
  }

  function renderLspDiagnostics(): void {
    const source = scriptTextareaEl.value || '';
    lspLastDiags = analyzeLuau(source);
    renderScriptHighlight();
    let errCount = 0;
    let warnCount = 0;
    for (const d of lspLastDiags) {
      if (d.severity === 'error') errCount++;
      else if (d.severity === 'warning') warnCount++;
    }
    const errWord = errCount === 1 ? 'error' : 'errors';
    const warnWord = warnCount === 1 ? 'warning' : 'warnings';
    lspBadgeEl.textContent = `${errCount} ${errWord}, ${warnCount} ${warnWord}`;
    lspBadgeEl.classList.toggle('has-errors', errCount > 0);
    lspBadgeEl.classList.toggle('has-warnings', errCount === 0 && warnCount > 0);

    if (lspLastDiags.length === 0) {
      lspDiagPanelEl.innerHTML = `<div style="padding:4px 10px;color:var(--st-muted)">No Luau diagnostics.</div>`;
      if (activeUtilityDock === 'script_analysis') renderUtilityDock();
      return;
    }
    lspDiagPanelEl.innerHTML = lspLastDiags
      .slice(0, 80)
      .map(
        (d, idx) =>
          `<button type="button" class="st-lsp-diag-row" data-diag-idx="${idx}"><span class="st-lsp-diag-sev is-${d.severity}">${escapeHtml(d.severity)}</span><span>Ln ${d.line}, Col ${d.col}</span><span style="flex:1 1 auto;overflow:hidden;text-overflow:ellipsis;white-space:nowrap">${escapeHtml(d.message)}</span></button>`,
      )
      .join('');
    lspDiagPanelEl.querySelectorAll<HTMLButtonElement>('[data-diag-idx]').forEach((btn) => {
      btn.addEventListener('click', () => {
        const d = lspLastDiags[Number(btn.dataset.diagIdx || 0)];
        if (!d) return;
        const res = computeGoToLineOffset(scriptTextareaEl.value, d.line);
        const start = Math.min(scriptTextareaEl.value.length, Math.max(0, d.start ?? res.startOffset));
        const end = Math.min(scriptTextareaEl.value.length, Math.max(start, d.end ?? start));
        scriptTextareaEl.focus();
        scriptTextareaEl.setSelectionRange(start, end);
        const cs = window.getComputedStyle(scriptTextareaEl);
        const lineH = Math.max(12, parseFloat(cs.lineHeight) || 20);
        scriptTextareaEl.scrollTop = Math.max(0, (d.line - 3) * lineH);
        scriptGutterEl.scrollTop = scriptTextareaEl.scrollTop;
        scriptHighlightEl.scrollTop = scriptTextareaEl.scrollTop;
        updateLspCursorInfo();
      });
    });
    if (activeUtilityDock === 'script_analysis') renderUtilityDock();
  }

  function scheduleLspDiagnostics(immediate = false): void {
    if (lspDiagTimer !== null) {
      window.clearTimeout(lspDiagTimer);
      lspDiagTimer = null;
    }
    if (immediate) {
      renderLspDiagnostics();
      updateLspCursorInfo();
      return;
    }
    lspDiagTimer = window.setTimeout(() => {
      lspDiagTimer = null;
      renderLspDiagnostics();
    }, 150);
    updateLspCursorInfo();
  }
  scheduleLspDiagnosticsFn = scheduleLspDiagnostics;

  lspBadgeEl.addEventListener('click', () => {
    lspDiagPanelEl.hidden = !lspDiagPanelEl.hidden;
    if (!lspDiagPanelEl.hidden) renderLspDiagnostics();
  });

  function positionLspPopup(el: HTMLElement, cursorPos: number, below = true): void {
    const before = scriptTextareaEl.value.slice(0, cursorPos);
    const lines = before.split('\n');
    const lineIdx = Math.max(0, lines.length - 1);
    const colIdx = lines[lineIdx].length;
    const cs = window.getComputedStyle(scriptTextareaEl);
    const lineH = Math.max(14, parseFloat(cs.lineHeight) || 20);
    const charW = 7.8;
    const topBase = 8 + lineIdx * lineH - scriptTextareaEl.scrollTop;
    const leftBase = 10 + colIdx * charW - scriptTextareaEl.scrollLeft;
    const maxW = Math.max(120, scriptCodeWrapEl.clientWidth - 230);
    const maxH = Math.max(80, scriptCodeWrapEl.clientHeight - 40);
    el.style.left = `${Math.max(4, Math.min(maxW, leftBase))}px`;
    el.style.top = below
      ? `${Math.max(4, Math.min(maxH, topBase + lineH + 2))}px`
      : `${Math.max(4, topBase - 46)}px`;
  }

  function closeLspAutocomplete(): void {
    lspAcEl.hidden = true;
    lspAcItems = [];
    lspAcIndex = 0;
  }

  function dismissLspPopups(): void {
    closeLspAutocomplete();
    lspHoverEl.hidden = true;
  }
  dismissLspPopupsFn = dismissLspPopups;

  function renderLspAcList(): void {
    if (lspAcItems.length === 0) {
      closeLspAutocomplete();
      return;
    }
    lspAcEl.innerHTML = lspAcItems
      .map(
        (it, i) =>
          `<div class="st-lsp-ac-item${i === lspAcIndex ? ' is-active' : ''}" data-ac-idx="${i}"><span>${escapeHtml(it.label)}</span><span class="st-lsp-ac-kind">${escapeHtml(it.kind)}</span></div>`,
      )
      .join('');
    lspAcEl.querySelectorAll<HTMLElement>('[data-ac-idx]').forEach((row) => {
      row.addEventListener('mousedown', (ev) => {
        ev.preventDefault();
        const item = lspAcItems[Number(row.dataset.acIdx || 0)];
        if (item) commitLspCompletion(item);
      });
    });
    const activeRow = lspAcEl.querySelector('.st-lsp-ac-item.is-active') as HTMLElement | null;
    activeRow?.scrollIntoView({ block: 'nearest' });
  }

  function openLspAutocomplete(): void {
    const src = scriptTextareaEl.value || '';
    const pos = scriptTextareaEl.selectionStart || 0;
    const items = getLspCompletions(src, pos, 15);
    if (items.length === 0) {
      closeLspAutocomplete();
      return;
    }
    lspAcItems = items;
    lspAcIndex = 0;
    lspAcEl.hidden = false;
    positionLspPopup(lspAcEl, pos, true);
    renderLspAcList();
  }

  function commitLspCompletion(item: LspCompletionItem): void {
    const src = scriptTextareaEl.value || '';
    const pos = scriptTextareaEl.selectionStart || 0;
    const before = src.slice(0, pos);
    const after = src.slice(scriptTextareaEl.selectionEnd || pos);
    const prefixMatch = before.match(/([A-Za-z0-9_]*)$/);
    const replaceLen = prefixMatch ? prefixMatch[1].length : 0;
    const insert = item.insertText || item.label;
    const nextBefore = before.slice(0, before.length - replaceLen) + insert;
    scriptTextareaEl.value = nextBefore + after;
    const nextPos = nextBefore.length;
    scriptTextareaEl.selectionStart = scriptTextareaEl.selectionEnd = nextPos;
    closeLspAutocomplete();
    scriptTextareaEl.dispatchEvent(new Event('input'));
    scriptTextareaEl.focus();
  }

  function extractSymbolAtOffset(src: string, pos: number): string {
    const isWordChar = (ch: string) => /[A-Za-z0-9_.:]/.test(ch);
    let s = pos;
    let e = pos;
    while (s > 0 && isWordChar(src[s - 1])) s--;
    while (e < src.length && isWordChar(src[e])) e++;
    return src.slice(s, e).replace(/^[.:]+|[.:]+$/g, '');
  }

  function updateLspHoverAtOffset(pos: number): void {
    const src = scriptTextareaEl.value || '';
    const fullSym = extractSymbolAtOffset(src, pos);
    const doc = fullSym ? getHoverDoc(fullSym) || getHoverDoc(fullSym.split(/[.:]/).pop() || '') : null;
    if (!doc) {
      lspHoverEl.hidden = true;
      return;
    }
    const depHtml = doc.deprecated
      ? `<div class="st-lsp-hover-dep">Deprecated${doc.replacement ? `: use ${escapeHtml(doc.replacement)}` : ''}</div>`
      : '';
    lspHoverEl.innerHTML = `<div class="st-lsp-hover-sig">${escapeHtml(doc.signature)}</div><div class="st-lsp-hover-doc">${escapeHtml(doc.documentation)}</div>${depHtml}`;
    lspHoverEl.hidden = false;
    positionLspPopup(lspHoverEl, pos, false);
  }

  scriptTextareaEl.addEventListener('click', () => {
    updateLspCursorInfo();
    updateLspHoverAtOffset(scriptTextareaEl.selectionStart || 0);
  });
  scriptTextareaEl.addEventListener('keyup', (ev) => {
    updateLspCursorInfo();
    if (ev.key === 'Escape') {
      dismissLspPopups();
      return;
    }
    if (ev.key === '.' || ev.key === ':') {
      openLspAutocomplete();
      return;
    }
    if (ev.key === '"' || ev.key === "'") {
      const before = scriptTextareaEl.value.slice(0, scriptTextareaEl.selectionStart || 0);
      if (/\b(?:GetService|Instance\.new)\s*\(\s*["']$/.test(before)) {
        openLspAutocomplete();
      }
      return;
    }
    if (!lspAcEl.hidden && (ev.key === 'Backspace' || /^[A-Za-z0-9_]$/.test(ev.key))) {
      openLspAutocomplete();
    }
    if (ev.key === 'ArrowLeft' || ev.key === 'ArrowRight' || ev.key === 'ArrowUp' || ev.key === 'ArrowDown') {
      if (lspAcEl.hidden) updateLspHoverAtOffset(scriptTextareaEl.selectionStart || 0);
    }
  });
  scriptTextareaEl.addEventListener('blur', () => {
    window.setTimeout(() => dismissLspPopups(), 120);
  });

  scriptTextareaEl.addEventListener('keydown', (ev) => {
    if (!ev.key || ev.isComposing || ev.keyCode === 229) return;
    const mod = ev.ctrlKey || ev.metaKey;
    const codeLetterMatch = /^Key([A-Z])$/.exec(ev.code || '');
    const keyLower =
      (ev.altKey || mod) && codeLetterMatch
        ? codeLetterMatch[1].toLowerCase()
        : ev.key.toLowerCase();
    if (mod && (ev.code === 'Space' || ev.key === ' ')) {
      ev.preventDefault();
      openLspAutocomplete();
      return;
    }
    if (!lspAcEl.hidden && lspAcItems.length > 0) {
      if (ev.key === 'ArrowDown') {
        ev.preventDefault();
        lspAcIndex = (lspAcIndex + 1) % lspAcItems.length;
        renderLspAcList();
        return;
      }
      if (ev.key === 'ArrowUp') {
        ev.preventDefault();
        lspAcIndex = (lspAcIndex - 1 + lspAcItems.length) % lspAcItems.length;
        renderLspAcList();
        return;
      }
      if (ev.key === 'Enter' || ev.key === 'Tab') {
        ev.preventDefault();
        const item = lspAcItems[lspAcIndex];
        if (item) commitLspCompletion(item);
        return;
      }
      if (ev.key === 'Escape') {
        ev.preventDefault();
        closeLspAutocomplete();
        return;
      }
    }
    if (mod && keyLower === 's') {
      ev.preventDefault();
      ev.stopPropagation();
      const id = Number(scriptTextareaEl.dataset.scriptId || 0);
      if (id > 0) saveScriptTab(id);
      return;
    }
    if (mod && keyLower === 'g') {
      ev.preventDefault();
      ev.stopPropagation();
      scriptGoToLine();
      return;
    }
    if (ev.key === 'F2' && !mod && !ev.altKey && !ev.shiftKey) {
      ev.preventDefault();
      ev.stopPropagation();
      const start = scriptTextareaEl.selectionStart || 0;
      const src = scriptTextareaEl.value;
      const preview = renameLuauSymbol(src, start, '__probe__');
      if (!preview.oldName) {
        setStatus('Place cursor on a Luau identifier to rename');
        return;
      }
      const nextName = window.prompt(`Rename symbol "${preview.oldName}" to:`, preview.oldName);
      if (!nextName || nextName.trim() === '' || nextName.trim() === preview.oldName) return;
      const res = renameLuauSymbol(src, start, nextName.trim());
      if (res.replacedCount > 0) {
        applyScriptEdit(res.text, res.selStart, res.selEnd);
        setStatus(`Renamed "${res.oldName}" -> "${res.newName}" (${res.replacedCount} occurrence${res.replacedCount === 1 ? '' : 's'})`);
      } else {
        setStatus(`Invalid Luau identifier "${nextName.trim()}"`);
      }
      return;
    }
    if (mod && ev.shiftKey && !ev.altKey && keyLower === 'o') {
      ev.preventDefault();
      ev.stopPropagation();
      const syms = extractLuauDocumentSymbols(scriptTextareaEl.value);
      if (syms.length === 0) {
        setStatus('No symbols found in script');
        return;
      }
      const existing = document.getElementById('st-script-symbol-picker');
      existing?.remove();
      const picker = document.createElement('div');
      picker.id = 'st-script-symbol-picker';
      picker.setAttribute('role', 'dialog');
      picker.setAttribute('aria-label', 'Go to Symbol');
      picker.style.cssText =
        'position:fixed;top:92px;left:50%;transform:translateX(-50%);width:min(420px,90vw);max-height:300px;background:var(--st-surface-100,#202227);color:var(--st-text-standard,#e5e7eb);border:1px solid var(--st-divider,#3f3f46);border-radius:6px;box-shadow:0 12px 32px rgba(0,0,0,0.45);z-index:9500;display:flex;flex-direction:column;overflow:hidden;';
      const filterInp = document.createElement('input');
      filterInp.type = 'text';
      filterInp.placeholder = 'Go to Symbol (@)...';
      filterInp.style.cssText =
        'padding:7px 10px;border:none;border-bottom:1px solid var(--st-divider,#3f3f46);background:transparent;color:inherit;font-size:12px;outline:none;';
      const listEl = document.createElement('div');
      listEl.setAttribute('role', 'listbox');
      listEl.style.cssText = 'overflow-y:auto;flex:1 1 auto;padding:4px;';
      picker.appendChild(filterInp);
      picker.appendChild(listEl);
      document.body.appendChild(picker);
      let activeIdx = 0;
      let filtered = syms;
      const closePicker = () => {
        picker.remove();
        document.removeEventListener('mousedown', onOutside, true);
        scriptTextareaEl.focus();
      };
      const onOutside = (mev: MouseEvent) => {
        if (!picker.contains(mev.target as Node)) closePicker();
      };
      const jumpTo = (sym: (typeof syms)[number]) => {
        closePicker();
        scriptTextareaEl.setSelectionRange(sym.startOffset, sym.endOffset);
        syncScriptGutter();
        setStatus(`${sym.kind} ${sym.name} (line ${sym.line})`);
      };
      const renderList = () => {
        const q = filterInp.value.trim().toLowerCase();
        filtered = q ? syms.filter((s) => s.name.toLowerCase().includes(q) || s.kind.toLowerCase().includes(q)) : syms;
        activeIdx = Math.max(0, Math.min(activeIdx, Math.max(0, filtered.length - 1)));
        listEl.innerHTML = '';
        if (filtered.length === 0) {
          const empty = document.createElement('div');
          empty.textContent = 'No matching symbols';
          empty.style.cssText = 'padding:8px;font-size:11px;opacity:0.7;';
          listEl.appendChild(empty);
          return;
        }
        filtered.forEach((sym, i) => {
          const row = document.createElement('button');
          row.type = 'button';
          row.setAttribute('role', 'option');
          row.setAttribute('aria-selected', i === activeIdx ? 'true' : 'false');
          row.style.cssText = `width:100%;display:flex;align-items:center;justify-content:space-between;gap:8px;padding:5px 8px;border:none;border-radius:4px;cursor:pointer;font-size:12px;text-align:left;color:inherit;background:${i === activeIdx ? 'var(--st-accent,#0078d4)' : 'transparent'};`;
          const left = document.createElement('span');
          left.textContent = `${sym.name}`;
          const right = document.createElement('span');
          right.textContent = `${sym.kind} :${sym.line}`;
          right.style.cssText = 'font-size:10px;opacity:0.75;';
          row.appendChild(left);
          row.appendChild(right);
          row.addEventListener('click', () => jumpTo(sym));
          listEl.appendChild(row);
        });
      };
      filterInp.addEventListener('input', () => {
        activeIdx = 0;
        renderList();
      });
      filterInp.addEventListener('keydown', (kev) => {
        if (kev.key === 'Escape') {
          kev.preventDefault();
          closePicker();
        } else if (kev.key === 'ArrowDown') {
          kev.preventDefault();
          if (filtered.length > 0) {
            activeIdx = (activeIdx + 1) % filtered.length;
            renderList();
          }
        } else if (kev.key === 'ArrowUp') {
          kev.preventDefault();
          if (filtered.length > 0) {
            activeIdx = (activeIdx - 1 + filtered.length) % filtered.length;
            renderList();
          }
        } else if (kev.key === 'Enter') {
          kev.preventDefault();
          if (filtered[activeIdx]) jumpTo(filtered[activeIdx]);
        }
      });
      document.addEventListener('mousedown', onOutside, true);
      renderList();
      filterInp.focus();
      return;
    }
    if (ev.key === 'F12' && !mod && !ev.altKey && !ev.shiftKey) {
      ev.preventDefault();
      ev.stopPropagation();
      const start = scriptTextareaEl.selectionStart || 0;
      const decl = findLuauDeclaration(scriptTextareaEl.value, start);
      if (decl) {
        scriptTextareaEl.focus();
        scriptTextareaEl.setSelectionRange(decl.offset, decl.offset + decl.name.length);
        syncScriptGutter();
        setStatus(`Jumped to ${decl.name} (line ${decl.line})`);
      }
      return;
    }
    if (mod && (keyLower === 'f' || keyLower === 'h')) {
      ev.preventDefault();
      if (activeUtilityDock !== 'find_replace') {
        toggleUtilityDock('find_replace');
      }
      const selectedText = scriptTextareaEl.value.slice(
        scriptTextareaEl.selectionStart,
        scriptTextareaEl.selectionEnd,
      );
      const findInput = document.getElementById('st-fr-find') as HTMLInputElement | null;
      const repInput = document.getElementById('st-fr-rep') as HTMLInputElement | null;
      if (findInput && selectedText && !selectedText.includes('\n')) {
        findInput.value = selectedText;
        findInput.dispatchEvent(new Event('input', { bubbles: true }));
      }
      if (keyLower === 'h' && repInput) {
        repInput.focus();
        repInput.select();
      } else if (findInput) {
        findInput.focus();
        findInput.select();
      }
      return;
    }
    if (mod && !ev.altKey && !ev.shiftKey && keyLower === 'j') {
      ev.preventDefault();
      ev.stopPropagation();
      const res = joinLuauLines(
        scriptTextareaEl.value,
        scriptTextareaEl.selectionStart || 0,
        scriptTextareaEl.selectionEnd || 0,
      );
      applyScriptEdit(res.text, res.selStart, res.selEnd);
      return;
    }
    if (ev.altKey && ev.shiftKey && !mod && keyLower === 'a') {
      ev.preventDefault();
      ev.stopPropagation();
      const res = toggleLuauBlockComment(
        scriptTextareaEl.value,
        scriptTextareaEl.selectionStart || 0,
        scriptTextareaEl.selectionEnd || 0,
      );
      applyScriptEdit(res.text, res.selStart, res.selEnd);
      return;
    }
    if (mod && ev.key === '/') {
      ev.preventDefault();
      ev.stopPropagation();
      scriptCommentSelection();
      return;
    }
    if (ev.key === 'F9') {
      ev.preventDefault();
      ev.stopPropagation();
      toggleActiveScriptBreakpoint();
      return;
    }
    if (ev.altKey && ev.shiftKey && keyLower === 'f') {
      ev.preventDefault();
      ev.stopPropagation();
      const start = scriptTextareaEl.selectionStart || 0;
      const end = scriptTextareaEl.selectionEnd || 0;
      if (end > start) {
        const res = formatLuauSelection(scriptTextareaEl.value, start, end);
        applyScriptEdit(res.text, res.selStart, res.selEnd);
        setStatus('Formatted selection');
      } else {
        scriptFormatDocument();
      }
      return;
    }
    if (
      ev.altKey &&
      !ev.ctrlKey &&
      !ev.metaKey &&
      !ev.shiftKey &&
      (ev.key === 'ArrowUp' || ev.key === 'ArrowDown')
    ) {
      ev.preventDefault();
      const res = moveLuauLines(
        scriptTextareaEl.value,
        scriptTextareaEl.selectionStart || 0,
        scriptTextareaEl.selectionEnd || 0,
        ev.key === 'ArrowUp' ? 'up' : 'down',
      );
      applyScriptEdit(res.text, res.selStart, res.selEnd);
      return;
    }
    if (
      (ev.altKey &&
        ev.shiftKey &&
        !ev.ctrlKey &&
        !ev.metaKey &&
        (ev.key === 'ArrowDown' || ev.key === 'ArrowUp')) ||
      (mod && ev.shiftKey && !ev.altKey && keyLower === 'd')
    ) {
      ev.preventDefault();
      const dir = ev.altKey && ev.shiftKey && ev.key === 'ArrowUp' ? 'up' : 'down';
      const res = duplicateLuauLines(
        scriptTextareaEl.value,
        scriptTextareaEl.selectionStart || 0,
        scriptTextareaEl.selectionEnd || 0,
        dir,
      );
      applyScriptEdit(res.text, res.selStart, res.selEnd);
      return;
    }
    if (ev.key === 'Tab' && !ev.ctrlKey && !ev.metaKey && !ev.altKey) {
      ev.preventDefault();
      const start = scriptTextareaEl.selectionStart || 0;
      const end = scriptTextareaEl.selectionEnd || 0;
      const res = ev.shiftKey
        ? outdentLuauSelection(scriptTextareaEl.value, start, end)
        : indentLuauSelection(scriptTextareaEl.value, start, end);
      applyScriptEdit(res.text, res.selStart, res.selEnd);
    }
  });
  const leftCol = document.getElementById('st-left-col') as HTMLElement;
  const dockToolbox = document.getElementById('st-dock-toolbox') as HTMLElement;
  const dockTerrain = document.getElementById('st-dock-terrain') as HTMLElement;
  const splitLeft = document.getElementById('st-split-left') as HTMLElement;
  const tbMountEl = document.getElementById('st-tb-mount') as HTMLElement;
  const viewportWrap = document.getElementById('st-viewport-wrap') as HTMLElement;
  const canvas = document.getElementById('studio-canvas') as HTMLCanvasElement;
  const explorerFilterInput = document.getElementById('st-explorer-filter') as HTMLInputElement;
  const selectedIds = new Set<number>();
  let preserveMultiSelection = false;
  let inMultiBroadcast = false;

  const applySelectionClick = (id: number, mods?: { ctrlKey?: boolean; shiftKey?: boolean; metaKey?: boolean }) => {
    if (playMode) {
      if (liveDynParts.some((p) => p.id === id)) {
        selectedLivePartId = id;
        selectedLiveNodeKey = null;
        selectedIds.clear();
        selectedIds.add(id);
        viewportDirty = true;
        glViewport.markDirty();
        if (state) {
          renderExplorer(state);
          renderProperties(state);
          renderRibbon(state);
          if (playContextMode === 'Server') {
            glViewport.render(buildRenderStateForViewport(state), selectedIds);
          }
        }
        return;
      }
      if (id >= 900000) {
        selectedLivePartId = null;
        selectedIds.clear();
        selectedIds.add(id);
        viewportDirty = true;
        glViewport.markDirty();
        if (state) {
          renderProperties(state);
          renderRibbon(state);
          if (playContextMode === 'Server') {
            glViewport.render(buildRenderStateForViewport(state), selectedIds);
          }
        }
        return;
      }
      selectedLivePartId = null;
      selectedLiveNodeKey = null;
    } else {
      selectedLivePartId = null;
    }
    const isMod = Boolean(mods?.ctrlKey || mods?.shiftKey || mods?.metaKey);
    if (isMod && id > 0) {
      if (selectedIds.size === 0 && state && state.selectedId > 0) {
        selectedIds.add(state.selectedId);
      }
      if (selectedIds.has(id)) {
        selectedIds.delete(id);
      } else {
        selectedIds.add(id);
      }
      const nextPrimary = selectedIds.has(id)
        ? id
        : (Array.from(selectedIds).pop() ?? 0);
      preserveMultiSelection = true;
      dispatchEvent(10, nextPrimary);
      preserveMultiSelection = false;
      if (nextPrimary > 0) explorerCtrl?.syncCursorFromMouse(nextPrimary, { focusTree: false });
      return;
    }
    selectedIds.clear();
    if (id > 0) selectedIds.add(id);
    dispatchEvent(10, id);
    if (id > 0) explorerCtrl?.syncCursorFromMouse(id, { focusTree: false });
  };

  const applyMarqueeSelection = (partIds: number[], additive: boolean) => {
    const prevKey = Array.from(selectedIds).sort((a, b) => a - b).join(',');
    selectedLivePartId = null;
    if (additive) {
      if (selectedIds.size === 0 && state && state.selectedId > 0) {
        selectedIds.add(state.selectedId);
      }
      // Studio SelectionHelper.luau:150-200: extend is symmetric difference (XOR).
      for (const pid of partIds) {
        if (selectedIds.has(pid)) selectedIds.delete(pid);
        else selectedIds.add(pid);
      }
    } else {
      selectedIds.clear();
      for (const pid of partIds) selectedIds.add(pid);
    }
    const selList = Array.from(selectedIds);
    const nextKey = selList.slice().sort((a, b) => a - b).join(',');
    if (nextKey === prevKey) return;
    const nextPrimary = selList.length > 0 ? selList[0] : 0;
    preserveMultiSelection = true;
    dispatchEvent(10, nextPrimary, selList.length > 1 ? selList.join(',') : '');
    preserveMultiSelection = false;
    if (nextPrimary > 0) explorerCtrl?.syncCursorFromMouse(nextPrimary, { focusTree: false });
  };

  const glViewport: StudioWebGLViewportHandle = createStudioWebGLViewport(canvas, {
    onSelect: (id: number, mods?: { ctrlKey?: boolean; shiftKey?: boolean; metaKey?: boolean }) => {
      applySelectionClick(id, mods);
    },
    onMarqueeSelect: (partIds: number[], additive: boolean) => {
      applyMarqueeSelection(partIds, additive);
    },
    onMovePart: (id: number, x: number, y: number, z: number) => {
      if (playMode && liveDynParts.some((p) => p.id === id)) {
        scheduleLivePartUpdate(id, { x, y, z });
        viewportDirty = true;
        return;
      }
      dispatchEvent(19, id, `pos=${x.toFixed(2)}, ${y.toFixed(2)}, ${z.toFixed(2)}`);
      if (playMode && liveRoomId) {
        sendBridgeMessage('set_prop', { partId: id, patch: { x, y, z } });
      }
    },
    onScalePart: (id: number, sx: number, sy: number, sz: number, x: number, y: number, z: number) => {
      if (playMode && liveDynParts.some((p) => p.id === id)) {
        scheduleLivePartUpdate(id, { sx, sy, sz, x, y, z });
        viewportDirty = true;
        return;
      }
      dispatchEvent(19, id, `size=${sx.toFixed(2)}, ${sy.toFixed(2)}, ${sz.toFixed(2)}`);
      dispatchEvent(19, id, `pos=${x.toFixed(2)}, ${y.toFixed(2)}, ${z.toFixed(2)}`);
      if (playMode && liveRoomId) {
        sendBridgeMessage('set_prop', { partId: id, patch: { sx, sy, sz, x, y, z } });
      }
    },
    onRotatePart: (id: number, rx: number, ry: number, rz: number) => {
      if (playMode && liveDynParts.some((p) => p.id === id)) {
        scheduleLivePartUpdate(id, { rx, yaw: ry, rz });
        viewportDirty = true;
        return;
      }
      dispatchEvent(19, id, `rot=${rx.toFixed(2)}, ${ry.toFixed(2)}, ${rz.toFixed(2)}`);
      if (playMode && liveRoomId) {
        sendBridgeMessage('set_prop', { partId: id, patch: { rx, ry, rz, yaw: ry } });
      }
    },
    onPivotChange: (id: number, px: number, py: number, pz: number) => {
      setOverlayProp(id, 'PivotOffset', `${px.toFixed(2)}, ${py.toFixed(2)}, ${pz.toFixed(2)}`, true);
      viewportDirty = true;
      glViewport.markDirty();
      if (state) renderProperties(state);
    },
    onBatchTransform: (ops) => {
      if (ops.length === 0) return;
      const wsOps: typeof ops = [];
      if (playMode) {
        for (const op of ops) {
          if (!liveDynParts.some((p) => p.id === op.id)) {
            wsOps.push(op);
            continue;
          }
          const patch: Record<string, number> = {};
          if (op.x !== undefined && op.y !== undefined && op.z !== undefined) {
            patch.x = op.x;
            patch.y = op.y;
            patch.z = op.z;
          }
          if (op.sx !== undefined && op.sy !== undefined && op.sz !== undefined) {
            patch.sx = op.sx;
            patch.sy = op.sy;
            patch.sz = op.sz;
          }
          if (op.ry !== undefined) {
            patch.yaw = op.ry;
          }
          if (Object.keys(patch).length > 0) {
            scheduleLivePartUpdate(op.id, patch);
          }
        }
        if (wsOps.length === 0) {
          viewportDirty = true;
          return;
        }
      }
      if (!exp) return;
      const targetOps = playMode ? wsOps : ops;
      for (const op of targetOps) {
        if (op.sx !== undefined && op.sy !== undefined && op.sz !== undefined) {
          exp.rbx_studio_wasm_ui_event(
            19,
            op.id,
            writeScratchString(`size=${op.sx.toFixed(2)}, ${op.sy.toFixed(2)}, ${op.sz.toFixed(2)}`),
          );
        }
        if (op.x !== undefined && op.y !== undefined && op.z !== undefined) {
          exp.rbx_studio_wasm_ui_event(
            19,
            op.id,
            writeScratchString(`pos=${op.x.toFixed(2)}, ${op.y.toFixed(2)}, ${op.z.toFixed(2)}`),
          );
        }
        if (op.rx !== undefined && op.ry !== undefined && op.rz !== undefined) {
          exp.rbx_studio_wasm_ui_event(
            19,
            op.id,
            writeScratchString(`rot=${op.rx.toFixed(2)}, ${op.ry.toFixed(2)}, ${op.rz.toFixed(2)}`),
          );
        }
      }
      const next = syncState();
      viewportDirty = true;
      if (next) renderProperties(next);
    },
    onToggleLock: (id: number) => {
      if (id < 100) return;
      if (lockedPartIds.has(id)) {
        lockedPartIds.delete(id);
      } else {
        lockedPartIds.add(id);
      }
      applyViewportRenderOptions();
      if (state) renderRibbon(state);
    },
    onContextMenu: ({ x, y, hitId }) => {
      if (!state || state.screen !== 1) return;
      const hasHit = hitId !== null && hitId > 0;
      let targetId = 0;

      if (hasHit) {
        if (playMode) {
          const live = liveDynParts.find((p) => p.id === hitId);
          if (live) {
            selectedLivePartId = live.id;
            selectedLiveNodeKey = null;
            selectedIds.clear();
            selectedIds.add(live.id);
            targetId = live.id;
            renderExplorer(state);
            renderProperties(state);
            renderRibbon(state);
            viewportDirty = true;
            glViewport.markDirty();
          } else {
            // Non-live static workspace part in Play Mode: target it read-only instead of empty sky.
            selectedLivePartId = null;
            selectedLiveNodeKey = null;
            targetId = hitId;
          }
        } else {
          // Select clicked part or its top-level Model/Tool ancestor unless already selected.
          const nodes = state.explorer || [];
          const byId = new Map<number, StudioExplorerNode>();
          for (const n of nodes) byId.set(n.id, n);
          if (selectedIds.has(hitId)) {
            targetId = hitId;
          } else {
            let cur = byId.get(hitId);
            let topContainer = 0;
            const seen = new Set<number>();
            while (cur && cur.parentId >= 100 && !seen.has(cur.id)) {
              seen.add(cur.id);
              const parent = byId.get(cur.parentId);
              if (!parent) break;
              if (parent.className === 'Model' || parent.className === 'Tool') {
                topContainer = parent.id;
                if (selectedIds.has(parent.id)) {
                  targetId = parent.id;
                  break;
                }
              }
              cur = parent;
            }
            if (!targetId) targetId = topContainer || hitId;
            if (!selectedIds.has(targetId)) {
              selectedIds.clear();
              selectedIds.add(targetId);
              dispatchEvent(10, targetId);
              explorerCtrl?.syncCursorFromMouse(targetId, { focusTree: false });
              state = syncState() || state;
              if (state) {
                renderExplorer(state);
                renderProperties(state);
                renderRibbon(state);
              }
              viewportDirty = true;
              glViewport.markDirty();
            }
          }
        }
      }

      closeOutputCtxMenu();
      closeOutputOptsMenu();
      const menu = document.createElement('div');
      menu.className = 'st-ctx-menu';
      menu.setAttribute('role', 'menu');
      menu.addEventListener('contextmenu', (ev) => {
        ev.preventDefault();
        ev.stopPropagation();
      });

      const addSep = () => {
        const s = document.createElement('div');
        s.className = 'st-ctx-sep';
        menu.appendChild(s);
      };
      const addItem = (
        label: string,
        shortcut: string,
        onClick: () => void,
        opts?: { disabled?: boolean; icon?: string },
      ) => {
        const b = document.createElement('button');
        b.type = 'button';
        b.className = 'st-ctx-item';
        b.setAttribute('role', 'menuitem');
        if (opts?.disabled) {
          b.disabled = true;
          b.style.cursor = 'default';
        }
        const ico = document.createElement('span');
        ico.className = 'st-ctx-icon';
        ico.setAttribute('aria-hidden', 'true');
        if (opts?.icon) {
          const im = document.createElement('img');
          im.src = bustStudioIconUrl(opts.icon);
          im.width = 16;
          im.height = 16;
          im.alt = '';
          im.draggable = false;
          ico.appendChild(im);
        }
        b.appendChild(ico);
        const lbl = document.createElement('span');
        lbl.className = 'st-ctx-label';
        lbl.textContent = label;
        b.appendChild(lbl);
        if (shortcut) {
          const sc = document.createElement('span');
          sc.className = 'st-ctx-shortcut';
          sc.textContent = shortcut;
          b.appendChild(sc);
        }
        if (!opts?.disabled) {
          b.addEventListener('click', (ev) => {
            ev.stopPropagation();
            closeOutputCtxMenu();
            onClick();
          });
        }
        menu.appendChild(b);
      };

      const insertPartAt = (parentId: number) => {
        if (playMode) {
          void spawnLivePart({ nearPlayer: true, shape: 1 });
          return;
        }
        const before = new Set((state?.explorer || []).map((n) => n.id));
        dispatchEvent(24, parentId, 'Part');
        expandedNodes.add(parentId);
        state = syncState() || state;
        const created = (state?.explorer || []).find((n) => !before.has(n.id));
        if (created) notifyExplorerInserted(created.id);
        if (state) {
          renderExplorer(state);
          renderProperties(state);
          renderRibbon(state);
        }
        viewportDirty = true;
        glViewport.markDirty();
      };

      if (hasHit && targetId > 0) {
        const livePart = playMode ? liveDynParts.find((p) => p.id === targetId) : undefined;
        const canModify = !playMode && targetId >= 100;
        const actionIds = !playMode ? getDraggableTargetIds(targetId) : [];
        const hasChildren = !playMode && (state?.explorer || []).some((n) => n.parentId === targetId);
        const hasModelTarget =
          !playMode &&
          actionIds.some(
            (id) => (state?.explorer || []).find((n) => n.id === id)?.className === 'Model',
          );
        const isPartTarget = playMode
          ? Boolean(livePart)
          : (state?.parts || []).some((p) => p.id === targetId);
        const targetPartIds = !playMode
          ? actionIds.filter((id) => (state?.parts || []).some((p) => p.id === id))
          : [];
        const effectivePartIds =
          targetPartIds.length > 0
            ? targetPartIds
            : (hitId !== null && (state?.parts || []).some((p) => p.id === hitId) ? [hitId] : []);
        const isAnchored = playMode
          ? Boolean(livePart?.anchored)
          : effectivePartIds.length > 0 &&
            effectivePartIds.every((id) =>
              Boolean((state?.parts || []).find((p) => p.id === id)?.anchored),
            );
        const lockTargets =
          effectivePartIds.length > 0
            ? effectivePartIds
            : (targetId >= 100 ? [targetId] : []);
        const isLocked =
          !playMode && lockTargets.length > 0 && lockTargets.every((id) => lockedPartIds.has(id));

        addItem('Cut', 'Ctrl+X', () => cutExplorerIds(actionIds), { disabled: !canModify, icon: '/studio-icons/ribbon_cut_16.png' });
        addItem('Copy', 'Ctrl+C', () => copyExplorerIds(actionIds), { disabled: !canModify, icon: '/studio-icons/ribbon_copy_16.png' });
        addItem('Paste Into', 'Ctrl+Shift+V', () => pasteIntoTarget(targetId), {
          disabled: playMode || (explorerClipboardIds.length === 0 && !canModify),
          icon: '/studio-icons/ribbon_paste_16.png',
        });
        addItem(
          'Duplicate',
          'Ctrl+D',
          () => {
            if (livePart) void duplicateLivePart(livePart);
            else duplicateExplorerIds(actionIds);
          },
          { disabled: playMode ? !livePart : !canModify, icon: '/studio-icons/ribbon_duplicate_16.png' },
        );
        addItem('Delete', 'Del', () => deleteSelectedItems(), {
          disabled: playMode ? !livePart : !canModify,
          icon: '/studio-icons/ctx_delete.png',
        });
        addSep();
        addItem('Group', 'Ctrl+G', () => groupExplorerIds(actionIds), { disabled: !canModify, icon: '/studio-icons/ribbon_group_16.png' });
        addItem('Ungroup', 'Ctrl+U', () => ungroupExplorerIds(actionIds), {
          disabled: !hasModelTarget,
          icon: '/studio-icons/ribbon_ungroup_16.png',
        });
        addSep();
        addItem('Select Children', '', () => selectChildrenOf(targetId), {
          disabled: !hasChildren,
          icon: '/studio-icons/ribbon_selectchildren_16.png',
        });
        addItem(
          'Zoom To',
          'F',
          () => {
            if (livePart) {
              glViewport.focusPart(livePart);
              glViewport.markDirty();
              viewportDirty = true;
              return;
            }
            if (isPartTarget) {
              focusSelectedPart();
              return;
            }
            const kids = (state?.explorer || [])
              .filter((n) => n.parentId === targetId)
              .map((c) => c.id);
            const firstPart = (state?.parts || []).find(
              (p) => p.id === targetId || kids.includes(p.id),
            );
            if (firstPart) {
              glViewport.focusPart(firstPart);
              glViewport.markDirty();
              viewportDirty = true;
            }
          },
          { disabled: !isPartTarget && !hasChildren, icon: '/studio-icons/ctx_zoomto.png' },
        );
        addSep();
        addItem('Insert Part', '', () => insertPartAt(playMode ? 1 : targetId), { icon: '/studio-icons/ribbon_part_block_16.png' });
        addSep();
        addItem(
          isAnchored ? 'Anchor (On)' : 'Anchor',
          '',
          () => {
            if (livePart) {
              void updateLivePart(livePart.id, { anchored: !livePart.anchored });
              return;
            }
            const nextVal = isAnchored ? '0' : '1';
            for (const pid of effectivePartIds) {
              dispatchEvent(19, pid, `anchored=${nextVal}`);
            }
            state = syncState() || state;
            if (state) {
              renderProperties(state);
              renderRibbon(state);
            }
            viewportDirty = true;
            glViewport.markDirty();
          },
          { disabled: playMode ? !livePart : effectivePartIds.length === 0, icon: '/studio-icons/ribbon_anchor_16.png' },
        );
        addItem(
          isLocked ? 'Lock (On)' : 'Lock',
          '',
          () => {
            for (const pid of lockTargets) {
              if (isLocked) lockedPartIds.delete(pid);
              else lockedPartIds.add(pid);
            }
            applyViewportRenderOptions();
            if (state) {
              renderProperties(state);
              renderRibbon(state);
            }
            viewportDirty = true;
            glViewport.markDirty();
          },
          { disabled: playMode || lockTargets.length === 0, icon: isLocked ? '/studio-icons/ribbon_unlock_16.png' : '/studio-icons/ribbon_lock_16.png' },
        );
      } else {
        addItem('Paste', 'Ctrl+V', () => pasteIntoTarget(1), {
          disabled: playMode || explorerClipboardIds.length === 0,
          icon: '/studio-icons/ribbon_paste_16.png',
        });
        addItem('Select All', 'Ctrl+A', () => selectAllParts(), {
          disabled: playMode || !(state.parts && state.parts.length > 0),
          icon: '/studio-icons/ribbon_selectall_16.png',
        });
        addSep();
        addItem('Insert Part', '', () => insertPartAt(1), { icon: '/studio-icons/ribbon_part_block_16.png' });
        addSep();
        addItem('Zoom To Extents', '', () => {
          glViewport.resetCamera();
          viewportDirty = true;
          glViewport.markDirty();
        }, { icon: '/studio-icons/ctx_zoomto.png' });
      }

      menu.style.left = `${Math.max(12, x)}px`;
      menu.style.top = `${Math.max(12, y)}px`;
      document.body.appendChild(menu);
      const menuRect = menu.getBoundingClientRect();
      const clampedX = Math.max(12, Math.min(x, window.innerWidth - menuRect.width - 12));
      const clampedY = Math.max(12, Math.min(y, window.innerHeight - menuRect.height - 12));
      menu.style.left = `${Math.round(clampedX)}px`;
      menu.style.top = `${Math.round(clampedY)}px`;
      outputCtxMenu = menu;
    },
  });
  applyViewportRenderOptions();
  const terrainEngine = new StudioTerrainEngine();
  glViewport.setTerrainEngine(terrainEngine);

  const getSelectedPartIdsForView = (): number[] => {
    const ids = new Set<number>();
    for (const sid of selectedIds) {
      if (sid >= 100) ids.add(sid);
    }
    if (ids.size === 0 && state && state.selectedId >= 100) {
      ids.add(state.selectedId);
    }
    return Array.from(ids);
  };

  let studioViewRegistryRef: StudioViewRegistry | null = null;
  const clothingFitBaselines = new Map<
    number,
    { x: number; y: number; z: number; sx: number; sy: number; sz: number }
  >();
  const studioViewCtx: StudioViewContext = {
    dispatchEvent: (kind: number, id?: number, arg?: string) => dispatchEvent(kind, id ?? 0, arg ?? ''),
    getState: () => state,
    getOpenScriptTabs: () =>
      openScriptTabs.map((t) => ({
        id: t.id,
        name: t.name,
        className: t.className,
        source: t.source,
        savedSource: t.savedSource,
        dirty: t.dirty,
      })),
    openScriptTab: (node) => openScriptTab(node),
    saveScriptTab: (id) => {
      const tab = openScriptTabs.find((t) => t.id === id);
      if (!tab) return false;
      tab.savedSource = tab.source;
      tab.dirty = false;
      scriptSavedSourceStore.set(id, tab.source);
      renderDocTabs();
      return true;
    },
    toggleToolbox: (force?: boolean) => toggleToolbox(force),
    toggleDebuggerDock: (tab?: 'callstack' | 'watch' | 'breakpoints' | 'remote') => {
      if (tab) {
        debuggerTab = tab;
        debuggerOpen = true;
        dockDebugger.hidden = false;
        renderDebuggerDock();
      } else {
        toggleDebuggerDock();
      }
    },
    toggleUtilityDock: (kind: string | null) => toggleUtilityDock(kind as UtilityDockKind | null),
    logOutput,
    terrainEngine,
    isPlayMode: () => playMode,
    onTerrainChanged: (immediate?: boolean) => {
      viewportDirty = true;
      glViewport.markDirty();
      if (playMode && liveRoomId) {
        scheduleTerrainSync(liveRoomId, Boolean(immediate));
      }
    },
    setTerrainBrush: (brush: TerrainBrushState | null) => {
      glViewport.setTerrainBrush(brush);
      viewportDirty = true;
      glViewport.markDirty();
    },
    applyMaterial: (materialName: string, color?: [number, number, number]) => {
      if (playMode) {
        if (selectedLivePartId === null) return;
        void updateLivePart(selectedLivePartId, {
          material: materialName,
          ...(color ? { r: color[0], g: color[1], b: color[2] } : {}),
        });
        return;
      }
      const ids = getSelectedPartIdsForView();
      if (ids.length === 0) {
        return;
      }
      for (const pid of ids) {
        dispatchEvent(19, pid, `material=${materialName}`);
        if (color) {
          dispatchEvent(19, pid, `color=${color[0]},${color[1]},${color[2]}`);
        }
      }
      viewportDirty = true;
      glViewport.markDirty();
      if (state) renderProperties(state);
    },
    applyCustomMaterialTexture: (
      _name: string,
      dataUrl: string,
      avgColor: [number, number, number],
      baseMaterial: string,
    ) => {
      if (playMode) {
        if (selectedLivePartId === null) return;
        void updateLivePart(selectedLivePartId, {
          material: baseMaterial,
          r: avgColor[0],
          g: avgColor[1],
          b: avgColor[2],
        });
        return;
      }
      const ids = getSelectedPartIdsForView();
      if (ids.length === 0) {
        return;
      }
      for (const pid of ids) {
        dispatchEvent(19, pid, `material=${baseMaterial}`);
        dispatchEvent(19, pid, `color=${avgColor[0]},${avgColor[1]},${avgColor[2]}`);
        glViewport.setPartMesh?.(pid, { meshUrl: '', textureUrl: dataUrl });
      }
      viewportDirty = true;
      glViewport.markDirty();
      if (state) renderProperties(state);
    },
    importCustomMesh: (mesh) => {
      const beforeIds = new Set((state?.parts || []).map((p) => p.id));
      dispatchEvent(24, 1, 'Part');
      const afterParts = state?.parts || [];
      const created = afterParts.find((p) => !beforeIds.has(p.id));
      if (!created) {
        logOutput(`Import 3D: failed to create part for "${mesh.name}".`);
        return;
      }
      const newId = created.id;
      const sx = Math.max(0.2, mesh.bounds.sx || 4);
      const sy = Math.max(0.2, mesh.bounds.sy || 4);
      const sz = Math.max(0.2, mesh.bounds.sz || 4);
      dispatchEvent(19, newId, `name=${mesh.name}`);
      dispatchEvent(19, newId, `size=${sx.toFixed(2)}, ${sy.toFixed(2)}, ${sz.toFixed(2)}`);
      glViewport.setCustomPartGeometry(newId, mesh.vertices, mesh.normals);
      applySelectionClick(newId);
      viewportDirty = true;
      glViewport.markDirty();
      if (state) renderProperties(state);
    },
    getCanvas: () => canvas,
    startTeamTest: () => startTeamTestSession(),
    cleanupTeamTest: () => {
      teamTestRoomId = '';
      stopPlayViewport({ deleteRoom: true });
      dispatchEvent(9, 25);
    },
    getLiveRoomInfo: () => ({
      roomId: liveRoomId,
      placeId: String(Number(activePlaceId) > 0 ? activePlaceId : '1818'),
      owned: liveRoomOwnedByMe,
      teamTestRoomId,
      players: livePlayers.map((p) => ({
        label: p.label,
        accountId: p.accountId,
        sessionId: p.sessionId,
      })),
    }),
    convertR6ToR15: () => {
      const r6Map: Record<string, Array<{ name: string; sy: number; ox: number; oy: number }>> = {
        Torso: [
          { name: 'UpperTorso', sy: 1.2, ox: 0, oy: 0.4 },
          { name: 'LowerTorso', sy: 0.8, ox: 0, oy: -0.6 },
        ],
        'Left Arm': [
          { name: 'LeftUpperArm', sy: 0.8, ox: 0, oy: 0.6 },
          { name: 'LeftLowerArm', sy: 0.8, ox: 0, oy: -0.2 },
          { name: 'LeftHand', sy: 0.4, ox: 0, oy: -0.8 },
        ],
        'Right Arm': [
          { name: 'RightUpperArm', sy: 0.8, ox: 0, oy: 0.6 },
          { name: 'RightLowerArm', sy: 0.8, ox: 0, oy: -0.2 },
          { name: 'RightHand', sy: 0.4, ox: 0, oy: -0.8 },
        ],
        'Left Leg': [
          { name: 'LeftUpperLeg', sy: 0.8, ox: 0, oy: 0.6 },
          { name: 'LeftLowerLeg', sy: 0.8, ox: 0, oy: -0.2 },
          { name: 'LeftFoot', sy: 0.4, ox: 0, oy: -0.8 },
        ],
        'Right Leg': [
          { name: 'RightUpperLeg', sy: 0.8, ox: 0, oy: 0.6 },
          { name: 'RightLowerLeg', sy: 0.8, ox: 0, oy: -0.2 },
          { name: 'RightFoot', sy: 0.4, ox: 0, oy: -0.8 },
        ],
      };
      const partsSnapshot = (state?.parts || []).slice();
      let converted = 0;
      for (const p of partsSnapshot) {
        const specs = r6Map[p.name];
        if (!specs) continue;
        for (const sp of specs) {
          const before = new Set((state?.parts || []).map((q) => q.id));
          dispatchEvent(24, 1, 'Part');
          const created = (state?.parts || []).find((q) => !before.has(q.id));
          if (!created) continue;
          dispatchEvent(19, created.id, `name=${sp.name}`);
          dispatchEvent(
            19,
            created.id,
            `size=${(p.sx || 1).toFixed(2)}, ${sp.sy.toFixed(2)}, ${(p.sz || 1).toFixed(2)}`,
          );
          dispatchEvent(
            19,
            created.id,
            `pos=${(p.x + sp.ox).toFixed(2)}, ${(p.y + sp.oy).toFixed(2)}, ${p.z.toFixed(2)}`,
          );
          dispatchEvent(19, created.id, `color=${p.r},${p.g},${p.b}`);
        }
        converted++;
      }
      viewportDirty = true;
      glViewport.markDirty();
      if (state) {
        renderExplorer(state);
        renderProperties(state);
      }
      return converted;
    },
    applyClothingFit: (patch) => {
      const ids = getSelectedPartIdsForView();
      if (ids.length === 0) {
        return;
      }
      for (const pid of ids) {
        const part = (state?.parts || []).find((p) => p.id === pid);
        if (!part) continue;
        let base = clothingFitBaselines.get(pid);
        if (!base) {
          base = {
            x: part.x,
            y: part.y,
            z: part.z,
            sx: part.sx || 1,
            sy: part.sy || 1,
            sz: part.sz || 1,
          };
          clothingFitBaselines.set(pid, base);
        }
        const nx = base.x + patch.ox;
        const ny = base.y + patch.oy;
        const nz = base.z + patch.oz;
        const sc = Math.max(0.1, patch.scale || 1);
        dispatchEvent(19, pid, `pos=${nx.toFixed(2)}, ${ny.toFixed(2)}, ${nz.toFixed(2)}`);
        dispatchEvent(
          19,
          pid,
          `size=${(base.sx * sc).toFixed(2)}, ${(base.sy * sc).toFixed(2)}, ${(base.sz * sc).toFixed(2)}`,
        );
        dispatchEvent(19, pid, `rot=0.00, ${patch.rot.toFixed(2)}, 0.00`);
      }
      viewportDirty = true;
      glViewport.markDirty();
      if (state) renderProperties(state);
    },
  };
  studioViewRegistryRef = createStudioViewRegistry(studioViewCtx);
  const rightCol = document.getElementById('st-right-col') as HTMLElement;
  const splitRight = document.getElementById('st-split-right') as HTMLElement;
  const splitProps = document.getElementById('st-split-props') as HTMLElement;
  const splitOutput = document.getElementById('st-split-output') as HTMLElement;
  const dockExplorer = document.getElementById('st-dock-explorer') as HTMLElement;
  const dockProperties = document.getElementById('st-dock-properties') as HTMLElement;
  const dockOutput = document.getElementById('st-dock-output') as HTMLElement;
  const dockDebugger = document.getElementById('st-dock-debugger') as HTMLElement;
  const dbgTitleEl = document.getElementById('st-dbg-title') as HTMLElement;
  const dbgToolbarEl = document.getElementById('st-dbg-toolbar') as HTMLElement;
  const dbgBodyEl = document.getElementById('st-dbg-body') as HTMLElement;
  const explorerTree = document.getElementById('st-explorer-tree') as HTMLElement;
  const propsBody = document.getElementById('st-properties-body') as HTMLElement;
  const outputList = document.getElementById('st-output-list') as HTMLElement;
  const outputFilterInput = document.getElementById('st-output-filter') as HTMLInputElement;
  const outputToolbar = document.getElementById('st-output-toolbar') as HTMLElement;
  const outputMsgBtn = document.getElementById('st-output-msg-btn') as HTMLButtonElement;
  const outputMsgLabel = document.getElementById('st-output-msg-label') as HTMLElement;
  const outputMsgMenu = document.getElementById('st-output-msg-menu') as HTMLElement;
  const outputCtxBtn = document.getElementById('st-output-ctx-btn') as HTMLButtonElement;
  const outputCtxLabel = document.getElementById('st-output-ctx-label') as HTMLElement;
  const outputCtxMenuDrop = document.getElementById('st-output-ctx-menu') as HTMLElement;
  const outputClearBtn = document.getElementById('st-output-clear') as HTMLButtonElement;
  const outputOptsBtn = document.getElementById('st-output-opts-btn') as HTMLButtonElement;
  const outputOptsMenu = document.getElementById('st-output-opts-menu') as HTMLElement;
  const outputOptTs = document.getElementById('st-output-opt-ts') as HTMLInputElement;
  const outputOptCtx = document.getElementById('st-output-opt-ctx') as HTMLInputElement;
  const outputOptClearPlay = document.getElementById('st-output-opt-clear-play') as HTMLInputElement;
  const cmdBar = document.getElementById('st-cmdbar') as HTMLElement;
  const cmdInput = document.getElementById('st-cmdbar-input') as HTMLInputElement;
  const cmdBarChevron = document.getElementById('st-cmdbar-chevron') as HTMLButtonElement | null;
  const modalLayer = document.getElementById('st-modal-layer') as HTMLElement;
  const ctxLayer = document.getElementById('st-ctx-layer') as HTMLElement;

  const dispatchEvent: StudioUiEventFn = (kind: number, id = 0, arg?: string) => {
    if (!exp) return;
    if (kind === 10 && !preserveMultiSelection) {
      selectedIds.clear();
      if (id > 0) selectedIds.add(id);
    }
    if (kind === 12) {
      const nextTheme: NextGenTheme = arg === 'light' || id === 0 ? 'light' : 'dark';
      document.documentElement.dataset.studioTheme = nextTheme;
      document.documentElement.style.colorScheme = nextTheme;
      try {
        window.localStorage.setItem('rbx-theme', nextTheme);
      } catch {
        // ignore storage restrictions
      }
      lastRibbonKey = '';
      lastPropsKey = '';
    }
    if (kind === 14 && (!arg || arg === '')) {
      localActiveModal = '';
    }
    const prevWasmUndoCount = state?.undoCount ?? 0;
    const argPtr = arg !== undefined ? writeScratchString(arg) : 0;
    let rc = exp.rbx_studio_wasm_ui_event(kind, id, argPtr);
    wasmStateDirty = true;
    // JS-side DataModel fallback for Insert Object / Constraint / UI / Effect classes rejected by WASM k_insert_classes[]
    if (kind === 24 && arg && !rc) {
      const cls = arg.trim();
      if (cls) {
        const nodes = state?.explorer || [];
        const uiClasses = new Set([
          'ScreenGui',
          'Frame',
          'TextLabel',
          'TextButton',
          'ImageLabel',
          'ImageButton',
          'ScrollingFrame',
          'TextBox',
          'UIListLayout',
          'UIGridLayout',
          'UIPageLayout',
          'UITableLayout',
          'UICorner',
          'UIStroke',
          'UIPadding',
          'UIGradient',
          'UIAspectRatioConstraint',
          'UISizeConstraint',
          'UITextSizeConstraint',
          'UIScale',
        ]);
        const scriptClasses = new Set(['ModuleScript', 'Script', 'LocalScript']);
        let parentId = id >= 100 ? id : 0;
        if (!parentId) {
          if (uiClasses.has(cls)) {
            parentId = nodes.find((n) => n.className === 'StarterGui' || n.name === 'StarterGui')?.id || 0;
          } else if (scriptClasses.has(cls)) {
            parentId = nodes.find((n) => n.className === 'ServerScriptService' || n.name === 'ServerScriptService')?.id || 0;
          }
        }
        if (!parentId) {
          parentId = nodes.find((n) => n.className === 'Workspace' || n.name === 'Workspace')?.id || 1;
        }
        const newId = nextLocalInstanceId++;
        const parentNode = nodes.find((n) => n.id === parentId);
        const node: StudioExplorerNode = {
          id: newId,
          parentId,
          name: cls,
          className: cls,
          depth: parentNode ? (parentNode.depth ?? 0) + 1 : 1,
        };
        localInstances.push(node);
        // Walk up ancestors so the newly inserted node is immediately visible in Explorer.
        let ancId = parentId;
        const ancSeen = new Set<number>();
        while (ancId > 0 && !ancSeen.has(ancId)) {
          ancSeen.add(ancId);
          expandedNodes.add(ancId);
          const anc = nodes.find((n) => n.id === ancId) || localInstances.find((n) => n.id === ancId);
          ancId = anc ? anc.parentId : 0;
        }
        selectedIds.clear();
        selectedIds.add(newId);
        localPlaceDirty = true;
        logOutput(`Inserted ${cls} "${node.name}"`);
        rc = 1;
        if (state) {
          state.explorer = [...(state.explorer || []), node];
          state.selectedId = newId;
        }
      }
    } else if (kind === 16 && arg && id >= 50000 && id < 900000) {
      const li = localInstances.find((n) => n.id === id);
      if (li) {
        li.name = arg;
        localPlaceDirty = true;
        rc = 1;
      }
    } else if (kind === 9 && id === 26 && state && state.selectedId >= 50000 && state.selectedId < 900000) {
      const idx = localInstances.findIndex((n) => n.id === state!.selectedId);
      if (idx >= 0) {
        localInstances.splice(idx, 1);
        localPlaceDirty = true;
        rc = 1;
      }
    }
    if (
      !inMultiBroadcast &&
      arg &&
      selectedIds.size > 1 &&
      selectedIds.has(id) &&
      (kind === 17 ||
        kind === 18 ||
        (kind === 19 &&
          (arg.startsWith('color=') ||
            arg.startsWith('material=') ||
            arg.startsWith('anchored=') ||
            arg.startsWith('canCollide=') ||
            arg.startsWith('locked=') ||
            arg.startsWith('transparency=') ||
            arg.startsWith('reflectance=') ||
            arg.startsWith('castShadow=') ||
            arg.startsWith('massless=') ||
            arg.startsWith('shape=') ||
            arg.startsWith('collisionGroup=') ||
            arg.startsWith('archivable=') ||
            arg.startsWith('canTouch=') ||
            arg.startsWith('canQuery=') ||
            arg.startsWith('topSurface=') ||
            arg.startsWith('bottomSurface=') ||
            arg.startsWith('frontSurface=') ||
            arg.startsWith('backSurface=') ||
            arg.startsWith('leftSurface=') ||
            arg.startsWith('rightSurface=') ||
            arg.startsWith('pivotOffset=') ||
            arg.startsWith('tags=') ||
            arg.startsWith('addTag=') ||
            arg.startsWith('removeTag=') ||
            arg.startsWith('materialVariant=') ||
            arg.startsWith('face='))))
    ) {
      inMultiBroadcast = true;
      exp.rbx_studio_wasm_ui_event(28, 1, 0);
      try {
        for (const otherId of selectedIds) {
          if (otherId === id) continue;
          const otherPtr = writeScratchString(arg);
          exp.rbx_studio_wasm_ui_event(kind, otherId, otherPtr);
        }
      } finally {
        exp.rbx_studio_wasm_ui_event(28, 0, 0);
        inMultiBroadcast = false;
      }
    }
    if (kind === 14 && arg && arg.length > 0 && !rc) {
      localActiveModal = arg;
    } else if (kind === 14 && arg && arg.length > 0 && rc) {
      localActiveModal = '';
    }
    if (kind === 26) {
      localPlaceDirty = false;
    }
    if (kind === 22 && arg && arg.startsWith('shortcut:')) {
      refreshCustomShortcuts();
    }
    if (kind === 22 && arg && arg.startsWith('showOutputTimestamps=')) {
      const next = arg.endsWith('=1') || arg.endsWith('=true');
      outputShowTimestamp = next;
      if (outputOptTs) outputOptTs.checked = next;
      renderOutputDock();
    } else if (kind === 22 && arg && arg.startsWith('showWelds=')) {
      showWeldsActive = arg.endsWith('=1') || arg.endsWith('=true');
      applyViewportRenderOptions();
    } else if (kind === 22 && arg && arg.startsWith('showConstraintDetails=')) {
      constraintDetailsActive = arg.endsWith('=1') || arg.endsWith('=true');
      vizModes.setModeEnabled('ContactPoints', constraintDetailsActive);
    } else if (kind === 22 && arg && arg.startsWith('showGrid=')) {
      showGridActive = arg.endsWith('=1') || arg.endsWith('=true');
      applyViewportRenderOptions();
    } else if (kind === 22 && arg && arg.startsWith('collisionCheck=')) {
      collisionsEnabled = arg.endsWith('=1') || arg.endsWith('=true');
      applyViewportRenderOptions();
    } else if (kind === 22 && arg && arg.startsWith('joinSurfaces=')) {
      joinSurfacesEnabled = arg.endsWith('=1') || arg.endsWith('=true');
    } else if (kind === 22 && arg && arg.startsWith('wireframeRendering=')) {
      wireframeActive = arg.endsWith('=1') || arg.endsWith('=true');
      applyViewportRenderOptions();
    } else if (kind === 22 && arg && arg.startsWith('uiVisibility=')) {
      uiVisibilityActive = arg.endsWith('=1') || arg.endsWith('=true');
      viewportWrap.dataset.uiVisibility = uiVisibilityActive ? 'on' : 'off';
      applyViewportRenderOptions();
    } else if (kind === 22 && arg && arg.startsWith('gridMaterial=')) {
      gridMaterialActive = arg.endsWith('=1') || arg.endsWith('=true');
      applyViewportRenderOptions();
    } else if (kind === 22 && arg && arg.startsWith('showBoundingBoxes=')) {
      boundingBoxesActive = arg.endsWith('=1') || arg.endsWith('=true');
      applyViewportRenderOptions();
    } else if (kind === 22 && arg && arg.startsWith('snapToGrid=')) {
      snapMoveEnabled = arg.endsWith('=1') || arg.endsWith('=true');
      applyViewportRenderOptions();
    } else if (kind === 22 && arg && arg.startsWith('snapRotate=')) {
      snapRotateEnabled = arg.endsWith('=1') || arg.endsWith('=true');
      applyViewportRenderOptions();
    } else if (kind === 22 && arg && arg.startsWith('moveIncrement=')) {
      const v = Number(arg.slice('moveIncrement='.length));
      if (Number.isFinite(v) && v >= 0) {
        snapMoveStep = Math.min(1000, v);
        applyViewportRenderOptions();
      }
    } else if (kind === 22 && arg && arg.startsWith('rotateIncrement=')) {
      const v = Number(arg.slice('rotateIncrement='.length));
      if (Number.isFinite(v) && v >= 0) {
        snapRotateStep = Math.min(360, v);
        applyViewportRenderOptions();
      }
    } else if (kind === 22 && arg && arg.startsWith('cameraSpeed=')) {
      const v = Number(arg.slice('cameraSpeed='.length));
      if (Number.isFinite(v) && v > 0) {
        // Studio Settings cameraSpeed is a multiplier (default 1.5 -> ~24 studs/s) or direct stud speed
        const flySpeed = v <= 10 ? v * 16 : v;
        nativeInput?.setFlySpeed?.(flySpeed);
      }
    }
    // Fast-path: avoid full Explorer innerHTML rebuild on selection-only, transform/prop edits, modals, tabs, or logs
    const isPropNonStruct =
      (kind === 19 && !(arg && (arg.startsWith('name=') || arg.startsWith('parent=')))) ||
      kind === 17 ||
      kind === 18 ||
      kind === 14 ||
      kind === 15 ||
      kind === 8 ||
      kind === 27;
    const isSelectOnly = kind === 10;
    const isRenameOnly = kind === 16 && Boolean(arg);
    if (isRenameOnly && explorerCtrl && arg) {
      explorerCtrl.updateRowName(id || (state?.selectedId ?? 0), arg);
    }
    skipExplorerInRenderUi = (isPropNonStruct || isSelectOnly || isRenameOnly) && Boolean(explorerCtrl && !playMode);
    lastRenderKey = '';
    try {
      renderUi();
    } finally {
      skipExplorerInRenderUi = false;
    }
    if (
      rc &&
      kind !== 20 &&
      kind !== 21 &&
      state &&
      ((state.undoCount ?? 0) > prevWasmUndoCount ||
        (state.canUndo && (kind === 16 || kind === 17 || kind === 18 || kind === 19 || kind === 24 || (kind === 9 && (id === 3 || id === 4 || id === 5 || id === 6 || id === 26 || id === 27 || id === 30 || id === 31 || id === 32 || id === 34 || id === 35 || id === 37 || id === 38 || id === 39 || (id >= 56 && id <= 61))))))
    ) {
      undoSourceStack.push('wasm');
      if (undoSourceStack.length > 128) undoSourceStack.shift();
      redoSourceStack.length = 0;
    }
    if (isSelectOnly) {
      if (explorerCtrl) {
        explorerCtrl.setSelection(Array.from(selectedIds), { syncHost: false, scrollIntoView: false });
      } else {
        fastSyncExplorerSelectionClasses(selectedIds);
      }
    }
    const isMultiSyncOp =
      kind === 20 ||
      kind === 21 ||
      (kind === 9 && (id === 27 || id === 28 || id === 29 || id === 33 || id === 36 || id === 42 || id === 43 || id === 70));
    if (rc && isMultiSyncOp && state && !playMode) {
      const wasmSel =
        Array.isArray(state.selectedIds) && state.selectedIds.length > 0
          ? state.selectedIds
          : state.selectedId > 0
            ? [state.selectedId]
            : [];
      selectedIds.clear();
      for (const sid of wasmSel) {
        if (sid > 0) selectedIds.add(sid);
      }
      if (explorerCtrl) {
        explorerCtrl.setSelection(Array.from(selectedIds), { syncHost: false, scrollIntoView: false });
      } else {
        fastSyncExplorerSelectionClasses(selectedIds);
      }
    }
    const isInsertOrUndoRedo =
      kind === 24 ||
      kind === 20 ||
      kind === 21 ||
      (kind === 9 && (id === 1 || id === 3 || id === 26 || id === 27 || id === 28 || id === 29 || id === 60 || id === 61));
    if (rc && isInsertOrUndoRedo && state && state.selectedId > 0) {
      notifyExplorerInserted(state.selectedId);
      if (kind === 20 || kind === 21 || (kind === 9 && (id === 28 || id === 29))) {
        explorerMod?.explorerRefresh?.({ force: true });
      }
    }
  };

  const wm: StudioWindowManager = installStudioWindowManager({
    workspaceEl: document.getElementById('st-workspace'),
    onLayoutChange: () => {
      viewportDirty = true;
      glViewport.markDirty();
    },
    onPanelClose: (panelId) => {
      if (panelId === 'toolbox') toggleToolbox(false);
      else if (panelId === 'terrain') toggleTerrainEditor(false);
      else if (panelId === 'utility') toggleUtilityDock(null);
      else if (panelId === 'explorer') dispatchEvent(9, 20);
      else if (panelId === 'properties') dispatchEvent(9, 21);
      else if (panelId === 'output') dispatchEvent(9, 22);
      else if (panelId === 'debugger') {
        if (debuggerOpen) toggleDebuggerDock();
      }
    },
  });
  wmRef = wm;
  (window as unknown as { __STUDIO_WM__?: StudioWindowManager }).__STUDIO_WM__ = wm;

  function openLocalModal(name: string, anchorEl?: Element | null): void {
    if (anchorEl) setModalAnchor(name, anchorEl);
    else clearModalAnchor();
    localActiveModal = name;
    dispatchEvent(14, 0, name);
  }

  function applyViewportRenderOptions(): void {
    const vp = glViewport as unknown as {
      setRenderOptions?: (opts: {
        wireframe?: boolean;
        showGrid?: boolean;
        gridSize?: number;
        boundingBoxes?: boolean;
        selectionStyle?: 'outline' | 'box' | 'both';
        showWelds?: boolean;
        snapMoveEnabled?: boolean;
        snapMoveStep?: number;
        snapRotateEnabled?: boolean;
        snapRotateStep?: number;
        localSpace?: boolean;
        pivotEditMode?: boolean;
        collisionsEnabled?: boolean;
        joinSurfacesEnabled?: boolean;
        lockedPartIds?: Set<number>;
        lockModeActive?: boolean;
        showViewSelector?: boolean;
      }) => void;
    };
    vp.setRenderOptions?.(
      applySelectionRenderMode(
        {
          wireframe: wireframeActive,
          showGrid: showGridActive,
          gridSize: gridSizeStuds,
          boundingBoxes: boundingBoxesActive,
          showWelds: showWeldsActive,
          snapMoveEnabled: pivotSnapActive || snapMoveEnabled,
          snapMoveStep,
          snapRotateEnabled: pivotSnapActive || snapRotateEnabled,
          snapRotateStep,
          localSpace: localSpaceMode,
          pivotEditMode: pivotEditActive,
          collisionsEnabled,
          joinSurfacesEnabled,
          lockedPartIds,
          lockModeActive,
          showViewSelector: viewSelectorActive,
        },
        selectionStyle,
      ),
    );
  }

  function logStatsSnapshot(mode: 'stats' | 'render' | 'physics' | 'network' | 'summary'): void {
    const cam = glViewport.getCameraState();
    const parts = state?.parts || [];
    const instances = state?.explorer || [];
    const anchoredCount = parts.filter((p) => p.anchored).length;
    if (mode === 'render') {
      logOutput(
        `[Render] ${smoothedFps.toFixed(1)} FPS (${lastFrameMs.toFixed(1)} ms), Parts=${parts.length}, Grid=${showGridActive ? `${gridSizeStuds}s` : 'Off'}, Wire=${wireframeActive ? 'On' : 'Off'}, BB=${boundingBoxesActive ? 'On' : 'Off'}`,
      );
    } else if (mode === 'physics') {
      logOutput(
        `[Physics] Anchored=${anchoredCount}, Dynamic=${parts.length - anchoredCount}, Parts=${parts.length}`,
      );
    } else if (mode === 'network') {
      logOutput(
        `[Network] Mode=${playMode ? `Play (${liveRoomId || 'connecting'})` : 'Edit'}`,
      );
    } else if (mode === 'summary') {
      logOutput(
        `[Summary] ${smoothedFps.toFixed(1)} FPS, Parts=${parts.length}, Instances=${instances.length}, Anchored=${anchoredCount}, Cam=(${cam.x.toFixed(1)}, ${cam.y.toFixed(1)}, ${cam.z.toFixed(1)})`,
      );
    } else {
      logOutput(
        `[Stats] ${smoothedFps.toFixed(1)} FPS (${lastFrameMs.toFixed(1)} ms), Parts=${parts.length}, Instances=${instances.length}, Cam=(${cam.x.toFixed(1)}, ${cam.y.toFixed(1)}, ${cam.z.toFixed(1)})`,
      );
    }
  }

  function snapshotPart(p: StudioPart): CsgPartSnapshot {
    return {
      id: p.id,
      name: p.name,
      className: p.className,
      x: p.x,
      y: p.y,
      z: p.z,
      sx: p.sx,
      sy: p.sy,
      sz: p.sz,
      r: p.r,
      g: p.g,
      b: p.b,
      transparency: typeof p.transparency === 'number' ? p.transparency : 0,
      anchored: Boolean(p.anchored),
      canCollide: p.canCollide !== false,
    };
  }

  function isCsgCandidate(p: StudioPart): boolean {
    if (p.name === 'Baseplate' || p.name === 'Terrain' || p.className === 'Terrain') return false;
    return p.sx < 128 || p.sz < 128;
  }

  function partsOverlapAabb(a: StudioPart, b: StudioPart): boolean {
    const axMin = a.x - a.sx * 0.5, axMax = a.x + a.sx * 0.5;
    const ayMin = a.y - a.sy * 0.5, ayMax = a.y + a.sy * 0.5;
    const azMin = a.z - a.sz * 0.5, azMax = a.z + a.sz * 0.5;
    const bxMin = b.x - b.sx * 0.5, bxMax = b.x + b.sx * 0.5;
    const byMin = b.y - b.sy * 0.5, byMax = b.y + b.sy * 0.5;
    const bzMin = b.z - b.sz * 0.5, bzMax = b.z + b.sz * 0.5;
    return axMin < bxMax && axMax > bxMin && ayMin < byMax && ayMax > byMin && azMin < bzMax && azMax > bzMin;
  }

  function findSiblingPartForCsg(sel: StudioPart, requireOverlap: boolean): StudioPart | null {
    const candidates = (state?.parts || []).filter((p) => p.id !== sel.id && isCsgCandidate(p));
    if (!candidates.length) return null;
    const overlapping = candidates.filter((p) => partsOverlapAabb(sel, p));
    if (overlapping.length > 0) return overlapping[0];
    if (requireOverlap) return null;
    let best: StudioPart | null = null;
    let bestDist = Infinity;
    for (const c of candidates) {
      const d = Math.hypot(c.x - sel.x, c.y - sel.y, c.z - sel.z);
      if (d < bestDist) {
        bestDist = d;
        best = c;
      }
    }
    return best;
  }

  function handleCsgNegate(): void {
    const sel = (state?.parts || []).find((p) => p.id === state?.selectedId);
    if (!sel) {
      return;
    }
    if (!csgHistory.has(sel.id)) {
      csgHistory.set(sel.id, { kind: 'negate', originals: [snapshotPart(sel)] });
    }
    try {
      const res = negatePart(sel, { resultId: sel.id, registry: defaultCsgRegistry });
      csgOpIdsByPart.set(sel.id, res.record.opId);
      const glBuf = defaultCsgRegistry.getGlBuffers(sel.id);
      if (glBuf && glBuf.positions.length > 0) {
        glViewport.setCustomPartGeometry(sel.id, glBuf.positions, glBuf.normals);
        viewportDirty = true;
        glViewport.markDirty();
      }
    } catch {
      // Keep native property fallback when geometry cannot be built.
    }
    exp?.rbx_studio_wasm_ui_event(28, 1, 0);
    try {
      dispatchEvent(19, sel.id, 'color=255,68,68');
      dispatchEvent(19, sel.id, 'transparency=0.45');
    } finally {
      exp?.rbx_studio_wasm_ui_event(28, 0, 0);
    }
  }

  function handleCsgUnion(): void {
    const multiParts =
      selectedIds.size > 1 && state?.parts
        ? state.parts.filter((p) => selectedIds.has(p.id) && isCsgCandidate(p))
        : [];
    const sel =
      multiParts[0] || (state?.parts || []).find((p) => p.id === state?.selectedId);
    if (!sel) {
      return;
    }
    const others =
      multiParts.length > 1
        ? multiParts.slice(1)
        : (() => {
            const o = findSiblingPartForCsg(sel, false);
            return o ? [o] : [];
          })();
    if (others.length === 0) {
      return;
    }
    const allParts = [sel, ...others];
    const originals = allParts.map(snapshotPart);
    let minX = Infinity, maxX = -Infinity;
    let minY = Infinity, maxY = -Infinity;
    let minZ = Infinity, maxZ = -Infinity;
    for (const p of allParts) {
      minX = Math.min(minX, p.x - p.sx * 0.5);
      maxX = Math.max(maxX, p.x + p.sx * 0.5);
      minY = Math.min(minY, p.y - p.sy * 0.5);
      maxY = Math.max(maxY, p.y + p.sy * 0.5);
      minZ = Math.min(minZ, p.z - p.sz * 0.5);
      maxZ = Math.max(maxZ, p.z + p.sz * 0.5);
    }
    const cx = (minX + maxX) * 0.5;
    const cy = (minY + maxY) * 0.5;
    const cz = (minZ + maxZ) * 0.5;
    const sx = Math.max(0.05, maxX - minX);
    const sy = Math.max(0.05, maxY - minY);
    const sz = Math.max(0.05, maxZ - minZ);
    csgHistory.set(sel.id, { kind: 'union', originals });
    try {
      const res = unionParts(allParts, false, { resultId: sel.id, registry: defaultCsgRegistry });
      csgOpIdsByPart.set(sel.id, res.record.opId);
      const glBuf = defaultCsgRegistry.getGlBuffers(sel.id);
      if (glBuf && glBuf.positions.length > 0) {
        glViewport.setCustomPartGeometry(sel.id, glBuf.positions, glBuf.normals);
        viewportDirty = true;
        glViewport.markDirty();
      }
    } catch {
      // Keep AABB fallback when CSG operation hits limits or degenerate input.
    }
    // Remove secondary parts and update primary into combined UnionOperation in 1 undo step
    exp?.rbx_studio_wasm_ui_event(28, 1, 0);
    try {
      for (const o of others) {
        dispatchEvent(10, o.id);
        dispatchEvent(9, 26, '');
      }
      dispatchEvent(10, sel.id);
      dispatchEvent(16, sel.id, 'UnionOperation');
      dispatchEvent(19, sel.id, `pos=${cx.toFixed(2)},${cy.toFixed(2)},${cz.toFixed(2)}`);
      dispatchEvent(19, sel.id, `size=${sx.toFixed(2)},${sy.toFixed(2)},${sz.toFixed(2)}`);
      dispatchEvent(19, sel.id, 'color=163,162,165');
      dispatchEvent(19, sel.id, 'transparency=0');
    } finally {
      exp?.rbx_studio_wasm_ui_event(28, 0, 0);
    }
  }

  function handleCsgIntersect(): void {
    const multiParts =
      selectedIds.size > 1 && state?.parts
        ? state.parts.filter((p) => selectedIds.has(p.id) && isCsgCandidate(p))
        : [];
    const sel =
      multiParts[0] || (state?.parts || []).find((p) => p.id === state?.selectedId);
    if (!sel) {
      return;
    }
    const other =
      multiParts.length > 1 ? multiParts[1] : findSiblingPartForCsg(sel, true);
    if (!other) {
      return;
    }
    const minX = Math.max(sel.x - sel.sx * 0.5, other.x - other.sx * 0.5);
    const maxX = Math.min(sel.x + sel.sx * 0.5, other.x + other.sx * 0.5);
    const minY = Math.max(sel.y - sel.sy * 0.5, other.y - other.sy * 0.5);
    const maxY = Math.min(sel.y + sel.sy * 0.5, other.y + other.sy * 0.5);
    const minZ = Math.max(sel.z - sel.sz * 0.5, other.z - other.sz * 0.5);
    const maxZ = Math.min(sel.z + sel.sz * 0.5, other.z + other.sz * 0.5);
    const sx = maxX - minX;
    const sy = maxY - minY;
    const sz = maxZ - minZ;
    if (sx <= 0.01 || sy <= 0.01 || sz <= 0.01) {
      return;
    }
    const origA = snapshotPart(sel);
    const origB = snapshotPart(other);
    const cx = (minX + maxX) * 0.5;
    const cy = (minY + maxY) * 0.5;
    const cz = (minZ + maxZ) * 0.5;
    csgHistory.set(sel.id, { kind: 'intersect', originals: [origA, origB] });
    try {
      const res = intersectParts([sel, other], false, { resultId: sel.id, registry: defaultCsgRegistry });
      csgOpIdsByPart.set(sel.id, res.record.opId);
      const glBuf = defaultCsgRegistry.getGlBuffers(sel.id);
      if (glBuf && glBuf.positions.length > 0) {
        glViewport.setCustomPartGeometry(sel.id, glBuf.positions, glBuf.normals);
        viewportDirty = true;
        glViewport.markDirty();
      }
    } catch {
      // Keep AABB fallback when CSG operation hits limits or degenerate input.
    }
    exp?.rbx_studio_wasm_ui_event(28, 1, 0);
    try {
      dispatchEvent(10, other.id);
      dispatchEvent(9, 26, '');
      dispatchEvent(10, sel.id);
      dispatchEvent(16, sel.id, 'IntersectOperation');
      dispatchEvent(19, sel.id, `pos=${cx.toFixed(2)},${cy.toFixed(2)},${cz.toFixed(2)}`);
      dispatchEvent(19, sel.id, `size=${sx.toFixed(2)},${sy.toFixed(2)},${sz.toFixed(2)}`);
      dispatchEvent(19, sel.id, 'transparency=0');
    } finally {
      exp?.rbx_studio_wasm_ui_event(28, 0, 0);
    }
  }

  function handleCsgSeparate(): void {
    const sel = (state?.parts || []).find((p) => p.id === state?.selectedId);
    if (!sel) {
      return;
    }
    const entry = csgHistory.get(sel.id);
    if (!entry) {
      return;
    }
    const first = entry.originals[0];
    exp?.rbx_studio_wasm_ui_event(28, 1, 0);
    try {
      dispatchEvent(16, sel.id, first.name);
      dispatchEvent(19, sel.id, `pos=${first.x.toFixed(2)},${first.y.toFixed(2)},${first.z.toFixed(2)}`);
      dispatchEvent(19, sel.id, `size=${first.sx.toFixed(2)},${first.sy.toFixed(2)},${first.sz.toFixed(2)}`);
      dispatchEvent(19, sel.id, `color=${first.r},${first.g},${first.b}`);
      dispatchEvent(19, sel.id, `transparency=${first.transparency}`);
      dispatchEvent(19, sel.id, `anchored=${first.anchored ? '1' : '0'}`);
      dispatchEvent(19, sel.id, `canCollide=${first.canCollide ? '1' : '0'}`);
      for (let i = 1; i < entry.originals.length; i++) {
        const orig = entry.originals[i];
        dispatchEvent(24, 0, orig.className || 'Part');
        const newId = state?.selectedId || 0;
        if (newId >= 100 && newId !== sel.id) {
          dispatchEvent(16, newId, orig.name);
          dispatchEvent(19, newId, `pos=${orig.x.toFixed(2)},${orig.y.toFixed(2)},${orig.z.toFixed(2)}`);
          dispatchEvent(19, newId, `size=${orig.sx.toFixed(2)},${orig.sy.toFixed(2)},${orig.sz.toFixed(2)}`);
          dispatchEvent(19, newId, `color=${orig.r},${orig.g},${orig.b}`);
          dispatchEvent(19, newId, `transparency=${orig.transparency}`);
          dispatchEvent(19, newId, `anchored=${orig.anchored ? '1' : '0'}`);
          dispatchEvent(19, newId, `canCollide=${orig.canCollide ? '1' : '0'}`);
          notifyExplorerInserted(newId);
        }
      }
    } finally {
      exp?.rbx_studio_wasm_ui_event(28, 0, 0);
    }
    const opId = csgOpIdsByPart.get(sel.id);
    if (opId !== undefined) {
      separateOperation(opId, defaultCsgRegistry);
      csgOpIdsByPart.delete(sel.id);
    }
    glViewport.setCustomPartGeometry(sel.id, new Float32Array(0), new Float32Array(0));
    viewportDirty = true;
    glViewport.markDirty();
    csgHistory.delete(sel.id);
  }

  function pickAndInsertModelFile(): void {
    const inp = document.createElement('input');
    inp.type = 'file';
    inp.accept = '.rbxm,.rbxmx';
    inp.style.display = 'none';
    document.body.appendChild(inp);
    inp.addEventListener('cancel', () => inp.remove(), { once: true });
    inp.addEventListener('change', () => {
      const file = inp.files?.[0];
      inp.remove();
      if (!file || !exp || !mem) return;
      void file.arrayBuffer().then((ab) => {
        if (!exp || !mem || !ab.byteLength) return;
        const bytes = new Uint8Array(ab);
        exp.rbx_wasm_reset_arena();
        scratchPtr = 0;
        const ptr = exp.rbx_wasm_alloc(bytes.length);
        if (!ptr) {
          logOutput(`Model import failed: arena allocation failed for ${file.name}`);
          return;
        }
        const prevMaxPartId = (state?.parts || []).reduce((m, p) => Math.max(m, p.id), 0);
        new Uint8Array(mem.buffer).set(bytes, ptr);
        const rootId = exp.rbx_studio_wasm_insert_rbxm(ptr, bytes.length, 8, 2.0, 0);
        wasmStateDirty = true;
        if (!rootId) {
          const err = readCString(exp.rbx_studio_wasm_get_last_error());
          logOutput(`Failed to insert model ${file.name}: ${err || 'parse error'}`);
          return;
        }
        notifyExplorerInserted(rootId);
        extractSkyboxAndMeshes(bytes, prevMaxPartId, rootId);
        if (state && state.screen === 1 && (!playMode || playContextMode === 'Server') && activeDocTab === 'place') {
          glViewport.render(buildRenderStateForViewport(state), selectedIds);
        }
      });
    });
    inp.addEventListener('cancel', () => inp.remove());
    inp.click();
  }

  function pickAndRunScriptFile(): void {
    const inp = document.createElement('input');
    inp.type = 'file';
    inp.accept = '.lua,.luau,.txt';
    inp.style.display = 'none';
    document.body.appendChild(inp);
    inp.addEventListener('cancel', () => inp.remove(), { once: true });
    inp.addEventListener('change', () => {
      const file = inp.files?.[0];
      inp.remove();
      if (!file) return;
      void file.text().then((src) => {
        const evalLua = (window as unknown as { __kiemfpEvalLua?: (s: string) => unknown }).__kiemfpEvalLua;
        if (typeof evalLua === 'function') {
          const res = evalLua(src);
          if (res && typeof res === 'object') {
            const r = res as { text?: unknown; ok?: boolean };
            logOutput(String(r.text ?? (r.ok ? '(ok)' : 'Lua error')));
          } else {
            logOutput(String(res ?? '(nil)'));
          }
        } else {
          dispatchEvent(11, 0, src.slice(0, 1024));
        }
      });
    });
    inp.click();
  }

  function insertAvatarRig(kind: 'r6_block' | 'r6_mesh' | 'r15_block'): void {
    const baseX = 8;
    const baseZ = 0;
    const rigIds: number[] = [];
    const vp = glViewport as unknown as {
      setPartMesh?: (partId: number, spec: { meshUrl: string; scale?: [number, number, number] }) => void;
    };
    const spawnLimb = (
      name: string,
      ox: number,
      oy: number,
      oz: number,
      sx: number,
      sy: number,
      sz: number,
      r: number,
      g: number,
      b: number,
      meshFile?: string,
    ) => {
      const beforeIds = new Set((state?.parts || []).map((p) => p.id));
      dispatchEvent(24, 0, 'Part');
      state = syncState() || state;
      const created = (state?.parts || []).find((p) => !beforeIds.has(p.id));
      const pid = created?.id || (state?.selectedId && state.selectedId >= 100 ? state.selectedId : 0);
      if (pid < 100) return;
      rigIds.push(pid);
      dispatchEvent(16, pid, name);
      dispatchEvent(19, pid, `pos=${(baseX + ox).toFixed(2)},${oy.toFixed(2)},${(baseZ + oz).toFixed(2)}`);
      dispatchEvent(19, pid, `size=${sx.toFixed(2)},${sy.toFixed(2)},${sz.toFixed(2)}`);
      dispatchEvent(19, pid, `color=${r},${g},${b}`);
      dispatchEvent(19, pid, 'anchored=1');
      if (meshFile && typeof vp.setPartMesh === 'function') {
        vp.setPartMesh(pid, { meshUrl: `/studio-content/meshes/${meshFile}` });
      }
    };

    exp?.rbx_studio_wasm_ui_event(28, 1, 0);
    try {
      if (kind === 'r15_block') {
        const r15PartIds = new Map<string, number>();
        const spawnR15 = (
          name: string,
          ox: number,
          oy: number,
          oz: number,
          sx: number,
          sy: number,
          sz: number,
          r: number,
          g: number,
          b: number,
        ) => {
          const beforeCount = rigIds.length;
          spawnLimb(name, ox, oy, oz, sx, sy, sz, r, g, b);
          if (rigIds.length > beforeCount) {
            r15PartIds.set(name, rigIds[rigIds.length - 1]);
          }
        };
        spawnR15('Head', 0, 4.75, 0, 1.2, 1.2, 1.2, 245, 205, 48);
        spawnR15('UpperTorso', 0, 3.4, 0, 2.0, 1.5, 1.0, 13, 105, 172);
        spawnR15('LowerTorso', 0, 2.3, 0, 2.0, 0.5, 1.0, 13, 105, 172);
        spawnR15('LeftUpperArm', -1.5, 3.6, 0, 1.0, 0.8, 1.0, 245, 205, 48);
        spawnR15('LeftLowerArm', -1.5, 2.8, 0, 1.0, 0.8, 1.0, 245, 205, 48);
        spawnR15('LeftHand', -1.5, 2.2, 0, 1.0, 0.4, 1.0, 245, 205, 48);
        spawnR15('RightUpperArm', 1.5, 3.6, 0, 1.0, 0.8, 1.0, 245, 205, 48);
        spawnR15('RightLowerArm', 1.5, 2.8, 0, 1.0, 0.8, 1.0, 245, 205, 48);
        spawnR15('RightHand', 1.5, 2.2, 0, 1.0, 0.4, 1.0, 245, 205, 48);
        spawnR15('LeftUpperLeg', -0.5, 1.6, 0, 1.0, 0.8, 1.0, 164, 189, 71);
        spawnR15('LeftLowerLeg', -0.5, 0.8, 0, 1.0, 0.8, 1.0, 164, 189, 71);
        spawnR15('LeftFoot', -0.5, 0.2, 0, 1.0, 0.4, 1.0, 164, 189, 71);
        spawnR15('RightUpperLeg', 0.5, 1.6, 0, 1.0, 0.8, 1.0, 164, 189, 71);
        spawnR15('RightLowerLeg', 0.5, 0.8, 0, 1.0, 0.8, 1.0, 164, 189, 71);
        spawnR15('RightFoot', 0.5, 0.2, 0, 1.0, 0.4, 1.0, 164, 189, 71);
        const r15Joints: Array<[string, string, string]> = [
          ['Neck', 'UpperTorso', 'Head'],
          ['Waist', 'LowerTorso', 'UpperTorso'],
          ['LeftShoulder', 'UpperTorso', 'LeftUpperArm'],
          ['LeftElbow', 'LeftUpperArm', 'LeftLowerArm'],
          ['LeftWrist', 'LeftLowerArm', 'LeftHand'],
          ['RightShoulder', 'UpperTorso', 'RightUpperArm'],
          ['RightElbow', 'RightUpperArm', 'RightLowerArm'],
          ['RightWrist', 'RightLowerArm', 'RightHand'],
          ['LeftHip', 'LowerTorso', 'LeftUpperLeg'],
          ['LeftKnee', 'LeftUpperLeg', 'LeftLowerLeg'],
          ['LeftAnkle', 'LeftLowerLeg', 'LeftFoot'],
          ['RightHip', 'LowerTorso', 'RightUpperLeg'],
          ['RightKnee', 'RightUpperLeg', 'RightLowerLeg'],
          ['RightAnkle', 'RightLowerLeg', 'RightFoot'],
        ];
        for (const [jName, p0Name, p1Name] of r15Joints) {
          const p1Id = r15PartIds.get(p1Name);
          if (!p1Id) continue;
          const beforeJ = new Set((state?.explorer || []).map((n) => n.id));
          dispatchEvent(24, p1Id, 'Motor6D');
          state = syncState() || state;
          const createdJ = (state?.explorer || []).find((n) => !beforeJ.has(n.id) && n.className === 'Motor6D');
          if (createdJ) {
            dispatchEvent(16, createdJ.id, jName);
            dispatchEvent(19, createdJ.id, `Part0=${p0Name}`);
            dispatchEvent(19, createdJ.id, `Part1=${p1Name}`);
          }
        }
      } else {
        const useMesh = kind === 'r6_mesh';
        spawnLimb('Head', 0, 4.5, 0, 2.0, 1.0, 1.0, 245, 205, 48, useMesh ? 'head.mesh' : undefined);
        spawnLimb('Torso', 0, 3.0, 0, 2.0, 2.0, 1.0, 13, 105, 172, useMesh ? 'torso.mesh' : undefined);
        spawnLimb('Left Arm', -1.5, 3.0, 0, 1.0, 2.0, 1.0, 245, 205, 48, useMesh ? 'leftarm.mesh' : undefined);
        spawnLimb('Right Arm', 1.5, 3.0, 0, 1.0, 2.0, 1.0, 245, 205, 48, useMesh ? 'rightarm.mesh' : undefined);
        spawnLimb('Left Leg', -0.5, 1.0, 0, 1.0, 2.0, 1.0, 164, 189, 71, useMesh ? 'leftleg.mesh' : undefined);
        spawnLimb('Right Leg', 0.5, 1.0, 0, 1.0, 2.0, 1.0, 164, 189, 71, useMesh ? 'rightleg.mesh' : undefined);
      }
    } finally {
      exp?.rbx_studio_wasm_ui_event(28, 0, 0);
    }
    if (rigIds.length > 0) {
      selectedIds.clear();
      for (const id of rigIds) selectedIds.add(id);
      explorerMod?.explorerSetSelection?.(rigIds, { scrollIntoView: true, expandParents: true, syncHost: false });
    }
    if (state && state.screen === 1 && (!playMode || playContextMode === 'Server') && activeDocTab === 'place') {
      glViewport.render(buildRenderStateForViewport(state), selectedIds);
    }
  }

  function alignSelectedPart(axis: 'X' | 'Y' | 'Z', mode: 'Min' | 'Center' | 'Max'): void {
    const allParts = state?.parts || [];
    const targetParts =
      selectedIds.size > 1
        ? allParts.filter((p) => selectedIds.has(p.id))
        : allParts.filter((p) => p.id === state?.selectedId);
    if (!targetParts.length) {
      return;
    }
    if (targetParts.length > 1) {
      const aligned = AlignToolEngine.computeAlignmentDeltas(targetParts, axis, mode, {
        reference: 'Selection',
      });
      inMultiBroadcast = true;
      exp?.rbx_studio_wasm_ui_event(28, 1, 0);
      try {
        for (const d of aligned.deltas) {
          dispatchEvent(
            19,
            d.id,
            `pos=${d.newPosition.x.toFixed(2)},${d.newPosition.y.toFixed(2)},${d.newPosition.z.toFixed(2)}`,
          );
        }
      } finally {
        exp?.rbx_studio_wasm_ui_event(28, 0, 0);
        inMultiBroadcast = false;
      }
      return;
    }
    let minX = Infinity, minY = Infinity, minZ = Infinity;
    let maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity;
    for (const p of targetParts) {
      minX = Math.min(minX, p.x - p.sx * 0.5);
      maxX = Math.max(maxX, p.x + p.sx * 0.5);
      minY = Math.min(minY, p.y - p.sy * 0.5);
      maxY = Math.max(maxY, p.y + p.sy * 0.5);
      minZ = Math.min(minZ, p.z - p.sz * 0.5);
      maxZ = Math.max(maxZ, p.z + p.sz * 0.5);
    }
    const cx = (minX + maxX) * 0.5;
    const cy = (minY + maxY) * 0.5;
    const cz = (minZ + maxZ) * 0.5;
    const halfX = (maxX - minX) * 0.5;
    const halfY = (maxY - minY) * 0.5;
    const halfZ = (maxZ - minZ) * 0.5;
    let dx = 0, dy = 0, dz = 0;
    if (axis === 'X') {
      const target = mode === 'Min' ? -halfX : mode === 'Max' ? halfX : 0;
      dx = target - cx;
    } else if (axis === 'Y') {
      const target = mode === 'Min' ? halfY : mode === 'Max' ? 10 - halfY : 5;
      dy = target - cy;
    } else {
      const target = mode === 'Min' ? -halfZ : mode === 'Max' ? halfZ : 0;
      dz = target - cz;
    }
    inMultiBroadcast = true;
    exp?.rbx_studio_wasm_ui_event(28, 1, 0);
    try {
      for (const p of targetParts) {
        const nx = p.x + dx;
        const ny = p.y + dy;
        const nz = p.z + dz;
        dispatchEvent(19, p.id, `pos=${nx.toFixed(2)},${ny.toFixed(2)},${nz.toFixed(2)}`);
      }
    } finally {
      exp?.rbx_studio_wasm_ui_event(28, 0, 0);
      inMultiBroadcast = false;
    }
  }

  function captureViewportScreenshot(): void {
    const vp = glViewport as unknown as { captureScreenshot?: () => string | null };
    const dataUrl = vp.captureScreenshot?.();
    if (!dataUrl) {
      logOutput('Screen Shot: viewport capture returned empty image.');
      return;
    }
    const a = document.createElement('a');
    a.href = dataUrl;
    a.download = 'RobloxStudio-Screenshot.png';
    document.body.appendChild(a);
    a.click();
    a.remove();
  }

  window.addEventListener('rbx-studio-action', (ev: Event) => {
    const detail = (ev as CustomEvent<Record<string, unknown>>).detail;
    if (!detail || typeof detail !== 'object') return;
    const type = String(detail.type || '');
    if (type === 'insert_service') {
      // handled by caller
    } else if (type === 'rig') {
      const rawKind = String(detail.kind || 'r6_block').toLowerCase();
      if (rawKind.includes('r15')) {
        insertAvatarRig('r15_block');
      } else if (rawKind.includes('mesh')) {
        insertAvatarRig('r6_mesh');
      } else {
        insertAvatarRig('r6_block');
      }
    } else if (type === 'align') {
      const axis = String(detail.axis || 'Y').toUpperCase();
      const mode = String(detail.mode || 'Min');
      if ((axis === 'X' || axis === 'Y' || axis === 'Z') && (mode === 'Min' || mode === 'Center' || mode === 'Max')) {
        alignSelectedPart(axis, mode);
      }
    }
  });

  function renderFooterQueuePopup(): void {
    if (!footerQueuePopup) return;
    if (!footerQueueOpen) {
      footerQueuePopup.hidden = true;
      footerQueuePopup.innerHTML = '';
      footerQueuePopup.style.top = '';
      footerQueuePopup.style.right = '';
      footerQueuePopup.style.bottom = '';
      footerQueueBtn?.setAttribute('aria-expanded', 'false');
      mezNotifBtn?.setAttribute('aria-expanded', 'false');
      document.getElementById('st-start-notif-btn')?.setAttribute('aria-expanded', 'false');
      return;
    }
    const items = footerTaskLog.slice(-12).reverse();
    footerQueuePopup.innerHTML = `
      <div class="st-footer-queue-hdr">
        <span>${footerQueueAnchor === 'footer' ? 'Task Queue' : 'Notifications'}</span>
        <button type="button" class="st-footer-queue-clear" id="st-footer-queue-clear">Clear</button>
      </div>
      <div class="st-footer-queue-list">
        ${items.length
          ? items
              .map(
                (it) =>
                  `<div class="st-footer-queue-item"><span class="st-footer-queue-ts">${escapeHtml(it.ts)}</span><span class="st-footer-queue-msg">${escapeHtml(it.msg)}</span></div>`,
              )
              .join('')
          : '<div class="st-footer-queue-empty">No recent notifications.</div>'}
      </div>
    `;
    const anchorEl =
      footerQueueAnchor === 'notif'
        ? mezNotifBtn
        : footerQueueAnchor === 'start-notif'
          ? document.getElementById('st-start-notif-btn')
          : footerQueueBtn;
    footerQueuePopup.style.top = '';
    footerQueuePopup.style.right = '';
    footerQueuePopup.style.bottom = '';
    footerQueuePopup.hidden = false;
    const pad = 6;
    const popRect = footerQueuePopup.getBoundingClientRect();
    const popW = popRect.width > 0 ? popRect.width : 300;
    const popH = popRect.height > 0 ? popRect.height : 350;
    if (anchorEl) {
      const r = anchorEl.getBoundingClientRect();
      if (r.width > 0 && r.height > 0) {
        if (footerQueueAnchor === 'footer') {
          const rawBottom = Math.round(window.innerHeight - r.top + 4);
          const maxBottom = Math.max(pad, Math.round(window.innerHeight - popH - pad));
          const rawRight = Math.round(window.innerWidth - r.right);
          const maxRight = Math.max(pad, Math.round(window.innerWidth - popW - pad));
          footerQueuePopup.style.top = 'auto';
          footerQueuePopup.style.bottom = `${Math.max(pad, Math.min(rawBottom, maxBottom))}px`;
          footerQueuePopup.style.right = `${Math.max(pad, Math.min(rawRight, maxRight))}px`;
        } else {
          const rawTop = Math.round(r.bottom + 2);
          const maxTop = Math.max(pad, Math.round(window.innerHeight - popH - pad));
          const rawRight = Math.round(window.innerWidth - r.right);
          const maxRight = Math.max(pad, Math.round(window.innerWidth - popW - pad));
          footerQueuePopup.style.top = `${Math.max(pad, Math.min(rawTop, maxTop))}px`;
          footerQueuePopup.style.right = `${Math.max(pad, Math.min(rawRight, maxRight))}px`;
          footerQueuePopup.style.bottom = 'auto';
        }
      }
    }
    footerQueueBtn?.setAttribute('aria-expanded', footerQueueAnchor === 'footer' ? 'true' : 'false');
    mezNotifBtn?.setAttribute('aria-expanded', footerQueueAnchor === 'notif' ? 'true' : 'false');
    document.getElementById('st-start-notif-btn')?.setAttribute('aria-expanded', footerQueueAnchor === 'start-notif' ? 'true' : 'false');
    document.getElementById('st-footer-queue-clear')?.addEventListener('click', (ev) => {
      ev.stopPropagation();
      footerTaskLog.length = 0;
      footerStatusText = 'Ready';
      if (footerStatusEl) footerStatusEl.textContent = footerStatusText;
      if (footerQueueLabel) footerQueueLabel.textContent = 'Tasks: Idle';
      renderFooterQueuePopup();
    });
  }

  function setStatus(msg: string): void {
    const clean = String(msg || '').trim();
    if (!clean) return;
    footerStatusText = clean;
    const now = new Date();
    const ts = `${String(now.getHours()).padStart(2, '0')}:${String(now.getMinutes()).padStart(2, '0')}:${String(now.getSeconds()).padStart(2, '0')}`;
    footerTaskLog.push({ ts, msg: clean });
    if (footerTaskLog.length > 50) footerTaskLog.shift();
    if (footerStatusEl) {
      footerStatusEl.textContent = clean.length > 72 ? `${clean.slice(0, 69)}...` : clean;
      footerStatusEl.title = clean;
    }
    if (footerDotEl) {
      const lower = clean.toLowerCase();
      footerDotEl.classList.toggle('is-error', lower.includes('error') || lower.includes('fail'));
      footerDotEl.classList.toggle('is-success', !lower.includes('error') && !lower.includes('fail'));
    }
    if (footerQueueLabel) {
      // setStatus records completed messages in footerTaskLog, not active jobs.
      footerQueueLabel.textContent = 'Tasks: Idle';
    }
    if (footerQueueOpen) {
      renderFooterQueuePopup();
    }
  }

  function resetClientWorldState(): void {
    glViewport.resetCamera();
    currentSkyboxFaces = null;
    skyboxFacesById.clear();
    glViewport.setSkyboxFaces(DEFAULT_SKYBOX_FACES);
    glViewport.setLightingOverrides?.(null);
    glViewport.clearPartMeshes?.();
    terrainEngine.clear();
    defaultCsgRegistry.clear();
    csgHistory.clear();
    csgOpIdsByPart.clear();
    localInstances.length = 0;
    nextLocalInstanceId = 50000;
    propUndoStack.length = 0;
    propRedoStack.length = 0;
    undoSourceStack.length = 0;
    redoSourceStack.length = 0;
    lastWasmLockedById.clear();
    const luau = (window as unknown as { __studioLuau?: { reset?: () => void; setPlayState?: (r: boolean, c?: boolean) => void } }).__studioLuau;
    luau?.setPlayState?.(false);
    luau?.reset?.();
    constraintTool.cancel();
    updateConstraintHintFn?.();
    viewportDirty = true;
    glViewport.markDirty();
  }

  let openingPlaceActive = false;

  function closeSysMenu(): void {
    activeSysMenu = null;
    if (sysMenuPopup) {
      sysMenuPopup.hidden = true;
      sysMenuPopup.innerHTML = '';
    }
    sysMenuEl?.querySelectorAll<HTMLButtonElement>('[data-sysmenu]').forEach((b) => {
      b.setAttribute('aria-expanded', 'false');
      b.classList.remove('is-open');
    });
  }

  function syncTopbarChromeVisibility(st: StudioUiState | null): void {
    const onStart = !st || st.screen === 0;
    const hideEditorChrome = onStart || openingPlaceActive;
    qabEl.hidden = hideEditorChrome;
    tabsEl.style.visibility = hideEditorChrome ? 'hidden' : 'visible';
    if (ngTabsAddBtn) ngTabsAddBtn.style.visibility = hideEditorChrome ? 'hidden' : 'visible';
    if (ribbonMinBtn) ribbonMinBtn.style.visibility = hideEditorChrome ? 'hidden' : 'visible';
    collabBtn.style.visibility = hideEditorChrome ? 'hidden' : 'visible';
    if (mezSaveBtn) mezSaveBtn.style.visibility = hideEditorChrome ? 'hidden' : 'visible';
    if (mezAssistantBtn) mezAssistantBtn.style.visibility = hideEditorChrome ? 'hidden' : 'visible';
    if (mezNotifBtn) mezNotifBtn.style.visibility = hideEditorChrome ? 'hidden' : 'visible';
    mezzanineEl?.querySelectorAll<HTMLElement>('.st-mez-right .st-mez-sep').forEach((sep) => {
      sep.style.visibility = hideEditorChrome ? 'hidden' : 'visible';
    });
    if (helpBtn) helpBtn.style.visibility = 'hidden';
    sysMenuEl?.querySelectorAll<HTMLElement>('[data-sysmenu-editor-only]').forEach((el) => {
      el.hidden = hideEditorChrome;
    });
  }

  function currentPlaceBaseTitle(_st?: StudioUiState | null): string {
    if (activeLocalFileName && activeLocalFileName.trim().length > 0) {
      return activeLocalFileName.trim();
    }
    return 'Place1';
  }

  function setRibbonMinimized(next: boolean): void {
    ribbonMinimized = next;
    ribbonCollapsedPref = next;
    ribbonBody.hidden = ribbonMinimized;
    try {
      window.localStorage.setItem('rbx-ng-ribbon-collapsed', ribbonMinimized ? '1' : '0');
    } catch {
      // ignore storage restrictions
    }
    if (ribbonMinBtn) {
      ribbonMinBtn.classList.toggle('is-collapsed', ribbonMinimized);
      ribbonMinBtn.title = ribbonMinimized ? 'Expand Ribbon (Ctrl+F1)' : 'Collapse Ribbon (Ctrl+F1)';
      ribbonMinBtn.setAttribute('aria-label', ribbonMinimized ? 'Expand Ribbon' : 'Collapse Ribbon');
      ribbonMinBtn.setAttribute('aria-expanded', ribbonMinimized ? 'false' : 'true');
    }
    viewportDirty = true;
    glViewport.markDirty();
  }

  ribbonMinBtn?.addEventListener('click', () => {
    setRibbonMinimized(!ribbonMinimized);
  });

  function closeRibbonCtxMenu(): void {
    if (ribbonCtxLayer) {
      ribbonCtxLayer.hidden = true;
      ribbonCtxLayer.innerHTML = '';
    }
  }

  function openRibbonCtxMenu(clientX: number, clientY: number): void {
    if (!ribbonCtxLayer) return;
    closeSysMenu();
    closeStudioContextMenu();
    ribbonCtxLayer.innerHTML = `
      <div class="st-file-menu-backdrop" id="st-ribctx-backdrop"></div>
      <div class="st-sysmenu-popup" role="menu" style="left:${Math.max(12, clientX)}px;top:${Math.max(12, clientY)}px">
        <button type="button" class="st-sysmenu-item-row st-sysmenu-popup-item" role="menuitem" data-ribctx="density-default"><span class="st-sysmenu-icon" aria-hidden="true">${ribbonDensity === 'default' ? '&#10003;' : ''}</span><span class="st-sysmenu-label">Default Density</span></button>
        <button type="button" class="st-sysmenu-item-row st-sysmenu-popup-item" role="menuitem" data-ribctx="density-compact"><span class="st-sysmenu-icon" aria-hidden="true">${ribbonDensity === 'compact' ? '&#10003;' : ''}</span><span class="st-sysmenu-label">Compact Density</span></button>
        <div class="st-sysmenu-sep st-sysmenu-popup-sep" role="separator"></div>
        <button type="button" class="st-sysmenu-item-row st-sysmenu-popup-item" role="menuitem" data-ribctx="toggle-labels"><span class="st-sysmenu-icon" aria-hidden="true">${ribbonShowLabels ? '&#10003;' : ''}</span><span class="st-sysmenu-label">Show Labels</span></button>
        <button type="button" class="st-sysmenu-item-row st-sysmenu-popup-item" role="menuitem" data-ribctx="toggle-collapse"><span class="st-sysmenu-icon" aria-hidden="true">${ribbonMinimized ? '&#10003;' : ''}</span><span class="st-sysmenu-label">Collapse Ribbon</span></button>
      </div>
    `;
    ribbonCtxLayer.hidden = false;
    const ribPopup = ribbonCtxLayer.querySelector('.st-sysmenu-popup') as HTMLElement | null;
    if (ribPopup) {
      const pr = ribPopup.getBoundingClientRect();
      const cx = Math.max(12, Math.min(clientX, window.innerWidth - pr.width - 12));
      const cy = Math.max(12, Math.min(clientY, window.innerHeight - pr.height - 12));
      ribPopup.style.left = `${Math.round(cx)}px`;
      ribPopup.style.top = `${Math.round(cy)}px`;
    }
    document.getElementById('st-ribctx-backdrop')?.addEventListener('click', () => closeRibbonCtxMenu());
    ribbonCtxLayer.querySelectorAll<HTMLButtonElement>('[data-ribctx]').forEach((btn) => {
      btn.addEventListener('click', () => {
        const act = btn.dataset.ribctx;
        if (act === 'density-default') ribbonDensity = 'default';
        else if (act === 'density-compact') ribbonDensity = 'compact';
        else if (act === 'toggle-labels') ribbonShowLabels = !ribbonShowLabels;
        else if (act === 'toggle-collapse') setRibbonMinimized(!ribbonMinimized);
        ribbonBody.dataset.density = ribbonDensity;
        ribbonBody.dataset.showLabels = ribbonShowLabels ? '1' : '0';
        try {
          window.localStorage.setItem('rbx-ng-ribbon-density', ribbonDensity);
          window.localStorage.setItem('rbx-ng-ribbon-labels', ribbonShowLabels ? '1' : '0');
        } catch {
          // ignore storage restrictions
        }
        closeRibbonCtxMenu();
        if (state) {
          lastRibbonKey = '';
          renderRibbon(state);
        }
      });
    });
  }

  ribbonBody.addEventListener(
    'contextmenu',
    (ev) => {
      ev.preventDefault();
      ev.stopImmediatePropagation();
      openRibbonCtxMenu(ev.clientX, ev.clientY);
    },
    true,
  );
  mezzanineEl?.addEventListener(
    'contextmenu',
    (ev) => {
      ev.preventDefault();
      ev.stopImmediatePropagation();
      openRibbonCtxMenu(ev.clientX, ev.clientY);
    },
    true,
  );

  function openSysMenu(name: string, anchor: HTMLElement): void {
    if (!sysMenuPopup) return;
    if (name === 'File') {
      closeSysMenu();
      return;
    }
    if (activeSysMenu === name) {
      closeSysMenu();
      return;
    }
    closeRibbonCtxMenu();
    if (state?.fileMenuOpen) {
      state.fileMenuOpen = false;
      fileMenuLayer.hidden = true;
      fileMenuLayer.innerHTML = '';
      fileBtn.setAttribute('aria-expanded', 'false');
      dispatchEvent(1, 0, '0');
    }
    if (state?.accountMenuOpen) {
      state.accountMenuOpen = false;
      accountMenuLayer.hidden = true;
      accountMenuLayer.innerHTML = '';
      accountBtn.setAttribute('aria-expanded', 'false');
      dispatchEvent(2, 0, '0');
    }
    type SysItem = { label: string; shortcut?: string; sep?: boolean; checked?: boolean; run: () => void };
    const menus: Record<string, SysItem[]> = {
      Edit: [
        { label: 'Undo', shortcut: 'Ctrl+Z', run: () => performUndo() },
        { label: 'Redo', shortcut: 'Ctrl+Y', run: () => performRedo() },
        { label: 'Cut', shortcut: 'Ctrl+X', sep: true, run: () => void nativeInput?.cutSelection() },
        { label: 'Copy', shortcut: 'Ctrl+C', run: () => void nativeInput?.copySelection() },
        { label: 'Paste', shortcut: 'Ctrl+V', run: () => void nativeInput?.pasteSelection() },
        {
          label: 'Paste Into',
          shortcut: 'Ctrl+Shift+V',
          run: () => {
            if (!playMode && state) pasteIntoTarget(state.selectedId > 0 ? state.selectedId : 1);
          },
        },
        {
          label: 'Paste at Original Location',
          shortcut: 'Ctrl+Alt+V',
          run: () => {
            if (!playMode && state) dispatchEvent(9, 37);
          },
        },
        {
          label: 'Paste Into at Original Location',
          shortcut: 'Ctrl+Shift+Alt+V',
          run: () => {
            if (!playMode && state) dispatchEvent(9, 38);
          },
        },
        { label: 'Duplicate', shortcut: 'Ctrl+D', run: () => dispatchEvent(9, 27) },
        { label: 'Delete', shortcut: 'Del', run: () => deleteSelectedItems() },
        { label: 'Group', shortcut: 'Ctrl+G', sep: true, run: () => { if (!playMode) groupExplorerIds(getDraggableTargetIds()); } },
        { label: 'Group as Folder', shortcut: 'Ctrl+Shift+G', run: () => { if (!playMode) groupExplorerIds(getDraggableTargetIds(), 'Folder'); } },
        { label: 'Ungroup', shortcut: 'Ctrl+U', run: () => { if (!playMode) ungroupExplorerIds(getDraggableTargetIds()); } },
        {
          label: 'Lock',
          shortcut: 'Alt+L',
          run: () => {
            if (!state || playMode) return;
            const ids = selectedIds.size > 0 ? Array.from(selectedIds).filter((id) => id >= 100) : state.selectedId >= 100 ? [state.selectedId] : [];
            if (ids.length === 0) {
              lockModeActive = !lockModeActive;
              applyViewportRenderOptions();
              renderRibbon(state);
              return;
            }
            const firstPart = (state.parts || []).find((p) => p.id === ids[0]);
            const nextLocked = !(firstPart?.locked || lockedPartIds.has(ids[0]));
            exp?.rbx_studio_wasm_ui_event(28, 1, 0);
            try {
              for (const pid of ids) {
                if (nextLocked) lockedPartIds.add(pid);
                else lockedPartIds.delete(pid);
                dispatchEvent(19, pid, `locked=${nextLocked ? '1' : '0'}`);
              }
            } finally {
              exp?.rbx_studio_wasm_ui_event(28, 0, 0);
            }
            state = syncState() || state;
            applyViewportRenderOptions();
            if (state) {
              renderProperties(state, true);
              renderRibbon(state);
            }
          },
        },
        {
          label: 'Unlock All',
          run: () => {
            lockedPartIds.clear();
            lockModeActive = false;
            if (state && !playMode) {
              const lockedParts = (state.parts || []).filter((p) => p.locked);
              if (lockedParts.length > 0) {
                exp?.rbx_studio_wasm_ui_event(28, 1, 0);
                try {
                  for (const lp of lockedParts) {
                    dispatchEvent(19, lp.id, 'locked=0');
                  }
                } finally {
                  exp?.rbx_studio_wasm_ui_event(28, 0, 0);
                }
                state = syncState() || state;
              }
              applyViewportRenderOptions();
              if (state) {
                renderProperties(state, true);
                renderRibbon(state);
              }
            }
            setStatus('Unlocked all parts');
          },
        },
        {
          label: 'Anchor',
          shortcut: 'Alt+A',
          run: () => {
            if (!state) return;
            const ids = selectedIds.size > 0 ? Array.from(selectedIds).filter((id) => id >= 100) : state.selectedId >= 100 ? [state.selectedId] : [];
            if (ids.length === 0) return;
            const firstPart = (state.parts || []).find((p) => p.id === ids[0]);
            const nextVal = firstPart?.anchored ? '0' : '1';
            for (const pid of ids) dispatchEvent(19, pid, `anchored=${nextVal}`);
            state = syncState() || state;
            if (state) {
              renderProperties(state, true);
              renderRibbon(state);
            }
          },
        },
        { label: 'Select All', shortcut: 'Ctrl+A', run: () => selectAllParts() },
        { label: 'Select Children', run: () => { if (!playMode) dispatchEvent(9, 33); } },
        { label: 'Select Parent', run: () => { if (!playMode) dispatchEvent(9, 70); } },
        { label: 'Invert Selection', run: () => { if (!playMode) dispatchEvent(9, 42); } },
        { label: 'Deselect', run: () => { if (!playMode) dispatchEvent(9, 43); } },
      ],
      View: [
        { label: 'Explorer', checked: Boolean(state?.docks.explorer), run: () => dispatchEvent(9, 20) },
        { label: 'Properties', checked: Boolean(state?.docks.properties), run: () => dispatchEvent(9, 21) },
        { label: 'Output', checked: Boolean(state?.docks.output), run: () => dispatchEvent(9, 22) },
        { label: 'Command Bar', checked: Boolean(state?.docks.commandBar), run: () => dispatchEvent(9, 23) },
        { label: 'Toolbox', checked: toolboxOpen, run: () => toggleToolbox() },
        { label: 'Terrain Editor', checked: terrainEditorOpen, run: () => toggleTerrainEditor() },
        { label: 'Script Analysis', sep: true, checked: activeUtilityDock === 'script_analysis', run: () => toggleUtilityDock('script_analysis') },
        { label: 'Debugger', checked: debuggerOpen, run: () => toggleDebuggerDock() },
        { label: 'Asset Manager', checked: activeUtilityDock === 'asset_manager', run: () => toggleUtilityDock('asset_manager') },
        { label: 'Material Manager', checked: activeUtilityDock === 'material_manager', run: () => toggleUtilityDock('material_manager') },
        { label: 'Tag Editor', checked: activeUtilityDock === 'tag_editor', run: () => toggleUtilityDock('tag_editor') },
        { label: 'Style Editor', checked: activeUtilityDock === 'style_editor', run: () => toggleUtilityDock('style_editor') },
        { label: 'View Selector', sep: true, checked: viewSelectorActive, run: () => { viewSelectorActive = !viewSelectorActive; applyViewportRenderOptions(); viewportDirty = true; glViewport.markDirty(); } },
        {
          label: 'Show Welds',
          checked: showWeldsActive,
          run: () => {
            showWeldsActive = !showWeldsActive;
            dispatchEvent(22, 0, `showWelds=${showWeldsActive ? 'true' : 'false'}`);
            applyViewportRenderOptions();
            if (state) renderRibbon(state);
          },
        },
        { label: 'Wireframe Rendering', checked: wireframeActive, run: () => { wireframeActive = !wireframeActive; applyViewportRenderOptions(); viewportDirty = true; glViewport.markDirty(); } },
        { label: 'Toggle Grid', checked: showGridActive, run: () => { showGridActive = !showGridActive; applyViewportRenderOptions(); viewportDirty = true; glViewport.markDirty(); } },
        {
          label: 'Full Screen',
          shortcut: 'F11',
          sep: true,
          checked: Boolean(document.fullscreenElement),
          run: () => {
            if (document.fullscreenElement) void document.exitFullscreen().catch(() => {});
            else void document.documentElement.requestFullscreen().catch(() => {});
          },
        },
        { label: 'Screen Shot', run: () => captureViewportScreenshot() },
        {
          label: `Switch to ${currentThemeKey() === 'dark' ? 'Light' : 'Dark'} Theme`,
          sep: true,
          run: () => {
            const nextDark = currentThemeKey() !== 'dark';
            dispatchEvent(12, nextDark ? 1 : 0, nextDark ? 'dark' : 'light');
            dispatchEvent(22, 0, `darkTheme=${nextDark ? 'true' : 'false'}`);
          },
        },
      ],
      Plugins: [
        { label: 'Manage Plugins', run: () => dispatchEvent(14, 0, 'manage_plugins') },
        { label: 'Avatar Importer', sep: true, run: () => openLocalModal('asset_importer') },
        { label: 'Animation Editor', run: () => toggleUtilityDock('animation_editor') },
        { label: 'Generate Rig', run: () => openLocalModal('rig_builder') },
      ],
      Test: [
        { label: 'Play', shortcut: 'F5', run: () => launchPlayMode('play') },
        { label: 'Play Here', run: () => launchPlayMode('playHere') },
        { label: 'Run', shortcut: 'F8', run: () => launchPlayMode('run') },
        { label: 'Server & Clients', shortcut: 'F7', sep: true, run: () => void startLocalServerAndPlayers() },
        { label: 'Cleanup Servers & Players', run: () => void cleanupServersAndPlayers() },
        { label: 'Pause / Resume', sep: true, run: () => { if (playMode || isSimulationRunning(state)) togglePlayPause(); } },
        { label: 'Respawn Players', run: () => { if (liveRoomId) void fetch(`/rcc/rooms/${encodeURIComponent(liveRoomId)}/respawn`, { method: 'POST', credentials: 'same-origin' }).then(() => logOutput('Respawned players')); } },
        { label: 'Stop', shortcut: 'Shift+F5', run: () => { stopPlayViewport(); dispatchEvent(9, 25); } },
      ],
      Window: [
        { label: 'Output', run: () => dispatchEvent(9, 22) },
        { label: 'Debugger', run: () => toggleDebuggerDock() },
        { label: 'Material Manager', run: () => toggleUtilityDock('material_manager') },
        { label: 'Asset Manager', run: () => toggleUtilityDock('asset_manager') },
        { label: 'Reset Layout', sep: true, run: () => resetStudioLayout() },
      ],
      Help: [
        { label: 'About Studio', run: () => dispatchEvent(14, 0, 'about_studio') },
        { label: 'Keyboard Shortcuts', run: () => dispatchEvent(14, 0, 'customize_shortcuts') },
      ],
    };
    const items = menus[name] || [];
    const rect = anchor.getBoundingClientRect();
    activeSysMenu = name;
    sysMenuEl?.querySelectorAll<HTMLButtonElement>('[data-sysmenu]').forEach((b) => {
      const open = b.dataset.sysmenu === name;
      b.setAttribute('aria-expanded', open ? 'true' : 'false');
      b.classList.toggle('is-open', open);
    });
    sysMenuPopup.innerHTML = `
      <div class="st-file-menu-backdrop" id="st-sysmenu-backdrop"></div>
      <div class="st-sysmenu-popup" role="menu" style="left:${Math.round(rect.left)}px;top:${Math.round(rect.bottom)}px">
        ${items
          .map(
            (it, idx) =>
              `${it.sep ? '<div class="st-sysmenu-sep st-sysmenu-popup-sep" role="separator"></div>' : ''}<button type="button" class="st-sysmenu-item-row st-sysmenu-popup-item${it.checked ? ' is-checked' : ''}" role="${it.checked !== undefined ? 'menuitemcheckbox' : 'menuitem'}"${it.checked !== undefined ? ` aria-checked="${it.checked ? 'true' : 'false'}"` : ''} data-sysitem="${idx}"><span class="st-sysmenu-icon" aria-hidden="true">${it.checked ? '&#10003;' : ''}</span><span class="st-sysmenu-label">${escapeHtml(it.label)}</span>${it.shortcut ? `<span class="st-sysmenu-shortcut st-sysmenu-popup-shortcut">${escapeHtml(it.shortcut)}</span>` : ''}</button>`,
          )
          .join('')}
      </div>
    `;
    sysMenuPopup.hidden = false;
    const sysPopupEl = sysMenuPopup.querySelector('.st-sysmenu-popup') as HTMLElement | null;
    if (sysPopupEl) {
      const pr = sysPopupEl.getBoundingClientRect();
      const cx = Math.max(12, Math.min(Math.round(rect.left), window.innerWidth - pr.width - 12));
      const cy = Math.max(12, Math.min(Math.round(rect.bottom), window.innerHeight - pr.height - 12));
      sysPopupEl.style.left = `${Math.round(cx)}px`;
      sysPopupEl.style.top = `${Math.round(cy)}px`;
    }
    document.getElementById('st-sysmenu-backdrop')?.addEventListener('click', () => closeSysMenu());
    sysMenuPopup.querySelectorAll<HTMLButtonElement>('[data-sysitem]').forEach((btn) => {
      btn.addEventListener('click', () => {
        const it = items[Number(btn.dataset.sysitem || -1)];
        closeSysMenu();
        it?.run();
      });
    });
  }

  sysMenuEl?.querySelectorAll<HTMLButtonElement>('[data-sysmenu]').forEach((btn) => {
    const name = btn.dataset.sysmenu || '';
    if (name === 'File') return;
    btn.addEventListener('click', (ev) => {
      ev.stopPropagation();
      openSysMenu(name, btn);
    });
  });

  mezTestModeSel?.addEventListener('change', () => {
    const v = mezTestModeSel.value;
    if (v === 'server') {
      mezLocalServerSelected = true;
      setStatus('Test mode: Server & Clients');
    } else if (v === 'play' || v === 'playHere' || v === 'run') {
      mezLocalServerSelected = false;
      selectedPlayMode = v;
      setStatus(`Test mode: ${v === 'playHere' ? 'Play Here' : v === 'run' ? 'Run' : 'Play'}`);
    }
  });
  mezSaveBtn?.addEventListener('click', () => {
    clearModalAnchor();
    dispatchEvent(14, 0, 'publish_to_roblox');
  });
  mezAssistantBtn?.addEventListener('click', () => {
    setStatus('Assistant ready');
  });
  mezNotifBtn?.addEventListener('click', (ev) => {
    ev.stopPropagation();
    const shouldClose = footerQueueOpen && footerQueueAnchor === 'notif';
    footerQueueAnchor = 'notif';
    footerQueueOpen = !shouldClose;
    renderFooterQueuePopup();
  });
  const startNotifBtn = document.getElementById('st-start-notif-btn') as HTMLButtonElement | null;
  startNotifBtn?.addEventListener('click', (ev) => {
    ev.stopPropagation();
    const shouldClose = footerQueueOpen && footerQueueAnchor === 'start-notif';
    footerQueueAnchor = 'start-notif';
    footerQueueOpen = !shouldClose;
    renderFooterQueuePopup();
  });
  bindAvatarFallback(document.getElementById('st-start-top-avatar') as HTMLImageElement | null);
  ngTabsAddBtn?.addEventListener('click', (ev) => {
    ev.stopPropagation();
    if (!ribbonCtxLayer) return;
    const rect = ngTabsAddBtn.getBoundingClientRect();
    ribbonCtxLayer.innerHTML = `
      <div class="st-file-menu-backdrop" id="st-ribctx-backdrop"></div>
      <div class="st-sysmenu-popup" role="menu" style="left:${Math.max(12, Math.round(rect.left))}px;top:${Math.max(12, Math.round(rect.bottom + 4))}px">
        ${NEXTGEN_TAB_ORDER.map(
          (t) =>
            `<button type="button" class="st-sysmenu-item-row st-sysmenu-popup-item" role="menuitem" data-toggle-ngtab="${escapeHtml(t)}"><span class="st-sysmenu-icon" aria-hidden="true">${customVisibleNgTabs.has(t) ? '&#10003;' : ''}</span><span class="st-sysmenu-label">${escapeHtml(t)}</span></button>`,
        ).join('')}
      </div>
    `;
    ribbonCtxLayer.hidden = false;
    const addTabPopup = ribbonCtxLayer.querySelector('.st-sysmenu-popup') as HTMLElement | null;
    if (addTabPopup) {
      const pr = addTabPopup.getBoundingClientRect();
      const cx = Math.max(12, Math.min(Math.round(rect.left), window.innerWidth - pr.width - 12));
      const cy = Math.max(12, Math.min(Math.round(rect.bottom + 4), window.innerHeight - pr.height - 12));
      addTabPopup.style.left = `${Math.round(cx)}px`;
      addTabPopup.style.top = `${Math.round(cy)}px`;
    }
    document.getElementById('st-ribctx-backdrop')?.addEventListener('click', () => closeRibbonCtxMenu());
    ribbonCtxLayer.querySelectorAll<HTMLButtonElement>('[data-toggle-ngtab]').forEach((btn) => {
      btn.addEventListener('click', () => {
        const t = btn.dataset.toggleNgtab as NextGenTabName;
        if (customVisibleNgTabs.has(t) && customVisibleNgTabs.size > 1) {
          customVisibleNgTabs.delete(t);
          if (activeNextGenTab === t) {
            activeNextGenTab = Array.from(customVisibleNgTabs)[0];
          }
        } else {
          customVisibleNgTabs.add(t);
        }
        closeRibbonCtxMenu();
        if (state) {
          renderRibbonTabs(state);
          lastRibbonKey = '';
          renderRibbon(state);
        }
      });
    });
  });

  footerQueueBtn?.addEventListener('click', (ev) => {
    ev.stopPropagation();
    const shouldClose = footerQueueOpen && footerQueueAnchor === 'footer';
    footerQueueAnchor = 'footer';
    footerQueueOpen = !shouldClose;
    renderFooterQueuePopup();
  });

  document.addEventListener('click', (ev) => {
    if (!footerQueueOpen || !footerQueuePopup) return;
    const t = ev.target as Node | null;
    if (
      t &&
      (footerQueuePopup.contains(t) ||
        footerQueueBtn?.contains(t) ||
        mezNotifBtn?.contains(t) ||
        startNotifBtn?.contains(t))
    ) {
      return;
    }
    footerQueueOpen = false;
    renderFooterQueuePopup();
  });

  document.addEventListener('keydown', (ev) => {
    if (ev.key === 'Escape' && footerQueueOpen) {
      footerQueueOpen = false;
      renderFooterQueuePopup();
    }
  });

  startViewToggleEl?.querySelectorAll<HTMLButtonElement>('[data-start-view]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const mode = btn.dataset.startView === 'list' ? 'list' : 'grid';
      startViewMode = mode;
      try {
        window.localStorage.setItem('rbx-start-view', mode);
      } catch {
        // ignore storage restrictions
      }
      startViewToggleEl.querySelectorAll<HTMLButtonElement>('[data-start-view]').forEach((b) => {
        b.classList.toggle('is-active', b.dataset.startView === mode);
      });
      startGrid.classList.toggle('is-list-view', mode === 'list');
    });
  });
  startGrid.classList.toggle('is-list-view', startViewMode === 'list');
  startViewToggleEl?.querySelectorAll<HTMLButtonElement>('[data-start-view]').forEach((b) => {
    b.classList.toggle('is-active', b.dataset.startView === startViewMode);
  });

  propsTabbarEl?.querySelectorAll<HTMLButtonElement>('[data-props-tab]').forEach((btn) => {
    btn.addEventListener('click', () => {
      const tab = (btn.dataset.propsTab || 'all') as 'all' | 'appearance' | 'data' | 'transform';
      activePropsTab = tab;
      propsTabbarEl.querySelectorAll<HTMLButtonElement>('[data-props-tab]').forEach((b) => {
        const active = b.dataset.propsTab === tab;
        b.classList.toggle('is-active', active);
        b.setAttribute('aria-selected', active ? 'true' : 'false');
      });
      if (state) renderProperties(state, true);
    });
  });
  const propsTabSearchBtn = document.getElementById('st-props-tab-search-btn') as HTMLButtonElement | null;
  const propsTabSearchInput = document.getElementById('st-prop-filter') as HTMLInputElement | null;
  propsTabSearchBtn?.addEventListener('click', () => {
    if (!propsTabSearchInput) return;
    const willShow = propsTabSearchInput.hidden;
    propsTabSearchInput.hidden = !willShow;
    propsTabbarEl?.classList.toggle('is-searching', willShow);
    if (willShow) {
      propsTabSearchInput.focus();
    } else if (propFilterText) {
      propFilterText = '';
      propsTabSearchInput.value = '';
      if (state) renderProperties(state, true);
    }
  });
  propsTabSearchInput?.addEventListener('input', () => {
    propFilterText = propsTabSearchInput.value;
    if (state) renderProperties(state, true);
  });
  propsTabSearchInput?.addEventListener('keydown', (ev) => {
    if (ev.key === 'Escape') {
      ev.preventDefault();
      ev.stopPropagation();
      if (propsTabSearchInput.value) {
        propsTabSearchInput.value = '';
        propFilterText = '';
        if (state) renderProperties(state, true);
      } else {
        propsTabSearchInput.hidden = true;
        propsTabbarEl?.classList.remove('is-searching');
        propsTabSearchInput.blur();
      }
    }
  });

  helpBtn?.addEventListener('click', () => {
    clearModalAnchor();
    dispatchEvent(14, 0, 'about_studio');
  });

  function showOpeningProgress(pct: number, label = 'Opening Place'): void {
    const clamped = Math.max(0, Math.min(100, Math.round(pct)));
    openingPlaceActive = true;
    appEl.classList.add('is-opening-place');
    syncTopbarChromeVisibility(state);
    if (openingLabel) openingLabel.textContent = label;
    if (openingFill) openingFill.style.width = `${clamped}%`;
    if (openingPct) openingPct.textContent = `${clamped}%`;
    if (openingOverlay) openingOverlay.hidden = false;
  }

  function hideOpeningProgress(): void {
    openingPlaceActive = false;
    appEl.classList.remove('is-opening-place');
    if (openingOverlay) openingOverlay.hidden = true;
    if (openingFill) openingFill.style.width = '0%';
    if (openingPct) openingPct.textContent = '0%';
    syncTopbarChromeVisibility(state);
  }

  function fetchAndLoadPlaceAsset(placeIdStr: string, title?: string, expectedSeq?: number): void {
    const pid = placeIdStr.trim();
    if (!pid || pid === '0') {
      hideOpeningProgress();
      return;
    }
    const seq = expectedSeq !== undefined ? expectedSeq : ++placeLoadSeq;
    showOpeningProgress(5, 'Opening Place');
    fetch(`/v1/asset/?id=${encodeURIComponent(pid)}`, { credentials: 'same-origin' })
      .then(async (r) => {
        if (seq !== placeLoadSeq) return null;
        if (!r.ok) {
          dispatchEvent(27, 0, `/v1/asset/?id=${pid} returned HTTP ${r.status}`);
          hideOpeningProgress();
          return null;
        }
        const total = Number(r.headers.get('content-length') || 0);
        if (r.body && typeof r.body.getReader === 'function' && total > 0) {
          const reader = r.body.getReader();
          const chunks: Uint8Array[] = [];
          let received = 0;
          while (true) {
            const { done, value } = await reader.read();
            if (seq !== placeLoadSeq) {
              reader.cancel().catch(() => {});
              return null;
            }
            if (done) break;
            if (value) {
              chunks.push(value);
              received += value.byteLength;
              const pct = 5 + (received / total) * 75;
              showOpeningProgress(Math.min(80, pct), 'Opening Place');
            }
          }
          const out = new Uint8Array(received);
          let off = 0;
          for (const c of chunks) {
            out.set(c, off);
            off += c.byteLength;
          }
          return out;
        }
        showOpeningProgress(35, 'Opening Place');
        const ab = await r.arrayBuffer();
        if (seq !== placeLoadSeq) return null;
        showOpeningProgress(75, 'Opening Place');
        return new Uint8Array(ab);
      })
      .then((bytes) => {
        if (!bytes || seq !== placeLoadSeq) return;
        if (bytes.byteLength === 0) {
          dispatchEvent(27, 0, `/v1/asset/?id=${pid} returned empty body`);
          hideOpeningProgress();
          return;
        }
        loadPlaceBytes(bytes, title || `place-${pid}.rbxl`, seq);
      })
      .catch((err) => {
        if (seq !== placeLoadSeq) return;
        const msg = err && err.message ? err.message : String(err);
        dispatchEvent(27, 0, `/v1/asset/?id=${pid} fetch error: ${msg}`);
        hideOpeningProgress();
      });
  }

  function openPlaceInEditor(placeIdStr: string, title?: string, gameIdx = 0): void {
    const seq = ++placeLoadSeq;
    activeLocalFileName = null;
    const pid = placeIdStr.trim();
    if (pid && pid !== '0' && /^\d+$/.test(pid)) {
      activePlaceId = pid;
      showOpeningProgress(5, 'Opening Place');
    }
    const arg = title ? `${pid}|${title}` : pid;
    resetClientWorldState();
    dispatchEvent(6, gameIdx, arg);
    if (pid && pid !== '0' && /^\d+$/.test(pid)) {
      fetchAndLoadPlaceAsset(pid, title, seq);
    }
  }

  function computePlaceFocusTarget(parts: StudioPart[]): StudioPart | null {
    if (!parts || parts.length === 0) return null;
    const isFinitePos = (p: StudioPart): boolean =>
      Number.isFinite(p.x) &&
      Number.isFinite(p.y) &&
      Number.isFinite(p.z) &&
      Number.isFinite(p.sx) &&
      Number.isFinite(p.sy) &&
      Number.isFinite(p.sz);
    const validParts = parts.filter((p) => {
      if (!isFinitePos(p)) return false;
      const absCoord = Math.max(Math.abs(p.x), Math.abs(p.y), Math.abs(p.z));
      if (absCoord > 10000) return false;
      const maxDim = Math.max(p.sx, p.sy, p.sz);
      if (maxDim <= 0.01) return false;
      // Skip origin zero/tiny config markers.
      if (absCoord < 0.01 && maxDim < 0.1) return false;
      return true;
    });
    if (validParts.length === 0) return null;

    const spawn = validParts.find((p) => p.className === 'SpawnLocation');
    if (spawn && validParts.length <= 50) {
      return {
        ...spawn,
        sx: Math.min(Math.max(spawn.sx, 8), 28),
        sy: Math.min(Math.max(spawn.sy, 4), 16),
        sz: Math.min(Math.max(spawn.sz, 8), 28),
      };
    }

    const nonBaseplate = validParts.filter((p) => p.name.toLowerCase() !== 'baseplate');
    const pool = nonBaseplate.length > 0 ? nonBaseplate : validParts;

    // Use median center so stray far-away geometry does not pull camera into empty sky.
    const sortedX = pool.map((p) => p.x).sort((a, b) => a - b);
    const sortedY = pool.map((p) => p.y).sort((a, b) => a - b);
    const sortedZ = pool.map((p) => p.z).sort((a, b) => a - b);
    const mid = Math.floor(pool.length / 2);
    const yIdx = Math.min(pool.length - 1, Math.floor(pool.length * (pool.length > 50 ? 0.72 : 0.5)));
    const cx = sortedX[mid];
    const cy = sortedY[yIdx];
    const cz = sortedZ[mid];

    // Measure spread from median using 75th-percentile offsets, clamped to sane view distance.
    const dx = pool.map((p) => Math.abs(p.x - cx) + p.sx * 0.5).sort((a, b) => a - b);
    const dy = pool.map((p) => Math.abs(p.y - cy) + p.sy * 0.5).sort((a, b) => a - b);
    const dz = pool.map((p) => Math.abs(p.z - cz) + p.sz * 0.5).sort((a, b) => a - b);
    const q75 = Math.min(pool.length - 1, Math.floor(pool.length * 0.75));
    const clampSpan = (v: number, minVal: number, maxVal: number): number =>
      Math.min(maxVal, Math.max(minVal, v * 2));

    return {
      ...pool[0],
      x: cx,
      y: cy,
      z: cz,
      sx: clampSpan(dx[q75], 12, 96),
      sy: clampSpan(dy[q75], 6, 48),
      sz: clampSpan(dz[q75], 12, 96),
    };
  }

  function focusLoadedPlace(parts?: StudioPart[]): void {
    const list = parts && parts.length > 0 ? parts : state?.parts || [];
    const target = computePlaceFocusTarget(list);
    if (target) {
      glViewport.focusPart(target);
    } else if (terrainEngine.hasTerrain) {
      const centerY = terrainEngine.getHeightAtWorld(0, 0);
      glViewport.focusPart({
        id: 0,
        parentId: 0,
        className: 'Part',
        name: 'Terrain',
        x: 0,
        y: centerY,
        z: 0,
        sx: 96,
        sy: 24,
        sz: 96,
        r: 106,
        g: 127,
        b: 63,
        transparency: 0,
        anchored: true,
        canCollide: true,
        material: 'Grass',
      });
    } else {
      glViewport.resetCamera();
    }
    viewportDirty = true;
    glViewport.markDirty();
  }

  function isRbxlxXmlBytes(bytes: Uint8Array, name: string): boolean {
    // Binary RBXL begins with "<roblox!" (0x3c 0x72 0x6f 0x62 0x6c 0x6f 0x78 0x21).
    if (
      bytes.length >= 8 &&
      bytes[0] === 0x3c &&
      bytes[1] === 0x72 &&
      bytes[2] === 0x6f &&
      bytes[3] === 0x62 &&
      bytes[4] === 0x6c &&
      bytes[5] === 0x6f &&
      bytes[6] === 0x78 &&
      bytes[7] === 0x21
    ) {
      return false;
    }
    if (/\.rbxlx$/i.test(name)) return true;
    const head = new TextDecoder('utf-8', { fatal: false })
      .decode(bytes.subarray(0, Math.min(bytes.length, 256)))
      .trimStart();
    return head.startsWith('<?xml') || /^<roblox[\s>]/i.test(head);
  }

  function loadRbxlxPlaceText(xmlText: string, name: string, byteLength: number, activeSeq: number): void {
    const rbxlxTerrainRes = loadTerrainFromRbxlx(xmlText, terrainEngine);
    if (rbxlxTerrainRes.regions > 0 && rbxlxTerrainRes.voxels > 0) {
      viewportDirty = true;
      glViewport.markDirty();
    }
    const parsed = parseRbxlxToPlace(xmlText);
    if (parsed.items.length === 0) {
      const msg = `Failed to parse ${name} (${byteLength} B): no <Item> elements found`;
      setStatus(msg);
      dispatchEvent(27, 0, msg.slice(0, 155));
      hideOpeningProgress();
      return;
    }

    const titleArg = name.replace(/\.rbxlx?$/i, '').trim() || 'Untitled Place';
    dispatchEvent(6, 0, titleArg);
    let curState = syncState();

    // Remove existing scene parts (including Baseplate/SpawnLocation seeded by case 6u) before importing.
    const existingIds = (curState?.parts || []).map((p) => p.id);
    for (const eid of existingIds) {
      dispatchEvent(10, eid);
      dispatchEvent(9, 26);
    }
    scriptSourceStore.clear();
    propOverlayStore.clear();
    lockedPartIds.clear();
    lastWasmLockedById.clear();
    curState = syncState();

    const serviceIdByClass = new Map<string, number>();
    for (const node of curState?.explorer || []) {
      if (node.parentId === 0 || node.id < 100) {
        if (!serviceIdByClass.has(node.className)) serviceIdByClass.set(node.className, node.id);
        if (node.name && !serviceIdByClass.has(node.name)) serviceIdByClass.set(node.name, node.id);
      }
    }
    const workspaceId = serviceIdByClass.get('Workspace') ?? 1;

    const parsedIdToWasmId = new Map<number, number>();
    const referentToWasmId = new Map<string, number>();
    let insertedCount = 0;

    for (const item of parsed.items) {
      if (item.parentId === 0) {
        const existingServiceId = serviceIdByClass.get(item.className) ?? serviceIdByClass.get(item.name);
        if (existingServiceId !== undefined) {
          parsedIdToWasmId.set(item.id, existingServiceId);
          if (item.referent) referentToWasmId.set(item.referent, existingServiceId);
          if (item.properties && Object.keys(item.properties).length > 0) {
            const svcOverlay = { ...(propOverlayStore.get(existingServiceId) || {}), ...item.properties };
            propOverlayStore.set(existingServiceId, svcOverlay);
            if (item.className === 'Workspace' && typeof item.properties.Gravity === 'number') {
              dispatchEvent(23, 0, `gravity=${item.properties.Gravity}`);
            }
          }
          continue;
        }
      }

      const targetParentId =
        item.parentId > 0 ? (parsedIdToWasmId.get(item.parentId) ?? workspaceId) : workspaceId;
      const prevLocalCount = localInstances.length;
      dispatchEvent(24, targetParentId, item.className);

      let newId = 0;
      if (localInstances.length > prevLocalCount) {
        newId = localInstances[localInstances.length - 1].id;
      } else {
        const afterState = syncState();
        newId = afterState?.selectedId || 0;
      }
      if (!newId) continue;

      insertedCount++;
      parsedIdToWasmId.set(item.id, newId);
      if (item.referent) referentToWasmId.set(item.referent, newId);

      if (item.name) {
        if (newId >= 50000 && newId < 900000) {
          dispatchEvent(16, newId, item.name);
        } else {
          dispatchEvent(19, newId, `name=${item.name}`);
        }
      }

      if (item.x !== undefined && item.y !== undefined && item.z !== undefined) {
        dispatchEvent(19, newId, `pos=${item.x.toFixed(4)},${item.y.toFixed(4)},${item.z.toFixed(4)}`);
      }
      if (item.sx !== undefined && item.sy !== undefined && item.sz !== undefined) {
        dispatchEvent(19, newId, `size=${item.sx.toFixed(4)},${item.sy.toFixed(4)},${item.sz.toFixed(4)}`);
      }
      if (item.rx !== undefined && item.ry !== undefined && item.rz !== undefined) {
        dispatchEvent(19, newId, `rot=${item.rx.toFixed(4)},${item.ry.toFixed(4)},${item.rz.toFixed(4)}`);
      }
      if (item.r !== undefined && item.g !== undefined && item.b !== undefined) {
        dispatchEvent(19, newId, `color=${item.r},${item.g},${item.b}`);
      }
      if (item.material !== undefined) {
        dispatchEvent(19, newId, `material=${item.material}`);
      }
      if (item.transparency !== undefined) {
        dispatchEvent(19, newId, `transparency=${item.transparency.toFixed(4)}`);
      }
      if (item.reflectance !== undefined) {
        dispatchEvent(19, newId, `reflectance=${item.reflectance.toFixed(4)}`);
      }
      if (item.castShadow !== undefined) {
        dispatchEvent(19, newId, `castShadow=${item.castShadow ? '1' : '0'}`);
      }
      if (item.massless !== undefined) {
        dispatchEvent(19, newId, `massless=${item.massless ? '1' : '0'}`);
      }
      if (item.shape !== undefined) {
        dispatchEvent(19, newId, `shape=${item.shape}`);
      }
      if (item.collisionGroup !== undefined && item.collisionGroup.length > 0) {
        dispatchEvent(19, newId, `collisionGroup=${item.collisionGroup}`);
      }
      if (item.archivable !== undefined) {
        dispatchEvent(19, newId, `archivable=${item.archivable ? '1' : '0'}`);
      }
      if (item.canTouch !== undefined) {
        dispatchEvent(19, newId, `canTouch=${item.canTouch ? '1' : '0'}`);
      }
      if (item.canQuery !== undefined) {
        dispatchEvent(19, newId, `canQuery=${item.canQuery ? '1' : '0'}`);
      }
      if (typeof item.properties?.TopSurface === 'string') {
        dispatchEvent(19, newId, `topSurface=${item.properties.TopSurface}`);
      }
      if (typeof item.properties?.BottomSurface === 'string') {
        dispatchEvent(19, newId, `bottomSurface=${item.properties.BottomSurface}`);
      }
      if (typeof item.properties?.MaterialVariant === 'string' && item.properties.MaterialVariant.length > 0) {
        dispatchEvent(19, newId, `materialVariant=${item.properties.MaterialVariant}`);
      }
      if (item.anchored !== undefined) {
        dispatchEvent(19, newId, `anchored=${item.anchored ? '1' : '0'}`);
      }
      if (item.canCollide !== undefined) {
        dispatchEvent(19, newId, `canCollide=${item.canCollide ? '1' : '0'}`);
      }
      if (item.locked !== undefined) {
        dispatchEvent(19, newId, `locked=${item.locked ? '1' : '0'}`);
        if (item.locked) lockedPartIds.add(newId);
        else lockedPartIds.delete(newId);
      }
      if (item.face !== undefined) {
        dispatchEvent(19, newId, `face=${item.face}`);
      }
      if (item.texture !== undefined && item.texture.length > 0) {
        dispatchEvent(19, newId, `texture=${item.texture}`);
      }

      if (parsed.scriptSources.has(item.id) || item.source !== undefined) {
        const src = parsed.scriptSources.get(item.id) ?? item.source ?? '';
        scriptSourceStore.set(newId, src);
      }

      // Preserve non-WASM overlay properties (Disabled, StudsPerTileU/V, Face, Texture, RunContext, Light/Sound/Attributes/etc.) for lossless re-export.
      const overlayRec: Record<string, unknown> = item.properties ? { ...item.properties } : {};
      if (item.attributes && Object.keys(item.attributes).length > 0) {
        overlayRec.Attributes = item.attributes;
      }
      if (item.disabled !== undefined) overlayRec.Disabled = item.disabled;
      if (item.face !== undefined) overlayRec.Face = item.face;
      if (item.texture !== undefined) overlayRec.Texture = item.texture;
      if (item.studsPerTileU !== undefined) overlayRec.StudsPerTileU = item.studsPerTileU;
      if (item.studsPerTileV !== undefined) overlayRec.StudsPerTileV = item.studsPerTileV;
      if (item.locked !== undefined) overlayRec.Locked = item.locked;
      if (Object.keys(overlayRec).length > 0) {
        propOverlayStore.set(newId, overlayRec);
      }
    }

    // Second pass: resolve joint/constraint Part0 and Part1 references now that all instances exist.
    for (const item of parsed.items) {
      if (!item.part0Ref && !item.part1Ref) continue;
      const wasmId = parsedIdToWasmId.get(item.id);
      if (!wasmId) continue;
      const overlayRec = propOverlayStore.get(wasmId) || {};
      if (item.part0Ref) {
        const target0 = parsed.referentMap.get(item.part0Ref);
        const targetWasmId0 = referentToWasmId.get(item.part0Ref);
        dispatchEvent(19, wasmId, `Part0=${target0?.name || item.part0Ref}`);
        overlayRec.Part0 = targetWasmId0 ?? target0?.name ?? item.part0Ref;
      }
      if (item.part1Ref) {
        const target1 = parsed.referentMap.get(item.part1Ref);
        const targetWasmId1 = referentToWasmId.get(item.part1Ref);
        dispatchEvent(19, wasmId, `Part1=${target1?.name || item.part1Ref}`);
        overlayRec.Part1 = targetWasmId1 ?? target1?.name ?? item.part1Ref;
      }
      propOverlayStore.set(wasmId, overlayRec);
    }

    dispatchEvent(26, 0, titleArg);
    localPlaceDirty = false;
    const loadedState = syncState();
    setStatus(`Loaded ${name} (${byteLength} B, instances=${insertedCount})`);
    renderUi();
    focusLoadedPlace(loadedState?.parts);
    showOpeningProgress(100, 'Opening Place');
    requestAnimationFrame(() => {
      if (activeSeq === placeLoadSeq) {
        hideOpeningProgress();
      }
    });
  }

  function loadPlaceBytes(bytes: Uint8Array, name: string, expectedSeq?: number, isLocalFile = false): void {
    if (!exp || !mem) {
      hideOpeningProgress();
      return;
    }
    if (expectedSeq !== undefined) {
      if (expectedSeq !== placeLoadSeq) return;
    } else {
      placeLoadSeq++;
    }
    const activeSeq = expectedSeq !== undefined ? expectedSeq : placeLoadSeq;
    activeLocalFileName = isLocalFile ? name : null;
    showOpeningProgress(85, 'Opening Place');
    resetClientWorldState();
    if (isRbxlxXmlBytes(bytes, name)) {
      const xmlText = new TextDecoder('utf-8').decode(bytes);
      loadRbxlxPlaceText(xmlText, name, bytes.length, activeSeq);
      return;
    }
    const terrainRes = loadTerrainFromRbxl(bytes, terrainEngine);
    if (terrainRes.regions > 0 && terrainRes.voxels > 0) {
      viewportDirty = true;
      glViewport.markDirty();
    }
    exp.rbx_wasm_reset_arena();
    scratchPtr = 0; // arena was reset; force reallocation on next string write
    const ptr = exp.rbx_wasm_alloc(bytes.length);
    if (!ptr) {
      setStatus(`Arena allocation failed for ${name} (${bytes.length} B)`);
      hideOpeningProgress();
      return;
    }
    new Uint8Array(mem.buffer).set(bytes, ptr);
    const ok = exp.rbx_studio_wasm_open_rbxl(ptr, bytes.length);
    wasmStateDirty = true;
    const err = readCString(exp.rbx_studio_wasm_get_last_error());
    const msg = ok
      ? `Loaded ${name} (${bytes.length} B, instances=${exp.rbx_studio_wasm_get_instance_count()})`
      : `Failed to load ${name} (${bytes.length} B): ${err || 'unsupported format'}`;
    setStatus(msg);
    if (!ok) {
      dispatchEvent(27, 0, msg.slice(0, 155));
      hideOpeningProgress();
      return;
    } else {
      const loadedState = syncState();
      extractSkyboxAndMeshes(bytes, 0, 1);
      focusLoadedPlace(loadedState?.parts);
      showOpeningProgress(95, 'Opening Place');
    }
    // Ensure we are on Place Editor screen if a place loaded without overwriting it with a stock Baseplate.
    if (ok && state && state.screen === 0) {
      const titleArg = name.replace(/\.rbxlx?$/i, '').trim() || 'Untitled Place';
      const hadParts = (state.parts?.length || 0) > 0;
      dispatchEvent(6, 0, titleArg);
      // wasm_ui_driver.c case 6u seeds Baseplate + SpawnLocation when part_count == 0;
      // remove any synthetic parts injected for a 0-part (e.g. terrain-only) RBXL.
      if (!hadParts && state && (state.parts?.length || 0) > 0) {
        const syntheticIds = state.parts
          .filter((p) => p.name === 'Baseplate' || p.name === 'SpawnLocation')
          .map((p) => p.id);
        for (const sid of syntheticIds) {
          dispatchEvent(10, sid);
          dispatchEvent(9, 26);
        }
        syncState();
      }
      focusLoadedPlace(state?.parts);
    } else {
      renderUi();
      if (ok) {
        focusLoadedPlace(state?.parts);
      }
    }
    showOpeningProgress(100, 'Opening Place');
    requestAnimationFrame(() => {
      if (activeSeq === placeLoadSeq) {
        hideOpeningProgress();
      }
    });
  }

  function renderFileMenu(st: StudioUiState): void {
    if (!st.fileMenuOpen) {
      fileMenuLayer.hidden = true;
      fileMenuLayer.innerHTML = '';
      return;
    }
    closeSysMenu();
    closeRibbonCtxMenu();
    const items: { label: string; icon: string; cmd: string; shortcut?: string; sep?: boolean }[] = [
      { label: 'New', icon: imgIcon(ICON_MAP.fileMenu.new, 16), cmd: 'new', shortcut: 'Ctrl+N' },
      { label: 'Open from File...', icon: imgIcon(ICON_MAP.fileMenu.openFile, 16), cmd: 'open_file', shortcut: 'Ctrl+O' },
      { label: 'Open from Roblox...', icon: imgIcon(ICON_MAP.fileMenu.openRoblox, 16), cmd: 'open_roblox', sep: true },
      ...(st.screen === 1
        ? [
            { label: 'Save to File', icon: imgIcon(ICON_MAP.fileMenu.save, 16), cmd: 'save_file', shortcut: 'Ctrl+S' },
            { label: 'Save to File As...', icon: imgIcon(ICON_MAP.fileMenu.saveAs, 16), cmd: 'save_as', shortcut: 'Ctrl+Shift+S' },
            { label: 'Publish to Roblox', icon: imgIcon(ICON_MAP.fileMenu.publish, 16), cmd: 'publish', shortcut: 'Alt+P', sep: true },
            { label: 'Game Settings', icon: imgIcon(ICON_MAP.fileMenu.gameSettings, 16), cmd: 'game_settings' },
          ]
        : []),
      { label: 'Studio Settings', icon: imgIcon(ICON_MAP.fileMenu.studioSettings, 16), cmd: 'studio_settings', shortcut: 'Alt+S' },
      { label: 'Beta Features...', icon: imgIcon(ICON_MAP.fileMenu.studioSettings, 16), cmd: 'beta_features' },
      { label: 'Customize Shortcuts', icon: imgIcon(ICON_MAP.fileMenu.shortcuts, 16), cmd: 'customize_shortcuts' },
      { label: 'Manage Plugins', icon: imgIcon(ICON_MAP.fileMenu.plugins, 16), cmd: 'manage_plugins', sep: true },
      ...(st.screen === 1 ? [{ label: 'Close Place', icon: imgIcon(ICON_MAP.fileMenu.exit, 16), cmd: 'exit', shortcut: 'Ctrl+W' }] : []),
      { label: 'About Roblox Studio', icon: imgIcon(ICON_MAP.fileMenu.about, 16), cmd: 'about_studio' },
    ];
    const recentHtml =
      st.recent && st.recent.length > 0
        ? st.recent
            .map(
              (r) =>
                `<button type="button" class="st-fm-recent-item" data-fm-recent="${escapeHtml(r)}"><span class="st-fm-icon">${classSpriteHtml('Part', 'part', 'st-class-sprite')}</span><span class="st-fm-label">${escapeHtml(r)}</span></button>`,
            )
            .join('')
        : '<div class="st-fm-recent-empty">No recent places yet.</div>';

    fileMenuLayer.innerHTML = `
      <div class="st-file-menu-backdrop" id="st-fm-backdrop"></div>
      <div class="st-file-menu" role="menu" aria-label="File Menu">
        <div class="st-file-menu-cols">
          <div class="st-file-menu-left">
            ${items
              .map(
                (it) =>
                  `<button type="button" class="st-fm-item" role="menuitem" data-fm-cmd="${it.cmd}"><span class="st-fm-icon">${it.icon}</span><span class="st-fm-label">${escapeHtml(it.label)}</span>${it.shortcut ? `<span class="st-fm-shortcut">${escapeHtml(it.shortcut)}</span>` : ''}</button>${it.sep ? '<div class="st-fm-sep"></div>' : ''}`,
              )
              .join('')}
          </div>
          <div class="st-file-menu-divider"></div>
          <div class="st-file-menu-right">
            <div class="st-fm-heading">Recent Games</div>
            ${recentHtml}
          </div>
        </div>
        <div class="st-file-menu-footer">
          <button type="button" class="st-fm-exit" role="menuitem" data-fm-cmd="exit"><span class="st-fm-icon">${imgIcon(ICON_MAP.fileMenu.exit, 16)}</span><span class="st-fm-label">Exit</span></button>
        </div>
      </div>
    `;
    fileMenuLayer.hidden = false;
    const fmEl = fileMenuLayer.querySelector('.st-file-menu') as HTMLElement | null;
    if (fmEl) {
      const pad = 4;
      const fr = fileBtn.getBoundingClientRect();
      const baseTop = fr.height > 0 ? Math.round(fr.bottom + 2) : 26;
      const baseLeft = fr.width > 0 ? Math.round(fr.left) : pad;
      const maxH = Math.max(160, window.innerHeight - baseTop - pad);
      fmEl.style.maxHeight = `${Math.round(maxH)}px`;
      const mr = fmEl.getBoundingClientRect();
      const mw = mr.width > 0 ? mr.width : 516;
      const mh = mr.height > 0 ? mr.height : 320;
      const clampedLeft = Math.max(pad, Math.min(baseLeft, Math.max(pad, window.innerWidth - mw - pad)));
      const clampedTop = Math.max(pad, Math.min(baseTop, Math.max(pad, window.innerHeight - mh - pad)));
      fmEl.style.left = `${Math.round(clampedLeft)}px`;
      fmEl.style.top = `${Math.round(clampedTop)}px`;
    }
    fileMenuLayer.querySelector('.st-file-menu')?.addEventListener('contextmenu', (ev) => ev.preventDefault());
    fileMenuLayer.querySelector('#st-fm-backdrop')?.addEventListener('contextmenu', (ev) => ev.preventDefault());

    document.getElementById('st-fm-backdrop')?.addEventListener('click', () => {
      dispatchEvent(1, 0, '0');
    });
    fileMenuLayer.querySelectorAll('[data-fm-cmd]').forEach((el) => {
      el.addEventListener('click', () => {
        const cmd = (el as HTMLElement).dataset.fmCmd || '';
        dispatchEvent(1, 0, '0');
        switch (cmd) {
          case 'new':
            requestClosePlaceTab();
            break;
          case 'open_file':
            void nativeInput?.openFile();
            break;
          case 'open_roblox':
            dispatchEvent(14, 0, 'open_from_roblox');
            break;
          case 'save_file':
            void nativeInput?.saveFile(false);
            dispatchEvent(26, 0, state?.placeTitle || 'Baseplate');
            break;
          case 'save_as':
            void nativeInput?.saveFile(true);
            dispatchEvent(26, 0, state?.placeTitle || 'Baseplate');
            break;
          case 'publish':
            dispatchEvent(14, 0, 'publish_to_roblox');
            break;
          case 'game_settings':
            openGameSettingsTab('basic_info');
            break;
          case 'studio_settings':
            dispatchEvent(14, 0, 'studio_settings');
            break;
          case 'beta_features':
            dispatchEvent(14, 0, 'studio_settings');
            break;
          case 'customize_shortcuts':
            dispatchEvent(14, 0, 'customize_shortcuts');
            break;
          case 'manage_plugins':
            dispatchEvent(14, 0, 'manage_plugins');
            break;
          case 'about_studio':
            dispatchEvent(14, 0, 'about_studio');
            break;
          case 'exit':
            requestClosePlaceTab();
            break;
        }
      });
    });
    fileMenuLayer.querySelectorAll('[data-fm-recent]').forEach((el) => {
      el.addEventListener('click', () => {
        const recentName = String((el as HTMLElement).dataset.fmRecent || '').trim();
        const baseName = recentName.replace(/\.rbxlx?$/i, '').trim();
        dispatchEvent(1, 0, '0');
        const matchedGame = (st.games || []).find((g) => g.name === baseName || g.name === recentName);
        if (matchedGame && matchedGame.placeId > 0) {
          openPlaceInEditor(String(matchedGame.placeId), matchedGame.name);
          return;
        }
        const matchedTmpl = (st.templates || []).find((t) => t.name === baseName || t.name === recentName);
        if (matchedTmpl) {
          const seq = ++placeLoadSeq;
          activeLocalFileName = null;
          const pid = templatePlaceId(matchedTmpl);
          if (pid > 0) activePlaceId = String(pid);
          resetClientWorldState();
          dispatchEvent(5, matchedTmpl.id);
          if (pid > 0) {
            fetchAndLoadPlaceAsset(String(pid), matchedTmpl.name, seq);
          }
          return;
        }
        const pidMatch = baseName.match(/\b(\d{4,})\b/);
        if (pidMatch) {
          openPlaceInEditor(pidMatch[1], baseName);
        }
      });
    });
  }

  function renderAccountMenu(st: StudioUiState): void {
    if (!st.accountMenuOpen) {
      accountMenuLayer.hidden = true;
      accountMenuLayer.innerHTML = '';
      return;
    }
    const nextTheme = st.theme === 'dark' ? 'Light' : 'Dark';
    const userName = authenticatedUserName || st.user || 'Account';
    const avatarSrc = authenticatedAvatarUrl || '/studio-icons/shared_default_user.png';
    const isSignedIn = Boolean(
      authenticatedUserName &&
        authenticatedUserName !== 'Roblox' &&
        authenticatedUserName !== 'Creator',
    );
    const isSidebarAnchor = st.screen === 0 && accountMenuAnchor === 'sidebar';
    const anchorBtn = isSidebarAnchor
      ? document.getElementById('st-start-user-row')
      : st.screen === 0
        ? document.getElementById('st-start-avatar-btn')
        : accountBtn;
    const ar = anchorBtn?.getBoundingClientRect();
    const topPx = isSidebarAnchor
      ? ar && ar.height > 0
        ? Math.round(ar.bottom + 4)
        : 92
      : ar && ar.height > 0
        ? Math.round(ar.bottom + 2)
        : st.screen === 0
          ? 40
          : 26;
    const leftPx =
      isSidebarAnchor && ar && ar.width > 0 ? Math.round(ar.left + 8) : 8;
    const rightPx =
      ar && ar.width > 0 ? Math.max(6, Math.round(window.innerWidth - ar.right)) : 6;
    const menuStyle = isSidebarAnchor
      ? ` style="left:${leftPx}px;top:${topPx}px;right:auto;"`
      : ` style="top:${topPx}px;right:${rightPx}px;"`;
    accountMenuLayer.innerHTML = `
      <div class="st-file-menu-backdrop" id="st-acc-backdrop"></div>
      <div class="st-account-menu" role="menu" aria-label="Account Menu"${menuStyle}>
        <div class="st-account-header">
          <img class="st-account-avatar" src="${escapeHtml(avatarSrc)}" width="24" height="24" alt="" draggable="false" />
          <div class="st-account-header-text">
            <span class="st-account-name">${escapeHtml(userName)}</span>
            <span class="st-account-sub">Roblox Studio</span>
          </div>
        </div>
        <button type="button" class="st-account-item" role="menuitem" id="st-acc-theme"><span class="st-account-icon">${imgIcon(ICON_MAP.fileMenu.about, 14)}</span><span class="st-account-label">Switch to ${nextTheme} Theme</span></button>
        <button type="button" class="st-account-item" role="menuitem" id="st-acc-settings"><span class="st-account-icon">${imgIcon(ICON_MAP.fileMenu.studioSettings, 14)}</span><span class="st-account-label">Studio Settings</span></button>
        ${isSignedIn ? '<button type="button" class="st-account-item" role="menuitem" id="st-acc-signout"><span class="st-account-icon"></span><span class="st-account-label">Sign Out</span></button>' : ''}
        <div class="st-account-sep"></div>
        <a class="st-account-item" role="menuitem" href="/studioc"><span class="st-account-icon"></span><span class="st-account-label">C++ Recomp (/studioc)</span></a>
        <a class="st-account-item" role="menuitem" href="/studiowin"><span class="st-account-icon"></span><span class="st-account-label">Windows HLE (/studiowin)</span></a>
        <a class="st-account-item" role="menuitem" href="/studiomac"><span class="st-account-icon"></span><span class="st-account-label">macOS Studio (/studiomac)</span></a>
      </div>
    `;
    accountMenuLayer.hidden = false;
    const accMenuEl = accountMenuLayer.querySelector('.st-account-menu') as HTMLElement | null;
    if (accMenuEl) {
      const pad = 6;
      const mr = accMenuEl.getBoundingClientRect();
      const mw = mr.width > 0 ? mr.width : 224;
      const mh = mr.height > 0 ? mr.height : 180;
      const maxTop = Math.max(pad, Math.round(window.innerHeight - mh - pad));
      accMenuEl.style.top = `${Math.max(pad, Math.min(topPx, maxTop))}px`;
      if (isSidebarAnchor) {
        const maxLeft = Math.max(pad, Math.round(window.innerWidth - mw - pad));
        accMenuEl.style.left = `${Math.max(pad, Math.min(leftPx, maxLeft))}px`;
        accMenuEl.style.right = 'auto';
      } else {
        const maxRight = Math.max(pad, Math.round(window.innerWidth - mw - pad));
        accMenuEl.style.left = 'auto';
        accMenuEl.style.right = `${Math.max(pad, Math.min(rightPx, maxRight))}px`;
      }
    }
    accountMenuLayer.querySelectorAll<HTMLImageElement>('img.st-account-avatar').forEach(bindAvatarFallback);
    accountMenuLayer.querySelector('.st-account-menu')?.addEventListener('contextmenu', (ev) => ev.preventDefault());
    accountMenuLayer.querySelector('#st-acc-backdrop')?.addEventListener('contextmenu', (ev) => ev.preventDefault());
    document.getElementById('st-acc-backdrop')?.addEventListener('click', () => dispatchEvent(2, 0, '0'));
    document.getElementById('st-acc-theme')?.addEventListener('click', () => {
      const nextDark = st.theme !== 'dark';
      dispatchEvent(2, 0, '0');
      dispatchEvent(12, nextDark ? 1 : 0, nextDark ? 'dark' : 'light');
      dispatchEvent(22, 0, `darkTheme=${nextDark ? 'true' : 'false'}`);
    });
    document.getElementById('st-acc-settings')?.addEventListener('click', () => {
      dispatchEvent(2, 0, '0');
      dispatchEvent(14, 0, 'studio_settings');
    });
    document.getElementById('st-acc-signout')?.addEventListener('click', () => {
      dispatchEvent(2, 0, '0');
      void fetch('/roblox/account/logout', { method: 'POST', credentials: 'same-origin' })
        .catch(() => {})
        .finally(() => {
          authenticatedUserName = '';
          authenticatedUserId = 0;
          authenticatedAvatarUrl = '/studio-icons/shared_default_user.png';
          if (exp) {
            exp.rbx_studio_wasm_set_user(writeScratchString(''));
            wasmStateDirty = true;
          }
          lastRenderKey = '';
          renderUi();
        });
    });
  }

  function bindPlaceThumbFallbacks(): void {
    const fallbackIcon = startPagePlaceholderIcon(state?.theme);
    startGrid.querySelectorAll('img.st-card-thumb-real').forEach((imgEl) => {
      imgEl.addEventListener(
        'error',
        () => {
          const box = imgEl.parentElement;
          const pid = Number(box?.getAttribute('data-place-thumb') || 0);
          if (pid > 0) {
            placeThumbCache.delete(pid);
            placeThumbFailed.add(pid);
          }
          if (box) {
            box.innerHTML = imgIcon(fallbackIcon, 64);
          }
        },
        { once: true },
      );
    });
  }

  function fetchPlaceIcons(placeIds: number[]): void {
    const unique: number[] = [];
    const seen = new Set<number>();
    for (const rawId of placeIds) {
      const pid = Number(rawId || 0);
      if (pid <= 0 || seen.has(pid)) continue;
      if (placeThumbCache.has(pid) || placeThumbInflight.has(pid) || placeThumbFailed.has(pid)) {
        continue;
      }
      seen.add(pid);
      unique.push(pid);
    }
    if (!unique.length) return;

    const fallbackIcon = startPagePlaceholderIcon(state?.theme);
    for (let i = 0; i < unique.length; i += 50) {
      const batch = unique.slice(i, i + 50);
      for (const pid of batch) placeThumbInflight.add(pid);
      const url = `/stomp/up/thumbnails/v1/places/gameicons?placeIds=${batch.join(',')}&size=256x256&format=Png&isCircular=false`;
      void fetch(url)
        .then((r) => (r.ok ? r.json() : null))
        .then((json: { data?: Array<{ targetId?: number; state?: string; imageUrl?: string }> } | null) => {
          const rows = Array.isArray(json?.data) ? json.data : [];
          for (const row of rows) {
            const tid = Number(row?.targetId || 0);
            if (tid <= 0) continue;
            if (row?.state === 'Completed' && row?.imageUrl) {
              const thumbUrl = rewriteToolboxThumbUrl(row.imageUrl);
              if (!thumbUrl) continue;
              placeThumbCache.set(tid, thumbUrl);
              startGrid.querySelectorAll(`[data-place-thumb="${tid}"]`).forEach((box) => {
                const img = document.createElement('img');
                img.className = 'st-card-thumb-real';
                img.src = thumbUrl;
                img.alt = '';
                img.decoding = 'async';
                img.loading = 'lazy';
                img.addEventListener(
                  'error',
                  () => {
                    placeThumbCache.delete(tid);
                    placeThumbFailed.add(tid);
                    box.innerHTML = imgIcon(fallbackIcon, 64);
                  },
                  { once: true },
                );
                box.innerHTML = '';
                box.appendChild(img);
              });
            } else if (row?.state !== 'Pending') {
              placeThumbFailed.add(tid);
            }
          }
        })
        .catch(() => {
          // leave neutral placeholder in place on network error
        })
        .finally(() => {
          for (const pid of batch) placeThumbInflight.delete(pid);
        });
    }
  }

  let activeStartNavKey: 'Recents' | 'Home' | 'Experiences' | 'Templates' | 'Archive' | 'MCP' = 'Home';
  let startSidebarCollapsed = (() => {
    try {
      return window.localStorage.getItem('rbx-start-sidebar-collapsed') === '1';
    } catch {
      return false;
    }
  })();
  let startMcpEnabled = true;

  type ArchivedHomeItem = { key: string; name: string; placeId?: number; archivedAt: number };
  function loadArchivedItems(): ArchivedHomeItem[] {
    try {
      const raw = window.localStorage.getItem('rbx-studio-archived-items');
      const parsed = raw ? JSON.parse(raw) : [];
      return Array.isArray(parsed) ? parsed : [];
    } catch {
      return [];
    }
  }
  function saveArchivedItems(items: ArchivedHomeItem[]): void {
    try {
      window.localStorage.setItem('rbx-studio-archived-items', JSON.stringify(items));
    } catch {
      // storage unavailable
    }
  }
  function formatHomeTimestamp(raw: unknown): string {
    if (!raw) return '';
    const d = new Date(String(raw));
    if (Number.isNaN(d.getTime())) return '';
    return `Modified ${d.toISOString().slice(0, 10)}`;
  }

  function renderStartPage(st: StudioUiState): void {
    const theme = currentThemeKey();
    const displayUser =
      authenticatedUserName ||
      (st.user && st.user !== 'Roblox' && st.user !== 'Creator' ? st.user : '') ||
      'Account';
    const avatarSrc = authenticatedAvatarUrl || '/studio-icons/shared_default_user.png';
    const topAv = document.getElementById('st-start-top-avatar') as HTMLImageElement | null;
    if (topAv) {
      bindAvatarFallback(topAv);
      if (topAv.getAttribute('src') !== avatarSrc) topAv.src = avatarSrc;
    }
    const topAvBtn = document.getElementById('st-start-avatar-btn') as HTMLButtonElement | null;
    if (topAvBtn) topAvBtn.setAttribute('aria-expanded', st.accountMenuOpen ? 'true' : 'false');

    const navItems: { id: number; key: 'Recents' | 'Home' | 'Experiences' | 'Templates' | 'Archive' | 'MCP'; label: string }[] = [
      { id: 2, key: 'Recents', label: 'Recents' },
      { id: 0, key: 'Home', label: 'Home' },
      { id: 1, key: 'Experiences', label: 'Experiences' },
      { id: 0, key: 'Templates', label: 'Templates' },
      { id: 3, key: 'Archive', label: 'Archive' },
      { id: 0, key: 'MCP', label: 'MCP' },
    ];
    if (st.startNav === 1) activeStartNavKey = 'Experiences';
    else if (st.startNav === 2) activeStartNavKey = 'Recents';
    else if (st.startNav === 3) activeStartNavKey = 'Archive';
    else if (activeStartNavKey !== 'Home' && activeStartNavKey !== 'Templates' && activeStartNavKey !== 'MCP') {
      activeStartNavKey = 'Home';
    }
    const logoSrc = getNextGenStartPageIcon('StudioLogo', theme, false) || ICON_MAP.startSidebar.new;
    const mcpSvg = '<svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><polyline points="4 17 10 11 4 5"/><line x1="12" y1="19" x2="20" y2="19"/></svg>';
    const collapseSvg = startSidebarCollapsed
      ? '<svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><rect x="3" y="4" width="18" height="16" rx="2"/><line x1="9" y1="4" x2="9" y2="20"/><polyline points="13 10 15 12 13 14"/></svg>'
      : '<svg width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><rect x="3" y="4" width="18" height="16" rx="2"/><line x1="9" y1="4" x2="9" y2="20"/><polyline points="15 10 13 12 15 14"/></svg>';

    startSidebar.classList.toggle('is-collapsed', startSidebarCollapsed);
    startSidebar.innerHTML = `
      <div class="st-start-brand">
        ${imgIcon(logoSrc, 22, 'st-start-brand-logo')}
        <span class="st-start-brand-text"><strong>ROBLOX</strong> Studio</span>
      </div>
      <button type="button" class="st-start-user-row" id="st-start-user-row" title="${escapeHtml(displayUser)}">
        <img class="st-start-user-avatar" id="st-start-user-avatar" src="${escapeHtml(avatarSrc)}" width="22" height="22" alt="" draggable="false" />
        <span class="st-start-user-name">${escapeHtml(displayUser)}</span>
      </button>
      <button type="button" class="st-start-new-btn" id="st-start-new-exp" title="New Experience">
        <span class="st-start-new-plus" aria-hidden="true">+</span>
        <span class="st-start-new-label">New Experience</span>
      </button>
      <nav class="st-start-nav" aria-label="Start Page Navigation">
        ${navItems
          .map((n) => {
            const active = st.startNav === 0 ? n.key === activeStartNavKey : st.startNav === n.id;
            const iconHtml =
              n.key === 'MCP'
                ? mcpSvg
                : imgIcon(
                    getNextGenStartPageIcon(n.key, theme, active) ||
                      (n.id === 1
                        ? ICON_MAP.startSidebar.myGames
                        : n.id === 2
                          ? ICON_MAP.startSidebar.recent
                          : n.id === 3
                            ? ICON_MAP.startSidebar.archive
                            : ICON_MAP.startSidebar.new),
                    18,
                  );
            return `<button type="button" class="st-start-nav-btn${active ? ' is-active' : ''}" data-start-nav="${n.id}" data-start-key="${n.key}" title="${n.label}">${iconHtml}<span>${n.label}</span></button>`;
          })
          .join('')}
      </nav>
      <div class="st-start-sidebar-footer">
        <a class="st-start-nav-btn st-start-footer-link" href="/create" title="Creator Hub">
          ${imgIcon(logoSrc, 16)}
          <span>Creator Hub</span>
        </a>
        <button type="button" class="st-start-nav-btn" id="st-start-hide-sidebar" title="${startSidebarCollapsed ? 'Show sidebar' : 'Hide sidebar'}">
          ${collapseSvg}
          <span>${startSidebarCollapsed ? 'Show sidebar' : 'Hide sidebar'}</span>
        </button>
      </div>
    `;
    const openBaseplateTemplate = (targetState: StudioUiState): void => {
      const bp =
        (targetState.templates || []).find((t) => t.name === 'Baseplate') ||
        (targetState.templates || [])[0];
      if (!bp) return;
      const seq = ++placeLoadSeq;
      activeLocalFileName = null;
      const pid = templatePlaceId(bp);
      if (pid > 0) {
        activePlaceId = String(pid);
        showOpeningProgress(5, 'Opening Place');
      }
      resetClientWorldState();
      dispatchEvent(5, bp.id);
      if (pid > 0) fetchAndLoadPlaceAsset(String(pid), bp.name, seq);
    };
    startSidebar.querySelectorAll<HTMLImageElement>('img.st-start-user-avatar').forEach(bindAvatarFallback);
    document.getElementById('st-start-user-row')?.addEventListener('click', (ev) => {
      ev.stopPropagation();
      closeSysMenu();
      closeRibbonCtxMenu();
      accountMenuAnchor = 'sidebar';
      dispatchEvent(2);
    });
    document.getElementById('st-start-hide-sidebar')?.addEventListener('click', () => {
      startSidebarCollapsed = !startSidebarCollapsed;
      try {
        window.localStorage.setItem('rbx-start-sidebar-collapsed', startSidebarCollapsed ? '1' : '0');
      } catch {
        // storage unavailable
      }
      if (state) renderStartPage(state);
    });
    document.getElementById('st-start-new-exp')?.addEventListener('click', () => {
      openBaseplateTemplate(state || st);
    });
    startSidebar.querySelectorAll<HTMLButtonElement>('[data-start-nav]').forEach((el) => {
      el.addEventListener('click', () => {
        const navId = Number(el.dataset.startNav || 0);
        const navKey = el.dataset.startKey as typeof activeStartNavKey | undefined;
        if (navKey) activeStartNavKey = navKey;
        const wasSameNav = st.startNav === navId;
        dispatchEvent(3, navId);
        if (wasSameNav && state) {
          renderStartPage(state);
        }
      });
    });

    const activeNav =
      st.startNav === 0
        ? navItems.find((n) => n.key === activeStartNavKey) || navItems[1]
        : navItems.find((n) => n.id === st.startNav) || navItems[1];
    startTitle.textContent = activeNav?.label || 'Home';

    const isHomeView = st.startNav === 0 && activeStartNavKey === 'Home';
    const isMcpView = st.startNav === 0 && activeStartNavKey === 'MCP';
    if (startHeader) startHeader.hidden = isHomeView || isMcpView;
    startGrid.classList.toggle('st-start-home-host', isHomeView || isMcpView);

    const canonicalOrder = [
      'Baseplate',
      'Classic Baseplate',
      'Flat Terrain',
      'Village',
      'Castle',
      'Suburban',
      'Pirate Island',
      'Modern City',
      'Classic Obby',
      'Racing',
      'FPS System',
      'Laser Tag',
      'Platformer',
    ];
    const rankOf = (name: string): number => {
      const idx = canonicalOrder.indexOf(name);
      return idx >= 0 ? idx : canonicalOrder.length;
    };

    if (isHomeView) {
      startSubtabs.hidden = true;
      const fallbackIcon = startPagePlaceholderIcon(st.theme);
      const archivedKeys = new Set(loadArchivedItems().map((a) => a.key));
      const games = (st.games || [])
        .filter((g) => !archivedKeys.has(`game:${g.placeId}`))
        .slice(0, 6);
      const recents = (st.recent || [])
        .filter((name) => !archivedKeys.has(`recent:${name}`))
        .slice(0, 6);
      const templatesSorted = (st.templates || []).slice().sort((a, b) => rankOf(a.name) - rankOf(b.name));

      const expCardsHtml = games.length
        ? games
            .map((g, idx) => {
              const gRec = g as unknown as Record<string, unknown>;
              const modLabel = formatHomeTimestamp(gRec.updated || gRec.updatedAt || gRec.modifiedAt);
              return `<div class="st-home-card" role="button" tabindex="0" data-home-open-game="${escapeHtml(String(g.placeId))}" data-home-open-game-idx="${idx}" data-home-open-game-title="${escapeHtml(g.name)}">
                  <div class="st-home-card-thumb-wrap">
                    ${placeThumbHtml(g.placeId, fallbackIcon)}
                    <img class="st-home-card-badge-av" src="${escapeHtml(avatarSrc)}" width="28" height="28" alt="" draggable="false" />
                  </div>
                  <div class="st-home-card-meta">
                    <div class="st-home-card-pill-row">
                      <span class="st-home-pill">Ages 16+</span>
                      <button type="button" class="st-home-kebab" aria-label="More options" data-home-kebab-game="${escapeHtml(String(g.placeId))}" data-home-kebab-title="${escapeHtml(g.name)}" data-home-kebab-idx="${idx}">${imgIcon(getNextGenStartPageIcon('Kebab', theme, false) || '', 16)}</button>
                    </div>
                    <div class="st-home-card-title">${escapeHtml(g.name)}</div>
                    ${modLabel ? `<div class="st-home-card-sub">${escapeHtml(modLabel)}</div>` : ''}
                    <div class="st-home-card-sub">${escapeHtml(displayUser)}</div>
                  </div>
                </div>`;
            })
            .join('')
        : recents.length
          ? recents
              .map(
                (name, idx) =>
                  `<div class="st-home-card" role="button" tabindex="0" data-home-open-recent-idx="${idx}" data-home-open-recent-name="${escapeHtml(name)}">
                    <div class="st-home-card-thumb-wrap">
                      <div class="st-card-thumb">${imgIcon(ICON_MAP.startSidebar.recent, 56)}</div>
                    </div>
                    <div class="st-home-card-meta">
                      <div class="st-home-card-pill-row">
                        <span class="st-home-pill">Private</span>
                        <button type="button" class="st-home-kebab" aria-label="More options" data-home-kebab-recent="${escapeHtml(name)}">${imgIcon(getNextGenStartPageIcon('Kebab', theme, false) || '', 16)}</button>
                      </div>
                      <div class="st-home-card-title">${escapeHtml(name)}</div>
                    </div>
                  </div>`,
              )
              .join('')
          : '<div class="st-start-empty">No recent experiences yet. Start a template below.</div>';

      const tmplCardsHtml = templatesSorted
        .slice(0, 12)
        .map(
          (t) =>
            `<button type="button" class="st-home-tmpl-card" data-home-open-template="${t.id}" title="${escapeHtml(t.name)}">
              ${templateThumbHtml(t, st.theme)}
              <span class="st-home-tmpl-label">${escapeHtml(t.name)}</span>
            </button>`,
        )
        .join('');

      startGrid.innerHTML = `
        <div class="st-start-home">
          <h1 class="st-home-welcome">Welcome, ${escapeHtml(displayUser)}</h1>
          <section class="st-tour-banner" aria-label="Studio Tour">
            <div class="st-tour-copy">
              <h2 class="st-tour-title">Take a quick tour</h2>
              <p class="st-tour-desc">Learn the basics of Studio by creating your first playable experience in this quick guided tour.</p>
              <button type="button" class="st-tour-btn" id="st-tour-start-btn">Start Learning</button>
            </div>
          </section>
          <section class="st-home-section">
            <div class="st-home-sec-head">
              <h2 class="st-home-sec-title">My Recent Experiences</h2>
              <button type="button" class="st-home-view-all" id="st-home-view-recents">View all</button>
            </div>
            <div class="st-home-exp-row">${expCardsHtml}</div>
          </section>
          <section class="st-home-section">
            <div class="st-home-sec-head">
              <div>
                <h2 class="st-home-sec-title">Open a Template</h2>
                <p class="st-home-sec-sub">See what's possible on Roblox in popular genres with our ready-made experiences, or start from scratch.</p>
              </div>
              <button type="button" class="st-home-view-all" id="st-home-view-templates">View all</button>
            </div>
            <div class="st-home-carousel-wrap">
              <div class="st-home-tmpl-row" id="st-home-tmpl-row">${tmplCardsHtml}</div>
              <button type="button" class="st-home-carousel-next" id="st-home-tmpl-next" title="Scroll templates" aria-label="Scroll templates">
                ${imgIcon(getNextGenStartPageIcon('RightChevron', theme, false) || '', 16)}
              </button>
            </div>
          </section>
        </div>
      `;

      document.getElementById('st-tour-start-btn')?.addEventListener('click', () => {
        openBaseplateTemplate(state || st);
      });
      document.getElementById('st-home-view-recents')?.addEventListener('click', () => {
        activeStartNavKey = 'Recents';
        dispatchEvent(3, 2);
      });
      document.getElementById('st-home-view-templates')?.addEventListener('click', () => {
        activeStartNavKey = 'Templates';
        dispatchEvent(3, 0);
        dispatchEvent(4, 0);
        if (state) renderStartPage(state);
      });
      document.getElementById('st-home-tmpl-next')?.addEventListener('click', () => {
        const row = document.getElementById('st-home-tmpl-row');
        if (row) row.scrollBy({ left: 480, behavior: 'smooth' });
      });
      const openHomeKebabMenu = (anchor: HTMLElement, opts: { key: string; name: string; placeId?: number; idx?: number; isGame: boolean }) => {
        if (!ribbonCtxLayer) return;
        const rect = anchor.getBoundingClientRect();
        ribbonCtxLayer.innerHTML = `
          <div class="st-file-menu-backdrop" id="st-home-kebab-backdrop"></div>
          <div class="st-sysmenu-popup" role="menu" style="left:${Math.max(12, Math.min(window.innerWidth - 190, Math.round(rect.left)))}px;top:${Math.max(12, Math.min(window.innerHeight - 160, Math.round(rect.bottom + 4)))}px">
            <button type="button" class="st-sysmenu-item-row st-sysmenu-popup-item" role="menuitem" data-hk-cmd="open"><span class="st-sysmenu-label">Open</span></button>
            <button type="button" class="st-sysmenu-item-row st-sysmenu-popup-item" role="menuitem" data-hk-cmd="details"><span class="st-sysmenu-label">Rename / Open Details</span></button>
            ${opts.placeId ? `<button type="button" class="st-sysmenu-item-row st-sysmenu-popup-item" role="menuitem" data-hk-cmd="copy"><span class="st-sysmenu-label">Copy Place ID</span></button>` : ''}
            <button type="button" class="st-sysmenu-item-row st-sysmenu-popup-item" role="menuitem" data-hk-cmd="archive"><span class="st-sysmenu-label">${opts.isGame ? 'Archive' : 'Remove from Recents'}</span></button>
          </div>
        `;
        ribbonCtxLayer.hidden = false;
        const kebabEl = ribbonCtxLayer.querySelector('.st-sysmenu-popup') as HTMLElement | null;
        if (kebabEl) {
          const pad = 12;
          const pr = kebabEl.getBoundingClientRect();
          const cx = Math.max(pad, Math.min(Math.round(rect.left), Math.max(pad, window.innerWidth - pr.width - pad)));
          const cy = Math.max(pad, Math.min(Math.round(rect.bottom + 4), Math.max(pad, window.innerHeight - pr.height - pad)));
          kebabEl.style.left = `${Math.round(cx)}px`;
          kebabEl.style.top = `${Math.round(cy)}px`;
        }
        document.getElementById('st-home-kebab-backdrop')?.addEventListener('click', () => closeRibbonCtxMenu());
        ribbonCtxLayer.querySelectorAll<HTMLButtonElement>('[data-hk-cmd]').forEach((btn) => {
          btn.addEventListener('click', () => {
            const cmd = btn.dataset.hkCmd;
            closeRibbonCtxMenu();
            if (cmd === 'open') {
              if (opts.isGame && opts.placeId) openPlaceInEditor(String(opts.placeId), opts.name, opts.idx || 0);
              else {
                const matchedGame = (st.games || []).find((g) => g.name === opts.name);
                if (matchedGame && matchedGame.placeId > 0) openPlaceInEditor(String(matchedGame.placeId), matchedGame.name);
              }
            } else if (cmd === 'details') {
              if (opts.isGame && opts.placeId) {
                openPlaceInEditor(String(opts.placeId), opts.name, opts.idx || 0);
                window.setTimeout(() => openGameSettingsTab('basic_info'), 150);
              }
            } else if (cmd === 'copy' && opts.placeId) {
              void navigator.clipboard?.writeText(String(opts.placeId)).catch(() => {});
              setStatus(`Copied Place ID ${opts.placeId}`);
            } else if (cmd === 'archive') {
              const items = loadArchivedItems().filter((a) => a.key !== opts.key);
              items.unshift({ key: opts.key, name: opts.name, placeId: opts.placeId, archivedAt: Date.now() });
              saveArchivedItems(items);
              if (state) renderStartPage(state);
            }
          });
        });
      };

      startGrid.querySelectorAll<HTMLElement>('[data-home-kebab-game]').forEach((el) => {
        el.addEventListener('click', (ev) => {
          ev.stopPropagation();
          const ds = el.dataset;
          const pid = Number(ds.homeKebabGame || 0);
          openHomeKebabMenu(el, { key: `game:${pid}`, name: ds.homeKebabTitle || 'Experience', placeId: pid > 0 ? pid : undefined, idx: Number(ds.homeKebabIdx || 0), isGame: true });
        });
      });
      startGrid.querySelectorAll<HTMLElement>('[data-home-kebab-recent]').forEach((el) => {
        el.addEventListener('click', (ev) => {
          ev.stopPropagation();
          const name = String(el.dataset.homeKebabRecent || '').trim();
          openHomeKebabMenu(el, { key: `recent:${name}`, name, isGame: false });
        });
      });

      startGrid.querySelectorAll('[data-home-open-game]').forEach((el) => {
        const triggerOpen = () => {
          const ds = (el as HTMLElement).dataset;
          openPlaceInEditor(String(ds.homeOpenGame || '0'), ds.homeOpenGameTitle || undefined, Number(ds.homeOpenGameIdx || 0));
        };
        el.addEventListener('click', triggerOpen);
        el.addEventListener('keydown', (ev) => {
          const ke = ev as KeyboardEvent;
          if ((ev.target as HTMLElement | null)?.closest('.st-home-kebab')) return;
          if (ke.key === 'Enter' || ke.key === ' ') {
            ke.preventDefault();
            triggerOpen();
          }
        });
      });
      startGrid.querySelectorAll('[data-home-open-recent-idx]').forEach((el) => {
        const triggerRecent = () => {
          const name = String((el as HTMLElement).dataset.homeOpenRecentName || '').trim();
          const matchedGame = (st.games || []).find((g) => g.name === name);
          if (matchedGame && matchedGame.placeId > 0) {
            openPlaceInEditor(String(matchedGame.placeId), matchedGame.name);
            return;
          }
          const matchedTmpl = (st.templates || []).find((t) => t.name === name);
          if (matchedTmpl) {
            const seq = ++placeLoadSeq;
            activeLocalFileName = null;
            const pid = templatePlaceId(matchedTmpl);
            if (pid > 0) activePlaceId = String(pid);
            resetClientWorldState();
            dispatchEvent(5, matchedTmpl.id);
            if (pid > 0) fetchAndLoadPlaceAsset(String(pid), matchedTmpl.name, seq);
          }
        };
        el.addEventListener('click', triggerRecent);
        el.addEventListener('keydown', (ev) => {
          const ke = ev as KeyboardEvent;
          if ((ev.target as HTMLElement | null)?.closest('.st-home-kebab')) return;
          if (ke.key === 'Enter' || ke.key === ' ') {
            ke.preventDefault();
            triggerRecent();
          }
        });
      });
      startGrid.querySelectorAll('[data-home-open-template]').forEach((el) => {
        el.addEventListener('click', () => {
          const seq = ++placeLoadSeq;
          activeLocalFileName = null;
          const id = Number((el as HTMLElement).dataset.homeOpenTemplate || 0);
          const tmpl = (st.templates || []).find((t) => t.id === id);
          const pid = tmpl ? templatePlaceId(tmpl) : 0;
          if (pid > 0) {
            activePlaceId = String(pid);
            showOpeningProgress(5, 'Opening Place');
          }
          resetClientWorldState();
          dispatchEvent(5, id);
          if (pid > 0) fetchAndLoadPlaceAsset(String(pid), tmpl?.name, seq);
        });
      });
      startGrid.querySelectorAll<HTMLImageElement>('img.st-home-card-badge-av').forEach(bindAvatarFallback);
      bindPlaceThumbFallbacks();
      fetchPlaceIcons([...games.map((g) => g.placeId), ...templatesSorted.slice(0, 12).map(templatePlaceId)]);
      return;
    }

    if (isMcpView) {
      startSubtabs.hidden = true;
      startGrid.innerHTML = `
        <div class="st-start-home">
          <h1 class="st-home-welcome">MCP Server</h1>
          <div class="st-mcp-card">
            <div class="st-mcp-row">
              <div>
                <div class="st-mcp-label">Enable Studio MCP Server</div>
                <div class="st-mcp-sub">Allow connected MCP clients to inspect and edit open places.</div>
              </div>
              <input type="checkbox" id="st-mcp-toggle" ${startMcpEnabled ? 'checked' : ''} />
            </div>
            <div class="st-mcp-row">
              <div>
                <div class="st-mcp-label">Endpoint</div>
                <div class="st-mcp-sub"><code>https://holywisp-mcp.int.eli.gift/mcp</code></div>
              </div>
              <span class="st-home-pill">${startMcpEnabled ? 'Ready' : 'Disabled'}</span>
            </div>
          </div>
        </div>
      `;
      document.getElementById('st-mcp-toggle')?.addEventListener('change', (ev) => {
        startMcpEnabled = Boolean((ev.target as HTMLInputElement).checked);
        if (state) renderStartPage(state);
      });
      return;
    }

    if (st.startNav === 0) {
      startSubtabs.hidden = false;
      const subs = ['All Templates', 'Theme', 'Gameplay'];
      startSubtabs.innerHTML = subs
        .map(
          (lbl, idx) =>
            `<button type="button" class="st-subtab-btn${st.startSubtab === idx ? ' is-active' : ''}" data-subtab="${idx}">${lbl}</button>`,
        )
        .join('');
      startSubtabs.querySelectorAll('[data-subtab]').forEach((el) => {
        el.addEventListener('click', () => {
          dispatchEvent(4, Number((el as HTMLElement).dataset.subtab || 0));
        });
      });

      const q = (st.search || '').trim().toLowerCase();
      const filtered = (st.templates || [])
        .filter((t) => {
          if (st.startSubtab === 1 && t.category !== 'Theme') return false;
          if (st.startSubtab === 2 && t.category !== 'Gameplay') return false;
          if (q && !t.name.toLowerCase().includes(q)) return false;
          return true;
        })
        .slice()
        .sort((a, b) => rankOf(a.name) - rankOf(b.name));
      startGrid.innerHTML = filtered.length
        ? filtered
            .map(
              (t) =>
                `<button type="button" class="st-card" data-open-template="${t.id}">
                  ${templateThumbHtml(t, st.theme)}
                  <div class="st-card-body">
                    <div class="st-card-name">${escapeHtml(t.name)}</div>
                  </div>
                </button>`,
            )
            .join('')
        : '<div class="st-start-empty">No templates match your search.</div>';

      startGrid.querySelectorAll('[data-open-template]').forEach((el) => {
        el.addEventListener('click', () => {
          const seq = ++placeLoadSeq;
          activeLocalFileName = null;
          const id = Number((el as HTMLElement).dataset.openTemplate || 0);
          const tmpl = (st.templates || []).find((t) => t.id === id);
          const pid = tmpl ? templatePlaceId(tmpl) : 0;
          if (pid > 0) {
            activePlaceId = String(pid);
            showOpeningProgress(5, 'Opening Place');
          }
          resetClientWorldState();
          dispatchEvent(5, id);
          if (pid > 0) {
            fetchAndLoadPlaceAsset(String(pid), tmpl?.name, seq);
          }
        });
      });
      bindPlaceThumbFallbacks();
      fetchPlaceIcons(filtered.map(templatePlaceId));
    } else if (st.startNav === 1) {
      startSubtabs.hidden = true;
      const q = (st.search || '').trim().toLowerCase();
      const games = (st.games || []).filter(
        (g) => !q || g.name.toLowerCase().includes(q),
      );
      const fallbackIcon = startPagePlaceholderIcon(st.theme);
      startGrid.innerHTML = games.length
        ? games
            .map(
              (g, idx) =>
                `<button type="button" class="st-card" data-open-game="${escapeHtml(String(g.placeId))}" data-open-game-idx="${idx}" data-open-game-title="${escapeHtml(g.name)}">
                  ${placeThumbHtml(g.placeId, fallbackIcon)}
                  <div class="st-card-body">
                    <div class="st-card-name">${escapeHtml(g.name)}</div>
                  </div>
                </button>`,
            )
            .join('')
        : '<div class="st-start-empty">No published games found for this account yet. Open a template under Templates or drag an .rbxl file in.</div>';

      startGrid.querySelectorAll('[data-open-game]').forEach((el) => {
        el.addEventListener('click', () => {
          const ds = (el as HTMLElement).dataset;
          const pidStr = String(ds.openGame || '0');
          const gameIdx = Number(ds.openGameIdx || 0);
          const title = ds.openGameTitle || undefined;
          openPlaceInEditor(pidStr, title, gameIdx);
        });
      });
      bindPlaceThumbFallbacks();
      fetchPlaceIcons(games.map((g) => g.placeId));
    } else if (st.startNav === 2) {
      startSubtabs.hidden = true;
      const q = (st.search || '').trim().toLowerCase();
      const archivedKeys = new Set(loadArchivedItems().map((a) => a.key));
      const rec = (st.recent || []).filter(
        (name) => !archivedKeys.has(`recent:${name}`) && (!q || name.toLowerCase().includes(q)),
      );
      startGrid.innerHTML = rec.length
        ? rec
            .map(
              (name, idx) =>
                `<button type="button" class="st-card" data-open-recent-idx="${idx}" data-open-recent-name="${escapeHtml(name)}">
                  <div class="st-card-thumb">${imgIcon(ICON_MAP.startSidebar.recent, 64)}</div>
                  <div class="st-card-body">
                    <div class="st-card-name">${escapeHtml(name)}</div>
                  </div>
                </button>`,
            )
            .join('')
        : `<div class="st-start-empty">${q ? 'No recent places match your search.' : 'No recent places yet.'}</div>`;
      startGrid.querySelectorAll('[data-open-recent-idx]').forEach((el) => {
        el.addEventListener('click', () => {
          const ds = (el as HTMLElement).dataset;
          const name = String(ds.openRecentName || '').trim();
          const matchedGame = (st.games || []).find((g) => g.name === name);
          if (matchedGame && matchedGame.placeId > 0) {
            openPlaceInEditor(String(matchedGame.placeId), matchedGame.name);
            return;
          }
          const matchedTmpl = (st.templates || []).find((t) => t.name === name);
          if (matchedTmpl) {
            const seq = ++placeLoadSeq;
            activeLocalFileName = null;
            const pid = templatePlaceId(matchedTmpl);
            if (pid > 0) activePlaceId = String(pid);
            resetClientWorldState();
            dispatchEvent(5, matchedTmpl.id);
            if (pid > 0) {
              fetchAndLoadPlaceAsset(String(pid), matchedTmpl.name, seq);
            }
            return;
          }
          const pidMatch = name.match(/\b(\d{4,})\b/);
          if (pidMatch) {
            openPlaceInEditor(pidMatch[1], name);
            return;
          }
        });
      });
    } else {
      startSubtabs.hidden = true;
      const q = (st.search || '').trim().toLowerCase();
      const archived = loadArchivedItems().filter((a) => !q || a.name.toLowerCase().includes(q));
      startGrid.innerHTML = archived.length
        ? archived
            .map(
              (a) =>
                `<div class="st-card" role="group" data-arch-key="${escapeHtml(a.key)}">
                  <div class="st-card-thumb">${imgIcon(ICON_MAP.startSidebar.archive, 56)}</div>
                  <div class="st-card-body">
                    <div class="st-card-name">${escapeHtml(a.name)}</div>
                    <div class="st-home-card-sub">Archived ${escapeHtml(new Date(a.archivedAt).toISOString().slice(0, 10))}</div>
                    <button type="button" class="st-home-view-all" data-unarchive-key="${escapeHtml(a.key)}">Restore</button>
                  </div>
                </div>`,
            )
            .join('')
        : `<div class="st-start-empty">${q ? 'No archived items match your search.' : 'Archive is empty.'}</div>`;
      startGrid.querySelectorAll<HTMLButtonElement>('[data-unarchive-key]').forEach((btn) => {
        btn.addEventListener('click', (ev) => {
          ev.stopPropagation();
          const k = btn.dataset.unarchiveKey || '';
          saveArchivedItems(loadArchivedItems().filter((a) => a.key !== k));
          if (state) renderStartPage(state);
        });
      });
    }
  }

  function setPlayIframeDragBypass(active: boolean): void {
    toolboxDragBypassActive = active;
    if (playIframe) {
      playIframe.style.pointerEvents = active && playMode ? 'none' : '';
    }
  }

  function normalToDecalFace(
    nx: number,
    ny: number,
    nz: number,
  ): 'Front' | 'Back' | 'Left' | 'Right' | 'Top' | 'Bottom' {
    const ax = Math.abs(nx);
    const ay = Math.abs(ny);
    const az = Math.abs(nz);
    if (ay >= ax && ay >= az) return ny >= 0 ? 'Top' : 'Bottom';
    if (ax >= ay && ax >= az) return nx >= 0 ? 'Right' : 'Left';
    return nz >= 0 ? 'Back' : 'Front';
  }

  function isDecalToolboxItem(item: ToolboxItem): boolean {
    const cat = item.category || toolboxCtrl?.getState().category || '';
    const assetTypeId = Number(item.assetTypeId || 0);
    return assetTypeId === 13 || cat === 'decals';
  }

  function startToolboxPointerDrag(item: ToolboxItem, startEv: PointerEvent, sourceEl?: HTMLElement): void {
    const vp = glViewport as unknown as {
      raycastSurface?: (cx: number, cy: number, excl?: Set<number>) => { x: number; y: number; z: number; nx: number; ny: number; nz: number; hitId: number };
      setSkyboxFaces?: (faces: Record<string, string> | null) => void;
      setPartDecal?: (partId: number, spec: { face: string; textureUrl: string; transparency?: number } | null) => void;
      setHoveredFace?: (spec: { partId: number; nx: number; ny: number; nz: number } | null) => void;
    };
    const isDecal = isDecalToolboxItem(item);
    let cachedVpRect = viewportWrap.getBoundingClientRect();
    let cachedTbRect = leftCol.getBoundingClientRect();
    let cachedExpRect = explorerTree.getBoundingClientRect();
    const refreshDragRects = () => {
      cachedVpRect = viewportWrap.getBoundingClientRect();
      cachedTbRect = leftCol.getBoundingClientRect();
      cachedExpRect = explorerTree.getBoundingClientRect();
    };
    const isInsideViewport = (cx: number, cy: number) =>
      cx >= cachedVpRect.left &&
      cx <= cachedVpRect.right &&
      cy >= cachedVpRect.top &&
      cy <= cachedVpRect.bottom;
    const isInsideToolbox = (cx: number, cy: number) => {
      if (!toolboxOpen || terrainEditorOpen || leftCol.hidden) return false;
      return (
        cx >= cachedTbRect.left &&
        cx <= cachedTbRect.right &&
        cy >= cachedTbRect.top &&
        cy <= cachedTbRect.bottom
      );
    };
    const snapV = (v: number) =>
      snapMoveEnabled && snapMoveStep > 0 ? Math.round(v / snapMoveStep) * snapMoveStep : v;

    const pill = document.createElement('div');
    pill.className = 'st-tb-drag-ghost';
    pill.style.position = 'fixed';
    pill.style.pointerEvents = 'none';
    pill.style.zIndex = '2600';
    pill.style.left = '0';
    pill.style.top = '0';
    pill.style.willChange = 'transform';
    pill.style.transform = `translate3d(${startEv.clientX + 12}px, ${startEv.clientY + 12}px, 0)`;
    pill.style.padding = '0';
    pill.style.border = '0';
    pill.style.borderRadius = '0';
    pill.style.background = 'transparent';
    pill.style.boxShadow = 'none';
    pill.style.opacity = '0.75';
    const existingImg = sourceEl?.querySelector<HTMLImageElement>('.st-tb-thumb-wrap img');
    const rawThumb = rewriteToolboxThumbUrl(item.thumbnailUrl);
    const imgSrc =
      (existingImg && existingImg.complete && existingImg.naturalWidth > 0
        ? existingImg.currentSrc || existingImg.src
        : '') || rawThumb;
    if (imgSrc) {
      const thumb = document.createElement('img');
      thumb.className = existingImg?.classList.contains('is-fallback')
        ? 'st-tb-drag-ghost-img is-fallback'
        : 'st-tb-drag-ghost-img';
      thumb.src = imgSrc;
      thumb.alt = '';
      thumb.width = 48;
      thumb.height = 48;
      thumb.style.width = '48px';
      thumb.style.height = '48px';
      thumb.style.borderRadius = '0';
      thumb.style.display = 'block';
      thumb.addEventListener('error', () => {
        thumb.style.display = 'none';
      }, { once: true });
      pill.appendChild(thumb);
    }
    document.body.appendChild(pill);

    if (playMode && playIframe) {
      setPlayIframeDragBypass(true);
    }

    let cancelled = false;
    let finished = false;
    let inserting = false;
    let previewFailed = false;
    let previewRootId = 0;
    let previewIsNonPart = false;
    let previewChangedSkybox = false;
    const prevSkyboxFaces: Record<string, string> | null = currentSkyboxFaces
      ? { ...currentSkyboxFaces }
      : null;
    let dragRotX = 0;
    let dragRotY = 0;
    const dragRotZ = 0;
    let previewParts: Array<{ id: number; ox: number; oy: number; oz: number; hsx: number; hsy: number; hsz: number; isRenderable: boolean }> = [];
    let previewPartRefs = new Map<number, StudioPart>();
    let previewExclude = new Set<number>();
    let lastClientX = startEv.clientX;
    let lastClientY = startEv.clientY;
    let dropClientX = startEv.clientX;
    let dropClientY = startEv.clientY;
    let curInViewport = false;
    let tbExpTargetId = 0;
    let lastExpDropRow: HTMLElement | null = null;
    let tbExpExpandTimer: number | null = null;
    let moveRafId: number | null = null;

    const PREVIEW_RENDERABLE_CLASSES = new Set([
      'Part',
      'MeshPart',
      'WedgePart',
      'CornerWedgePart',
      'TrussPart',
      'SpawnLocation',
      'Seat',
      'VehicleSeat',
      'UnionOperation',
    ]);

    const clearTbExpHighlight = () => {
      if (tbExpExpandTimer !== null) {
        window.clearTimeout(tbExpExpandTimer);
        tbExpExpandTimer = null;
      }
      tbExpTargetId = 0;
      if (lastExpDropRow) {
        lastExpDropRow.classList.remove('is-drop-target');
        lastExpDropRow = null;
      }
    };

    const findExplorerDropRow = (cx: number, cy: number): { row: HTMLElement; targetId: number } | null => {
      if (explorerTree.hidden) return null;
      const r = cachedExpRect;
      if (r.width <= 0 || r.height <= 0 || cx < r.left || cx > r.right || cy < r.top || cy > r.bottom) {
        return null;
      }
      const els = typeof document.elementsFromPoint === 'function' ? document.elementsFromPoint(cx, cy) : [];
      for (const el of els) {
        const row = (el as HTMLElement | null)?.closest?.('.st-exp-row[data-exp-id]') as HTMLElement | null;
        if (row && explorerTree.contains(row)) {
          const targetId = Number(row.dataset.expId || 0);
          if (targetId > 0) return { row, targetId };
        }
      }
      return null;
    };

    const deletePreview = () => {
      if (previewRootId > 0 && exp) {
        exp.rbx_studio_wasm_ui_event(10, previewRootId, writeScratchString(''));
        exp.rbx_studio_wasm_ui_event(9, 26, writeScratchString(''));
        skyboxFacesById.delete(previewRootId);
        previewRootId = 0;
        previewParts = [];
        previewPartRefs.clear();
        previewExclude = new Set<number>();
        previewIsNonPart = false;
        if (previewChangedSkybox) {
          currentSkyboxFaces = prevSkyboxFaces ? { ...prevSkyboxFaces } : null;
          vp.setSkyboxFaces?.(prevSkyboxFaces ? { ...prevSkyboxFaces } : DEFAULT_SKYBOX_FACES);
          previewChangedSkybox = false;
        }
        lastRenderKey = '';
        const st = syncState();
        if (st && st.screen === 1 && !playMode) glViewport.render(st, selectedIds);
      } else if (previewChangedSkybox) {
        currentSkyboxFaces = prevSkyboxFaces ? { ...prevSkyboxFaces } : null;
        vp.setSkyboxFaces?.(prevSkyboxFaces ? { ...prevSkyboxFaces } : DEFAULT_SKYBOX_FACES);
        previewChangedSkybox = false;
      }
    };

    const applyPreviewRotation = () => {
      if (!exp || previewParts.length === 0) return;
      const rotArg = `rot=${dragRotX.toFixed(2)},${dragRotY.toFixed(2)},${dragRotZ.toFixed(2)}`;
      for (const pp of previewParts) {
        exp.rbx_studio_wasm_ui_event(19, pp.id, writeScratchString(rotArg));
      }
    };

    const movePreviewToCursor = (cx: number, cy: number) => {
      if (!exp || previewParts.length === 0) return;
      const hit = vp.raycastSurface
        ? vp.raycastSurface(cx, cy, previewExclude)
        : { ...raycastGroundPlane(cx, cy), nx: 0, ny: 1, nz: 0, hitId: 0 };
      const boundParts = previewParts.filter((p) => p.isRenderable);
      const metricParts = boundParts.length > 0 ? boundParts : previewParts;
      const minBottomOffset = metricParts.reduce((m, p) => Math.min(m, p.oy - p.hsy), Infinity);
      const maxTopOffset = metricParts.reduce((m, p) => Math.max(m, p.oy + p.hsy), -Infinity);
      const safeMinBottom = Number.isFinite(minBottomOffset) ? minBottomOffset : 0;
      const safeMaxTop = Number.isFinite(maxTopOffset) ? maxTopOffset : 0;
      const baseX = snapV(hit.x);
      const baseZ = snapV(hit.z);
      const baseY =
        hit.ny < 0 ? hit.y - safeMaxTop : hit.ny > 0 ? hit.y - safeMinBottom : snapV(hit.y) - safeMinBottom;
      for (const pp of previewParts) {
        const px = baseX + pp.ox;
        const py = baseY + pp.oy;
        const pz = baseZ + pp.oz;
        const arg = `pos=${px.toFixed(3)},${py.toFixed(3)},${pz.toFixed(3)}`;
        exp.rbx_studio_wasm_ui_event(19, pp.id, writeScratchString(arg));
        const ref = previewPartRefs.get(pp.id);
        if (ref) {
          ref.x = px;
          ref.y = py;
          ref.z = pz;
        }
      }
      if (state && state.screen === 1 && !playMode) {
        glViewport.markDirty();
        glViewport.render(state, selectedIds);
      }
    };

    const beginPreviewInsert = async (cx: number, cy: number) => {
      if (isDecal || inserting || previewFailed || previewRootId > 0 || playMode || cancelled || finished) return;
      const assetId = Number(item.assetId || 0);
      if (assetId > 0 && isToolboxAssetUnavailable(assetId)) {
        previewFailed = true;
        return;
      }
      inserting = true;
      const prevMaxId = (state?.parts || []).reduce((m, p) => Math.max(m, p.id), 0);
      const prevExplorerMaxId = (state?.explorer || []).reduce((m, n) => Math.max(m, n.id), 0);
      const beforeSkybox = currentSkyboxFaces;
      const hit = vp.raycastSurface
        ? vp.raycastSurface(cx, cy)
        : { ...raycastGroundPlane(cx, cy), nx: 0, ny: 1, nz: 0, hitId: 0 };
      const ok = await insertToolboxItem(item, hit.x, hit.y, hit.z);
      inserting = false;
      if (!ok) {
        previewFailed = true;
        return;
      }
      const st = syncState();
      if (!st) return;
      if (currentSkyboxFaces !== beforeSkybox) {
        previewChangedSkybox = true;
      }
      const newParts = (st.parts || []).filter((p) => p.id > prevMaxId);
      const renderableParts = newParts.filter((p) => PREVIEW_RENDERABLE_CLASSES.has(p.className));
      if (renderableParts.length === 0) {
        const nonPartRoot =
          st.selectedId > prevExplorerMaxId
            ? st.selectedId
            : newParts[0]?.id || (st.explorer || []).find((n) => n.id > prevExplorerMaxId)?.id || 0;
        if (nonPartRoot > 0) {
          previewRootId = nonPartRoot;
          previewIsNonPart = true;
          if (cancelled) {
            deletePreview();
            renderUi();
            return;
          }
          if (finished) {
            notifyExplorerInserted(nonPartRoot);
            return;
          }
          if (!isInsideViewport(lastClientX, lastClientY)) {
            deletePreview();
          }
          return;
        }
        previewFailed = true;
        return;
      }
      const rootId = st.selectedId > 0 ? st.selectedId : renderableParts[0].id;
      if (cancelled) {
        exp?.rbx_studio_wasm_ui_event(10, rootId, writeScratchString(''));
        exp?.rbx_studio_wasm_ui_event(9, 26, writeScratchString(''));
        if (previewChangedSkybox) {
          currentSkyboxFaces = prevSkyboxFaces ? { ...prevSkyboxFaces } : null;
          vp.setSkyboxFaces?.(prevSkyboxFaces ? { ...prevSkyboxFaces } : DEFAULT_SKYBOX_FACES);
          previewChangedSkybox = false;
        }
        lastRenderKey = '';
        renderUi();
        return;
      }
      previewRootId = rootId;
      previewIsNonPart = false;
      const cxAvg = renderableParts.reduce((s, p) => s + p.x, 0) / renderableParts.length;
      const cyAvg = renderableParts.reduce((s, p) => s + p.y, 0) / renderableParts.length;
      const czAvg = renderableParts.reduce((s, p) => s + p.z, 0) / renderableParts.length;
      previewParts = newParts.map((p) => ({
        id: p.id,
        ox: p.x - cxAvg,
        oy: p.y - cyAvg,
        oz: p.z - czAvg,
        hsx: p.sx * 0.5,
        hsy: p.sy * 0.5,
        hsz: p.sz * 0.5,
        isRenderable: PREVIEW_RENDERABLE_CLASSES.has(p.className),
      }));
      previewPartRefs = new Map(newParts.map((p) => [p.id, p]));
      previewExclude = new Set(newParts.map((p) => p.id));
      if (finished) {
        // User released over the viewport while the async fetch was in flight.
        movePreviewToCursor(dropClientX, dropClientY);
        notifyExplorerInserted(rootId);
        return;
      }
      if (!isInsideViewport(lastClientX, lastClientY)) {
        deletePreview();
      } else {
        movePreviewToCursor(lastClientX, lastClientY);
      }
    };

    const cleanup = () => {
      if (moveRafId !== null) {
        window.cancelAnimationFrame(moveRafId);
        moveRafId = null;
      }
      window.removeEventListener('pointermove', onMove, true);
      window.removeEventListener('pointerup', onUp, true);
      window.removeEventListener('pointercancel', onCancel, true);
      window.removeEventListener('keydown', onKey, true);
      window.removeEventListener('resize', refreshDragRects);
      clearTbExpHighlight();
      vp.setHoveredFace?.(null);
      pill.remove();
      setPlayIframeDragBypass(false);
    };

    const flushMoveFrame = () => {
      moveRafId = null;
      if (cancelled || finished) return;
      const cx = lastClientX;
      const cy = lastClientY;
      curInViewport = isInsideViewport(cx, cy);
      const backInTb = isInsideToolbox(cx, cy);
      const expDrop = !playMode || playContextMode === 'Server' ? findExplorerDropRow(cx, cy) : null;
      if (expDrop) {
        vp.setHoveredFace?.(null);
        pill.style.display = '';
        pill.style.opacity = '0.9';
        if (previewRootId > 0 && !playMode) {
          deletePreview();
        }
        if (lastExpDropRow && lastExpDropRow !== expDrop.row) {
          lastExpDropRow.classList.remove('is-drop-target');
        }
        if (lastExpDropRow !== expDrop.row) {
          expDrop.row.classList.add('is-drop-target');
          lastExpDropRow = expDrop.row;
        }
        if (tbExpTargetId !== expDrop.targetId) {
          if (tbExpExpandTimer !== null) {
            window.clearTimeout(tbExpExpandTimer);
            tbExpExpandTimer = null;
          }
          tbExpTargetId = expDrop.targetId;
          const targetNode = (state?.explorer || []).find((n) => n.id === expDrop.targetId);
          const isExpandable =
            targetNode &&
            !expandedNodes.has(expDrop.targetId) &&
            (expDrop.targetId < 100 ||
              targetNode.className === 'Folder' ||
              targetNode.className === 'Model' ||
              targetNode.className === 'Tool' ||
              (state?.explorer || []).some((c) => c.parentId === expDrop.targetId));
          if (isExpandable) {
            const tid = expDrop.targetId;
            tbExpExpandTimer = window.setTimeout(() => {
              tbExpExpandTimer = null;
              if (tbExpTargetId === tid && !expandedNodes.has(tid)) {
                expandedNodes.add(tid);
                if (state) renderExplorer(state);
              }
            }, 450);
          }
        }
        return;
      }
      clearTbExpHighlight();
      if (isDecal) {
        pill.style.display = '';
        pill.style.opacity = backInTb ? '0.65' : '0.95';
        if (curInViewport && !playMode) {
          const hit = vp.raycastSurface
            ? vp.raycastSurface(cx, cy)
            : { ...raycastGroundPlane(cx, cy), nx: 0, ny: 1, nz: 0, hitId: 0 };
          vp.setHoveredFace?.(
            hit.hitId > 0 ? { partId: hit.hitId, nx: hit.nx, ny: hit.ny, nz: hit.nz } : null,
          );
        } else {
          vp.setHoveredFace?.(null);
        }
        return;
      }
      if (curInViewport && !playMode) {
        pill.style.display = 'none';
        if (previewRootId > 0) {
          if (!previewIsNonPart) {
            movePreviewToCursor(cx, cy);
          }
        } else if (!inserting && !previewFailed) {
          void beginPreviewInsert(cx, cy);
        }
      } else {
        pill.style.display = '';
        pill.style.opacity = backInTb ? '0.6' : '0.75';
        if (previewRootId > 0 && !playMode) {
          deletePreview();
        }
      }
    };

    const onMove = (ev: PointerEvent) => {
      lastClientX = ev.clientX;
      lastClientY = ev.clientY;
      pill.style.transform = `translate3d(${ev.clientX + 12}px, ${ev.clientY + 12}px, 0)`;
      if (moveRafId === null) {
        moveRafId = window.requestAnimationFrame(flushMoveFrame);
      }
    };

    const onCancel = () => {
      cancelled = true;
      finished = true;
      deletePreview();
      cleanup();
      renderUi();
    };

    const onKey = (ev: KeyboardEvent) => {
      if (ev.key === 'Escape') {
        ev.preventDefault();
        onCancel();
        return;
      }
      if (ev.ctrlKey || ev.metaKey || ev.altKey) return;
      if (!isDecal && !previewIsNonPart && previewParts.length > 0 && !playMode) {
        if (ev.key === 'r' || ev.key === 'R') {
          ev.preventDefault();
          dragRotY = (dragRotY + 90) % 360;
          for (const pp of previewParts) {
            const ox = pp.ox;
            const oz = pp.oz;
            pp.ox = oz;
            pp.oz = -ox;
            const hsx = pp.hsx;
            pp.hsx = pp.hsz;
            pp.hsz = hsx;
          }
          applyPreviewRotation();
          movePreviewToCursor(lastClientX, lastClientY);
        } else if (ev.key === 't' || ev.key === 'T') {
          ev.preventDefault();
          dragRotX = (dragRotX + 90) % 360;
          for (const pp of previewParts) {
            const oy = pp.oy;
            const oz = pp.oz;
            pp.oy = -oz;
            pp.oz = oy;
            const hsy = pp.hsy;
            pp.hsy = pp.hsz;
            pp.hsz = hsy;
          }
          applyPreviewRotation();
          movePreviewToCursor(lastClientX, lastClientY);
        }
      }
    };

    const onUp = (ev: PointerEvent) => {
      finished = true;
      dropClientX = ev.clientX;
      dropClientY = ev.clientY;
      const expDrop = !playMode || playContextMode === 'Server' ? findExplorerDropRow(ev.clientX, ev.clientY) : null;
      if (expDrop) {
        cleanup();
        deletePreview();
        void insertToolboxItem(item, 0, 0, 0, { targetParentId: expDrop.targetId });
        return;
      }
      const inVp = isInsideViewport(ev.clientX, ev.clientY);
      const inTb = isInsideToolbox(ev.clientX, ev.clientY);
      cleanup();
      if (!inVp || inTb) {
        cancelled = true;
        deletePreview();
        renderUi();
        return;
      }
      if (playMode) {
        if (playContextMode === 'Server') {
          const hit = vp.raycastSurface
            ? vp.raycastSurface(ev.clientX, ev.clientY)
            : { ...raycastGroundPlane(ev.clientX, ev.clientY), nx: 0, ny: 1, nz: 0, hitId: 0 };
          void insertToolboxItem(item, hit.x, hit.y, hit.z);
          return;
        }
        const rect = viewportWrap.getBoundingClientRect();
        const u = rect.width > 0 ? Math.max(0, Math.min(1, (ev.clientX - rect.left) / rect.width)) : 0.5;
        const v = rect.height > 0 ? Math.max(0, Math.min(1, (ev.clientY - rect.top) / rect.height)) : 0.5;
        const cat = item.category || toolboxCtrl?.getState().category || 'models';
        const assetId = Number(item.assetId || 0);
        const cleanName = String(item.name || '').trim().slice(0, 63);
        void (async () => {
          const RENDERABLE_BASE = new Set([
            'Part',
            'MeshPart',
            'WedgePart',
            'CornerWedgePart',
            'TrussPart',
            'SpawnLocation',
            'Seat',
            'VehicleSeat',
            'UnionOperation',
          ]);
          let extractedParts: Array<Record<string, unknown>> = [];
          if (assetId > 0 && exp && mem) {
            const fetchRes = await fetchToolboxAsset(assetId, { name: cleanName, category: cat });
            if (fetchRes.ok && fetchRes.bytes && fetchRes.bytes.byteLength > 0) {
              const bytes = fetchRes.bytes;
              exp.rbx_wasm_reset_arena();
              scratchPtr = 0;
              const ptr = exp.rbx_wasm_alloc(bytes.length);
              if (ptr) {
                const prevMaxPartId = (state?.parts || []).reduce((m, p) => Math.max(m, p.id), 0);
                new Uint8Array(mem.buffer).set(bytes, ptr);
                const rootId = exp.rbx_studio_wasm_insert_rbxm(ptr, bytes.length, 0, 2, 0);
                wasmStateDirty = true;
                if (rootId > 0) {
                  const st = syncState();
                  const added = (st?.parts || []).filter(
                    (p) => p.id > prevMaxPartId && RENDERABLE_BASE.has(p.className),
                  );
                  if (added.length > 0) {
                    const cx = added.reduce((s, p) => s + p.x, 0) / added.length;
                    const cy = added.reduce((s, p) => s + p.y, 0) / added.length;
                    const cz = added.reduce((s, p) => s + p.z, 0) / added.length;
                    extractedParts = added.slice(0, 64).map((p) => ({
                      name: p.name || p.className || 'Part',
                      x: p.x - cx,
                      y: p.y - cy,
                      z: p.z - cz,
                      sx: p.sx,
                      sy: p.sy,
                      sz: p.sz,
                      r: p.r,
                      g: p.g,
                      b: p.b,
                      anchored: Boolean(p.anchored),
                      canCollide: Boolean(p.canCollide),
                      transparency: p.transparency ?? 0,
                      material: p.material || 'Plastic',
                    }));
                  }
                  // Keep inserted preview inside Client play snapshot clean by removing the temporary WASM root.
                  exp.rbx_studio_wasm_ui_event(10, rootId, writeScratchString(''));
                  exp.rbx_studio_wasm_ui_event(9, 26, writeScratchString(''));
                  syncState();
                }
              }
            }
          }
          sendBridgeMessage('insert_rbxm', {
            u,
            v,
            ...(assetId > 0 ? { assetId } : {}),
            ...(extractedParts.length > 0 ? { parts: extractedParts } : {}),
            name: cleanName || (assetId > 0 ? `Asset_${assetId}` : 'InsertedModel'),
            item: { ...item, category: cat, assetId, name: cleanName || item.name },
          });
        })();
        toolboxCtrl?.recordRecent({ ...item, category: cat });
        return;
      }
      if (isDecal) {
        const hit = vp.raycastSurface
          ? vp.raycastSurface(ev.clientX, ev.clientY)
          : { ...raycastGroundPlane(ev.clientX, ev.clientY), nx: 0, ny: 1, nz: 0, hitId: 0 };
        const face = normalToDecalFace(hit.nx, hit.ny, hit.nz);
        void insertToolboxItem(item, hit.x, hit.y, hit.z, {
          decalParentId: hit.hitId > 0 ? hit.hitId : 0,
          decalFace: face,
          decalNormal: { nx: hit.nx, ny: hit.ny, nz: hit.nz },
        });
        return;
      }
      if (previewRootId > 0) {
        if (!previewIsNonPart) {
          movePreviewToCursor(ev.clientX, ev.clientY);
        }
        syncState();
        notifyExplorerInserted(previewRootId);
      } else if (!inserting && !previewFailed) {
        const hit = vp.raycastSurface
          ? vp.raycastSurface(ev.clientX, ev.clientY)
          : { ...raycastGroundPlane(ev.clientX, ev.clientY), nx: 0, ny: 1, nz: 0, hitId: 0 };
        void insertToolboxItem(item, hit.x, hit.y, hit.z);
      }
    };

    window.addEventListener('pointermove', onMove, true);
    window.addEventListener('pointerup', onUp, true);
    window.addEventListener('pointercancel', onCancel, true);
    window.addEventListener('keydown', onKey, true);
    window.addEventListener('resize', refreshDragRects);
    onMove(startEv);
  }

  function ensureToolboxMounted(): StudioToolboxController {
    if (!toolboxCtrl) {
      toolboxCtrl = mountStudioToolbox({
        container: tbMountEl,
        onInsert: (item, dropX, dropY, dropZ) => {
          void insertToolboxItem(item, dropX ?? 0, dropY ?? 0, dropZ ?? 0);
        },
        onDragStart: () => {
          if (playMode && playIframe) {
            setPlayIframeDragBypass(true);
          }
        },
        onPointerDrag: (item, ev, el) => startToolboxPointerDrag(item, ev, el),
      });
    }
    return toolboxCtrl;
  }

  function renderToolbox(): void {
    const showLeft = toolboxOpen || terrainEditorOpen;
    leftCol.hidden = !showLeft;
    splitLeft.hidden = !showLeft;
    if (!showLeft) {
      dockToolbox.hidden = true;
      dockTerrain.hidden = true;
      wmRef?.sync();
      return;
    }
    leftCol.style.flexBasis = `${leftDockWidth}px`;
    leftCol.style.width = `${leftDockWidth}px`;
    if (terrainEditorOpen) {
      dockToolbox.hidden = true;
      dockTerrain.hidden = false;
      wmRef?.sync();
      return;
    }
    dockTerrain.hidden = true;
    dockToolbox.hidden = !toolboxOpen;
    if (toolboxOpen) {
      ensureToolboxMounted();
    }
    wmRef?.sync();
  }

  function logOutput(msg: string): void {
    dispatchEvent(27, 0, msg.slice(0, 155));
  }

  function raycastGroundPlane(clientX: number, clientY: number): Vec3 {
    return glViewport.raycastGround(clientX, clientY);
  }

  function mapAssetRefUrl(raw: string): string {
    const s = String(raw || '').trim();
    if (!s) return '';
    if (s.startsWith('rbxasset://')) {
      return `/studio-content/${s.slice('rbxasset://'.length)}`;
    }
    const rbxId = s.match(/rbxassetid:\/\/(\d+)/i);
    if (rbxId) return `/v1/asset/?id=${rbxId[1]}`;
    const httpId = s.match(/^https?:\/\/(?:www\.)?roblox\.com\/asset\/?\?id=(\d+)/i);
    if (httpId) return `/v1/asset/?id=${httpId[1]}`;
    if (s.startsWith('/v1/asset/') || s.startsWith('/studio-content/')) return s;
    return '';
  }

  function extractBinaryPropAssetUrl(bytes: Uint8Array, propName: string): string {
    const needle = new TextEncoder().encode(propName);
    const maxScan = bytes.length - needle.length - 4;
    for (let i = 0; i <= maxScan; i++) {
      let hit = true;
      for (let j = 0; j < needle.length; j++) {
        if (bytes[i + j] !== needle[j]) {
          hit = false;
          break;
        }
      }
      if (!hit) continue;
      // Search a small window after the property name for an rbxasset/roblox asset URL string
      const winEnd = Math.min(bytes.length, i + needle.length + 512);
      let ascii = '';
      for (let k = i + needle.length; k < winEnd; k++) {
        const b = bytes[k];
        if (b >= 32 && b < 127) ascii += String.fromCharCode(b);
        else ascii += ' ';
      }
      const m = ascii.match(/(?:rbxassetid:\/\/\d+|rbxasset:\/\/[^\s"'<>]+|https?:\/\/(?:www\.)?roblox\.com\/asset\/?\?id=\d+)/i);
      if (m) {
        const mapped = mapAssetRefUrl(m[0]);
        if (mapped) return mapped;
      }
    }
    return '';
  }

  function extractSkyboxAndMeshes(bytes: Uint8Array, prevMaxPartId: number, rootId: number): void {
    const vp = glViewport as unknown as {
      setSkyboxFaces?: (faces: Record<string, string> | null) => void;
      setPartMesh?: (partId: number, spec: { meshUrl: string; textureUrl?: string; scale?: [number, number, number]; fitToPartSize?: boolean }) => void;
    };
    const applySkyboxFaces = (nextFaces: Record<string, string>) => {
      if (Object.keys(nextFaces).length === 0) return;
      currentSkyboxFaces = { ...nextFaces };
      if (rootId > 0) skyboxFacesById.set(rootId, { ...nextFaces });
      vp.setSkyboxFaces?.(nextFaces);
    };

    // 0. Prefer native WASM skybox JSON export if present.
    let appliedWasmSky = false;
    const skyPtr = exp?.rbx_studio_wasm_get_last_skybox_json?.() || 0;
    if (skyPtr) {
      const skyJson = readCString(skyPtr).trim();
      if (skyJson) {
        try {
          const parsed = JSON.parse(skyJson) as Record<string, unknown>;
          const wasmFaces: Record<string, string> = {};
          for (const key of ['bk', 'dn', 'ft', 'lf', 'rt', 'up']) {
            const raw = typeof parsed[key] === 'string' ? (parsed[key] as string) : '';
            const mapped = raw ? mapAssetRefUrl(raw) : '';
            if (mapped) wasmFaces[key] = mapped;
          }
          if (Object.keys(wasmFaces).length > 0) {
            applySkyboxFaces(wasmFaces);
            appliedWasmSky = true;
          }
        } catch {
          // Fall back to XML/binary scan below if JSON is malformed.
        }
      }
    }

    const isXml =
      bytes.length >= 6 &&
      new TextDecoder('utf-8', { fatal: false }).decode(bytes.subarray(0, 64)).trimStart().startsWith('<');

    // 1. Skybox faces (SkyboxBk, SkyboxDn, SkyboxFt, SkyboxLf, SkyboxRt, SkyboxUp)
    const skyMap: Array<[string, string]> = [
      ['SkyboxBk', 'bk'],
      ['SkyboxDn', 'dn'],
      ['SkyboxFt', 'ft'],
      ['SkyboxLf', 'lf'],
      ['SkyboxRt', 'rt'],
      ['SkyboxUp', 'up'],
    ];
    const faces: Record<string, string> = {};
    if (isXml) {
      const xmlText = new TextDecoder('utf-8', { fatal: false }).decode(bytes);
      if (!appliedWasmSky) {
        for (const [prop, key] of skyMap) {
          const re = new RegExp(`<Content[^>]*name="${prop}"[^>]*>[\\s\\S]*?<url>\\s*([^<]+?)\\s*</url>`, 'i');
          const m = xmlText.match(re);
          if (m) {
            const url = mapAssetRefUrl(m[1]);
            if (url) faces[key] = url;
          }
        }
        applySkyboxFaces(faces);
      }

      // 2. SpecialMesh items (MeshId, TextureId, Scale) matched to newly inserted Parts
      if (typeof vp.setPartMesh === 'function' && state?.parts) {
        const RENDERABLE_MESH_TARGETS = new Set([
          'Part',
          'MeshPart',
          'WedgePart',
          'CornerWedgePart',
          'TrussPart',
          'SpawnLocation',
          'Seat',
          'VehicleSeat',
          'UnionOperation',
        ]);
        const parts = state.parts;
        const newParts = parts.filter((p) => p.id > prevMaxPartId && RENDERABLE_MESH_TARGETS.has(p.className));
        // Walk XML <Item ...> stack to pair each SpecialMesh with its enclosing Part's Name
        const tagRe = /<(\/?)Item\b([^>]*)>/gi;
        const stack: Array<{ cls: string; name: string; start: number }> = [];
        let tm: RegExpExecArray | null;
        while ((tm = tagRe.exec(xmlText)) !== null) {
          const isClose = tm[1] === '/';
          if (!isClose) {
            const attrs = tm[2] || '';
            const clsM = attrs.match(/\bclass="([^"]+)"/i);
            const cls = clsM ? clsM[1] : '';
            stack.push({ cls, name: '', start: tm.index + tm[0].length });
          } else {
            const top = stack.pop();
            if (!top) continue;
            const body = xmlText.slice(top.start, tm.index);
            if (top.cls !== 'SpecialMesh') {
              // Capture part name on enclosing items lazily when needed
              const nameM = body.match(/<string[^>]*name="Name"[^>]*>([^<]+)<\/string>/i);
              if (nameM && !top.name) top.name = nameM[1].trim();
              continue;
            }
            const meshM = body.match(/<Content[^>]*name="MeshId"[^>]*>[\s\S]*?<url>\s*([^<]+?)\s*<\/url>/i);
            const texM = body.match(/<Content[^>]*name="TextureId"[^>]*>[\s\S]*?<url>\s*([^<]+?)\s*<\/url>/i);
            const meshUrl = meshM ? mapAssetRefUrl(meshM[1]) : '';
            if (!meshUrl) continue;
            const textureUrl = texM ? mapAssetRefUrl(texM[1]) : undefined;
            const sxM = body.match(/<Vector3[^>]*name="Scale"[^>]*>[\s\S]*?<X>([^<]+)<\/X>[\s\S]*?<Y>([^<]+)<\/Y>[\s\S]*?<Z>([^<]+)<\/Z>/i);
            const scale: [number, number, number] | undefined = sxM
              ? [Number(sxM[1]) || 1, Number(sxM[2]) || 1, Number(sxM[3]) || 1]
              : undefined;

            // Find parent Part name from the opening slice of parent Item
            let parentName = '';
            const parent = stack[stack.length - 1];
            if (parent) {
              const pSlice = xmlText.slice(parent.start, Math.min(xmlText.length, parent.start + 4096));
              const pnM = pSlice.match(/<string[^>]*name="Name"[^>]*>([^<]+)<\/string>/i);
              if (pnM) parentName = pnM[1].trim();
            }
            const target =
              (parentName ? newParts.find((p) => p.name === parentName) : undefined) ||
              newParts.find((p) => p.parentId === rootId) ||
              newParts[0] ||
              (parentName ? parts.find((p) => p.name === parentName) : undefined);
            if (target) {
              vp.setPartMesh(target.id, {
                meshUrl,
                ...(textureUrl ? { textureUrl } : {}),
                ...(scale ? { scale } : {}),
              });
            }
          }
        }
      }
    } else {
      // Binary .rbxl/.rbxm Skybox extraction
      if (!appliedWasmSky) {
        for (const [prop, key] of skyMap) {
          const url = extractBinaryPropAssetUrl(bytes, prop);
          if (url) faces[key] = url;
        }
        applySkyboxFaces(faces);
      }
      // Binary .rbxl/.rbxm MeshPart/SpecialMesh/SurfaceAppearance extraction
      if (typeof vp.setPartMesh === 'function' && state?.parts && state.parts.length > 0) {
        const newParts = prevMaxPartId > 0 ? state.parts.filter((p) => p.id > prevMaxPartId) : state.parts;
        const targetParts = newParts.length > 0 ? newParts : state.parts;
        const extracted = extractRbxlPartMeshes(bytes, targetParts);
        for (const m of extracted) {
          vp.setPartMesh(m.partId, {
            meshUrl: m.meshUrl,
            ...(m.textureUrl ? { textureUrl: m.textureUrl } : {}),
            ...(m.scale ? { scale: m.scale } : {}),
            ...(m.fitToPartSize !== undefined ? { fitToPartSize: m.fitToPartSize } : {}),
          });
        }
      }
    }
  }

  async function insertToolboxItem(
    item: ToolboxItem,
    dropX: number,
    dropY: number,
    dropZ: number,
    opts?: {
      decalParentId?: number;
      decalFace?: 'Front' | 'Back' | 'Left' | 'Right' | 'Top' | 'Bottom';
      decalNormal?: { nx: number; ny: number; nz: number };
      targetParentId?: number;
    },
  ): Promise<boolean> {
    const cat = item.category || toolboxCtrl?.getState().category || 'models';
    const assetId = Number(item.assetId || 0);
    const assetTypeId = Number(item.assetTypeId || 0);
    const cleanName = String(item.name || '').trim().slice(0, 44);

    // Plugins install into Plugin Manager instead of dumping their RBXM (e.g. SyncAPI) into Workspace.
    if (cat === 'plugins' || assetTypeId === 38 || /\(plugin\)/i.test(cleanName)) {
      try {
        const key = 'rbx_studio_installed_plugins';
        const raw = localStorage.getItem(key);
        const list = raw ? (JSON.parse(raw) as Array<{ assetId: number; name: string; creatorName: string; enabled: boolean }>) : [];
        if (!list.some((p) => p.assetId === assetId && assetId > 0) && !list.some((p) => p.name === cleanName && assetId <= 0)) {
          list.push({
            assetId,
            name: cleanName || 'Plugin',
            creatorName: String(item.creatorName || 'Roblox'),
            enabled: true,
          });
          localStorage.setItem(key, JSON.stringify(list));
        }
      } catch {
        // ignore storage quota errors
      }
      toolboxCtrl?.recordRecent({ ...item, category: 'plugins' });
      openUtilityDock('plugin_manager');
      return true;
    }

    if (playMode) {
      if (!liveRoomId) {
        logOutput('Cannot insert Toolbox item: waiting for active room ID.');
        return false;
      }
      const isClick = dropX === 0 && dropY === 0 && dropZ === 0;
      const baseX = dropX;
      const baseY = dropY + 1;
      const baseZ = dropZ;
      if (assetId > 0 && exp && mem && assetTypeId !== 3 && cat !== 'audio' && assetTypeId !== 13 && cat !== 'decals') {
        const fetchRes = await fetchToolboxAsset(assetId, { name: cleanName, category: cat });
        if (fetchRes.ok && fetchRes.bytes && fetchRes.bytes.byteLength > 0) {
          const bytes = fetchRes.bytes;
          const prevPartIds = new Set((state?.parts || []).map((p) => p.id));
          exp.rbx_wasm_reset_arena();
          scratchPtr = 0;
          const ptr = exp.rbx_wasm_alloc(bytes.length);
          if (ptr) {
            new Uint8Array(mem.buffer).set(bytes, ptr);
            const rootId = exp.rbx_studio_wasm_insert_rbxm(ptr, bytes.length, baseX, baseY, baseZ);
            wasmStateDirty = true;
            if (rootId) {
              const afterState = syncState();
              const parsedParts = (afterState?.parts || []).filter((p) => !prevPartIds.has(p.id)).slice(0, 24);
              const extracted = parsedParts.map((p) => ({
                name: p.name || cleanName || 'Part',
                x: p.x,
                y: p.y,
                z: p.z,
                sx: p.sx,
                sy: p.sy,
                sz: p.sz,
                r: p.r,
                g: p.g,
                b: p.b,
                anchored: Boolean(p.anchored),
                shape: partShapeCode(p.className),
                material: p.material,
                transparency: p.transparency,
              }));
              dispatchEvent(10, rootId);
              dispatchEvent(9, 26, '');
              if (extracted.length > 0) {
                for (const ep of extracted) {
                  await spawnLivePart({
                    ...ep,
                    nearPlayer: isClick,
                  });
                }
                toolboxCtrl?.recordRecent({ ...item, category: cat });
                return true;
              }
            }
          }
        }
      }
      await spawnLivePart({
        name: cleanName || 'ToolboxPart',
        ...(isClick ? {} : { x: baseX, y: baseY, z: baseZ }),
        sx: 4,
        sy: 2,
        sz: 4,
        anchored: true,
        shape: 1,
        nearPlayer: isClick,
      });
      toolboxCtrl?.recordRecent({ ...item, category: cat });
      return true;
    }

    if (!exp || !mem) return false;

    const reparentInsertedIfRequested = (insertedId: number): void => {
      const targetParentId = opts?.targetParentId || 0;
      if (targetParentId <= 0 || insertedId < 100 || insertedId === targetParentId) return;
      dispatchEvent(19, insertedId, `parent=${targetParentId}`);
      expandedNodes.add(targetParentId);
      state = syncState() || state;
      if (state) {
        renderExplorer(state);
        renderProperties(state);
      }
      viewportDirty = true;
      glViewport.markDirty();
    };

    if (assetTypeId === 3 || cat === 'audio') {
      dispatchEvent(24, 0, 'Sound');
      const selId = state?.selectedId || 0;
      if (selId >= 100) {
        if (cleanName) dispatchEvent(16, selId, cleanName);
        if (assetId > 0) dispatchEvent(19, selId, `soundId=rbxassetid://${assetId}`);
        reparentInsertedIfRequested(selId);
        notifyExplorerInserted(selId);
      }
      toolboxCtrl?.recordRecent({ ...item, category: cat });
      return true;
    }

    if (assetTypeId === 13 || cat === 'decals') {
      const parentId =
        opts?.decalParentId && opts.decalParentId > 0
          ? opts.decalParentId
          : opts?.targetParentId && opts.targetParentId > 0
            ? opts.targetParentId
            : 0;
      const face =
        opts?.decalFace ||
        (opts?.decalNormal
          ? normalToDecalFace(opts.decalNormal.nx, opts.decalNormal.ny, opts.decalNormal.nz)
          : 'Front');
      dispatchEvent(24, parentId, 'Decal');
      const selId = state?.selectedId || 0;
      if (selId >= 100) {
        if (cleanName) dispatchEvent(16, selId, cleanName);
        if (assetId > 0) {
          dispatchEvent(19, selId, `texture=rbxassetid://${assetId}`);
          setOverlayProp(selId, 'Texture', `rbxassetid://${assetId}`, false);
        }
        if (parentId > 0) {
          dispatchEvent(19, selId, `face=${face}`);
          setOverlayProp(selId, 'Face', face, false);
        }
        notifyExplorerInserted(selId);
      }
      if (parentId > 0 && assetId > 0) {
        const vpDecal = glViewport as unknown as {
          setPartDecal?: (
            partId: number,
            spec: { face: string; textureUrl: string; transparency?: number } | null,
          ) => void;
        };
        vpDecal.setPartDecal?.(parentId, {
          face,
          textureUrl: `/v1/asset/?id=${assetId}`,
        });
      }
      toolboxCtrl?.recordRecent({ ...item, category: cat });
      viewportDirty = true;
      glViewport.markDirty();
      return true;
    }

    if (assetId <= 0) {
      logOutput(`Toolbox error: invalid assetId for "${cleanName || 'asset'}"`);
      return false;
    }

    const fetchRes = await fetchToolboxAsset(assetId, { name: cleanName, category: cat });
    if (!fetchRes.ok || !fetchRes.bytes || fetchRes.bytes.byteLength === 0) {
      if (fetchRes.shouldLogFailure) {
        logOutput(
          fetchRes.logMessage ||
            (fetchRes.status === 401
              ? `Asset ${assetId} (${cleanName || cat}) requires a Roblox .ROBLOSECURITY cookie on assetdelivery.roblox.com (HTTP 401)`
              : `Failed to fetch asset ${assetId} (${cleanName || cat}): ${fetchRes.error || `HTTP ${fetchRes.status}`}`),
        );
      }
      return false;
    }
    const bytes = fetchRes.bytes;

    if (dropX === 0 && dropZ === 0) {
      const r = viewportWrap.getBoundingClientRect();
      if (r.width > 0 && r.height > 0) {
        const centerHit = glViewport.raycastGround(r.left + r.width / 2, r.top + r.height / 2);
        dropX = centerHit.x;
        dropY = centerHit.y;
        dropZ = centerHit.z;
      } else {
        dropX = 8;
        dropY = 2.0;
        dropZ = 0;
      }
    }

    exp.rbx_wasm_reset_arena();
    scratchPtr = 0;
    const ptr = exp.rbx_wasm_alloc(bytes.length);
    if (!ptr) {
      logOutput(`Arena allocation failed for asset ${assetId} (${bytes.length} B)`);
      return false;
    }
    const prevMaxPartId = (state?.parts || []).reduce((m, p) => Math.max(m, p.id), 0);
    new Uint8Array(mem.buffer).set(bytes, ptr);
    const rootId = exp.rbx_studio_wasm_insert_rbxm(ptr, bytes.length, dropX, dropY, dropZ);
    wasmStateDirty = true;
    if (!rootId) {
      const err = readCString(exp.rbx_studio_wasm_get_last_error());
      logOutput(`Failed to insert asset ${assetId} (${cleanName || cat}): ${err || 'parse error'}`);
      return false;
    }
    toolboxCtrl?.recordRecent({ ...item, category: cat });
    reparentInsertedIfRequested(rootId);
    notifyExplorerInserted(rootId);
    extractSkyboxAndMeshes(bytes, prevMaxPartId, rootId);
    viewportDirty = true;
    glViewport.markDirty();
    if (state && state.screen === 1 && (!playMode || playContextMode === 'Server') && activeDocTab === 'place') {
      glViewport.render(buildRenderStateForViewport(state), selectedIds);
    }
    return true;
  }

  function toggleToolbox(force?: boolean): void {
    toolboxOpen = force !== undefined ? force : !toolboxOpen;
    renderToolbox();
    if (state) renderRibbon(state);
  }

  function isSimStartBtn(id: string, lbl: string): boolean {
    return (
      id === 'playGameActionGroup' ||
      id === 'simulationRunAction' ||
      lbl === 'Play' ||
      lbl === 'Run'
    );
  }

  function isSimPauseBtn(id: string, lbl: string): boolean {
    return id === 'simulationPauseActionV2' || lbl === 'Pause';
  }

  function isSimStopBtn(id: string, lbl: string): boolean {
    return id === 'simulationResetAction' || lbl === 'Stop';
  }

  function isSimulationRunning(st?: StudioUiState | null): boolean {
    return playMode || Boolean(st?.running);
  }

  function playModeMeta(mode: StudioPlayMode): { label: string; action: string; icon16: string; icon32: string; desc: string } {
    if (mode === 'playHere') {
      return {
        label: 'Play Here',
        action: 'simulationPlayFromCameraAction',
        icon16: ICON_MAP.ribbon.simulationPlayFromCameraAction?.icon16 || '/studio-icons/ribbon_playhere_16.png',
        icon32: ICON_MAP.ribbon.simulationPlayFromCameraAction?.icon32 || '/studio-icons/ribbon_playhere_32.png',
        desc: 'Play from the current camera position',
      };
    }
    if (mode === 'run') {
      return {
        label: 'Run',
        action: 'simulationRunAction',
        icon16: ICON_MAP.ribbon.simulationRunAction?.icon16 || '/studio-icons/ribbon_run_16.png',
        icon32: ICON_MAP.ribbon.simulationRunAction?.icon32 || '/studio-icons/ribbon_run_32.png',
        desc: 'Run simulation without spawning a player character',
      };
    }
    return {
      label: 'Play',
      action: 'simulationPlayAction',
      icon16: ICON_MAP.ribbon.simulationPlayAction?.icon16 || '/studio-icons/ribbon_play_16.png',
      icon32: ICON_MAP.ribbon.simulationPlayAction?.icon32 || '/studio-icons/ribbon_play_32.png',
      desc: 'Play the game inside the window (F5)',
    };
  }

  type RibbonSplitMenuKey =
    | 'material'
    | 'placePartAction'
    | 'groupSelectionAction'
    | 'lockToolAction'
    | 'playGameActionGroup'
    | 'actionParticleEffects'
    | 'createConstraintAction'
    | 'toggleUIMenuAction'
    | 'selectionRenderModeGroup'
    | 'serverMode'
    | 'playersMode'
    | 'script'
    | 'color'
    | 'anchor'
    | 'pivot'
    | 'attachment'
    | 'weld'
    | 'uiFrame'
    | 'uiLabel'
    | 'uiInput'
    | 'uiAppearance'
    | 'uiLayout'
    | 'uiConstraint';

  interface RibbonSplitMenuItem {
    name: string;
    label: string;
    value?: string;
    tooltip: string;
    icon16: string;
    playMode?: StudioPlayMode;
    insertClass?: string;
    selectionStyle?: 'outline' | 'box' | 'both';
    serverModeValue?: boolean;
    playersCountValue?: number;
    colorRgb?: [number, number, number];
    anchorValue?: boolean;
    pivotAction?: 'edit' | 'reset';
    livePart?: { name: string; shape: number; sx: number; sy: number; sz: number };
  }

  /* Declarative split-button menus sourced from RobloxStudioRibbon.xml
   * (placePartAction :87-94/:189-196, groupSelectionAction :110-113/:202-205,
   *  lockToolAction :115-118/:206-209, playGameActionGroup :121-124). */
  const RIBBON_SPLIT_MENUS: Record<RibbonSplitMenuKey, ReadonlyArray<RibbonSplitMenuItem>> = {
    placePartAction: [
      {
        name: 'PartLargeAction',
        label: 'Block',
        value: 'Part',
        tooltip: 'Insert a block part',
        icon16: ICON_MAP.ribbon.PartLargeAction?.icon16 || '/studio-icons/ribbon_part_block_16.png',
        insertClass: 'Part',
        livePart: { name: 'Part', shape: 1, sx: 4, sy: 1, sz: 2 },
      },
      {
        name: 'SphereLargeAction',
        label: 'Sphere',
        value: 'Sphere',
        tooltip: 'Insert a sphere part',
        icon16: ICON_MAP.ribbon.SphereLargeAction?.icon16 || '/studio-icons/ribbon_part_sphere_16.png',
        insertClass: 'Sphere',
        livePart: { name: 'Sphere', shape: 0, sx: 2, sy: 2, sz: 2 },
      },
      {
        name: 'WedgeLargeAction',
        label: 'Wedge',
        value: 'WedgePart',
        tooltip: 'Insert a wedge part',
        icon16: ICON_MAP.ribbon.WedgeLargeAction?.icon16 || '/studio-icons/ribbon_part_wedge_16.png',
        insertClass: 'WedgePart',
        livePart: { name: 'Wedge', shape: 3, sx: 4, sy: 1, sz: 2 },
      },
      {
        name: 'CornerWedgeLargeAction',
        label: 'CornerWedge',
        value: 'CornerWedgePart',
        tooltip: 'Insert a corner wedge part',
        icon16:
          ICON_MAP.ribbon.CornerWedgeLargeAction?.icon16 || '/studio-icons/ribbon_part_cornerwedge_16.png',
        insertClass: 'CornerWedgePart',
        livePart: { name: 'CornerWedge', shape: 4, sx: 4, sy: 1, sz: 2 },
      },
      {
        name: 'CylinderLargeAction',
        label: 'Cylinder',
        value: 'Cylinder',
        tooltip: 'Insert a cylinder part',
        icon16: ICON_MAP.ribbon.CylinderLargeAction?.icon16 || '/studio-icons/ribbon_part_cylinder_16.png',
        insertClass: 'Cylinder',
        livePart: { name: 'Cylinder', shape: 2, sx: 2, sy: 4, sz: 2 },
      },
    ],
    groupSelectionAction: [
      {
        name: 'groupSelectionAction',
        label: 'Group',
        tooltip: 'Group parts into a model',
        icon16: ICON_MAP.ribbon.groupSelectionAction?.icon16 || '/studio-icons/ribbon_group_16.png',
      },
      {
        name: 'groupSelectionFolderAction',
        label: 'Folder',
        tooltip: 'Group parts into a folder',
        icon16: ICON_MAP.ribbon.groupSelectionFolderAction?.icon16 || '/studio-icons/ribbon_folder_16.png',
        insertClass: 'Folder',
      },
      {
        name: 'ungroupSelectionAction',
        label: 'Ungroup',
        tooltip: 'Ungroup model',
        icon16: ICON_MAP.ribbon.ungroupSelectionAction?.icon16 || '/studio-icons/ribbon_ungroup_16.png',
      },
    ],
    lockToolAction: [
      {
        name: 'lockToolAction',
        label: 'Lock',
        tooltip: 'Lock mode',
        icon16: ICON_MAP.ribbon.lockAction?.icon16 || '/studio-icons/ribbon_lock_16.png',
      },
      {
        name: 'unlockAllAction',
        label: 'Unlock All',
        tooltip: 'Unlock all parts',
        icon16: ICON_MAP.ribbon.unlockAllAction?.icon16 || '/studio-icons/ribbon_unlock_16.png',
      },
    ],
    playGameActionGroup: [
      {
        name: 'simulationPlayAction',
        label: 'Play',
        value: 'simulationPlayAction',
        tooltip: 'Play the game inside the window (F5)',
        icon16: ICON_MAP.ribbon.simulationPlayAction?.icon16 || '/studio-icons/ribbon_play_16.png',
        playMode: 'play',
      },
      {
        name: 'simulationPlayFromCameraAction',
        label: 'Play Here',
        value: 'simulationPlayFromCameraAction',
        tooltip: 'Play from the current camera position',
        icon16: ICON_MAP.ribbon.simulationPlayFromCameraAction?.icon16 || '/studio-icons/ribbon_playhere_16.png',
        playMode: 'playHere',
      },
      {
        name: 'simulationRunAction',
        label: 'Run',
        value: 'simulationRunAction',
        tooltip: 'Run simulation without spawning a player character',
        icon16: ICON_MAP.ribbon.simulationRunAction?.icon16 || '/studio-icons/ribbon_run_16.png',
        playMode: 'run',
      },
    ],
    actionParticleEffects: [
      'ParticleEmitter',
      'Fire',
      'Smoke',
      'Sparkles',
      'PointLight',
      'SpotLight',
      'SurfaceLight',
      'Beam',
      'Trail',
      'Explosion',
    ].map((cls) => ({
      name: `insert_${cls}`,
      label: cls,
      value: cls,
      tooltip: `Insert ${cls} into selected part or Workspace`,
      icon16: `/studio-icons/effects/${cls}.png`,
      insertClass: cls,
    })),
    createConstraintAction: [
      'WeldConstraint',
      'HingeConstraint',
      'BallSocketConstraint',
      'PrismaticConstraint',
      'CylindricalConstraint',
      'UniversalConstraint',
      'SpringConstraint',
      'RodConstraint',
      'RopeConstraint',
      'AlignPosition',
      'AlignOrientation',
      'LinearVelocity',
      'AngularVelocity',
      'VectorForce',
      'Torque',
      'LineForce',
      'PlaneConstraint',
      'RigidConstraint',
      'TorsionSpringConstraint',
      'Weld',
      'NoCollisionConstraint',
    ].map((cls) => ({
      name: `insert_${cls}`,
      label: cls,
      value: cls,
      tooltip: `Insert ${cls} into selected part`,
      icon16: `/studio-icons/constraints/${cls}.png`,
      insertClass: cls,
    })),
    toggleUIMenuAction: [
      { cls: 'ScreenGui', icon: '/studio-icons/ribbon_ui_16.png' },
      { cls: 'Frame', icon: '/studio-icons/ribbon_frame_16.png' },
      { cls: 'TextLabel', icon: '/studio-icons/ribbon_textlabel_16.png' },
      { cls: 'TextButton', icon: '/studio-icons/ribbon_textbutton_16.png' },
      { cls: 'ImageLabel', icon: '/studio-icons/ribbon_imagelabel_16.png' },
      { cls: 'ImageButton', icon: '/studio-icons/ribbon_imagebutton_16.png' },
      { cls: 'ScrollingFrame', icon: '/studio-icons/ribbon_scrollingframe_16.png' },
      { cls: 'UIListLayout', icon: '/studio-icons/ribbon_ui_16.png' },
      { cls: 'UICorner', icon: '/studio-icons/ribbon_ui_16.png' },
    ].map(({ cls, icon }) => ({
      name: `insert_${cls}`,
      label: cls,
      value: cls,
      tooltip: `Insert ${cls} into StarterGui or selected container`,
      icon16: icon,
      insertClass: cls,
    })),
    selectionRenderModeGroup: SELECTION_RENDER_MODES.map((m) => ({
      name: m.actionName,
      label: m.label,
      tooltip: m.tooltip,
      icon16: ICON_MAP.ribbon.selectionRenderModeGroup?.icon16 || '/studio-icons/ribbon_showboundingboxes_16.png',
      selectionStyle: m.id,
    })),
    serverMode: [
      {
        name: 'serverModeLocal',
        label: 'Local Server',
        tooltip: 'Enable Local Server mode for test runs',
        icon16: '/studio-icons/ribbon_server_16.png?v=5',
        serverModeValue: true,
      },
      {
        name: 'serverModeNone',
        label: 'No Server',
        tooltip: 'Run client-only test session without a separate local server',
        icon16: '/studio-icons/ribbon_server_16.png?v=5',
        serverModeValue: false,
      },
    ],
    playersMode: [0, 1, 2, 3, 4, 5, 6, 7, 8].map((count) => ({
      name: `playersMode_${count}`,
      label: `${count} ${count === 1 ? 'Player' : 'Players'}`,
      tooltip: `Set test player count to ${count}`,
      icon16: '/studio-icons/ribbon_player_16.png?v=5',
      playersCountValue: count,
    })),
    script: [
      { name: 'insert_Script', label: 'Script', value: 'Script', tooltip: 'Insert a server Script', icon16: '/studio-icons/ribbon_script_16.png', insertClass: 'Script' },
      { name: 'insert_LocalScript', label: 'LocalScript', value: 'LocalScript', tooltip: 'Insert a LocalScript', icon16: '/studio-icons/ribbon_localscript_16.png', insertClass: 'LocalScript' },
      { name: 'insert_ModuleScript', label: 'ModuleScript', value: 'ModuleScript', tooltip: 'Insert a ModuleScript', icon16: '/studio-icons/ribbon_modulescript_16.png', insertClass: 'ModuleScript' },
    ],
    color: [
      { name: 'color_red', label: 'Bright red', tooltip: 'Set part color to Bright red', icon16: '/studio-icons/ribbon_color_16.png', colorRgb: [196, 40, 28] },
      { name: 'color_orange', label: 'Bright orange', tooltip: 'Set part color to Bright orange', icon16: '/studio-icons/ribbon_color_16.png', colorRgb: [218, 133, 65] },
      { name: 'color_yellow', label: 'Bright yellow', tooltip: 'Set part color to Bright yellow', icon16: '/studio-icons/ribbon_color_16.png', colorRgb: [245, 205, 48] },
      { name: 'color_green', label: 'Bright green', tooltip: 'Set part color to Bright green', icon16: '/studio-icons/ribbon_color_16.png', colorRgb: [75, 151, 75] },
      { name: 'color_blue', label: 'Bright blue', tooltip: 'Set part color to Bright blue', icon16: '/studio-icons/ribbon_color_16.png', colorRgb: [13, 105, 172] },
      { name: 'color_white', label: 'White', tooltip: 'Set part color to White', icon16: '/studio-icons/ribbon_color_16.png', colorRgb: [242, 243, 243] },
      { name: 'color_grey', label: 'Medium stone grey', tooltip: 'Set part color to Medium stone grey', icon16: '/studio-icons/ribbon_color_16.png', colorRgb: [163, 162, 165] },
      { name: 'color_black', label: 'Really black', tooltip: 'Set part color to Really black', icon16: '/studio-icons/ribbon_color_16.png', colorRgb: [17, 17, 17] },
    ],
    anchor: [
      { name: 'anchor_on', label: 'Anchor', tooltip: 'Anchor selected parts', icon16: '/studio-icons/ribbon_anchor_16.png', anchorValue: true },
      { name: 'anchor_off', label: 'Unanchor', tooltip: 'Unanchor selected parts', icon16: '/studio-icons/ribbon_anchor_16.png', anchorValue: false },
    ],
    pivot: [
      { name: 'pivot_edit', label: 'Edit Pivot', tooltip: 'Toggle pivot editing mode', icon16: '/studio-icons/ribbon_editpivot_16.png', pivotAction: 'edit' },
      { name: 'pivot_reset', label: 'Reset Pivot', tooltip: 'Reset pivot offset to center', icon16: '/studio-icons/ribbon_resetpivot_16.png', pivotAction: 'reset' },
    ],
    attachment: [
      { name: 'insert_Attachment', label: 'Attachment', value: 'Attachment', tooltip: 'Insert an Attachment', icon16: '/studio-icons/constraints/WeldConstraint.png', insertClass: 'Attachment' },
      { name: 'insert_Bone', label: 'Bone', value: 'Bone', tooltip: 'Insert a Bone', icon16: '/studio-icons/constraints/WeldConstraint.png', insertClass: 'Bone' },
    ],
    weld: [
      { name: 'insert_WeldConstraint', label: 'WeldConstraint', value: 'WeldConstraint', tooltip: 'Insert a WeldConstraint', icon16: '/studio-icons/constraints/WeldConstraint.png', insertClass: 'WeldConstraint' },
      { name: 'insert_Weld', label: 'Weld', value: 'Weld', tooltip: 'Insert a Weld', icon16: '/studio-icons/constraints/Weld.png', insertClass: 'Weld' },
    ],
    uiFrame: [
      { name: 'insert_Frame', label: 'Frame', value: 'Frame', tooltip: 'Insert Frame', icon16: '/studio-icons/ribbon_frame_16.png', insertClass: 'Frame' },
      { name: 'insert_ScrollingFrame', label: 'ScrollingFrame', value: 'ScrollingFrame', tooltip: 'Insert ScrollingFrame', icon16: '/studio-icons/ribbon_scrollingframe_16.png', insertClass: 'ScrollingFrame' },
      { name: 'insert_CanvasGroup', label: 'CanvasGroup', value: 'CanvasGroup', tooltip: 'Insert CanvasGroup', icon16: '/studio-icons/ribbon_frame_16.png', insertClass: 'CanvasGroup' },
    ],
    uiLabel: [
      { name: 'insert_TextLabel', label: 'TextLabel', value: 'TextLabel', tooltip: 'Insert TextLabel', icon16: '/studio-icons/ribbon_textlabel_16.png', insertClass: 'TextLabel' },
      { name: 'insert_ImageLabel', label: 'ImageLabel', value: 'ImageLabel', tooltip: 'Insert ImageLabel', icon16: '/studio-icons/ribbon_imagelabel_16.png', insertClass: 'ImageLabel' },
      { name: 'insert_ViewportFrame', label: 'ViewportFrame', value: 'ViewportFrame', tooltip: 'Insert ViewportFrame', icon16: '/studio-icons/ribbon_frame_16.png', insertClass: 'ViewportFrame' },
    ],
    uiInput: [
      { name: 'insert_TextButton', label: 'TextButton', value: 'TextButton', tooltip: 'Insert TextButton', icon16: '/studio-icons/ribbon_textbutton_16.png', insertClass: 'TextButton' },
      { name: 'insert_ImageButton', label: 'ImageButton', value: 'ImageButton', tooltip: 'Insert ImageButton', icon16: '/studio-icons/ribbon_imagebutton_16.png', insertClass: 'ImageButton' },
      { name: 'insert_TextBox', label: 'TextBox', value: 'TextBox', tooltip: 'Insert TextBox', icon16: '/studio-icons/ribbon_textlabel_16.png', insertClass: 'TextBox' },
    ],
    uiAppearance: [
      { name: 'insert_UICorner', label: 'UICorner', value: 'UICorner', tooltip: 'Insert UICorner', icon16: '/studio-icons/ribbon_ui_16.png', insertClass: 'UICorner' },
      { name: 'insert_UIStroke', label: 'UIStroke', value: 'UIStroke', tooltip: 'Insert UIStroke', icon16: '/studio-icons/ribbon_ui_16.png', insertClass: 'UIStroke' },
      { name: 'insert_UIGradient', label: 'UIGradient', value: 'UIGradient', tooltip: 'Insert UIGradient', icon16: '/studio-icons/ribbon_ui_16.png', insertClass: 'UIGradient' },
      { name: 'insert_UIPadding', label: 'UIPadding', value: 'UIPadding', tooltip: 'Insert UIPadding', icon16: '/studio-icons/ribbon_ui_16.png', insertClass: 'UIPadding' },
    ],
    uiLayout: [
      { name: 'insert_UIListLayout', label: 'UIListLayout', value: 'UIListLayout', tooltip: 'Insert UIListLayout', icon16: '/studio-icons/ribbon_ui_16.png', insertClass: 'UIListLayout' },
      { name: 'insert_UIGridLayout', label: 'UIGridLayout', value: 'UIGridLayout', tooltip: 'Insert UIGridLayout', icon16: '/studio-icons/ribbon_ui_16.png', insertClass: 'UIGridLayout' },
      { name: 'insert_UIPageLayout', label: 'UIPageLayout', value: 'UIPageLayout', tooltip: 'Insert UIPageLayout', icon16: '/studio-icons/ribbon_ui_16.png', insertClass: 'UIPageLayout' },
      { name: 'insert_UITableLayout', label: 'UITableLayout', value: 'UITableLayout', tooltip: 'Insert UITableLayout', icon16: '/studio-icons/ribbon_ui_16.png', insertClass: 'UITableLayout' },
    ],
    uiConstraint: [
      { name: 'insert_UIAspectRatioConstraint', label: 'UIAspectRatioConstraint', value: 'UIAspectRatioConstraint', tooltip: 'Insert UIAspectRatioConstraint', icon16: '/studio-icons/ribbon_ui_16.png', insertClass: 'UIAspectRatioConstraint' },
      { name: 'insert_UISizeConstraint', label: 'UISizeConstraint', value: 'UISizeConstraint', tooltip: 'Insert UISizeConstraint', icon16: '/studio-icons/ribbon_ui_16.png', insertClass: 'UISizeConstraint' },
      { name: 'insert_UITextSizeConstraint', label: 'UITextSizeConstraint', value: 'UITextSizeConstraint', tooltip: 'Insert UITextSizeConstraint', icon16: '/studio-icons/ribbon_ui_16.png', insertClass: 'UITextSizeConstraint' },
      { name: 'insert_UIScale', label: 'UIScale', value: 'UIScale', tooltip: 'Insert UIScale', icon16: '/studio-icons/ribbon_ui_16.png', insertClass: 'UIScale' },
    ],
  };

  function resolveRibbonSplitMenuKey(id: string, action?: string): RibbonSplitMenuKey | null {
    if (id === 'lockAction' || action === 'lockAction') return 'lockToolAction';
    if (id === 'materialManagerAction' || action === 'material') return 'material';
    if (id === 'RobloxUIEditor' || action === 'RobloxUIEditor') return 'toggleUIMenuAction';
    if (id === 'ng-model-effect' || id === 'insertEffectAction' || action === 'insertEffectAction') return 'actionParticleEffects';
    if (id === 'insertScriptAction' || action === 'script') return 'script';
    if (id === 'actionColorSelector' || action === 'color') return 'color';
    if (id === 'anchorAction' || action === 'anchor') return 'anchor';
    if (id === 'editPivotAction' || action === 'pivot') return 'pivot';
    if (id === 'createAttachmentAction' || action === 'attachment') return 'attachment';
    if (id === 'createWeldAction' || action === 'weld') return 'weld';
    if (id === 'insertFrameAction' || action === 'uiFrame') return 'uiFrame';
    if (id === 'insertTextLabelAction' || action === 'uiLabel') return 'uiLabel';
    if (id === 'insertTextButtonAction' || action === 'uiInput') return 'uiInput';
    if (id === 'insertUiAppearanceAction' || action === 'uiAppearance') return 'uiAppearance';
    if (id === 'insertUiLayoutAction' || action === 'uiLayout') return 'uiLayout';
    if (id === 'insertUiConstraintAction' || action === 'uiConstraint') return 'uiConstraint';
    const keys: RibbonSplitMenuKey[] = [
      'placePartAction',
      'groupSelectionAction',
      'lockToolAction',
      'playGameActionGroup',
      'actionParticleEffects',
      'createConstraintAction',
      'toggleUIMenuAction',
      'selectionRenderModeGroup',
      'serverMode',
      'playersMode',
      'script',
      'color',
      'anchor',
      'pivot',
      'attachment',
      'weld',
      'uiFrame',
      'uiLabel',
      'uiInput',
      'uiAppearance',
      'uiLayout',
      'uiConstraint',
    ];
    for (const k of keys) {
      if (id === k || action === k) return k;
    }
    return null;
  }

  function findRibbonVerb(actionName: string, label: string): number | undefined {
    const groups = state?.ribbonGroups?.[state.activeTab] || [];
    for (const grp of groups) {
      for (const btn of grp.buttons || []) {
        if (btn.action === actionName || btn.id === actionName || btn.label === label) {
          return btn.verb;
        }
      }
    }
    return undefined;
  }

  function closeRibbonSplitMenu(): void {
    if (ribbonSplitMenuEl) {
      ribbonSplitMenuEl.remove();
      ribbonSplitMenuEl = null;
    }
    qabEl.querySelector('[data-qab="play-menu"]')?.setAttribute('aria-expanded', 'false');
    ribbonBody.querySelectorAll('[data-play-menu-toggle], [data-split-menu]').forEach((el) => {
      el.setAttribute('aria-expanded', 'false');
    });
  }

  function syncQabPlayButton(): void {
    const meta = playModeMeta(selectedPlayMode);
    const qabPlayBtn = qabEl.querySelector('[data-qab="play"]') as HTMLButtonElement | null;
    if (qabPlayBtn) {
      qabPlayBtn.title = meta.desc;
      qabPlayBtn.innerHTML = imgIcon(meta.icon16, 16);
    }
  }

  function launchPlayMode(
    mode: StudioPlayMode,
    opts?: { roomId?: string; teamTest?: boolean; owned?: boolean },
  ): void {
    selectedPlayMode = mode;
    closeRibbonSplitMenu();
    syncQabPlayButton();
    if (isSimulationRunning(state)) return;
    startPlayViewport(mode, opts);
    dispatchEvent(9, 24);
    if (state) renderRibbon(state);
  }

  async function startTeamTestSession(): Promise<void> {
    let pid = Number(activePlaceId) > 0 ? String(activePlaceId) : '1818';
    try {
      const placesResp = await fetch('/rcc/places', {
        credentials: 'include',
        headers: { Accept: 'application/json' },
      });
      if (placesResp.ok) {
        const pJson = (await placesResp.json().catch(() => null)) as unknown;
        const list = Array.isArray(pJson)
          ? pJson
          : pJson && typeof pJson === 'object' && Array.isArray((pJson as Record<string, unknown>).places)
            ? ((pJson as Record<string, unknown>).places as unknown[])
            : pJson && typeof pJson === 'object' && Array.isArray((pJson as Record<string, unknown>).data)
              ? ((pJson as Record<string, unknown>).data as unknown[])
              : [];
        const targetTitle = String(state?.placeTitle || '').trim().toLowerCase();
        const match =
          list.find((item) => {
            if (!item || typeof item !== 'object') return false;
            const o = item as Record<string, unknown>;
            return String(o.placeId || o.id || '') === pid;
          }) ||
          list.find((item) => {
            if (!item || typeof item !== 'object') return false;
            const o = item as Record<string, unknown>;
            return targetTitle && String(o.name || o.title || '').trim().toLowerCase() === targetTitle;
          }) ||
          list[0];
        if (match && typeof match === 'object') {
          const o = match as Record<string, unknown>;
          const resolved = String(o.placeId || o.id || '').trim();
          if (resolved && Number(resolved) > 0) pid = resolved;
        }
      }
    } catch {
      // keep activePlaceId fallback
    }

    let roomId = '';
    const rccPlace = await resolveRccPlaceName(state?.placeTitle || 'Baseplate');
    try {
      const roomResp = await fetch('/rcc/rooms', {
        method: 'POST',
        credentials: 'include',
        headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
        body: JSON.stringify({
          place: rccPlace,
          title: state?.placeTitle || rccPlace,
          placeId: Number(pid) || pid,
          isPrivate: false,
          maxPlayers: Math.max(testPlayersCount, 8),
        }),
      });
      if (roomResp.ok) {
        const rJson = (await roomResp.json().catch(() => null)) as Record<string, unknown> | null;
        roomId = String(rJson?.roomId || rJson?.id || '').trim();
      } else {
        logOutput(`Team Test: failed to create room (HTTP ${roomResp.status})`);
      }
    } catch (err) {
      logOutput(`Team Test: room creation error (${err instanceof Error ? err.message : String(err)})`);
    }

    if (roomId) {
      teamTestRoomId = roomId;
      const shareUrl = `${window.location.origin}/studio/play?roomId=${encodeURIComponent(roomId)}&placeId=${encodeURIComponent(pid)}`;
      try {
        window.history.replaceState(
          null,
          '',
          `/studio/play?roomId=${encodeURIComponent(roomId)}&placeId=${encodeURIComponent(pid)}`,
        );
      } catch {
        // ignore history restrictions
      }
      if (navigator.clipboard?.writeText) {
        void navigator.clipboard.writeText(shareUrl).catch(() => {});
      }
      logOutput(`Team Test room ready: ${shareUrl}`);
      dispatchEvent(9, 10);
      launchPlayMode('play', { roomId, teamTest: true, owned: true });
    } else {
      dispatchEvent(9, 10);
      launchPlayMode('play');
    }
  }

  function openRibbonSplitMenu(menuKey: RibbonSplitMenuKey, anchorEl: HTMLElement): void {
    const anchorKey = `${menuKey}:${anchorEl.dataset.qab || anchorEl.dataset.playMenuToggle || anchorEl.dataset.splitMenu || 'ribbon'}`;
    const wasOpen = Boolean(ribbonSplitMenuEl && ribbonSplitMenuEl.dataset.anchorId === anchorKey);
    closeSpectrumColorPicker();
    closeSysMenu();
    closeRibbonCtxMenu();
    closeRibbonSplitMenu();
    if (wasOpen) return;

    const r = anchorEl.getBoundingClientRect();
    const menu = document.createElement('div');
    menu.className = 'st-play-dropdown-menu';
    menu.setAttribute('role', 'menu');
    menu.dataset.anchorId = anchorKey;
    menu.dataset.menuKey = menuKey;
    menu.style.position = 'fixed';
    menu.style.left = `${Math.max(4, Math.min(window.innerWidth - 180, Math.round(r.left)))}px`;
    menu.style.top = `${Math.round(r.bottom + 2)}px`;
    menu.style.minWidth = '156px';
    menu.style.zIndex = '1200';
    menu.style.display = 'flex';
    menu.style.flexDirection = 'column';
    menu.style.gap = '1px';
    menu.style.maxHeight = '320px';
    menu.style.overflowY = 'auto';
    menu.addEventListener('contextmenu', (ev) => ev.preventDefault());

    if (menuKey === 'material') {
      const targetIds =
        selectedIds.size > 0
          ? Array.from(selectedIds).filter((id) => id >= 100)
          : state && state.selectedId >= 100
            ? [state.selectedId]
            : [];
      const curPart = targetIds.length > 0 ? (state?.parts || []).find((p) => p.id === targetIds[0]) : undefined;
      const curMat = curPart?.material || 'Plastic';
      for (const mat of STUDIO_MATERIALS) {
        const item = document.createElement('button');
        item.type = 'button';
        item.className = `st-play-dropdown-item${mat === curMat ? ' is-selected' : ''}`;
        item.setAttribute('role', 'menuitem');
        item.innerHTML = `<span class="st-play-dd-label">${escapeHtml(mat)}</span>`;
        item.addEventListener('click', (ev) => {
          ev.stopPropagation();
          closeRibbonSplitMenu();
          if (targetIds.length > 0) {
            dispatchEvent(18, targetIds[0], mat);
          }
          if (state) renderProperties(state, true);
        });
        menu.appendChild(item);
      }
      document.body.appendChild(menu);
      ribbonSplitMenuEl = menu;
      const mRect = menu.getBoundingClientRect();
      if (mRect.right > window.innerWidth - 12) {
        menu.style.left = `${Math.max(4, Math.round(window.innerWidth - mRect.width - 12))}px`;
      }
      if (mRect.bottom > window.innerHeight - 12) {
        menu.style.top = `${Math.max(4, Math.round(r.top - mRect.height - 2))}px`;
      }
      return;
    }

    const items = RIBBON_SPLIT_MENUS[menuKey];
    const anchorVerb = Number(anchorEl.dataset.splitVerb || 0);
    for (const def of items) {
      const isSelected = Boolean(
        (def.playMode && selectedPlayMode === def.playMode) ||
          (def.selectionStyle && selectionStyle === def.selectionStyle) ||
          (def.serverModeValue !== undefined && serverModeLocal === def.serverModeValue) ||
          (def.playersCountValue !== undefined && testPlayersCount === def.playersCountValue),
      );
      const item = document.createElement('button');
      item.type = 'button';
      item.className = `st-play-dropdown-item${isSelected ? ' is-selected' : ''}`;
      item.setAttribute('role', 'menuitem');
      item.dataset.splitItemAction = def.name;
      if (def.playMode) {
        item.dataset.playModeChoice = def.playMode;
        item.dataset.playAction = def.name;
      }
      item.title = def.tooltip;
      const itemIcon =
        def.insertClass &&
        menuKey !== 'placePartAction' &&
        menuKey !== 'groupSelectionAction' &&
        menuKey !== 'actionParticleEffects' &&
        menuKey !== 'createConstraintAction'
          ? classSpriteHtml(def.insertClass, '', 'st-exp-icon')
          : imgIcon(def.icon16, 16);
      item.innerHTML = `<span class="st-play-dd-icon">${itemIcon}</span><span class="st-play-dd-label">${escapeHtml(def.label)}</span>`;
      item.addEventListener('click', (ev) => {
        ev.stopPropagation();
        closeRibbonSplitMenu();
        if (def.playMode) {
          launchPlayMode(def.playMode);
          return;
        }
        if (def.serverModeValue !== undefined) {
          serverModeLocal = def.serverModeValue;
          if (state) renderRibbon(state);
          return;
        }
        if (def.playersCountValue !== undefined) {
          testPlayersCount = def.playersCountValue;
          if (state) renderRibbon(state);
          return;
        }
        if (def.selectionStyle) {
          selectionStyle = def.selectionStyle;
          applyViewportRenderOptions();
          if (state) renderRibbon(state);
          return;
        }
        if (def.colorRgb) {
          const [r, g, b] = def.colorRgb;
          const targetId = state?.selectedId || 0;
          if (playMode && selectedLivePartId !== null) {
            void updateLivePart(selectedLivePartId, { r, g, b });
          } else if (targetId >= 100) {
            dispatchEvent(19, targetId, `color=${r}, ${g}, ${b}`);
          }
          return;
        }
        if (def.anchorValue !== undefined) {
          const targetId = state?.selectedId || 0;
          if (playMode && selectedLivePartId !== null) {
            void updateLivePart(selectedLivePartId, { anchored: def.anchorValue });
          } else if (targetId >= 100) {
            dispatchEvent(19, targetId, `anchored=${def.anchorValue ? 'true' : 'false'}`);
          }
          if (state) renderRibbon(state);
          return;
        }
        if (def.pivotAction) {
          if (def.pivotAction === 'edit') {
            pivotEditActive = !pivotEditActive;
          } else {
            pivotEditActive = false;
            const targetIds = selectedIds.size > 0 ? [...selectedIds] : state?.selectedId ? [state.selectedId] : [];
            for (const pid of targetIds) {
              glViewport.setPartPivotOffset?.(pid, null);
              const rec = propOverlayStore.get(pid);
              if (rec && 'PivotOffset' in rec) {
                delete rec.PivotOffset;
                localPlaceDirty = true;
              }
            }
          }
          applyViewportRenderOptions();
          glViewport.markDirty();
          viewportDirty = true;
          if (state) {
            renderRibbon(state);
            renderProperties(state);
          }
          return;
        }
        if (def.name === 'groupSelectionAction') {
          if (!playMode) groupExplorerIds(getDraggableTargetIds(), 'Model');
          return;
        }
        if (def.name === 'groupSelectionFolderAction') {
          if (!playMode) groupExplorerIds(getDraggableTargetIds(), 'Folder');
          return;
        }
        if (def.name === 'ungroupSelectionAction') {
          if (!playMode) ungroupExplorerIds(getDraggableTargetIds());
          return;
        }
        if (def.name === 'lockToolAction') {
          lockModeActive = !lockModeActive;
          applyViewportRenderOptions();
          if (state) renderRibbon(state);
          return;
        }
        if (def.name === 'unlockAllAction') {
          lockedPartIds.clear();
          lockModeActive = false;
          if (!playMode) {
            dispatchEvent(9, 39);
            state = syncState() || state;
          }
          applyViewportRenderOptions();
          if (state) {
            renderProperties(state, true);
            renderRibbon(state);
          }
          setStatus('Unlocked all parts');
          return;
        }
        if (playMode && def.livePart) {
          void spawnLivePart({
            name: def.livePart.name,
            nearPlayer: true,
            shape: def.livePart.shape,
            sx: def.livePart.sx,
            sy: def.livePart.sy,
            sz: def.livePart.sz,
          });
          return;
        }
        const matchedVerb = findRibbonVerb(def.name, def.label);
        if (matchedVerb !== undefined && !def.insertClass) {
          dispatchEvent(9, matchedVerb);
          return;
        }
        if (def.insertClass) {
          if (
            menuKey === 'createConstraintAction' &&
            def.insertClass !== 'Attachment' &&
            Object.prototype.hasOwnProperty.call(CONSTRAINT_METADATA, def.insertClass)
          ) {
            constraintTool.begin(def.insertClass as ConstraintClassName);
            updateConstraintHintFn?.();
            logOutput(`${def.insertClass}: click first part surface to place Attachment0 (Esc to cancel).`);
            return;
          }
          const targetId =
            menuKey === 'actionParticleEffects' || menuKey === 'createConstraintAction'
              ? state && state.selectedId >= 100
                ? state.selectedId
                : 0
              : 0;
          dispatchEvent(24, targetId, def.insertClass);
          expandedNodes.add(1);
          if (targetId >= 100) expandedNodes.add(targetId);
          const nextState = syncState();
          if (nextState) {
            const newId = nextState.selectedId || targetId;
            if (newId >= 100) notifyExplorerInserted(newId);
            renderExplorer(nextState);
            renderProperties(nextState, true);
          }
          return;
        }
        if (anchorVerb > 0) {
          dispatchEvent(9, anchorVerb);
        }
      });
      menu.appendChild(item);
    }

    document.body.appendChild(menu);
    const mr = menu.getBoundingClientRect();
    const mw = mr.width || menu.offsetWidth || 168;
    const mh = mr.height || menu.offsetHeight || 160;
    const clampedLeft = Math.max(12, Math.min(Math.round(r.left), window.innerWidth - mw - 12));
    const clampedTop = Math.max(12, Math.min(Math.round(r.bottom + 2), window.innerHeight - mh - 12));
    menu.style.left = `${clampedLeft}px`;
    menu.style.top = `${clampedTop}px`;
    ribbonSplitMenuEl = menu;
    anchorEl.setAttribute('aria-expanded', 'true');
  }

  interface PrePlaySnapshot {
    localPlaceDirty: boolean;
    propOverlay: Map<number, Record<string, unknown>>;
    scriptSources: Map<number, string>;
    scriptSavedSources: Map<number, string>;
    activeDocTab: 'place' | number;
    terrainSnapshot?: ReturnType<StudioTerrainEngine['snapshot']>;
  }
  let prePlaySnapshot: PrePlaySnapshot | null = null;

  function updatePlayChrome(): void {
    const dirtyMark = state?.dirty ? ' *' : '';
    const baseTitle = `${currentPlaceBaseTitle(state)}${dirtyMark}`;
    if (!playMode || playState === 'stopped') {
      docTabTitle.textContent = baseTitle;
      viewportWrap.classList.remove('is-play-client', 'is-play-server');
      return;
    }
    docTabTitle.textContent = `${baseTitle} - ${playContextMode}`;
    viewportWrap.classList.toggle('is-play-client', playContextMode === 'Client');
    viewportWrap.classList.toggle('is-play-server', playContextMode === 'Server');
  }

  function togglePlayPause(): void {
    if (!playMode) return;
    playState = playState === 'paused' ? 'running' : 'paused';
    const paused = playState === 'paused';
    sendBridgeMessage('set_prop', { patch: { paused } });
    if (liveRoomId) {
      const action = paused ? 'pause' : 'resume';
      void fetch(`/rcc/rooms/${encodeURIComponent(liveRoomId)}/${action}`, {
        method: 'POST',
        credentials: 'same-origin',
      }).then((res) => {
        if (res.ok) logOutput(paused ? 'Server paused' : 'Server resumed');
      });
    }
    updatePlayChrome();
    if (state) renderRibbon(state);
  }

  function togglePlaySimContext(): void {
    playContextMode = playContextMode === 'Client' ? 'Server' : 'Client';
    if (activeExtraClientIdx !== null) {
      selectExtraTestClient(null);
    }
    if (playMode) {
      if (playIframe) {
        sendBridgeMessage('set_prop', { patch: { context: playContextMode } });
      }
      if (playContextMode === 'Server') {
        // Keep playIframe visible behind the Server canvas so Chromium does not throttle rAF/keepalives (Error 277).
        if (playIframe) {
          playIframe.style.visibility = 'visible';
          playIframe.style.opacity = '1';
          playIframe.style.pointerEvents = 'none';
          playIframe.style.zIndex = '0';
        }
        canvas.hidden = false;
        canvas.style.display = '';
        canvas.style.position = 'relative';
        canvas.style.zIndex = '2';
        if (livePlayers.length > 0) {
          const p0 = livePlayers[0];
          const cam = glViewport.getCameraState();
          const dist = Math.hypot(cam.x - p0.x, cam.y - p0.y, cam.z - p0.z);
          if (!serverCameraFramedForSession || dist > 30) {
            glViewport.focusPart({
              id: 0,
              name: p0.label || 'Player',
              className: 'Part',
              x: p0.x,
              y: p0.y,
              z: p0.z,
              sx: 4,
              sy: 5,
              sz: 4,
              r: 1,
              g: 1,
              b: 1,
            });
            serverCameraFramedForSession = true;
          }
        }
        viewportDirty = true;
        glViewport.markDirty();
        updatePlayChrome();
        if (state) {
          renderExplorer(state);
          renderRibbon(state);
          glViewport.render(buildRenderStateForViewport(state), selectedIds);
        }
        canvas.focus();
      } else {
        canvas.hidden = true;
        canvas.style.display = 'none';
        if (playIframe) {
          playIframe.style.visibility = 'visible';
          playIframe.style.opacity = '1';
          playIframe.style.zIndex = '5';
          playIframe.style.pointerEvents = toolboxDragBypassActive ? 'none' : '';
          playIframe.focus();
        }
        updatePlayChrome();
        if (state) {
          renderExplorer(state);
          renderRibbon(state);
        }
      }
      emitOutputDivider(playContextMode);
      return;
    }
    if (state) renderRibbon(state);
  }

  function getRibbonDispatchContext(): StudioRibbonDispatchContext {
    return {
      dispatchEvent,
      selectedId: state?.selectedId ?? 0,
      activeTab: state?.activeTab ?? 0,
      running: isSimulationRunning(state),
      openModal: (modalId: string) => {
        clearModalAnchor();
        dispatchEvent(14, 0, modalId);
      },
      toggleToolbox: () => toggleToolbox(),
      launchPlayMode: (mode: 'play' | 'playHere' | 'run') => launchPlayMode(mode),
      stopPlayViewport: () => stopPlayViewport(),
      logOutput,
      togglePlaySimContext,
      scriptGoToLine,
      scriptCommentSelection,
      scriptFormatDocument,
      downloadPlaceCopy,
    };
  }

  function startPlayViewport(
    mode: StudioPlayMode = selectedPlayMode,
    opts?: { roomId?: string; teamTest?: boolean; owned?: boolean },
  ): void {
    activePlayMode = mode;
    selectedPlayMode = mode;
    closeRibbonSplitMenu();
    syncQabPlayButton();
    if (playMode && playIframe) {
      playState = 'running';
      updatePlayChrome();
      sendInitModeEnvelope(mode);
      if (playContextMode === 'Client') {
        playIframe.focus();
      }
      return;
    }
    // Snapshot all unsaved local work before entering playtest so Stop never loses edits
    const clonedOverlay = new Map<number, Record<string, unknown>>();
    for (const [k, v] of propOverlayStore.entries()) {
      clonedOverlay.set(k, { ...v });
    }
    prePlaySnapshot = {
      localPlaceDirty,
      propOverlay: clonedOverlay,
      scriptSources: new Map(scriptSourceStore),
      scriptSavedSources: new Map(scriptSavedSourceStore),
      activeDocTab,
      terrainSnapshot: terrainEngine.snapshot(),
    };
    ensureLiveChannel();
    clearLiveRoomState();
    clearModalAnchor();
    if (outputClearOnPlay) {
      clearOutputEntries();
    }
    playMode = true;
    playState = 'running';
    playContextMode = mode === 'run' ? 'Server' : 'Client';
    (window as unknown as { __studioLuau?: { setPlayState?: (r: boolean, c?: boolean) => void } }).__studioLuau?.setPlayState?.(true, mode !== 'run');
    wmRef?.setLayoutMode?.(mode === 'run' ? 'pserv' : 'play');
    emitOutputDivider(playContextMode);
    activeDocTab = 'place';
    scriptEditorEl.hidden = true;
    viewportWrap.classList.toggle('is-playing', true);
    docStripEl.querySelector('[data-doctab="place"]')?.classList.add('is-playing');
    updatePlayChrome();
    liveTelemetryStage = 'booting';
    updateTelemetryPill();
    const pid = Number(activePlaceId) > 0 ? activePlaceId : '1818';
    const placeName = state?.placeTitle || 'Baseplate';
    const explicitRoomId = opts?.roomId && /^[0-9a-f]{16}$/i.test(opts.roomId.trim()) ? opts.roomId.trim() : '';
    const sessionRoomId = explicitRoomId || `studio-${pid}-${Date.now().toString(36)}`;
    if (explicitRoomId) {
      liveRoomId = explicitRoomId;
      liveRoomOwnedByMe = Boolean(opts?.owned);
      syncedRoomId = opts?.owned ? '' : explicitRoomId;
      if (opts?.teamTest) teamTestRoomId = explicitRoomId;
    }
    let src = `/play-frame?placeId=${encodeURIComponent(pid)}&placeName=${encodeURIComponent(placeName)}&roomId=${encodeURIComponent(sessionRoomId)}&embed=studio&studioMode=${encodeURIComponent(mode)}`;
    if (mode === 'playHere') {
      const cam = glViewport.getCameraState();
      src += `&spawnX=${encodeURIComponent(cam.x.toFixed(2))}&spawnY=${encodeURIComponent(cam.y.toFixed(2))}&spawnZ=${encodeURIComponent(cam.z.toFixed(2))}&spawnYaw=${encodeURIComponent(cam.yaw.toFixed(4))}`;
    }
    if (playIframe) {
      playIframe.remove();
      playIframe = null;
    }
    const iframe = document.createElement('iframe');
    iframe.id = 'st-play-iframe';
    iframe.className = 'st-play-iframe';
    iframe.src = src;
    iframe.tabIndex = 0;
    iframe.setAttribute(
      'allow',
      'fullscreen; gamepad; autoplay; microphone; screen-wake-lock; keyboard-lock; clipboard-read; clipboard-write',
    );
    iframe.allowFullscreen = true;
    iframe.addEventListener('load', () => {
      if (playMode && playIframe === iframe && playContextMode === 'Client') {
        iframe.focus();
      }
    });
    if (playContextMode === 'Server') {
      // Keep playIframe visible behind the Server canvas so Chromium does not throttle rAF/keepalives (Error 277).
      iframe.style.visibility = 'visible';
      iframe.style.opacity = '1';
      iframe.style.pointerEvents = 'none';
      iframe.style.zIndex = '0';
      canvas.hidden = false;
      canvas.style.display = '';
      canvas.style.position = 'relative';
      canvas.style.zIndex = '2';
      viewportDirty = true;
      glViewport.markDirty();
    } else {
      canvas.hidden = true;
      canvas.style.display = 'none';
    }
    if (toolboxDragBypassActive) {
      iframe.style.pointerEvents = 'none';
    }
    viewportWrap.appendChild(iframe);
    playIframe = iframe;
    serverCameraFramedForSession = false;
    lastBridgeSnapshotAt = 0;
    seedProvisionalPlayerIfEmpty();
    syncLivePlayerInterpTargets(livePlayers);
    if (livePollTimer !== null) {
      window.clearInterval(livePollTimer);
    }
    livePollTimer = window.setInterval(() => {
      if (playMode && liveRoomId) {
        void pollLiveRoom();
        void pollServerConsole();
      }
    }, 150);
    renderDocTabs();
    if (playContextMode === 'Client') {
      iframe.focus();
    } else {
      canvas.focus();
    }
  }

  async function cleanupServersAndPlayers(): Promise<void> {
    const rid = liveRoomId;
    if (rid) {
      try {
        await fetch(`/rcc/rooms/${encodeURIComponent(rid)}/cleanup`, {
          method: 'POST',
          credentials: 'same-origin',
          headers: { Accept: 'application/json' },
        });
      } catch {
        // ignore transient cleanup errors before stopping viewport
      } finally {
        if (liveRoomId === rid) {
          liveRoomId = '';
          lastServerConsoleSeq = 0;
          lastServerConsolePollAt = 0;
        }
      }
    }
    stopPlayViewport();
    dispatchEvent(9, 25);
  }

  function stopPlayViewport(opts?: { deleteRoom?: boolean }): void {
    const wasPlaying = playMode;
    const rid = liveRoomId || (opts?.deleteRoom ? teamTestRoomId : '');
    const shouldDeleteRoom = Boolean(
      rid && (opts?.deleteRoom === true || (liveRoomOwnedByMe && !teamTestRoomId)),
    );
    playMode = false;
    playState = 'stopped';
    playContextMode = 'Client';
    if (wasPlaying) wmRef?.setLayoutMode?.('edit');
    const luau = (window as unknown as { __studioLuau?: { reset?: () => void; setPlayState?: (r: boolean, c?: boolean) => void } }).__studioLuau;
    luau?.setPlayState?.(false);
    luau?.reset?.();
    setPlayIframeDragBypass(false);
    closeRibbonSplitMenu();
    clearModalAnchor();
    updatePlayChrome();
    viewportWrap.classList.toggle('is-playing', false);
    viewportWrap.classList.remove('is-play-client', 'is-play-server');
    docStripEl.querySelector('[data-doctab="place"]')?.classList.remove('is-playing');
    if (liveDragFlushTimer !== null) {
      window.clearTimeout(liveDragFlushTimer);
      liveDragFlushTimer = null;
    }
    pendingLiveDragPatches.clear();
    if (playIframe) {
      playIframe.remove();
      playIframe = null;
    }
    clearExtraTestClients();
    swordSwingStartMs.clear();
    lastBridgeSnapshotAt = 0;
    serverCameraFramedForSession = false;
    clearLiveRoomState();
    if (shouldDeleteRoom) {
      if (opts?.deleteRoom) teamTestRoomId = '';
      void fetch(`/rcc/rooms/${encodeURIComponent(rid)}?force=1`, {
        method: 'DELETE',
        credentials: 'include',
      }).catch(() => {});
    }
    resetTelemetryPill();
    canvas.hidden = false;
    canvas.style.display = '';
    viewportDirty = true;
    glViewport.markDirty();
    // Restore pre-play unsaved work snapshot so no edits are lost on stop
    if (prePlaySnapshot) {
      localPlaceDirty = localPlaceDirty || prePlaySnapshot.localPlaceDirty;
      for (const [k, v] of prePlaySnapshot.propOverlay.entries()) {
        if (!propOverlayStore.has(k)) propOverlayStore.set(k, v);
      }
      for (const [k, v] of prePlaySnapshot.scriptSources.entries()) {
        if (!scriptSourceStore.has(k)) scriptSourceStore.set(k, v);
      }
      for (const [k, v] of prePlaySnapshot.scriptSavedSources.entries()) {
        if (!scriptSavedSourceStore.has(k)) scriptSavedSourceStore.set(k, v);
      }
      activeDocTab = prePlaySnapshot.activeDocTab;
      if (prePlaySnapshot.terrainSnapshot !== undefined) {
        terrainEngine.restore(prePlaySnapshot.terrainSnapshot);
        glViewport.markDirty();
      }
      prePlaySnapshot = null;
    }
    renderDocTabs();
    if (wasPlaying) {
      emitOutputDivider('Edit');
    }
    if (state) {
      renderExplorer(state);
      renderProperties(state);
      renderRibbon(state);
    }
  }

  const STUDIO_VIEW_DOCK_IDS = new Set<UtilityDockKind>([
    'terrain_editor',
    'material_manager',
    'team_create',
    'video_recorder',
    'mesh_importer',
    'r15_migrator',
    'layered_clothing_editor',
    'animation_editor',
    'style_editor',
    'tag_editor',
    'avatar_setup',
    'script_recovery',
    'drafts',
    'team_chat',
    'internal_debugger',
    'player_emulator',
  ]);

  function toggleTerrainEditor(force?: boolean): void {
    const next = force !== undefined ? force : !terrainEditorOpen;
    if (next === terrainEditorOpen && (next ? !dockTerrain.hidden : dockTerrain.hidden)) {
      return;
    }
    terrainEditorOpen = next;
    if (activeUtilityDock === 'terrain_editor') {
      activeUtilityDock = null;
      dockUtility.hidden = true;
    }
    renderToolbox();
    if (terrainEditorOpen) {
      studioViewRegistryRef?.open('terrain_editor');
    } else {
      studioViewRegistryRef?.close('terrain_editor');
      resetTerrainBrushUiState();
      glViewport.setTerrainBrush(null);
    }
    if (state) renderRibbon(state);
  }

  function resetStudioLayout(): void {
    leftDockWidth = 308;
    rightDockWidth = 256;
    explorerPct = 50;
    leftCol.style.flexBasis = `${leftDockWidth}px`;
    leftCol.style.width = `${leftDockWidth}px`;
    rightCol.style.flexBasis = `${rightDockWidth}px`;
    rightCol.style.width = `${rightDockWidth}px`;
    dockExplorer.style.flex = `1 1 ${explorerPct}%`;
    dockProperties.style.flex = `1 1 ${100 - explorerPct}%`;
    toolboxOpen = true;
    if (terrainEditorOpen) {
      terrainEditorOpen = false;
      studioViewRegistryRef?.close('terrain_editor');
      resetTerrainBrushUiState();
      glViewport.setTerrainBrush(null);
    }
    if (activeUtilityDock) {
      toggleUtilityDock(null);
    } else {
      dockUtility.hidden = true;
    }
    if (debuggerOpen) {
      debuggerOpen = false;
      dockDebugger.hidden = true;
    }
    if (state) {
      if (!state.docks.explorer) dispatchEvent(9, 20);
      if (!state.docks.properties) dispatchEvent(9, 21);
    }
    wmRef?.resetLayout();
    renderToolbox();
    renderUi();
    viewportDirty = true;
    glViewport.markDirty();
    setStatus('Layout reset');
  }

  let inToggleUtilityDock = false;
  function toggleUtilityDock(kind: UtilityDockKind | null): void {
    if (kind === 'terrain_editor') {
      toggleTerrainEditor();
      return;
    }
    if (inToggleUtilityDock) return;
    inToggleUtilityDock = true;
    try {
      const prev = activeUtilityDock;
      activeUtilityDock = null;
      if (prev && STUDIO_VIEW_DOCK_IDS.has(prev)) {
        studioViewRegistryRef?.close(prev);
      }
      if (kind === null || prev === kind) {
        dockUtility.hidden = true;
      } else {
        activeUtilityDock = kind;
        dockUtility.hidden = false;
        renderUtilityDock();
      }
      wmRef?.sync();
      if (state) renderRibbon(state);
    } finally {
      inToggleUtilityDock = false;
    }
  }

  function renderUtilityDock(): void {
    if (!activeUtilityDock) {
      dockUtility.hidden = true;
      return;
    }
    dockUtility.hidden = false;
    const titles: Record<UtilityDockKind, string> = {
      asset_manager: 'Asset Manager',
      object_browser: 'Object Browser',
      script_analysis: 'Script Analysis',
      find_replace: 'Find All / Replace',
      diagnostics: 'Diagnostics',
      task_scheduler: 'Task Scheduler',
      script_performance: 'Script Performance',
      tag_editor: 'Tag Editor',
      code_snippets: 'Code Snippets',
      global_wind: 'Global Wind',
      terrain_editor: 'Terrain Editor',
      material_manager: 'Material Manager',
      team_create: 'Team Create',
      video_recorder: 'Video Recorder',
      mesh_importer: 'Import 3D',
      r15_migrator: 'R15 Migrator',
      layered_clothing_editor: 'Accessory Fitting Tool',
      animation_editor: 'Animation Editor',
      style_editor: 'Style Editor',
      avatar_setup: 'Avatar Settings',
      script_recovery: 'Script Recovery',
      drafts: 'Drafts',
      team_chat: 'Chat',
      internal_debugger: 'Internal Debugger',
      player_emulator: 'Player Emulator',
    };
    utilTitleEl.textContent = titles[activeUtilityDock];

    if (STUDIO_VIEW_DOCK_IDS.has(activeUtilityDock) && studioViewRegistryRef) {
      const desc = studioViewRegistryRef.get(activeUtilityDock);
      if (desc) {
        utilBodyEl.innerHTML = `<div id="${escapeHtml(desc.containerId)}" class="st-view-host"></div>`;
        studioViewRegistryRef.open(activeUtilityDock);
        return;
      }
    }

    if (activeUtilityDock === 'asset_manager') {
      renderAssetManagerView(utilBodyEl, {
        dispatchEvent,
        getState: () => state,
        openScriptTab,
        logOutput,
      });
      return;
    }

    if (activeUtilityDock === 'object_browser') {
      const classes = [
        { name: 'Part', members: 'Name, Color, BrickColor, Material, Transparency, Reflectance, CastShadow, Position, Size, Orientation, CFrame, Anchored, CanCollide, Shape, Face, Texture, UDIMTile' },
        { name: 'Model', members: 'Name, PrimaryPart, WorldPivot, Scale, LevelOfDetail, Archivable' },
        { name: 'Folder', members: 'Name, ClassName, Parent, Archivable' },
        { name: 'Script', members: 'Name, Source, Enabled, Disabled, RunContext, LinkedSource' },
        { name: 'LocalScript', members: 'Name, Source, Enabled, Disabled' },
        { name: 'ModuleScript', members: 'Name, Source, LinkedSource' },
        { name: 'ParticleEmitter', members: 'Color, Texture, Lifetime (NumberRange), Speed (NumberRange), Rate, Size, Enabled, LightEmission' },
        { name: 'Lighting', members: 'Ambient, OutdoorAmbient, Brightness, ClockTime, FogColor, FogStart, FogEnd, GlobalShadows, Technology' },
        { name: 'Camera', members: 'FieldOfView, CameraType, CFrame, ZoomDistance (NumberRange)' },
        { name: 'Sound', members: 'SoundId, Volume, PlaybackSpeed, Looped, Playing, RollOffMode' },
        { name: 'Decal', members: 'Face, Texture, UDIMTile, Color3, Transparency' },
        { name: 'Frame', members: 'BackgroundColor3, BackgroundTransparency, Position (Vector2), Size (Vector2), Visible, ZIndex' },
      ];
      utilBodyEl.innerHTML = classes
        .map((c) => `<div class="st-util-row"><strong>${escapeHtml(c.name)}</strong><span style="color:var(--st-muted);font-size:11px;text-align:right">${escapeHtml(c.members)}</span></div>`)
        .join('');
      return;
    }

    if (activeUtilityDock === 'script_analysis') {
      const issues: Array<{ id: number; name: string; line: number; col: number; start?: number; end?: number; msg: string; severity: 'err' | 'warn' | 'info' }> = [];
      const nodes = state?.explorer || [];
      const seenIds = new Set<number>();
      const sources: Array<[number, string]> = [];
      for (const tab of openScriptTabs) {
        seenIds.add(tab.id);
        sources.push([tab.id, tab.source]);
      }
      for (const [id, src] of scriptSourceStore.entries()) {
        if (!seenIds.has(id)) sources.push([id, src]);
      }
      for (const [id, src] of sources) {
        const node = nodes.find((n) => n.id === id);
        const name = node?.name || openScriptTabs.find((t) => t.id === id)?.name || `Script#${id}`;
        const diags = analyzeLuau(src);
        for (const d of diags) {
          issues.push({
            id,
            name,
            line: d.line,
            col: d.col,
            start: d.start,
            end: d.end,
            msg: d.message,
            severity: d.severity === 'error' ? 'err' : d.severity === 'warning' ? 'warn' : 'info',
          });
        }
      }
      if (issues.length === 0) {
        utilBodyEl.innerHTML = '<div style="color:var(--st-muted);padding:6px">No Luau analysis warnings or errors found across open scripts.</div>';
      } else {
        utilBodyEl.innerHTML = issues
          .slice(0, 120)
          .map(
            (it, idx) =>
              `<div class="st-util-row" style="display:flex;align-items:center;gap:8px"><span class="st-lsp-diag-sev is-${it.severity === 'err' ? 'error' : it.severity === 'warn' ? 'warning' : 'info'}">${it.severity === 'err' ? 'Error' : it.severity === 'warn' ? 'Warn' : 'Info'}</span><span style="flex:1 1 auto;min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap">${escapeHtml(it.name)}:${it.line}:${it.col}: ${escapeHtml(it.msg)}</span><button type="button" class="st-modal-btn" data-sa-idx="${idx}">Go</button></div>`,
          )
          .join('');
        utilBodyEl.querySelectorAll<HTMLButtonElement>('[data-sa-idx]').forEach((btn) => {
          btn.addEventListener('click', () => {
            const it = issues[Number(btn.dataset.saIdx || 0)];
            if (!it) return;
            const node = nodes.find((n) => n.id === it.id);
            const tab = openScriptTabs.find((t) => t.id === it.id);
            if (node) openScriptTab(node);
            else if (tab) openScriptTab({ id: tab.id, name: tab.name, className: tab.className });
            const res = computeGoToLineOffset(scriptTextareaEl.value, it.line);
            const start = Math.min(scriptTextareaEl.value.length, Math.max(0, it.start ?? res.startOffset));
            const end = Math.min(scriptTextareaEl.value.length, Math.max(start, it.end ?? start));
            scriptTextareaEl.focus();
            scriptTextareaEl.setSelectionRange(start, end);
            const cs = window.getComputedStyle(scriptTextareaEl);
            const lineH = Math.max(12, parseFloat(cs.lineHeight) || 20);
            scriptTextareaEl.scrollTop = Math.max(0, (it.line - 3) * lineH);
            scriptGutterEl.scrollTop = scriptTextareaEl.scrollTop;
            scriptHighlightEl.scrollTop = scriptTextareaEl.scrollTop;
            updateLspCursorInfo();
          });
        });
      }
      return;
    }

    if (activeUtilityDock === 'find_replace') {
      utilBodyEl.innerHTML = `
        <div style="display:flex;gap:4px;margin-bottom:6px">
          <input type="text" class="st-prop-input" id="st-fr-find" placeholder="Find in all scripts..." style="border:1px solid var(--st-input-border)" />
          <input type="text" class="st-prop-input" id="st-fr-rep" placeholder="Replace with..." style="border:1px solid var(--st-input-border)" />
          <button type="button" class="st-modal-btn" id="st-fr-run" style="white-space:nowrap;flex-shrink:0">Find</button>
          <button type="button" class="st-modal-btn" id="st-fr-repall" style="white-space:nowrap;flex-shrink:0">Replace All</button>
        </div>
        <div class="st-fr-flags">
          <label class="st-fr-flag"><input type="checkbox" id="st-fr-case" /> Match Case</label>
          <label class="st-fr-flag"><input type="checkbox" id="st-fr-word" /> Whole Word</label>
          <label class="st-fr-flag"><input type="checkbox" id="st-fr-regex" /> Regex</label>
        </div>
        <div id="st-fr-results" style="color:var(--st-muted)">Enter text and click Find.</div>
      `;
      const findInp = document.getElementById('st-fr-find') as HTMLInputElement | null;
      const repInp = document.getElementById('st-fr-rep') as HTMLInputElement | null;
      const caseChk = document.getElementById('st-fr-case') as HTMLInputElement | null;
      const wordChk = document.getElementById('st-fr-word') as HTMLInputElement | null;
      const regexChk = document.getElementById('st-fr-regex') as HTMLInputElement | null;
      const resEl = document.getElementById('st-fr-results');
      const runSearch = () => {
        const q = findInp?.value || '';
        if (!q || !resEl) return;
        const matchCase = Boolean(caseChk?.checked);
        const wholeWord = Boolean(wordChk?.checked);
        const useRegex = Boolean(regexChk?.checked);
        let matcher: RegExp;
        try {
          let pattern = useRegex ? q : q.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
          if (wholeWord) pattern = `\\b${pattern}\\b`;
          matcher = new RegExp(pattern, matchCase ? '' : 'i');
        } catch (err) {
          resEl.textContent = `Invalid regex: ${(err as Error).message}`;
          return;
        }
        const nodes = state?.explorer || [];
        const matches: string[] = [];
        for (const [id, src] of scriptSourceStore.entries()) {
          const name = nodes.find((n) => n.id === id)?.name || `Script#${id}`;
          src.split('\n').forEach((ln, idx) => {
            if (matcher.test(ln)) {
              matches.push(
                `<button type="button" class="st-util-row st-fr-row" data-fr-script-id="${id}" data-fr-line="${idx + 1}"><span>${escapeHtml(name)}:${idx + 1}</span><code>${escapeHtml(ln.trim().slice(0, 80))}</code></button>`,
              );
            }
          });
        }
        resEl.innerHTML = matches.length ? matches.join('') : 'No matches found.';
        resEl.querySelectorAll<HTMLButtonElement>('[data-fr-script-id]').forEach((btn) => {
          btn.addEventListener('click', () => {
            const sid = Number(btn.dataset.frScriptId || 0);
            const lineNum = Number(btn.dataset.frLine || 1);
            if (!sid) return;
            const node = (state?.explorer || []).find((n) => n.id === sid);
            openScriptTab(
              node
                ? { id: node.id, name: node.name, className: node.className || 'Script' }
                : { id: sid, name: `Script#${sid}`, className: 'Script' },
            );
            const res = computeGoToLineOffset(scriptTextareaEl.value, lineNum);
            scriptTextareaEl.focus();
            scriptTextareaEl.setSelectionRange(res.startOffset, res.endOffset);
            const cs = window.getComputedStyle(scriptTextareaEl);
            const lineH = Math.max(12, parseFloat(cs.lineHeight) || 20);
            scriptTextareaEl.scrollTop = Math.max(0, (lineNum - 3) * lineH);
            scriptGutterEl.scrollTop = scriptTextareaEl.scrollTop;
            scriptHighlightEl.scrollTop = scriptTextareaEl.scrollTop;
            updateLspCursorInfo();
          });
        });
      };
      document.getElementById('st-fr-run')?.addEventListener('click', runSearch);
      document.getElementById('st-fr-repall')?.addEventListener('click', () => {
        const q = findInp?.value || '';
        const r = repInp?.value || '';
        if (!q) return;
        const sourceMap: Record<string, string> = {};
        const keyToId = new Map<string, number>();
        for (const [id, src] of scriptSourceStore.entries()) {
          const k = String(id);
          sourceMap[k] = src;
          keyToId.set(k, id);
        }
        for (const tab of openScriptTabs) {
          const k = String(tab.id);
          if (!(k in sourceMap)) {
            sourceMap[k] = tab.source;
            keyToId.set(k, tab.id);
          }
        }
        const replaced = findAndReplaceAll(sourceMap, q, r, {
          caseSensitive: Boolean(caseChk?.checked),
          wholeWord: Boolean(wordChk?.checked),
          regex: Boolean(regexChk?.checked),
        });
        const activeScriptId = Number(scriptTextareaEl.dataset.scriptId || 0);
        for (const [k, nextSrc] of Object.entries(replaced.sources)) {
          const id = keyToId.get(k);
          if (id === undefined) continue;
          if (nextSrc !== sourceMap[k]) {
            scriptSourceStore.set(id, nextSrc);
            const tab = openScriptTabs.find((t) => t.id === id);
            if (tab) {
              tab.source = nextSrc;
              tab.dirty = tab.source !== tab.savedSource;
            }
            if (activeDocTab === id || activeScriptId === id) {
              scriptTextareaEl.value = nextSrc;
              syncScriptGutter();
              syncScriptSourceLengthProp(id, nextSrc);
              scheduleLspDiagnosticsFn?.(true);
            }
          }
        }
        renderDocTabs();
        if (resEl) {
          const matchWord = replaced.totalMatches === 1 ? 'match' : 'matches';
          const fileWord = replaced.filesChanged === 1 ? 'file' : 'files';
          resEl.textContent = `Replaced ${replaced.totalMatches} ${matchWord} across ${replaced.filesChanged} ${fileWord}.`;
        }
      });
      return;
    }

    if (activeUtilityDock === 'diagnostics') {
      const used = exp?.rbx_wasm_arena_used ? exp.rbx_wasm_arena_used() : 0;
      const cap = exp?.rbx_wasm_arena_cap ? exp.rbx_wasm_arena_cap() : 0;
      utilBodyEl.innerHTML = `
        <div class="st-util-row"><span>Frame Rate</span><strong>${smoothedFps.toFixed(1)} FPS (${lastFrameMs.toFixed(1)} ms)</strong></div>
        <div class="st-util-row"><span>WASM Arena</span><strong>${(used / 1024).toFixed(1)} KB / ${(cap / 1024).toFixed(1)} KB</strong></div>
        <div class="st-util-row"><span>Instances / Parts</span><strong>${state?.explorer?.length || 0} / ${state?.parts?.length || 0}</strong></div>
        <div class="st-util-row"><span>Document State</span><strong>${hasAnyDirtyDocument() ? 'Modified (Unsaved)' : 'Clean'}</strong></div>
        <div class="st-util-row"><span>Luau Highlighter</span><strong>${luauHighlightFound ? 'Active (studio-syntax-highlight.ts)' : 'Plain-text fallback'}</strong></div>
      `;
      return;
    }

    if (activeUtilityDock === 'task_scheduler') {
      const jobs = [
        { name: 'RenderJob', freq: '60 Hz', ms: (lastFrameMs * 0.45).toFixed(2) },
        { name: 'PhysicsStep', freq: '60 Hz', ms: (lastFrameMs * 0.2).toFixed(2) },
        { name: 'Heartbeat', freq: '60 Hz', ms: (lastFrameMs * 0.12).toFixed(2) },
        { name: 'LuauGC', freq: '10 Hz', ms: '0.18' },
        { name: 'DataModelSync', freq: '30 Hz', ms: '0.24' },
      ];
      utilBodyEl.innerHTML = jobs
        .map((j) => `<div class="st-util-row"><strong>${j.name}</strong><span>${j.freq}: ${j.ms} ms</span></div>`)
        .join('');
      return;
    }

    if (activeUtilityDock === 'script_performance') {
      const nodes = (state?.explorer || []).filter((n) => SCRIPT_CLASSES.has(n.className));
      utilBodyEl.innerHTML = nodes.length
        ? nodes
            .map((n) => {
              const src = scriptSourceStore.get(n.id) ?? defaultScriptSource(n.className);
              const lines = src.split('\n').length;
              return `<div class="st-util-row"><span>${escapeHtml(n.name)} (${escapeHtml(n.className)})</span><span>${lines} lines • ${playMode ? '0.2%' : '0.0%'}</span></div>`;
            })
            .join('')
        : '<div style="color:var(--st-muted);padding:6px">No scripts in current place.</div>';
      return;
    }

    if (activeUtilityDock === 'tag_editor') {
      const selId = state?.selectedId || 0;
      const tags = selId > 0 ? Array.from(instanceTagsMap.get(selId) || []) : [];
      utilBodyEl.innerHTML = `
        <div style="display:flex;gap:4px;margin-bottom:6px">
          <input type="text" class="st-prop-input" id="st-tag-input" placeholder="Add tag to instance #${selId}..." style="border:1px solid var(--st-input-border)" />
          <button type="button" class="st-modal-btn" id="st-tag-add">Add</button>
        </div>
        ${tags.length ? tags.map((t) => `<div class="st-util-row"><span>#${escapeHtml(t)}</span><button type="button" class="st-modal-btn" data-tag-del="${escapeHtml(t)}">Remove</button></div>`).join('') : '<div style="color:var(--st-muted)">No tags on selected instance.</div>'}
      `;
      document.getElementById('st-tag-add')?.addEventListener('click', () => {
        const inp = document.getElementById('st-tag-input') as HTMLInputElement | null;
        const tag = inp?.value.trim() || '';
        if (!tag || selId <= 0) return;
        let set = instanceTagsMap.get(selId);
        if (!set) {
          set = new Set<string>();
          instanceTagsMap.set(selId, set);
        }
        set.add(tag);
        localPlaceDirty = true;
        renderDocTabs();
        renderUtilityDock();
      });
      utilBodyEl.querySelectorAll<HTMLButtonElement>('[data-tag-del]').forEach((btn) => {
        btn.addEventListener('click', () => {
          const tag = btn.dataset.tagDel || '';
          instanceTagsMap.get(selId)?.delete(tag);
          localPlaceDirty = true;
          renderDocTabs();
          renderUtilityDock();
        });
      });
      return;
    }

    if (activeUtilityDock === 'code_snippets') {
      const snippets = [
        { name: 'Touched Event', code: 'script.Parent.Touched:Connect(function(hit)\n\tprint(hit.Name)\nend)\n' },
        { name: 'Heartbeat Loop', code: 'local RunService = game:GetService("RunService")\nRunService.Heartbeat:Connect(function(dt)\n\t-- per-frame logic\nend)\n' },
        { name: 'Tween Part', code: 'local TweenService = game:GetService("TweenService")\nlocal info = TweenInfo.new(1, Enum.EasingStyle.Quad)\n' },
      ];
      utilBodyEl.innerHTML = snippets
        .map((s, idx) => `<div class="st-util-row"><span>${escapeHtml(s.name)}</span><button type="button" class="st-modal-btn" data-snip-idx="${idx}">Insert</button></div>`)
        .join('');
      utilBodyEl.querySelectorAll<HTMLButtonElement>('[data-snip-idx]').forEach((btn) => {
        btn.addEventListener('click', () => {
          const snip = snippets[Number(btn.dataset.snipIdx || 0)];
          if (!snip) return;
          if (activeDocTab !== 'place') {
            scriptTextareaEl.value += '\n' + snip.code;
            scriptTextareaEl.dispatchEvent(new Event('input'));
          }
        });
      });
      return;
    }

    if (activeUtilityDock === 'global_wind') {
      utilBodyEl.innerHTML = `
        <div class="st-util-row">
          <span>GlobalWind (studs/s)</span>
          <input type="text" class="st-prop-input" id="st-wind-vec" value="${globalWindVec.map((n) => fmtNum(n)).join(', ')}" style="width:140px;border:1px solid var(--st-input-border)" />
        </div>
      `;
      document.getElementById('st-wind-vec')?.addEventListener('change', (ev) => {
        const inp = ev.target as HTMLInputElement;
        const v = parseVec3(inp.value);
        if (v) {
          globalWindVec = [
            Math.max(-500, Math.min(500, v[0])),
            Math.max(-500, Math.min(500, v[1])),
            Math.max(-500, Math.min(500, v[2])),
          ];
          localPlaceDirty = true;
          renderDocTabs();
        } else {
          inp.value = globalWindVec.map((n) => fmtNum(n)).join(', ');
        }
      });
    }
  }

  function getRibbonBtnCapability(b: StudioRibbonBtn): { available: boolean; reason?: string } {
    if (b.capabilityGated) {
      return {
        available: false,
        reason:
          b.gatedReason ||
          `${b.label || b.action || b.id} (${b.requiredCapability || 'backend'}) unavailable in this build`,
      };
    }
    const lbl = (b.label || '').trim().toLowerCase();
    const id = (b.id || '').trim().toLowerCase();
    const act = (b.action || '').trim().toLowerCase();
    if (
      lbl === 'collaborate' ||
      lbl === 'team create' ||
      id.includes('collaborate') ||
      act.includes('collaborate') ||
      id.includes('teamcreate') ||
      act.includes('teamcreate') ||
      lbl === 'terrain editor' ||
      id.includes('terraineditor') ||
      act.includes('terraineditor') ||
      act === 'toggleterraintoolsdockaction' ||
      act === 'toggleterraintoolsdockaliasaction' ||
      lbl === 'material generator' ||
      lbl === 'material manager' ||
      id.includes('materialgenerator') ||
      act.includes('materialgenerator') ||
      act === 'materialmanageraction' ||
      lbl === 'import 3d' ||
      id.includes('import3d') ||
      act.includes('import3d') ||
      act === 'meshimporteraction' ||
      act === 'togglevideorecordaction' ||
      act === 'r15migratoraction' ||
      act === 'layeredclothingeditoraction' ||
      lbl === 'team test' ||
      id === 'startteamtestaction' ||
      act === 'startteamtestaction' ||
      act === 'cleanupteamtestaction' ||
      id.includes('teamtest') ||
      act.includes('teamtest')
    ) {
      return { available: true };
    }
    if (
      act === 'servermode' ||
      act === 'playersmode' ||
      id === 'servermode' ||
      id === 'playersmode'
    ) {
      return { available: true };
    }
    if (
      act === 'toggledraftsdockaction' ||
      act === 'togglescriptrecoverydockaction' ||
      act === 'togglechatdockaction' ||
      act === 'togglestudiointernaldebuggerdockaction' ||
      act === 'animationeditoraction' ||
      act === 'robloxclassicaction'
    ) {
      return { available: true };
    }
    return { available: true };
  }

  function ribbonBtnRequiresSelection(b: StudioRibbonBtn): boolean {
    const act = (b.action || b.id || '').trim();
    const lbl = (b.label || '').trim().toLowerCase();
    const selActions = new Set([
      'copyAction',
      'cutAction',
      'duplicateSelectionAction',
      'deleteSelectedAction',
      'groupSelectionAction',
      'ungroupSelectionAction',
      'anchorAction',
      'unionSelectionAction',
      'intersectSelectionAction',
      'negateSelectionAction',
      'separateSelectionAction',
      'editPivotAction',
      'clearPivotAction',
    ]);
    if (selActions.has(act)) return true;
    return (
      lbl === 'copy' ||
      lbl === 'cut' ||
      lbl === 'duplicate' ||
      lbl === 'delete' ||
      lbl === 'group' ||
      lbl === 'ungroup' ||
      lbl === 'anchor' ||
      lbl === 'union' ||
      lbl === 'intersect' ||
      lbl === 'negate' ||
      lbl === 'separate' ||
      lbl === 'edit pivot' ||
      lbl === 'reset pivot'
    );
  }

  function renderRibbonBtn(b: StudioRibbonBtn, st: StudioUiState, small: boolean): string {
    const gizmoMap: Record<string, number> = {
      advArrowToolAction: 0,
      advTranslateAction: 1,
      resizeAction: 2,
      advRotateAction: 3,
      Transform: 4,
      Select: 0,
      Move: 1,
      Scale: 2,
      Rotate: 3,
    };
    const effectiveGizmoTool = transformGizmoActive ? 4 : st.gizmoTool;
    const gIdx = (b.action && gizmoMap[b.action]) ?? gizmoMap[b.label];
    const isGizmoActive = gIdx !== undefined && effectiveGizmoTool === gIdx;
    const isToolboxActive = (b.action === 'luaToolboxAction' || b.id === 'luaToolboxAction' || b.label === 'Toolbox') && toolboxOpen;
    const actKey = b.action || b.id || '';
    const selPartObj =
      playMode && selectedLivePartId !== null
        ? liveDynParts.find((p) => p.id === selectedLivePartId)
        : (st.parts || []).find((p) => p.id === st.selectedId);
    const isExtraActive =
      ((actKey === 'anchorAction' || b.label === 'Anchor') && Boolean(selPartObj?.anchored)) ||
      ((actKey === 'lockAction' || actKey === 'lockToolAction' || b.label === 'Lock') &&
        (lockModeActive || (st.selectedId >= 100 && lockedPartIds.has(st.selectedId)))) ||
      ((actKey === 'toggleCollisionCheckAction' || b.label === 'Collisions') && collisionsEnabled) ||
      (b.label === 'Call Stack' && debuggerOpen && debuggerTab === 'callstack') ||
      ((b.label === 'Watch' || actKey === 'watchDockWidgetActionV2') && debuggerOpen && debuggerTab === 'watch') ||
      (b.label === 'Breakpoints' && debuggerOpen && debuggerTab === 'breakpoints') ||
      ((b.label === 'Remote Debugger' || actKey === 'remoteDebugDockWidgetAction') &&
        debuggerOpen &&
        debuggerTab === 'remote') ||
      (actKey === 'editPivotAction' && pivotEditActive) ||
      (actKey === 'togglePivotSnapAction' && pivotSnapActive) ||
      (actKey === 'audioToggleAction' && audioMuted) ||
      ((actKey === 'toggle3DGridAction' || actKey === 'toggleShowGridAction') && showGridActive) ||
      (actKey === 'toggleGridMaterialAction' && gridMaterialActive) ||
      (actKey === 'gridSizeToTwoAction' && gridSizeStuds === 2) ||
      (actKey === 'gridSizeToFourAction' && gridSizeStuds === 4) ||
      (actKey === 'gridSizeToSixteenAction' && gridSizeStuds === 16) ||
      (actKey === 'toggleWireframeRenderingAction' && wireframeActive) ||
      (actKey === 'DEPRECATED_toggleBoundingBoxVisibilityAction' && boundingBoxesActive) ||
      (actKey === 'showWeldsAction' && showWeldsActive) ||
      (actKey === 'draggerMode' && draggerModePhysical) ||
      (actKey === 'showConstraintDetailsAction' && constraintDetailsActive) ||
      (actKey === 'constraintDrawOnTopAction' && constraintDrawOnTop) ||
      (actKey === 'constraintGizmoScaleAction' && constraintGizmoScale !== 1) ||
      (actKey === 'simulationToggleAccuratePlaySoloAction' && playMode && playContextMode === 'Server') ||
      (actKey === 'simulationPauseActionV2' && playState === 'paused') ||
      (actKey === 'deviceEmulatorToggleAction' && deviceEmulatorPreset !== 'off') ||
      (actKey === 'playerEmulatorToggleAction' && playerEmulatorActive) ||
      (actKey === 'viewSelectorAction' && viewSelectorActive) ||
      (actKey === 'toggleUIVisibilityAction' && uiVisibilityActive) ||
      (actKey === 'toggleAssetManagerDockAction' && activeUtilityDock === 'asset_manager') ||
      (actKey === 'objectBrowserAction' && activeUtilityDock === 'object_browser') ||
      (actKey === 'toggleScriptAnalysisDockAction' && activeUtilityDock === 'script_analysis') ||
      (actKey === 'toggleFindReplaceWidgetAction' && activeUtilityDock === 'find_replace') ||
      (actKey === 'toggleDiagnosticsDockAction' && activeUtilityDock === 'diagnostics') ||
      (actKey === 'toggleTaskSchedulerDockAction' && activeUtilityDock === 'task_scheduler') ||
      (actKey === 'toggleScriptPerformanceDockAction' && activeUtilityDock === 'script_performance') ||
      (actKey === 'toggleTagEditorDockAction' && activeUtilityDock === 'tag_editor') ||
      (actKey === 'toggleCodeSnippetsDockAction' && activeUtilityDock === 'code_snippets') ||
      (actKey === 'toggleGlobalWindControlDockAction' && activeUtilityDock === 'global_wind') ||
      ((actKey === 'toggleTerrainToolsDockAction' || actKey === 'toggleTerrainToolsDockAliasAction') && terrainEditorOpen) ||
      ((actKey === 'materialManagerAction' || actKey === 'materialGeneratorAction') && activeUtilityDock === 'material_manager') ||
      (actKey === 'toggleTeamCreateDockAction' && activeUtilityDock === 'team_create') ||
      (actKey === 'toggleVideoRecordAction' && activeUtilityDock === 'video_recorder') ||
      (actKey === 'meshImporterAction' && activeUtilityDock === 'mesh_importer') ||
      (actKey === 'r15migratorAction' && activeUtilityDock === 'r15_migrator') ||
      (actKey === 'layeredClothingEditorAction' && activeUtilityDock === 'layered_clothing_editor') ||
      (actKey === 'animationEditorAction' && activeUtilityDock === 'animation_editor') ||
      (actKey === 'styleEditorAction' && activeUtilityDock === 'style_editor') ||
      (actKey === 'robloxClassicAction' && activeUtilityDock === 'avatar_setup') ||
      (actKey === 'toggleScriptRecoveryDockAction' && activeUtilityDock === 'script_recovery') ||
      (actKey === 'toggleDraftsDockAction' && activeUtilityDock === 'drafts') ||
      (actKey === 'toggleChatDockAction' && activeUtilityDock === 'team_chat') ||
      (actKey === 'toggleStudioInternalDebuggerDockAction' && activeUtilityDock === 'internal_debugger');
    const running = isSimulationRunning(st);
    const isStart = isSimStartBtn(b.id, b.label);
    const isPause = isSimPauseBtn(b.id, b.label);
    const isResume = actKey === 'simulationResumeActionV2' || b.label === 'Resume';
    const isCurrentCtx = actKey === 'simulationToggleAccuratePlaySoloAction';
    const isStop = isSimStopBtn(b.id, b.label);
    const isTeamTest = actKey === 'startTeamTestAction' || b.label === 'Team Test';
    const isStartServer = actKey === 'startServerAndPlayersAction' || b.label === 'Start';
    const cap = getRibbonBtnCapability(b);
    const hasSelection =
      (playMode && selectedLivePartId !== null) ||
      st.selectedId >= 100 ||
      Array.from(selectedIds).some((id) => id >= 100);
    const needsSel = ribbonBtnRequiresSelection(b);
    const isDisabled =
      (running ? isStart || isTeamTest || isStartServer : isPause || isStop || isResume || isCurrentCtx) ||
      (running && isPause && playState === 'paused') ||
      (running && isResume && playState !== 'paused') ||
      (needsSel && !hasSelection);
    const displayLabel = isCurrentCtx
      ? `Current: ${playContextMode}`
      : actKey === 'serverMode'
        ? serverModeLocal
          ? 'Local Server'
          : 'No Server'
        : actKey === 'playersMode'
          ? `${testPlayersCount} ${testPlayersCount === 1 ? 'Player' : 'Players'}`
          : b.label;
    const capAttr = !cap.available
      ? ` data-capability="unavailable" data-capability-reason="${escapeHtml(cap.reason || 'Unavailable in this build')}"`
      : '';
    const titleAttr = !cap.available
      ? ` title="${escapeHtml(`${displayLabel || actKey} (${cap.reason || 'unavailable in this build'})`)}"`
      : needsSel && !hasSelection
        ? ' title="Select a part or instance first"'
        : ` title="${escapeHtml(displayLabel || actKey)}"`;
    const themeKey = st.theme === 'dark' ? 'dark' : 'light';
    const arrowImg = `<img class="st-split-caret-img" src="/studio-icons/dropdown_arrow_${themeKey}.png" width="8" height="8" alt="" draggable="false" />`;
    const sz = small ? 16 : 32;
    if (actKey === 'draggerMode' || b.id === 'draggerMode' || b.label === 'Dragger Mode') {
      return `<label class="st-dragger-mode-label" title="Dragger Mode"><span>Mode:</span><select class="st-dragger-select" data-dragger-select="1" data-rib-action="draggerMode" aria-label="Dragger Mode" title="Dragger Mode"><option value="geometric"${!draggerModePhysical ? ' selected' : ''}>Geometric</option><option value="physical"${draggerModePhysical ? ' selected' : ''}>Physical</option></select></label>`;
    }
    if (actKey === 'toggleCollisionCheckAction' || b.id === 'toggleCollisionCheckAction' || b.label === 'Collisions') {
      return `<label class="st-tool-check" title="Collisions"><input type="checkbox" data-tool-check="collisions" data-rib-action="toggleCollisionCheckAction" data-rib-verb="${b.verb}"${collisionsEnabled ? ' checked' : ''} /><span>Collisions</span></label>`;
    }
    if (actKey === 'toggleJointCreationAction' || b.id === 'toggleJointCreationAction' || b.label === 'Join Surfaces') {
      return `<label class="st-tool-check" title="Join Surfaces"><input type="checkbox" data-tool-check="joinSurfaces" data-rib-action="toggleJointCreationAction" data-rib-verb="${b.verb}"${joinSurfacesEnabled ? ' checked' : ''} /><span>Join Surfaces</span></label>`;
    }
    if (actKey === 'constraintGizmoScaleAction' || b.id === 'constraintGizmoScaleAction') {
      return `<label class="st-snap-row st-constraint-scale-wrap" title="Constraint Gizmo Scale (0.1x to 60x)"><span class="st-snap-label">Scale</span><input type="number" class="st-snap-num st-constraint-scale-num" id="constraintGizmoScaleAction" data-constraint-scale="1" min="0.1" max="60" step="0.1" value="${constraintGizmoScale}" aria-label="Constraint gizmo scale" /><span class="st-snap-unit">x</span></label>`;
    }
    const splitKey = resolveRibbonSplitMenuKey(b.id, b.action);
    if (splitKey === 'playGameActionGroup' && !small) {
      const meta = playModeMeta(selectedPlayMode);
      const disabledAttr = isDisabled ? ' disabled aria-disabled="true"' : '';
      return `<div class="st-rib-play-split" data-play-group="1">
        <button type="button" class="st-rib-btn st-rib-large-btn" data-rib-verb="${b.verb}" data-rib-label="${escapeHtml(meta.label)}" data-rib-action="${escapeHtml(meta.action)}" data-rib-id="playGameActionGroup"${disabledAttr} title="${escapeHtml(meta.desc)}">${imgIcon(meta.icon32, 32)}<span>${escapeHtml(meta.label)}</span></button>
        <button type="button" class="st-rib-play-caret" data-play-menu-toggle="ribbon" data-split-menu="playGameActionGroup" data-split-verb="${b.verb}" aria-haspopup="menu" aria-expanded="false" title="Choose Play / Play Here / Run"${disabledAttr}>${arrowImg}</button>
      </div>`;
    }
    const iconSrc = ribbonIconUrl(b, sz);
    const cls = small ? 'st-rib-btn-small' : 'st-rib-btn st-rib-large-btn';
    const btnHtml = `<button type="button" class="${cls}${b.active || isGizmoActive || isToolboxActive || isExtraActive ? ' is-active' : ''}" data-rib-verb="${b.verb}" data-rib-label="${escapeHtml(displayLabel)}" data-rib-action="${escapeHtml(b.action || '')}" data-rib-id="${escapeHtml(b.id)}"${capAttr}${isDisabled ? ' disabled aria-disabled="true"' : ''}${titleAttr}>${imgIcon(iconSrc, sz)}<span>${escapeHtml(displayLabel)}</span></button>`;
    if (splitKey) {
      const disabledAttr = isDisabled ? ' disabled aria-disabled="true"' : '';
      const splitCls = small ? 'st-rib-split is-small' : 'st-rib-split';
      return `<div class="${splitCls}" data-split-group="${splitKey}">${btnHtml}<button type="button" class="st-rib-play-caret" data-split-menu="${splitKey}" data-split-verb="${b.verb}" aria-haspopup="menu" aria-expanded="false" title="${escapeHtml(b.label)} options"${disabledAttr}>${arrowImg}</button></div>`;
    }
    return btnHtml;
  }

  function renderRibbon(st: StudioUiState): void {
    const activeCtxTabs = getContextualTabsForState(st);
    const activeCtxTab = activeContextualTabId
      ? activeCtxTabs.find((t) => t.id === activeContextualTabId)
      : undefined;
    if (activeContextualTabId && !activeCtxTab) {
      activeContextualTabId = null;
    }
    const selPartForKey = (st.parts || []).find((p) => p.id === st.selectedId);
    const ribbonKey = [
      st.activeTab,
      activeNextGenTab,
      ribbonDensity,
      ribbonShowLabels ? 1 : 0,
      activeContextualTabId || '',
      st.gizmoTool,
      transformGizmoActive ? 1 : 0,
      st.selectedId,
      selectedIds.size,
      isSimulationRunning(st) ? 1 : 0,
      playState,
      playContextMode,
      selectedPlayMode,
      toolboxOpen ? 1 : 0,
      terrainEditorOpen ? 1 : 0,
      st.theme,
      st.docks?.explorer ? 1 : 0,
      st.docks?.properties ? 1 : 0,
      st.docks?.output ? 1 : 0,
      st.docks?.commandBar ? 1 : 0,
      activeUtilityDock || '',
      viewSelectorActive ? 1 : 0,
      uiVisibilityActive ? 1 : 0,
      collisionsEnabled ? 1 : 0,
      joinSurfacesEnabled ? 1 : 0,
      draggerModePhysical ? 1 : 0,
      showGridActive ? 1 : 0,
      gridMaterialActive ? 1 : 0,
      gridSizeStuds,
      wireframeActive ? 1 : 0,
      boundingBoxesActive ? 1 : 0,
      showWeldsActive ? 1 : 0,
      audioMuted ? 1 : 0,
      pivotEditActive ? 1 : 0,
      pivotSnapActive ? 1 : 0,
      lockModeActive ? 1 : 0,
      constraintDetailsActive ? 1 : 0,
      constraintDrawOnTop ? 1 : 0,
      constraintGizmoScale,
      serverModeLocal ? 1 : 0,
      testPlayersCount,
      deviceEmulatorPreset,
      playerEmulatorActive ? 1 : 0,
      selPartForKey?.anchored ? 1 : 0,
      selPartForKey ? (lockedPartIds.has(selPartForKey.id) ? 1 : 0) : 0,
      snapRotateEnabled ? 1 : 0,
      snapMoveEnabled ? 1 : 0,
      snapRotateStep,
      snapMoveStep,
    ].join('|');
    if (ribbonKey === lastRibbonKey && ribbonBody.children.length > 0) return;
    lastRibbonKey = ribbonKey;

    const wasmGroups = st.ribbonGroups?.[st.activeTab] || [];
    const tabName = (st.tabs?.[st.activeTab] || PRIMARY_RIBBON_TABS[st.activeTab] || 'HOME').toUpperCase();
    ribbonBody.dataset.ribbonTab = activeCtxTab ? activeCtxTab.id : activeNextGenTab;
    ribbonBody.dataset.density = ribbonDensity;
    ribbonBody.dataset.showLabels = ribbonShowLabels ? '1' : '0';

    if (!activeCtxTab) {
      const controls: ReadonlyArray<NextGenRibbonControl> = NEXTGEN_RIBBON_TABS[activeNextGenTab] || NEXTGEN_RIBBON_TABS.Home;
      const theme = currentThemeKey();
      const iconSz = ribbonDensity === 'compact' ? 20 : 24;
      const arrowImg = `<img class="st-split-caret-img" src="/studio-icons/dropdown_arrow_${theme}.png" width="8" height="8" alt="" draggable="false" />`;
      const effectiveRibbonSelId =
        st.selectedId >= 100
          ? st.selectedId
          : Array.from(selectedIds).find((id) => id >= 100) || st.selectedId;
      const hasSel = (playMode && selectedLivePartId !== null) || effectiveRibbonSelId >= 100;
      const selPartNow = playMode && selectedLivePartId !== null
        ? liveDynParts.find((p) => p.id === selectedLivePartId)
        : (st.parts || []).find((p) => p.id === effectiveRibbonSelId);
      const isPartSel = Boolean(selPartNow);
      const gizmoToolMap: Record<string, number> = {
        advArrowToolAction: 0,
        advTranslateAction: 1,
        resizeAction: 2,
        advRotateAction: 3,
        Transform: 4,
      };
      const effGizmo = transformGizmoActive ? 4 : st.gizmoTool;

      const ngHtml = controls
        .map((c) => {
          if (c.kind === 'separator') {
            return `<div class="st-ng-sep" aria-hidden="true"></div>`;
          }
          if (c.kind === 'grid-controls') {
            return `<div class="st-ng-grid-controls">
              <label class="st-snap-row" title="Toggle move snap increment">
                <input type="checkbox" class="st-snap-cb" data-snap-toggle="move" data-rib-action="toggleDragGridAction" data-snap-verb="0"${snapMoveEnabled ? ' checked' : ''} />
                <span class="st-snap-label">Move</span>
                <input type="number" class="st-snap-num" id="setDragGridIncrementAction" data-snap-step="move" data-rib-action="setDragGridIncrementAction" data-snap-verb="0" min="0" max="1000" step="0.25" value="${snapMoveStep}" aria-label="Move snap studs" />
                <span class="st-snap-unit">Studs</span>
              </label>
              <label class="st-snap-row" title="Toggle rotate snap increment">
                <input type="checkbox" class="st-snap-cb" data-snap-toggle="rotate" data-rib-action="toggleRotateGridAction" data-snap-verb="0"${snapRotateEnabled ? ' checked' : ''} />
                <span class="st-snap-label">Rotate</span>
                <input type="number" class="st-snap-num" id="setRotateIncrementAction" data-snap-step="rotate" data-rib-action="setRotateIncrementAction" data-snap-verb="0" min="0" max="360" step="1" value="${snapRotateStep}" aria-label="Rotate snap degrees" />
                <span class="st-snap-unit">&deg;</span>
              </label>
            </div>`;
          }
          const act = c.action || c.id;
          if (act === 'draggerMode') {
            return `<div class="st-ng-dragger">
              <label class="st-dragger-mode-label" title="Dragger Mode"><span>Mode:</span><select class="st-dragger-select" data-dragger-select="1" data-rib-action="draggerMode" aria-label="Dragger Mode" title="Dragger Mode">
                <option value="geometric"${!draggerModePhysical ? ' selected' : ''}>Geometric</option>
                <option value="physical"${draggerModePhysical ? ' selected' : ''}>Physical</option>
              </select></label>
              <label class="st-tool-check" title="Collisions"><input type="checkbox" data-tool-check="collisions" data-rib-action="toggleCollisionCheckAction" data-rib-verb="7"${collisionsEnabled ? ' checked' : ''} /><span>Collisions</span></label>
              <label class="st-tool-check" title="Join Surfaces"><input type="checkbox" data-tool-check="joinSurfaces" data-rib-action="toggleJointCreationAction" data-rib-verb="8"${joinSurfacesEnabled ? ' checked' : ''} /><span>Join Surfaces</span></label>
            </div>`;
          }
          const iconSrc =
            getNextGenRibbonIcon(c.iconKey, theme, ribbonDensity === 'compact' ? 'standard' : 'medium') ||
            getNextGenRibbonIcon(act, theme, ribbonDensity === 'compact' ? 'standard' : 'medium') ||
            ribbonIconUrl({ id: c.id, action: act, label: c.label, verb: 0, active: false }, 32);
          const needsSel = c.enabledWhen === 'hasSelection' || c.enabledWhen === 'hasPartSelection' || c.enabledWhen === 'multiPartSelection';
          const disabled = needsSel && (c.enabledWhen === 'hasPartSelection' ? !isPartSel : !hasSel);
          const gIdx = gizmoToolMap[act];
          const isActive =
            (gIdx !== undefined && effGizmo === gIdx) ||
            (act === 'luaToolboxAction' && toolboxOpen) ||
            (act === 'toggleExplorerAction' && Boolean(st.docks?.explorer)) ||
            (act === 'togglePropertiesAction' && Boolean(st.docks?.properties)) ||
            (act === 'toggleOutputAction' && Boolean(st.docks?.output)) ||
            (act === 'toggleTerrainToolsDockAction' && terrainEditorOpen) ||
            (act === 'anchorAction' && Boolean(selPartNow?.anchored)) ||
            (act === 'lockAction' && (lockModeActive || (st.selectedId >= 100 && lockedPartIds.has(st.selectedId)))) ||
            (act === 'editPivotAction' && pivotEditActive) ||
            (act === 'toggleAssetManagerAction' && activeUtilityDock === 'asset_manager');
          const disAttr = disabled ? ' disabled aria-disabled="true"' : '';
          const lblHtml = ribbonShowLabels ? `<span class="st-ng-btn-lbl">${escapeHtml(c.label)}</span>` : '';
          const splitKey = resolveRibbonSplitMenuKey(act, c.menuKey || act);
          const btnHtml = `<button type="button" class="st-ng-btn st-rib-btn${isActive ? ' is-active' : ''}" data-rib-verb="0" data-rib-label="${escapeHtml(c.label)}" data-rib-action="${escapeHtml(act)}" data-rib-id="${escapeHtml(c.id)}"${disAttr} title="${escapeHtml(c.label)}">${imgIcon(iconSrc, iconSz)}${lblHtml}</button>`;
          if (c.kind === 'split' && splitKey && (splitKey === 'material' || RIBBON_SPLIT_MENUS[splitKey])) {
            return `<div class="st-ng-split" data-split-group="${splitKey}">${btnHtml}<button type="button" class="st-rib-play-caret st-ng-split-caret" data-split-menu="${splitKey}" data-split-verb="0" aria-haspopup="menu" aria-expanded="false" title="${escapeHtml(c.label)} options"${disAttr}>${arrowImg}</button></div>`;
          }
          return btnHtml;
        })
        .join('');

      ribbonBody.innerHTML = `<div class="st-ng-ribbon-row">${ngHtml}</div>`;
    } else {
    const regGroups = RIBBON_REGISTRY_BY_TAB[tabName];
    const wasmBtnByKey = new Map<string, StudioRibbonBtn>();
    for (const wg of wasmGroups) {
      for (const wb of wg.buttons || []) {
        if (wb.id) wasmBtnByKey.set(wb.id, wb);
        if (wb.action) wasmBtnByKey.set(wb.action, wb);
      }
    }
    const groups: StudioRibbonGroup[] = activeCtxTab
      ? activeCtxTab.groups.map((cg) => ({
          name: cg.label,
          buttons: cg.actions.map((act) => ({
            id: act.id,
            action: act.uiActionId || act.id,
            label: act.label,
            size: 'small',
            verb: 0,
            active: false,
            capabilityGated: act.status === 'CAPABILITY-GATED',
            requiredCapability: act.requiredCapability,
            gatedReason: act.gatedReason,
          })),
        }))
      : regGroups && regGroups.length > 0
        ? regGroups.map((rg) => ({
            name: rg.name,
            buttons: rg.buttons.map((rb) => {
              const wb = wasmBtnByKey.get(rb.id) || wasmBtnByKey.get(rb.action);
              return {
                id: rb.id,
                action: rb.action,
                label: rb.label,
                size: rb.size || wb?.size || (rb.icon ? 'large' : 'small'),
                verb: rb.verb || wb?.verb || 0,
                active: wb?.active ?? rb.active ?? false,
                capabilityGated: rb.capabilityGated,
                requiredCapability: rb.requiredCapability,
                gatedReason: rb.gatedReason,
              };
            }),
          }))
        : wasmGroups;
    ribbonBody.innerHTML = groups
      .map((grp) => {
        if (grp.name === 'Snap to Grid') {
          const btns = grp.buttons || [];
          const rotToggleVerb = btns.find((b) => b.action === 'toggleRotateGridAction' || b.id === 'toggleRotateGridAction')?.verb ?? 0;
          const moveToggleVerb = btns.find((b) => b.action === 'toggleDragGridAction' || b.id === 'toggleDragGridAction')?.verb ?? 0;
          const rotStepVerb = btns.find((b) => b.action === 'setRotateIncrementAction' || b.id === 'setRotateIncrementAction')?.verb ?? 0;
          const moveStepVerb = btns.find((b) => b.action === 'setDragGridIncrementAction' || b.id === 'setDragGridIncrementAction')?.verb ?? 0;
          return `<div class="st-ribbon-group">
            <div class="st-ribbon-group-btns">
              <div class="st-snap-grid-rows">
                <label class="st-snap-row" title="Toggle move snap increment">
                  <input type="checkbox" class="st-snap-cb" data-snap-toggle="move" data-rib-action="toggleDragGridAction" data-snap-verb="${moveToggleVerb}"${snapMoveEnabled ? ' checked' : ''} />
                  <span class="st-snap-label">Move</span>
                  <input type="number" class="st-snap-num" id="setDragGridIncrementAction" data-snap-step="move" data-rib-action="setDragGridIncrementAction" data-snap-verb="${moveStepVerb}" min="0" max="1000" step="0.25" value="${snapMoveStep}" aria-label="Move snap studs" />
                  <span class="st-snap-unit">Studs</span>
                </label>
                <label class="st-snap-row" title="Toggle rotate snap increment">
                  <input type="checkbox" class="st-snap-cb" data-snap-toggle="rotate" data-rib-action="toggleRotateGridAction" data-snap-verb="${rotToggleVerb}"${snapRotateEnabled ? ' checked' : ''} />
                  <span class="st-snap-label">Rotate</span>
                  <input type="number" class="st-snap-num" id="setRotateIncrementAction" data-snap-step="rotate" data-rib-action="setRotateIncrementAction" data-snap-verb="${rotStepVerb}" min="0" max="360" step="1" value="${snapRotateStep}" aria-label="Rotate snap degrees" />
                  <span class="st-snap-unit">&deg;</span>
                </label>
              </div>
            </div>
            <div class="st-ribbon-group-label">${escapeHtml(grp.name)}</div>
          </div>`;
        }
        const itemsHtml: string[] = [];
        const btns = grp.buttons || [];
        let i = 0;
        while (i < btns.length) {
          const b = btns[i];
          if (b.size === 'small') {
            const col: string[] = [];
            while (i < btns.length && btns[i].size === 'small' && col.length < 3) {
              col.push(renderRibbonBtn(btns[i], st, true));
              i++;
            }
            itemsHtml.push(`<div class="st-rib-small-col">${col.join('')}</div>`);
          } else {
            itemsHtml.push(renderRibbonBtn(b, st, false));
            i++;
          }
        }
        return `<div class="st-ribbon-group">
            <div class="st-ribbon-group-btns">${itemsHtml.join('')}</div>
            <div class="st-ribbon-group-label">${escapeHtml(grp.name)}</div>
          </div>`;
      })
      .join('');
    }

    ribbonBody.querySelectorAll<HTMLInputElement>('.st-snap-cb').forEach((cb) => {
      cb.addEventListener('change', () => {
        const kind = cb.dataset.snapToggle;
        if (kind === 'rotate') {
          snapRotateEnabled = cb.checked;
          applyViewportRenderOptions();
          dispatchEvent(22, 0, `snapRotate=${cb.checked ? 'true' : 'false'}`);
        } else if (kind === 'move') {
          snapMoveEnabled = cb.checked;
          applyViewportRenderOptions();
          dispatchEvent(22, 0, `snapToGrid=${cb.checked ? 'true' : 'false'}`);
        } else {
          const verb = Number(cb.dataset.snapVerb || 0);
          applyViewportRenderOptions();
          if (verb > 0) dispatchEvent(9, verb, cb.checked ? '1' : '0');
        }
      });
    });

    ribbonBody.querySelectorAll<HTMLInputElement>('.st-snap-num').forEach((inp) => {
      const applySnapStep = (commit: boolean) => {
        const kind = inp.dataset.snapStep;
        const parsed = Number(inp.value);
        if (!Number.isFinite(parsed) || parsed < 0) return;
        const clamped = kind === 'rotate' ? Math.min(360, parsed) : Math.min(1000, parsed);
        if (kind === 'rotate') snapRotateStep = clamped;
        else if (kind === 'move') snapMoveStep = clamped;
        if (commit) inp.value = String(clamped);
        applyViewportRenderOptions();
        if (commit) {
          if (kind === 'rotate') dispatchEvent(22, 0, `rotateIncrement=${clamped}`);
          else if (kind === 'move') dispatchEvent(22, 0, `moveIncrement=${clamped}`);
        }
      };
      inp.addEventListener('input', () => applySnapStep(false));
      inp.addEventListener('change', () => applySnapStep(true));
    });

    ribbonBody.querySelectorAll<HTMLInputElement>('[data-constraint-scale]').forEach((inp) => {
      const applyScale = (commit: boolean) => {
        const parsed = Number(inp.value);
        if (!Number.isFinite(parsed)) return;
        const clamped = Math.min(60, Math.max(0.1, parsed));
        constraintGizmoScale = clamped;
        if (commit) inp.value = String(clamped);
        applyViewportRenderOptions();
        viewportDirty = true;
        glViewport.markDirty();
      };
      inp.addEventListener('input', () => applyScale(false));
      inp.addEventListener('change', () => applyScale(true));
    });

    ribbonBody.querySelectorAll<HTMLSelectElement>('.st-dragger-select').forEach((sel) => {
      sel.addEventListener('change', (ev) => {
        ev.stopPropagation();
        const nextPhysical = sel.value === 'physical';
        if (nextPhysical !== draggerModePhysical) {
          draggerModePhysical = nextPhysical;
          dispatchEvent(9, 9);
        }
        if (state) renderRibbon(state);
      });
    });

    ribbonBody.querySelectorAll<HTMLInputElement>('[data-tool-check]').forEach((cb) => {
      cb.addEventListener('change', (ev) => {
        ev.stopPropagation();
        const kind = cb.dataset.toolCheck;
        if (kind === 'collisions') {
          collisionsEnabled = cb.checked;
          dispatchEvent(9, 7);
          dispatchEvent(22, 0, `collisionCheck=${collisionsEnabled ? 'true' : 'false'}`);
          applyViewportRenderOptions();
        } else if (kind === 'joinSurfaces') {
          joinSurfacesEnabled = cb.checked;
          dispatchEvent(9, 8);
          dispatchEvent(22, 0, `joinSurfaces=${joinSurfacesEnabled ? 'true' : 'false'}`);
          applyViewportRenderOptions();
        }
        if (state) renderRibbon(state);
      });
    });

    ribbonBody.querySelectorAll<HTMLButtonElement>('[data-split-menu]').forEach((caret) => {
      caret.addEventListener('click', (ev) => {
        ev.stopPropagation();
        if (caret.disabled || caret.hasAttribute('disabled')) return;
        const menuKey = caret.dataset.splitMenu as RibbonSplitMenuKey | undefined;
        if (menuKey && (menuKey === 'material' || RIBBON_SPLIT_MENUS[menuKey])) {
          openRibbonSplitMenu(menuKey, caret);
        }
      });
    });

    ribbonBody.querySelectorAll('.st-rib-btn, .st-rib-btn-small').forEach((el) => {
      el.addEventListener('click', (ev) => {
        ev.stopPropagation();
        const htmlEl = el as HTMLButtonElement;
        if (htmlEl.disabled || htmlEl.hasAttribute('disabled')) return;
        const lbl = htmlEl.dataset.ribLabel || '';
        const action = htmlEl.dataset.ribAction || htmlEl.dataset.ribId || '';
        const id = htmlEl.dataset.ribId || '';
        const verb = Number(htmlEl.dataset.ribVerb || 0);
        const running = isSimulationRunning(state);
        if (action === 'luaToolboxAction' || id === 'luaToolboxAction' || lbl === 'Toolbox') {
          toggleToolbox();
        } else if (action === 'simulationPlayFromCameraAction' || lbl === 'Play Here') {
          launchPlayMode('playHere');
        } else if (action === 'simulationRunAction' || lbl === 'Run') {
          launchPlayMode('run');
        } else if (isSimStartBtn(id, lbl)) {
          launchPlayMode(id === 'playGameActionGroup' ? selectedPlayMode : 'play');
        } else if (isSimPauseBtn(id, lbl)) {
          if (!running) return;
          togglePlayPause();
        } else if (action === 'simulationResumeActionV2' || lbl === 'Resume') {
          if (!running) return;
          if (playState === 'paused') togglePlayPause();
        } else if (action === 'simulationToggleAccuratePlaySoloAction' || id === 'simulationToggleAccuratePlaySoloAction' || lbl.startsWith('Current')) {
          getRibbonDispatchContext().togglePlaySimContext?.();
        } else if (action === 'packageManagerAction' || id === 'packageManagerAction') {
          toggleUtilityDock('asset_manager');
        } else if (
          action === 'gameSecuritySettingsAction' ||
          id === 'gameSecuritySettingsAction' ||
          action === 'SettingsOpenSecurity' ||
          lbl === 'Security'
        ) {
          openGameSettingsTab('security');
        } else if (action === 'scriptMenuFindAction' || id === 'scriptMenuFindAction') {
          toggleUtilityDock('find_replace');
        } else if (action === 'scriptMenuGoToLineAction' || id === 'scriptMenuGoToLineAction') {
          getRibbonDispatchContext().scriptGoToLine?.();
        } else if (action === 'scriptMenuCommentSelectionAction' || id === 'scriptMenuCommentSelectionAction') {
          getRibbonDispatchContext().scriptCommentSelection?.();
        } else if (action === 'scriptMenuFormatDocumentAction' || id === 'scriptMenuFormatDocumentAction') {
          getRibbonDispatchContext().scriptFormatDocument?.();
        } else if (action === 'fileSaveToRobloxAction' || id === 'fileSaveToRobloxAction') {
          clearModalAnchor();
          dispatchEvent(14, 0, 'publish_to_roblox');
        } else if (action === 'filePublishToRobloxAsAction' || id === 'filePublishToRobloxAsAction') {
          clearModalAnchor();
          dispatchEvent(14, 0, 'publish_to_roblox');
        } else if (action === 'fileDownloadCopyAction' || id === 'fileDownloadCopyAction') {
          getRibbonDispatchContext().downloadPlaceCopy?.();
        } else if (action === 'fileClosePlaceAction' || id === 'fileClosePlaceAction') {
          requestClosePlaceTab();
        } else if (isSimStopBtn(id, lbl)) {
          if (!running) return;
          stopPlayViewport();
          dispatchEvent(9, 25);
        } else if (action === 'draggerMode' || lbl === 'Dragger Mode') {
          draggerModePhysical = !draggerModePhysical;
          dispatchEvent(9, 9);
          if (state) renderRibbon(state);
        } else if (action === 'Transform' || lbl === 'Transform') {
          transformGizmoActive = true;
          dispatchEvent(25, 4);
          viewportDirty = true;
          glViewport.markDirty();
          if (state) renderRibbon(state);
        } else if (action === 'showConstraintDetailsAction' || lbl === 'Details') {
          constraintDetailsActive = !constraintDetailsActive;
          dispatchEvent(22, 0, `showConstraintDetails=${constraintDetailsActive ? 'true' : 'false'}`);
          vizModes.setModeEnabled('ContactPoints', constraintDetailsActive);
          if (state) renderRibbon(state);
        } else if (action === 'constraintDrawOnTopAction' || lbl === 'Draw On Top') {
          constraintDrawOnTop = !constraintDrawOnTop;
          glViewport.setRenderOptions?.({ showWelds: showWeldsActive || constraintDrawOnTop });
          viewportDirty = true;
          glViewport.markDirty();
          if (state) renderRibbon(state);
        } else if (action === 'constraintGizmoScaleAction' && lbl === 'Scale') {
          if (state) renderRibbon(state);
        } else if (action === 'serverMode' || id === 'serverMode' || lbl === 'Server') {
          openRibbonSplitMenu('serverMode', htmlEl);
        } else if (action === 'playersMode' || id === 'playersMode' || lbl === 'Players') {
          openRibbonSplitMenu('playersMode', htmlEl);
        } else if (action === 'startServerAndPlayersAction' || lbl === 'Start') {
          void startLocalServerAndPlayers();
        } else if (action === 'deviceEmulatorToggleAction' || action === 'uiDeviceEmulatorAction' || lbl === 'Device' || lbl === 'Device Emulator') {
          const order: Array<'off' | 'iphone14' | 'ipad' | 'hd1080'> = ['off', 'iphone14', 'ipad', 'hd1080'];
          deviceEmulatorPreset = order[(order.indexOf(deviceEmulatorPreset) + 1) % order.length];
          const sizes: Record<string, string> = {
            off: '100%',
            iphone14: '390px',
            ipad: '768px',
            hd1080: '100%',
          };
          viewportWrap.style.maxWidth = sizes[deviceEmulatorPreset];
          viewportWrap.style.margin = deviceEmulatorPreset === 'off' ? '' : '0 auto';
          viewportWrap.dataset.deviceEmulator = deviceEmulatorPreset;
          viewportDirty = true;
          glViewport.markDirty();
          if (state) renderRibbon(state);
        } else if (action === 'playerEmulatorToggleAction' || lbl === 'Player') {
          playerEmulatorActive = !playerEmulatorActive;
          viewportWrap.dataset.playerEmulator = playerEmulatorActive ? 'on' : 'off';
          toggleUtilityDock('player_emulator');
          if (state) renderRibbon(state);
        } else if (action === 'toggleAssetManagerDockAction' || lbl === 'Asset Manager') {
          toggleUtilityDock('asset_manager');
        } else if (action === 'objectBrowserAction' || lbl === 'Object Browser') {
          toggleUtilityDock('object_browser');
        } else if (action === 'toggleScriptAnalysisDockAction' || lbl === 'Script Analysis') {
          toggleUtilityDock('script_analysis');
        } else if (action === 'toggleFindReplaceWidgetAction' || lbl === 'Find All / Replace') {
          toggleUtilityDock('find_replace');
        } else if (action === 'toggleDiagnosticsDockAction' || lbl === 'Diagnostics') {
          toggleUtilityDock('diagnostics');
        } else if (action === 'toggleTaskSchedulerDockAction' || lbl === 'Task Scheduler') {
          toggleUtilityDock('task_scheduler');
        } else if (action === 'toggleScriptPerformanceDockAction' || lbl === 'Script Performance') {
          toggleUtilityDock('script_performance');
        } else if (action === 'toggleTagEditorDockAction' || lbl === 'Tag Editor') {
          toggleUtilityDock('tag_editor');
        } else if (action === 'toggleCodeSnippetsDockAction' || lbl === 'Code Snippets') {
          toggleUtilityDock('code_snippets');
        } else if (action === 'toggleGlobalWindControlDockAction' || lbl === 'Global Wind') {
          toggleUtilityDock('global_wind');
        } else if (
          action === 'toggleTerrainToolsDockAction' ||
          action === 'toggleTerrainToolsDockAliasAction' ||
          lbl === 'Terrain Editor'
        ) {
          toggleUtilityDock('terrain_editor');
        } else if (action === 'materialGeneratorAction' || lbl === 'Material Generator') {
          toggleUtilityDock('material_manager');
        } else if (action === 'meshImporterAction' || lbl === 'Import 3D') {
          const picker = document.createElement('input');
          picker.type = 'file';
          picker.accept = '.fbx,.obj,.gltf,.glb';
          picker.style.display = 'none';
          picker.addEventListener(
            'change',
            () => {
              const file = picker.files?.[0];
              picker.remove();
              if (!file) return;
              pendingAssetImportFile = file;
              openLocalModal('asset_importer', htmlEl);
            },
            { once: true },
          );
          picker.addEventListener(
            'cancel',
            () => {
              picker.remove();
            },
            { once: true },
          );
          document.body.appendChild(picker);
          picker.click();
        } else if (action === 'toggleVideoRecordAction') {
          toggleUtilityDock('video_recorder');
        } else if (action === 'r15migratorAction') {
          toggleUtilityDock('r15_migrator');
        } else if (action === 'layeredClothingEditorAction') {
          toggleUtilityDock('layered_clothing_editor');
        } else if (action === 'animationEditorAction' || id === 'animationEditorAction' || lbl === 'Animation Editor') {
          toggleUtilityDock('animation_editor');
        } else if (action === 'robloxClassicAction' || id === 'robloxClassicAction' || lbl === 'Avatar Settings') {
          toggleUtilityDock('avatar_setup');
        } else if (action === 'toggleScriptRecoveryDockAction' || id === 'toggleScriptRecoveryDockAction' || lbl === 'Script Recovery') {
          toggleUtilityDock('script_recovery');
        } else if (action === 'toggleDraftsDockAction' || id === 'toggleDraftsDockAction' || lbl === 'Drafts') {
          toggleUtilityDock('drafts');
        } else if (action === 'toggleChatDockAction' || id === 'toggleChatDockAction' || lbl === 'Chat') {
          toggleUtilityDock('team_chat');
        } else if (action === 'toggleStudioInternalDebuggerDockAction' || id === 'toggleStudioInternalDebuggerDockAction' || lbl === 'Internal Debugger') {
          toggleUtilityDock('internal_debugger');
        } else if (action === 'toggleTeamCreateDockAction') {
          toggleUtilityDock('team_create');
        } else if (action === 'cleanupTeamTestAction' || id === 'cleanupTeamTestAction') {
          teamTestRoomId = '';
          stopPlayViewport({ deleteRoom: true });
          dispatchEvent(9, 25);
        } else if (action === 'viewSelectorAction' || lbl === 'View Selector') {
          viewSelectorActive = !viewSelectorActive;
          viewSelectorEl.hidden = true;
          applyViewportRenderOptions();
          if (state) renderRibbon(state);
        } else if (action === 'toggleUIVisibilityAction' || lbl === 'UI Visibility') {
          uiVisibilityActive = !uiVisibilityActive;
          dispatchEvent(9, 52);
          viewportWrap.dataset.uiVisibility = uiVisibilityActive ? 'on' : 'off';
          glViewport.setRenderOptions?.({ showGrid: uiVisibilityActive && showGridActive });
          viewportDirty = true;
          glViewport.markDirty();
          if (state) renderRibbon(state);
        } else if (
          action === 'layoutMenu' ||
          action === 'resetViewAction' ||
          action === 'ViewResetLayout' ||
          action === 'resetLayout' ||
          id === 'ViewResetLayout' ||
          lbl === 'Layouts' ||
          lbl === 'Reset View'
        ) {
          resetStudioLayout();
        } else if (action === 'switchWindowsMenu' || lbl === 'Switch Windows') {
          if (openScriptTabs.length === 0) {
            requestSwitchDocTab('place');
          } else if (activeDocTab === 'place') {
            requestSwitchDocTab(openScriptTabs[0].id);
          } else {
            const idx = openScriptTabs.findIndex((t) => t.id === activeDocTab);
            const next = idx >= 0 && idx + 1 < openScriptTabs.length ? openScriptTabs[idx + 1].id : 'place';
            requestSwitchDocTab(next);
          }
        } else if (action === 'advArrowToolAction' || lbl === 'Select') {
          transformGizmoActive = false;
          dispatchEvent(25, 0);
        } else if (action === 'advTranslateAction' || lbl === 'Move') {
          transformGizmoActive = false;
          dispatchEvent(25, 1);
        } else if (action === 'resizeAction' || lbl === 'Scale') {
          transformGizmoActive = false;
          dispatchEvent(25, 2);
        } else if (action === 'advRotateAction' || lbl === 'Rotate') {
          transformGizmoActive = false;
          dispatchEvent(25, 3);
        }
        else if (action === 'toggleBasicObjectsDockAction' || lbl === 'Insert Object') {
          setModalAnchor('insert_object', htmlEl);
          dispatchEvent(14, 0, 'insert_object');
        } else if (action === 'managePluginsAction' || action === 'openPluginsFolderAction' || lbl === 'Manage Plugins' || lbl === 'Plugins Folder') {
          clearModalAnchor();
          openLocalModal('manage_plugins', htmlEl);
        }
        else if (action === 'luaGameSettingsAction' || lbl === 'Game Settings') {
          openGameSettingsTab('basic_info');
        }
        else if (action === 'insertBasicObject' || action === 'startLocationAction' || id === 'insertBasicObject' || lbl === 'Spawn') {
          if (playMode) {
            void spawnLivePart({ name: 'SpawnLocation', nearPlayer: true, sx: 12, sy: 1, sz: 12, anchored: true, shape: 1 });
          } else {
            dispatchEvent(9, 60);
          }
        }
        else if (action === 'insertModelAction' || id === 'insertModelAction') {
          pickAndInsertModelFile();
        }
        else if (action === 'insertServiceAction' || id === 'insertServiceAction' || lbl === 'Service') {
          openLocalModal('insert_service', htmlEl);
        }
        else if (action === 'actionParticleEffects' || id === 'actionParticleEffects' || lbl === 'Effects') {
          openRibbonSplitMenu('actionParticleEffects', htmlEl);
        }
        else if (action === 'createConstraintAction' || id === 'createConstraintAction' || lbl === 'Create') {
          openRibbonSplitMenu('createConstraintAction', htmlEl);
        }
        else if (
          action === 'toggleUIMenuAction' ||
          id === 'toggleUIMenuAction' ||
          action === 'RobloxUIEditor' ||
          id === 'RobloxUIEditor' ||
          lbl === 'UI' ||
          lbl === 'UI Editor'
        ) {
          openRibbonSplitMenu('toggleUIMenuAction', htmlEl);
        }
        else if (action === 'anchorAction' || id === 'anchorAction' || lbl === 'Anchor') {
          if (playMode) {
            if (selectedLivePartId !== null) {
              const live = liveDynParts.find((p) => p.id === selectedLivePartId);
              if (live) void updateLivePart(live.id, { anchored: !live.anchored });
            }
            return;
          }
          const effSelId =
            state && state.selectedId >= 100
              ? state.selectedId
              : (Array.from(selectedIds).find((sid) => sid >= 100) ?? 0);
          const sel = (state?.parts || []).find((p) => p.id === effSelId);
          if (sel) {
            const next = !sel.anchored;
            dispatchEvent(19, sel.id, `anchored=${next ? '1' : '0'}`);
            state = syncState() || state;
            if (state) {
              renderProperties(state, true);
              renderRibbon(state);
            }
          }
        }
        else if (action === 'lockAction' || id === 'lockAction' || action === 'lockToolAction' || id === 'lockToolAction' || lbl === 'Lock') {
          if (playMode) {
            return;
          }
          const selId =
            state && state.selectedId >= 100
              ? state.selectedId
              : (Array.from(selectedIds).find((sid) => sid >= 100) ?? 0);
          if (selId >= 100) {
            if (lockedPartIds.has(selId)) {
              lockedPartIds.delete(selId);
            } else {
              lockedPartIds.add(selId);
            }
          } else {
            lockModeActive = !lockModeActive;
          }
          applyViewportRenderOptions();
          if (state) {
            renderProperties(state, true);
            renderRibbon(state);
          }
        }
        else if (action === 'toggleCollisionCheckAction' || id === 'toggleCollisionCheckAction' || lbl === 'Collisions') {
          collisionsEnabled = !collisionsEnabled;
          dispatchEvent(9, 7);
          dispatchEvent(22, 0, `collisionCheck=${collisionsEnabled ? 'true' : 'false'}`);
          applyViewportRenderOptions();
          if (state) renderRibbon(state);
        }
        else if (action === 'toggleJointCreationAction' || id === 'toggleJointCreationAction' || lbl === 'Join Surfaces') {
          joinSurfacesEnabled = !joinSurfacesEnabled;
          dispatchEvent(9, 8);
          dispatchEvent(22, 0, `joinSurfaces=${joinSurfacesEnabled ? 'true' : 'false'}`);
          applyViewportRenderOptions();
          if (state) renderRibbon(state);
        }
        else if (lbl === 'Call Stack' || action.toLowerCase().includes('callstack') || id.toLowerCase().includes('callstack')) {
          toggleDebuggerDock('callstack');
        }
        else if (lbl === 'Watch' || action === 'watchDockWidgetActionV2' || id === 'watchDockWidgetActionV2') {
          toggleDebuggerDock('watch');
        }
        else if (lbl === 'Breakpoints' || action.toLowerCase().includes('breakpoint') || id.toLowerCase().includes('breakpoint')) {
          toggleDebuggerDock('breakpoints');
        }
        else if (lbl === 'Remote Debugger' || action === 'remoteDebugDockWidgetAction' || id === 'remoteDebugDockWidgetAction') {
          toggleDebuggerDock('remote');
        }
        else if (action === 'negateSelectionAction' || id === 'negateSelectionAction' || lbl === 'Negate') {
          handleCsgNegate();
        }
        else if (action === 'unionSelectionAction' || id === 'unionSelectionAction' || lbl === 'Union') {
          handleCsgUnion();
        }
        else if (action === 'intersectSelectionAction' || id === 'intersectSelectionAction' || lbl === 'Intersect') {
          handleCsgIntersect();
        }
        else if (action === 'separateSelectionAction' || id === 'separateSelectionAction' || lbl === 'Separate') {
          handleCsgSeparate();
        }
        else if (action === 'editPivotAction' || id === 'editPivotAction' || lbl === 'Edit Pivot') {
          pivotEditActive = !pivotEditActive;
          applyViewportRenderOptions();
          glViewport.markDirty();
          viewportDirty = true;
          if (state) renderRibbon(state);
        }
        else if (action === 'togglePivotSnapAction' || id === 'togglePivotSnapAction' || lbl === 'Snap') {
          pivotSnapActive = !pivotSnapActive;
          applyViewportRenderOptions();
          viewportDirty = true;
          glViewport.markDirty();
          if (state) renderRibbon(state);
        }
        else if (
          action === 'insertScriptAction' ||
          id === 'ng-home-script' ||
          id === 'ng-script-script' ||
          lbl === 'Script'
        ) {
          const explorer = state?.explorer || [];
          const selNode = explorer.find((n) => n.id === state?.selectedId);
          const sssNode = explorer.find((n) => n.className === 'ServerScriptService' || n.name === 'ServerScriptService');
          const validScriptParent =
            selNode &&
            selNode.id > 0 &&
            (selNode.className === 'ServerScriptService' ||
              selNode.className === 'ServerStorage' ||
              selNode.className === 'ReplicatedStorage' ||
              selNode.className === 'StarterPack' ||
              selNode.className === 'StarterGui' ||
              selNode.className === 'Folder' ||
              selNode.className === 'Model' ||
              selNode.className === 'Tool');
          const parentId = validScriptParent ? selNode.id : sssNode?.id || 0;
          const beforeIds = new Set(explorer.map((n) => n.id));
          dispatchEvent(24, parentId, 'Script');
          if (parentId > 0) expandedNodes.add(parentId);
          state = syncState() || state;
          const created = (state?.explorer || []).find((n) => !beforeIds.has(n.id));
          if (created) {
            dispatchEvent(10, created.id);
            renderUi();
            activateExplorerNode(created.id);
            setStatus(`Inserted Script "${created.name}"`);
          } else {
            renderUi();
            setStatus('Inserted Script');
          }
        }
        else if (action === 'toggleExplorerAction' || id === 'ng-home-explorer') {
          dispatchEvent(9, 20);
        }
        else if (action === 'togglePropertiesAction' || id === 'ng-home-properties') {
          dispatchEvent(9, 21);
        }
        else if (action === 'toggleOutputAction' || id === 'ng-script-output') {
          dispatchEvent(9, 22);
        }
        else if (action === 'toggleCommandBarAction' || id === 'ng-script-command-bar') {
          dispatchEvent(9, 23);
        }
        else if (action === 'toggleAssetManagerAction' || id === 'ng-home-asset-manager') {
          toggleUtilityDock('asset_manager');
        }
        else if (action === 'toggleScriptAnalysisAction' || id === 'ng-script-analysis') {
          toggleUtilityDock('script_analysis');
        }
        else if (action === 'togglePerformanceAction' || id === 'ng-script-performance') {
          toggleUtilityDock('script_performance');
        }
        else if (action === 'findInScriptsAction' || id === 'ng-script-find') {
          toggleUtilityDock('find_replace');
        }
        else if (action === 'formatDocumentAction' || id === 'ng-script-format') {
          if (activeDocTab !== 'place' && scriptTextareaEl) {
            const formatted = formatLuauDocument(scriptTextareaEl.value);
            scriptTextareaEl.value = formatted;
            scriptTextareaEl.dispatchEvent(new Event('input', { bubbles: true }));
            setStatus('Formatted document');
          } else {
            setStatus('Open a script tab to format');
          }
        }
        else if (action === 'goToLineAction' || id === 'ng-script-line') {
          if (activeDocTab !== 'place') {
            scriptGoToLine();
          } else {
            setStatus('Open a script tab to jump to a line');
          }
        }
        else if (action === 'scriptNavigateBackAction' || id === 'ng-script-back') {
          if (openScriptTabs.length > 0) {
            const idx = openScriptTabs.findIndex((t) => t.id === activeDocTab);
            const prevIdx = idx > 0 ? idx - 1 : openScriptTabs.length - 1;
            requestSwitchDocTab(openScriptTabs[prevIdx].id);
          } else {
            requestSwitchDocTab('place');
          }
        }
        else if (action === 'scriptNavigateForwardAction' || id === 'ng-script-forward') {
          if (openScriptTabs.length > 0) {
            const idx = openScriptTabs.findIndex((t) => t.id === activeDocTab);
            const nextIdx = idx >= 0 && idx + 1 < openScriptTabs.length ? idx + 1 : 0;
            requestSwitchDocTab(openScriptTabs[nextIdx].id);
          } else {
            requestSwitchDocTab('place');
          }
        }
        else if (action === 'insertEffectAction' || id === 'ng-model-effect') {
          openRibbonSplitMenu('actionParticleEffects', htmlEl);
        }
        else if (action === 'insertFrameAction' || id === 'ng-ui-frame') {
          dispatchEvent(24, 0, 'Frame');
        }
        else if (action === 'insertTextLabelAction' || id === 'ng-ui-label') {
          dispatchEvent(24, 0, 'TextLabel');
        }
        else if (action === 'insertTextButtonAction' || id === 'ng-ui-input') {
          dispatchEvent(24, 0, 'TextButton');
        }
        else if (action === 'insertUiAppearanceAction' || id === 'ng-ui-appearance') {
          dispatchEvent(24, 0, 'UICorner');
        }
        else if (action === 'insertUiLayoutAction' || id === 'ng-ui-layout') {
          dispatchEvent(24, 0, 'UIListLayout');
        }
        else if (action === 'insertUiConstraintAction' || id === 'ng-ui-constraint') {
          dispatchEvent(24, 0, 'UIAspectRatioConstraint');
        }
        else if (action === 'createAttachmentAction' || id === 'ng-model-attachment') {
          dispatchEvent(24, state?.selectedId || 0, 'Attachment');
        }
        else if (action === 'createWeldAction' || id === 'ng-model-weld') {
          dispatchEvent(24, state?.selectedId || 0, 'WeldConstraint');
        }
        else if (action === 'pluginsSlotAction' || id === 'ng-plugins-slot') {
          clearModalAnchor();
          openLocalModal('manage_plugins', htmlEl);
        }
        else if (action === 'avatarSetupAction' || id === 'ng-avatar-setup') {
          openGameSettingsTab('avatar');
        }
        else if (action === 'styleEditorAction') {
          toggleUtilityDock('style_editor');
        }
        else if (action === 'animatedImageImporterAction') {
          openLocalModal('asset_importer', htmlEl);
        }
        else if (action === 'adaptiveAnimationSupportAction' || action === 'animationGraphEditorAction') {
          toggleUtilityDock('animation_editor');
        }
        else if (action === 'clearPivotAction' || id === 'clearPivotAction' || action === 'resetPivotAction' || id === 'ng-model-reset-pivot' || lbl === 'Reset' || lbl === 'Reset Pivot') {
          pivotEditActive = false;
          const targetIds =
            selectedIds.size > 0
              ? [...selectedIds]
              : state?.selectedId
                ? [state.selectedId]
                : [];
          for (const pid of targetIds) {
            glViewport.setPartPivotOffset?.(pid, null);
            const rec = propOverlayStore.get(pid);
            if (rec && 'PivotOffset' in rec) {
              delete rec.PivotOffset;
              localPlaceDirty = true;
            }
          }
          applyViewportRenderOptions();
          glViewport.markDirty();
          viewportDirty = true;
          if (state) {
            renderRibbon(state);
            renderProperties(state);
          }
        }
        else if (action === 'alignToolAction' || id === 'alignToolAction' || lbl === 'Align Tool') {
          openLocalModal('align_tool', htmlEl);
        }
        else if (action === 'collisionGroupsEditorAction' || id === 'collisionGroupsEditorAction' || lbl === 'Collision Groups') {
          openLocalModal('collision_groups', htmlEl);
        }
        else if (action === 'executeScriptAction' || id === 'executeScriptAction' || lbl === 'Run Script') {
          pickAndRunScriptFile();
        }
        else if (action === 'rigBuilderAction' || id === 'rigBuilderAction' || lbl === 'Build Rig') {
          openLocalModal('rig_builder', htmlEl);
        }
        else if (action === 'createAccessoryAction' || id === 'createAccessoryAction' || lbl === 'Accessory') {
          exp?.rbx_studio_wasm_ui_event(28, 1, 0);
          try {
            dispatchEvent(24, 0, 'Accessory');
            const accId = state?.selectedId || 0;
            dispatchEvent(24, accId >= 100 ? accId : 0, 'Part');
            const handleId = state?.selectedId || 0;
            if (handleId >= 100 && handleId !== accId) {
              dispatchEvent(16, handleId, 'Handle');
              dispatchEvent(19, handleId, 'pos=8.00,2.00,0.00');
              dispatchEvent(19, handleId, 'size=1.00,1.00,1.00');
            }
          } finally {
            exp?.rbx_studio_wasm_ui_event(28, 0, 0);
          }
        }
        else if (action === 'audioToggleAction' || id === 'audioToggleAction' || lbl === 'Mute') {
          audioMuted = !audioMuted;
          document.querySelectorAll<HTMLMediaElement>('audio, video').forEach((el) => {
            el.muted = audioMuted;
          });
          if (playMode) {
            sendBridgeMessage('set_prop', { patch: { muted: audioMuted } });
          }
          if (state) renderRibbon(state);
        }
        else if (action === 'cleanupServersAndPlayersAction' || id === 'cleanupServersAndPlayersAction' || lbl === 'Cleanup') {
          void cleanupServersAndPlayers();
        }
        else if (action === 'toggle3DGridAction' || action === 'toggleShowGridAction' || lbl === 'Show Grid') {
          showGridActive = !showGridActive;
          dispatchEvent(9, 46);
          applyViewportRenderOptions();
          if (state) renderRibbon(state);
        }
        else if (action === 'toggleGridMaterialAction' || lbl === 'Grid Material') {
          gridMaterialActive = !gridMaterialActive;
          showGridActive = gridMaterialActive || showGridActive;
          dispatchEvent(9, 53);
          applyViewportRenderOptions();
          if (state) renderRibbon(state);
        }
        else if (action === 'gridSizeToTwoAction' || lbl === '2 Studs') {
          gridSizeStuds = 2;
          showGridActive = true;
          dispatchEvent(9, 48);
          applyViewportRenderOptions();
          if (state) renderRibbon(state);
        }
        else if (action === 'gridSizeToFourAction' || lbl === '4 Studs') {
          gridSizeStuds = 4;
          showGridActive = true;
          dispatchEvent(9, 49);
          applyViewportRenderOptions();
          if (state) renderRibbon(state);
        }
        else if (action === 'gridSizeToSixteenAction' || lbl === '16 Studs') {
          gridSizeStuds = 16;
          showGridActive = true;
          dispatchEvent(9, 50);
          applyViewportRenderOptions();
          if (state) renderRibbon(state);
        }
        else if (action === 'toggleWireframeRenderingAction' || lbl === 'Wireframe Rendering') {
          wireframeActive = !wireframeActive;
          dispatchEvent(9, 51);
          applyViewportRenderOptions();
          if (state) renderRibbon(state);
        }
        else if (action === 'DEPRECATED_toggleBoundingBoxVisibilityAction' || lbl === 'Bounding Boxes') {
          boundingBoxesActive = !boundingBoxesActive;
          dispatchEvent(9, 54);
          applyViewportRenderOptions();
          if (state) renderRibbon(state);
        }
        else if (action === 'selectionRenderModeGroup' || lbl === 'Selection Style') {
          openRibbonSplitMenu('selectionRenderModeGroup', htmlEl);
        }
        else if (action === 'showWeldsAction' || lbl === 'Show Welds') {
          showWeldsActive = !showWeldsActive;
          dispatchEvent(22, 0, `showWelds=${showWeldsActive ? 'true' : 'false'}`);
          applyViewportRenderOptions();
          if (state) renderRibbon(state);
        }
        else if (action === 'actionFullScreen' || action === 'toggleFullScreen' || lbl === 'Full Screen') {
          if (document.fullscreenElement) {
            void document.exitFullscreen().catch(() => {});
          } else {
            void document.documentElement.requestFullscreen().catch(() => {});
          }
        }
        else if (action === 'screenShotAction' || action === 'takeScreenShotAction' || lbl === 'Screen Shot') {
          captureViewportScreenshot();
        }
        else if (action === 'testStatsAction') {
          logStatsSnapshot('stats');
        }
        else if (action === 'testRenderStatsAction') {
          logStatsSnapshot('render');
        }
        else if (action === 'testPhysicsStatsAction') {
          logStatsSnapshot('physics');
        }
        else if (action === 'testNetworkStatsAction') {
          logStatsSnapshot('network');
        }
        else if (action === 'testSummaryStatsAction') {
          logStatsSnapshot('summary');
        }
        else if (action === 'testClearStatsAction') {
          clearOutputEntries();
        }
        else if (
          playMode &&
          (action === 'placePartAction' ||
            action === 'PartLargeAction' ||
            id === 'placePartAction' ||
            id === 'PartLargeAction' ||
            lbl === 'Part')
        ) {
          void spawnLivePart({ nearPlayer: true, shape: 1 });
        } else if (
          !playMode &&
          (action === 'placePartAction' || id === 'placePartAction')
        ) {
          dispatchEvent(9, 3);
        } else if (
          playMode &&
          (action === 'SphereLargeAction' || id === 'SphereLargeAction' || lbl === 'Sphere' || lbl === 'Ball')
        ) {
          void spawnLivePart({ name: 'Sphere', nearPlayer: true, shape: 0, sx: 2, sy: 2, sz: 2 });
        } else if (
          playMode &&
          (action === 'CylinderLargeAction' || id === 'CylinderLargeAction' || lbl === 'Cylinder')
        ) {
          void spawnLivePart({ name: 'Cylinder', nearPlayer: true, shape: 2, sx: 2, sy: 4, sz: 2 });
        } else if (
          !playMode &&
          (action === 'deleteSelectedAction' ||
            id === 'deleteSelectedAction' ||
            lbl === 'Delete')
        ) {
          deleteSelectedItems();
        } else if (
          playMode &&
          (action === 'deleteSelectedAction' ||
            id === 'deleteSelectedAction' ||
            lbl === 'Delete' ||
            action === 'cutAction' ||
            id === 'cutAction' ||
            lbl === 'Cut')
        ) {
          if (selectedLivePartId !== null) {
            const live = liveDynParts.find((p) => p.id === selectedLivePartId);
            if (live && (action === 'cutAction' || id === 'cutAction' || lbl === 'Cut')) {
              copiedLivePart = { ...live };
            }
            void deleteLivePart(selectedLivePartId);
          }
          return;
        } else if (
          playMode &&
          (action === 'copyAction' || id === 'copyAction' || lbl === 'Copy')
        ) {
          const live = selectedLivePartId !== null ? liveDynParts.find((p) => p.id === selectedLivePartId) : null;
          if (live) {
            copiedLivePart = { ...live };
          }
          return;
        } else if (
          playMode &&
          (action === 'duplicateSelectionAction' ||
            id === 'duplicateSelectionAction' ||
            lbl === 'Duplicate')
        ) {
          const live = selectedLivePartId !== null ? liveDynParts.find((p) => p.id === selectedLivePartId) : null;
          if (live) {
            void duplicateLivePart(live);
          }
          return;
        } else if (
          playMode &&
          (action === 'pasteAction' || id === 'pasteAction' || lbl === 'Paste')
        ) {
          const src =
            copiedLivePart ||
            (selectedLivePartId !== null ? liveDynParts.find((p) => p.id === selectedLivePartId) : null);
          if (src) {
            void duplicateLivePart(src);
          }
          return;
        } else if (
          playMode &&
          (action === 'groupSelectionAction' ||
            id === 'groupSelectionAction' ||
            lbl === 'Group')
        ) {
          return;
        } else if (
          playMode &&
          (action === 'actionColorSelector' ||
            action === 'colorAction' ||
            id === 'colorAction' ||
            lbl === 'Color')
        ) {
          if (selectedLivePartId !== null) {
            const live = liveDynParts.find((p) => p.id === selectedLivePartId);
            if (live) {
              const hex = rgbToHex(live.r, live.g, live.b);
              openSpectrumColorPicker(htmlEl, hex, (r, g, b) => {
                void updateLivePart(live.id, { r, g, b });
              });
            }
          }
          return;
        } else if (
          !playMode &&
          (action === 'copyAction' || id === 'copyAction' || lbl === 'Copy')
        ) {
          const ids = getDraggableTargetIds();
          if (ids.length > 0) {
            explorerClipboardIds = [...ids];
            explorerClipboardCut = false;
          }
          return;
        } else if (
          !playMode &&
          (action === 'cutAction' || id === 'cutAction' || lbl === 'Cut')
        ) {
          const ids = getDraggableTargetIds();
          if (ids.length > 0) {
            explorerClipboardIds = [...ids];
            explorerClipboardCut = true;
          }
          return;
        } else if (
          !playMode &&
          (action === 'pasteAction' || id === 'pasteAction' || lbl === 'Paste')
        ) {
          const targetId = state && state.selectedId > 0 ? state.selectedId : 1;
          pasteIntoTarget(targetId);
          return;
        } else if (
          !playMode &&
          (action === 'duplicateSelectionAction' ||
            id === 'duplicateSelectionAction' ||
            lbl === 'Duplicate') &&
          selectedIds.size > 1
        ) {
          const ids = Array.from(selectedIds);
          const dupIds: number[] = [];
          for (const sid of ids) {
            const before = new Set((state?.parts || []).map((p) => p.id));
            dispatchEvent(10, sid);
            dispatchEvent(9, verb);
            const after = state?.parts || [];
            const created = after.find((p) => !before.has(p.id));
            if (created) dupIds.push(created.id);
          }
          if (dupIds.length > 0) {
            applyMarqueeSelection(dupIds, false);
            notifyExplorerInserted(dupIds[dupIds.length - 1]);
          }
        } else if (
          !playMode &&
          (action === 'groupSelectionAction' ||
            id === 'groupSelectionAction' ||
            lbl === 'Group')
        ) {
          const ids = getDraggableTargetIds();
          if (ids.length > 0) {
            groupExplorerIds(ids, 'Model');
          }
          return;
        } else if (
          action === 'actionColorSelector' ||
          action === 'colorAction' ||
          id === 'colorAction' ||
          lbl === 'Color'
        ) {
          dispatchEvent(9, 4);
          setModalAnchor('color_picker', htmlEl);
          dispatchEvent(14, state && state.selectedId >= 100 ? state.selectedId : 0, 'color_picker');
        } else if (
          action === 'materialManagerAction' ||
          action === 'materialManagerOpenAction' ||
          action === 'toggleMaterialManagerAction' ||
          action === 'materialGeneratorAction' ||
          lbl === 'Material Manager' ||
          lbl === 'Material'
        ) {
          toggleUtilityDock('material_manager');
        } else if (
          lbl.toLowerCase() === 'collaborate' ||
          lbl.toLowerCase() === 'team create' ||
          id.toLowerCase().includes('collaborate') ||
          action.toLowerCase().includes('collaborate') ||
          id.toLowerCase().includes('teamcreate') ||
          action.toLowerCase().includes('teamcreate')
        ) {
          toggleUtilityDock('team_create');
        } else if (action === 'diffMenuCloseDiffAction' || id === 'diffMenuCloseDiffAction') {
          diffModeActive = false;
          activeContextualTabId = null;
          if (state) {
            renderRibbonTabs(state);
            renderRibbon(state);
          }
        } else if (
          action === 'uiAlignLeftAction' ||
          action === 'uiAlignCenterAction' ||
          action === 'uiAlignRightAction' ||
          action === 'uiAlignTopAction' ||
          action === 'uiAlignMiddleAction' ||
          action === 'uiAlignBottomAction' ||
          action === 'uiDistributeHorizontalAction' ||
          action === 'uiDistributeVerticalAction' ||
          action === 'uiSizeToFitAction'
        ) {
          const targetId = state?.selectedId || 0;
          if (targetId >= 100) {
            if (action === 'uiAlignLeftAction') setOverlayProp(targetId, 'Position', '0, 0, 0, 0');
            else if (action === 'uiAlignCenterAction') setOverlayProp(targetId, 'Position', '0.5, 0, 0, 0');
            else if (action === 'uiAlignRightAction') setOverlayProp(targetId, 'Position', '1, 0, 0, 0');
            else if (action === 'uiAlignTopAction') setOverlayProp(targetId, 'Position', '0, 0, 0, 0');
            else if (action === 'uiAlignMiddleAction') setOverlayProp(targetId, 'Position', '0, 0, 0.5, 0');
            else if (action === 'uiAlignBottomAction') setOverlayProp(targetId, 'Position', '0, 0, 1, 0');
            else if (action === 'uiSizeToFitAction') setOverlayProp(targetId, 'Size', '1, 0, 1, 0');
            if (state) renderProperties(state);
          }
          logOutput(`UI Layout: applied ${lbl || action}`);
        } else if (action === 'uiToggleVisibilityAction') {
          const targetId = state?.selectedId || 0;
          if (targetId >= 100) {
            const cur = Boolean(getOverlayProp(targetId, 'Visible', true));
            setOverlayProp(targetId, 'Visible', !cur);
            if (state) renderProperties(state);
          } else {
            uiVisibilityActive = !uiVisibilityActive;
            viewportWrap.dataset.uiVisibility = uiVisibilityActive ? 'on' : 'off';
          }
          if (state) renderRibbon(state);
        } else if (action === 'uiToggleGridAction') {
          showGridActive = !showGridActive;
          applyViewportRenderOptions();
          if (state) renderRibbon(state);
        } else if (action === 'scriptMenuReplaceAction') {
          toggleUtilityDock('find_replace');
        } else if (action === 'scriptMenuIndentSelectionAction' || action === 'scriptMenuOutdentSelectionAction') {
          if (activeDocTab !== 'place' && !scriptEditorEl.hidden) {
            const val = scriptTextareaEl.value;
            const s = scriptTextareaEl.selectionStart || 0;
            const e = scriptTextareaEl.selectionEnd || 0;
            const lineStart = val.lastIndexOf('\n', Math.max(0, s - 1)) + 1;
            const rawEnd = val.indexOf('\n', e);
            const lineEnd = rawEnd < 0 ? val.length : rawEnd;
            const block = val.slice(lineStart, lineEnd);
            const lines = block.split('\n');
            const outdent = action === 'scriptMenuOutdentSelectionAction';
            const nextLines = lines.map((ln) =>
              outdent ? ln.replace(/^(\t|  )/, '') : `\t${ln}`,
            );
            const nextBlock = nextLines.join('\n');
            applyScriptEdit(val.slice(0, lineStart) + nextBlock + val.slice(lineEnd), lineStart, lineStart + nextBlock.length);
          }
        } else if (action === 'scriptMenuToggleBreakpointAction' || action === 'toggleBreakpointAction') {
          if (!toggleActiveScriptBreakpoint()) {
            toggleDebuggerDock('breakpoints');
          }
        } else if (
          action === 'diffMenuPrevChangeAction' ||
          action === 'diffMenuNextChangeAction' ||
          action === 'diffMenuToggleSideBySideAction' ||
          action === 'diffMenuToggleWhitespaceAction' ||
          action === 'diffMenuToggleWordWrapAction'
        ) {
          if (action === 'diffMenuToggleWordWrapAction') {
            scriptTextareaEl.style.whiteSpace =
              scriptTextareaEl.style.whiteSpace === 'pre-wrap' ? 'pre' : 'pre-wrap';
          }
          logOutput(`Diff: ${lbl || action}`);
        } else if (action === 'startTeamTestAction' || id === 'startTeamTestAction' || lbl === 'Team Test') {
          void startTeamTestSession();
        } else if (htmlEl.dataset.capability === 'unavailable') {
          const reason = htmlEl.dataset.capabilityReason || `${lbl || action || id} backend unavailable in this build`;
          logOutput(reason);
          dispatchEvent(27, 0, reason);
        }
        else dispatchEvent(9, verb);
      });
    });
  }

  function renderExplorer(st: StudioUiState): void {
    if (explorerCtrl && !playMode) {
      explorerCtrl.render(false);
      return;
    }
    const byParent = new Map<number, StudioExplorerNode[]>();
    for (const n of st.explorer || []) {
      const list = byParent.get(n.parentId) || [];
      list.push(n);
      byParent.set(n.parentId, list);
    }

    const rows: string[] = [];
    const livePlayerKey = (p: LivePlayer, idx: number): string =>
      String(p.accountId || p.sessionId || p.slot || `${p.label}-${idx}`);

    type LiveExtraItem = {
      label: string;
      className: string;
      icon: string;
      livePartId?: number;
      liveNodeKey?: string;
      children?: LiveExtraItem[];
    };

    const liveExtrasFor = (n: StudioExplorerNode): LiveExtraItem[] => {
      if (!playMode) return [];
      const effectivePlayers =
        livePlayers.length > 0
          ? livePlayers
          : (() => {
              const [sx, sy, sz] = getDefaultSpawnCenter();
              const label =
                authenticatedUserName && authenticatedUserName.trim()
                  ? authenticatedUserName.trim()
                  : 'Player1';
              return [
                {
                  label,
                  accountId: authenticatedUserId > 0 ? authenticatedUserId : undefined,
                  slot: 1,
                  x: sx,
                  y: sy,
                  z: sz,
                  yaw: 0,
                  equippedTool: '',
                  isProvisional: true,
                },
              ];
            })();
      if (n.className === 'Players' || n.name === 'Players') {
        return effectivePlayers.map((p, idx) => {
          const pk = livePlayerKey(p, idx);
          const pKey = `player:${pk}`;
          return {
            label: p.label,
            className: 'Player',
            icon: 'players',
            liveNodeKey: pKey,
            children: [
              { label: 'Backpack', className: 'Backpack', icon: 'folder', liveNodeKey: `${pKey}:Backpack` },
              { label: 'PlayerGui', className: 'PlayerGui', icon: 'folder', liveNodeKey: `${pKey}:PlayerGui` },
              { label: 'PlayerScripts', className: 'PlayerScripts', icon: 'folder', liveNodeKey: `${pKey}:PlayerScripts` },
              { label: 'StarterGear', className: 'StarterGear', icon: 'folder', liveNodeKey: `${pKey}:StarterGear` },
            ],
          };
        });
      }
      if (n.className === 'Workspace' || n.name === 'Workspace') {
        const charItems: LiveExtraItem[] = effectivePlayers.map((p, idx) => {
          const ck = livePlayerKey(p, idx);
          const cKey = `char:${ck}`;
          const app = ensureAvatarAppearance(p);
          const kids: LiveExtraItem[] = [
            { label: 'Head', className: 'Part', icon: 'part', liveNodeKey: `${cKey}:Head` },
            { label: 'Torso', className: 'Part', icon: 'part', liveNodeKey: `${cKey}:Torso` },
            { label: 'HumanoidRootPart', className: 'Part', icon: 'part', liveNodeKey: `${cKey}:HumanoidRootPart` },
            { label: 'Left Arm', className: 'Part', icon: 'part', liveNodeKey: `${cKey}:LeftArm` },
            { label: 'Right Arm', className: 'Part', icon: 'part', liveNodeKey: `${cKey}:RightArm` },
            { label: 'Left Leg', className: 'Part', icon: 'part', liveNodeKey: `${cKey}:LeftLeg` },
            { label: 'Right Leg', className: 'Part', icon: 'part', liveNodeKey: `${cKey}:RightLeg` },
            { label: 'Humanoid', className: 'Humanoid', icon: 'humanoid', liveNodeKey: `${cKey}:Humanoid` },
            { label: 'Body Colors', className: 'BodyColors', icon: 'configuration', liveNodeKey: `${cKey}:BodyColors` },
          ];
          if (app) {
            if (app.shirtId > 0) {
              kids.push({ label: 'Shirt', className: 'Shirt', icon: 'shirt', liveNodeKey: `${cKey}:Shirt` });
            }
            if (app.pantsId > 0) {
              kids.push({ label: 'Pants', className: 'Pants', icon: 'pants', liveNodeKey: `${cKey}:Pants` });
            }
            if (app.tshirtId > 0) {
              kids.push({ label: 'Shirt Graphic', className: 'ShirtGraphic', icon: 'shirt', liveNodeKey: `${cKey}:ShirtGraphic` });
            }
            for (const acc of app.accessories) {
              kids.push({
                label: acc.name,
                className: 'Accessory',
                icon: 'accessory',
                liveNodeKey: `${cKey}:Acc_${acc.assetId}`,
              });
            }
          }
          if (p.equippedTool) {
            kids.push({ label: p.equippedTool, className: 'Tool', icon: 'tool', liveNodeKey: `${cKey}:Tool` });
          }
          return {
            label: p.label,
            className: 'Model',
            icon: 'model',
            liveNodeKey: cKey,
            children: kids,
          };
        });
        const partItems: LiveExtraItem[] = liveDynParts.map((p) => {
          const isSpawn =
            p.className === 'SpawnLocation' || (!p.className && p.name === 'SpawnLocation');
          return {
            label: p.name,
            className: isSpawn ? 'SpawnLocation' : p.className || 'Part',
            icon: isSpawn ? 'spawnlocation' : 'part',
            livePartId: p.id,
          };
        });
        return [...charItems, ...partItems];
      }
      return [];
    };

    const hideSyncedEditCopies = playMode && Boolean(syncedRoomId) && syncedRoomId === liveRoomId;
    const hasLiveSpawnLocation =
      playMode &&
      liveDynParts.some(
        (p) => p.className === 'SpawnLocation' || (!p.className && p.name === 'SpawnLocation'),
      );

    const themeKey = st.theme === 'dark' ? 'dark' : 'light';
    const q = explorerFilter.trim().toLowerCase();
    const byId = new Map<number, StudioExplorerNode>();
    for (const n of st.explorer || []) byId.set(n.id, n);
    let shouldScrollToSel = false;
    if (st.selectedId > 0 && st.selectedId !== lastAutoExpandedSelId) {
      lastAutoExpandedSelId = st.selectedId;
      shouldScrollToSel = true;
      const visited = new Set<number>();
      let cur = byId.get(st.selectedId);
      while (cur && cur.parentId > 0 && !visited.has(cur.parentId)) {
        visited.add(cur.parentId);
        expandedNodes.add(cur.parentId);
        cur = byId.get(cur.parentId);
      }
    }
    const keepIds = new Set<number>();
    if (q) {
      const matchLive = (list: LiveExtraItem[]): boolean =>
        list.some(
          (ex) =>
            ex.label.toLowerCase().includes(q) ||
            ex.className.toLowerCase().includes(q) ||
            (ex.children ? matchLive(ex.children) : false),
        );
      for (const n of st.explorer || []) {
        const extrasForMatch = liveExtrasFor(n);
        if (
          n.name.toLowerCase().includes(q) ||
          n.className.toLowerCase().includes(q) ||
          (extrasForMatch.length > 0 && matchLive(extrasForMatch))
        ) {
          let cur: StudioExplorerNode | undefined = n;
          while (cur) {
            keepIds.add(cur.id);
            cur = cur.parentId ? byId.get(cur.parentId) : undefined;
          }
        }
      }
    }

    const walk = (parentId: number, depth: number) => {
      const children = sortExplorerChildren(byParent.get(parentId) || []);
      for (const n of children) {
        if (q && !keepIds.has(n.id)) continue;
        if (
          hideSyncedEditCopies &&
          EDIT_SYNC_PART_CLASSES.has(n.className) &&
          !EDIT_SYNC_EXCLUDED_NAMES.has(n.name)
        ) {
          continue;
        }
        if (hasLiveSpawnLocation && n.className === 'SpawnLocation') {
          continue;
        }
        const kids = byParent.get(n.id) || [];
        const extras = liveExtrasFor(n);
        const hasKids = kids.length > 0 || extras.length > 0;
        const open = q ? true : expandedNodes.has(n.id);
        const isSel =
          selectedLivePartId === null &&
          selectedLiveNodeKey === null &&
          (selectedIds.size > 0 ? selectedIds.has(n.id) : st.selectedId === n.id);
        const twistyHtml = hasKids
          ? `<img class="st-exp-twisty-img" src="/studio-icons/nextgen/explorer/${themeKey}/${open ? 'expanded' : 'collapsed'}.png" alt="" />`
          : '';
        rows.push(
          `<div class="st-exp-row${isSel ? ' is-selected' : ''}"${n.id >= 100 ? ' draggable="true"' : ''} data-exp-id="${n.id}" data-explorer-id="${n.id}" data-depth="${depth}" style="--exp-depth:${depth};padding-left:${depth * 12 + 6}px">
            <span class="st-exp-twisty" data-twisty-id="${n.id}">${twistyHtml}</span>
            ${classSpriteHtml(n.className, n.icon, 'st-exp-icon')}
            <span class="st-exp-name">${escapeHtml(n.name)}</span>
            <button type="button" class="st-exp-add-btn" data-exp-add="${n.id}" title="Insert Object..." aria-label="Insert Object"><img src="/studio-icons/nextgen/explorer/${themeKey}/insertObject.png" alt="" /></button>
          </div>`,
        );
        if (hasKids && open) {
          walk(n.id, depth + 1);
          const renderLiveExtras = (items: LiveExtraItem[], curDepth: number) => {
            for (const ex of items) {
              const exHasKids = Boolean(ex.children && ex.children.length > 0);
              const exMatchesSelf =
                !q ||
                ex.label.toLowerCase().includes(q) ||
                ex.className.toLowerCase().includes(q);
              const childMatches = (list?: LiveExtraItem[]): boolean => {
                if (!list) return false;
                return list.some(
                  (c) =>
                    c.label.toLowerCase().includes(q) ||
                    c.className.toLowerCase().includes(q) ||
                    childMatches(c.children),
                );
              };
              const exMatchesKids = q ? childMatches(ex.children) : false;
              if (q && !exMatchesSelf && !exMatchesKids) continue;
              const exOpen = Boolean(ex.liveNodeKey && (q ? exMatchesKids : expandedLiveNodes.has(ex.liveNodeKey)));
              const isLiveSel =
                (ex.livePartId !== undefined && selectedLivePartId === ex.livePartId) ||
                (ex.liveNodeKey !== undefined && selectedLiveNodeKey === ex.liveNodeKey);
              const liveAttr =
                ex.livePartId !== undefined
                  ? ` data-live-part-id="${ex.livePartId}"`
                  : ex.liveNodeKey !== undefined
                    ? ` data-live-node="${escapeHtml(ex.liveNodeKey)}"`
                    : '';
              const exTwisty =
                exHasKids && ex.liveNodeKey
                  ? `<span class="st-exp-twisty" data-live-twisty="${escapeHtml(ex.liveNodeKey)}"><img class="st-exp-twisty-img" src="/studio-icons/nextgen/explorer/${themeKey}/${exOpen ? 'expanded' : 'collapsed'}.png" alt="" /></span>`
                  : '<span class="st-exp-twisty"></span>';
              rows.push(
                `<div class="st-exp-row st-exp-row-live${isLiveSel ? ' is-selected' : ''}"${liveAttr} data-depth="${curDepth}" style="--exp-depth:${curDepth};padding-left:${curDepth * 12 + 6}px">
                  ${exTwisty}
                  ${classSpriteHtml(ex.className, ex.icon, 'st-exp-icon')}
                  <span class="st-exp-name">${escapeHtml(ex.label)}</span>
                </div>`,
              );
              if (exHasKids && exOpen && ex.children) {
                renderLiveExtras(ex.children, curDepth + 1);
              }
            }
          };
          renderLiveExtras(extras, depth + 1);
        }
      }
    };
    walk(0, 0);
    explorerTree.innerHTML = rows.join('');
    if (shouldScrollToSel) {
      explorerTree.querySelector('.st-exp-row.is-selected')?.scrollIntoView({ block: 'nearest' });
    }
  }

  const STUDIO_MATERIALS: readonly string[] = [
    'Plastic', 'SmoothPlastic', 'Neon', 'Wood', 'WoodPlanks', 'Marble', 'Slate',
    'Concrete', 'Granite', 'Brick', 'Pebble', 'Cobblestone', 'Rock', 'Sandstone',
    'Basalt', 'CrackedLava', 'Mud', 'Ground', 'LeafyGrass', 'Grass', 'Sand',
    'Snow', 'Glacier', 'Ice', 'ForceField', 'Foil', 'Metal', 'DiamondPlate',
    'CorrodedMetal', 'Fabric', 'Glass', 'Asphalt', 'Limestone', 'Pavement', 'Salt',
    'Cardboard', 'Carpet', 'CeramicTiles', 'ClayRoofTiles', 'Leather', 'Plaster',
    'RoofShingles', 'Rubber',
  ];

  const BRICK_COLOR_PRESETS: ReadonlyArray<{ name: string; hex: string }> = [
    { name: 'Medium stone grey', hex: '#a3a2a5' },
    { name: 'Bright red', hex: '#c4281c' },
    { name: 'Bright blue', hex: '#0d69ac' },
    { name: 'Bright green', hex: '#4b974b' },
    { name: 'Bright yellow', hex: '#f5cd30' },
    { name: 'Bright orange', hex: '#da8541' },
    { name: 'Bright violet', hex: '#6b327c' },
    { name: 'Really black', hex: '#111111' },
    { name: 'Institutional white', hex: '#f8f8f8' },
    { name: 'Dark stone grey', hex: '#635f62' },
    { name: 'Toothpaste', hex: '#00ffff' },
    { name: 'Hot pink', hex: '#ff00bf' },
    { name: 'Earth green', hex: '#27462d' },
    { name: 'Reddish brown', hex: '#694028' },
    { name: 'Sand blue', hex: '#74869d' },
    { name: 'Gold', hex: '#efbe38' },
  ];

  const BASE_PART_CLASSES = new Set([
    'Part', 'WedgePart', 'CornerWedgePart', 'TrussPart', 'SpawnLocation',
    'Seat', 'VehicleSeat', 'MeshPart', 'UnionOperation', 'NegateOperation',
  ]);

  type PropWidgetKind =
    | 'name'
    | 'readonly'
    | 'color3'
    | 'material'
    | 'enum'
    | 'number'
    | 'numberRange'
    | 'boolean'
    | 'string'
    | 'vector2'
    | 'vector3'
    | 'cframe'
    | 'udim';

  interface PropFieldDef {
    key: string;
    label: string;
    category: string;
    kind: PropWidgetKind;
    readOnly?: boolean;
    min?: number;
    max?: number;
    step?: number;
    slider?: boolean;
    options?: readonly string[];
    defaultValue?: unknown;
  }

  function getOverlayProp(id: number, key: string, fallback: unknown): unknown {
    const rec = propOverlayStore.get(id);
    return rec && key in rec ? rec[key] : fallback;
  }

  function setOverlayProp(id: number, key: string, value: unknown, recordUndo = true): void {
    let rec = propOverlayStore.get(id);
    if (!rec) {
      rec = {};
      propOverlayStore.set(id, rec);
    }
    const prev = key in rec ? rec[key] : undefined;
    if (recordUndo && prev !== value) {
      propUndoStack.push({ id, key, prev, next: value });
      if (propUndoStack.length > 64) propUndoStack.shift();
      propRedoStack.length = 0;
      undoSourceStack.push('prop');
      if (undoSourceStack.length > 128) undoSourceStack.shift();
      redoSourceStack.length = 0;
    }
    rec[key] = value;
    sceneOverlayVersion++;
    viewportDirty = true;
    localPlaceDirty = true;
    renderDocTabs();
    syncQabUndoRedoButtons();
  }

  function syncQabUndoRedoButtons(): void {
    const undoBtn = qabEl.querySelector('[data-qab="undo"]') as HTMLButtonElement | null;
    const redoBtn = qabEl.querySelector('[data-qab="redo"]') as HTMLButtonElement | null;
    const wasmCanUndo = Boolean(state && (state.canUndo || (state.undoCount ?? 0) > 0));
    const wasmCanRedo = Boolean(state && (state.canRedo || (state.redoCount ?? 0) > 0));
    const canUndo = Boolean(wasmCanUndo || propUndoStack.length > 0 || (playMode && liveUndoStack.length > 0));
    const canRedo = Boolean(wasmCanRedo || propRedoStack.length > 0 || (playMode && liveRedoStack.length > 0));
    if (undoBtn) undoBtn.disabled = !canUndo;
    if (redoBtn) redoBtn.disabled = !canRedo;
  }

  function performUndo(): void {
    if (playMode && liveUndoStack.length > 0) {
      undoLocalProp();
      return;
    }
    const wasmCanUndo = Boolean(state && (state.canUndo || (state.undoCount ?? 0) > 0));
    while (undoSourceStack.length > 0) {
      const top = undoSourceStack.pop()!;
      if (top === 'prop' && propUndoStack.length > 0) {
        redoSourceStack.push('prop');
        undoLocalProp();
        return;
      }
      if (top === 'wasm' && wasmCanUndo) {
        redoSourceStack.push('wasm');
        dispatchEvent(20);
        return;
      }
    }
    if (wasmCanUndo) {
      redoSourceStack.push('wasm');
      dispatchEvent(20);
    } else if (propUndoStack.length > 0) {
      redoSourceStack.push('prop');
      undoLocalProp();
    }
  }

  function performRedo(): void {
    if (playMode && liveRedoStack.length > 0) {
      redoLocalProp();
      return;
    }
    const wasmCanRedo = Boolean(state && (state.canRedo || (state.redoCount ?? 0) > 0));
    while (redoSourceStack.length > 0) {
      const top = redoSourceStack.pop()!;
      if (top === 'prop' && propRedoStack.length > 0) {
        undoSourceStack.push('prop');
        redoLocalProp();
        return;
      }
      if (top === 'wasm' && wasmCanRedo) {
        undoSourceStack.push('wasm');
        dispatchEvent(21);
        return;
      }
    }
    if (wasmCanRedo) {
      undoSourceStack.push('wasm');
      dispatchEvent(21);
    } else if (propRedoStack.length > 0) {
      undoSourceStack.push('prop');
      redoLocalProp();
    }
  }

  function undoLocalProp(): void {
    if (playMode && liveUndoStack.length > 0) {
      const entry = liveUndoStack.pop()!;
      liveRedoStack.push(entry);
      if (entry.kind === 'spawn') {
        void deleteLivePart(entry.partId, false);
      } else if (entry.kind === 'update' && entry.prev) {
        void updateLivePart(entry.partId, entry.prev, false);
      } else if (entry.kind === 'delete' && entry.prev) {
        void spawnLivePart({ ...(entry.prev as Record<string, unknown>), recordUndo: false });
      }
      return;
    }
    const entry = propUndoStack.pop();
    if (!entry) return;
    propRedoStack.push(entry);
    let rec = propOverlayStore.get(entry.id);
    if (!rec) {
      rec = {};
      propOverlayStore.set(entry.id, rec);
    }
    if (entry.prev === undefined) delete rec[entry.key];
    else rec[entry.key] = entry.prev;
    sceneOverlayVersion++;
    viewportDirty = true;
    localPlaceDirty = true;
    renderDocTabs();
    if (state) renderProperties(state, true);
    syncQabUndoRedoButtons();
  }

  function redoLocalProp(): void {
    if (playMode && liveRedoStack.length > 0) {
      const entry = liveRedoStack.pop()!;
      liveUndoStack.push(entry);
      if (entry.kind === 'spawn' && entry.next) {
        void spawnLivePart({ ...(entry.next as Record<string, unknown>), recordUndo: false });
      } else if (entry.kind === 'update' && entry.next) {
        void updateLivePart(entry.partId, entry.next, false);
      } else if (entry.kind === 'delete') {
        void deleteLivePart(entry.partId, false);
      }
      return;
    }
    const entry = propRedoStack.pop();
    if (!entry) return;
    propUndoStack.push(entry);
    let rec = propOverlayStore.get(entry.id);
    if (!rec) {
      rec = {};
      propOverlayStore.set(entry.id, rec);
    }
    rec[entry.key] = entry.next;
    sceneOverlayVersion++;
    viewportDirty = true;
    localPlaceDirty = true;
    renderDocTabs();
    if (state) renderProperties(state, true);
    syncQabUndoRedoButtons();
  }

  function parseHexColor(raw: string): { r: number; g: number; b: number; a?: number } | null {
    const rgbMatch = raw.trim().match(/^\[?\s*(\d{1,3})\s*,\s*(\d{1,3})\s*,\s*(\d{1,3})\s*\]?$/);
    if (rgbMatch) {
      const clamp = (n: number) => Math.max(0, Math.min(255, n));
      return {
        r: clamp(Number(rgbMatch[1])),
        g: clamp(Number(rgbMatch[2])),
        b: clamp(Number(rgbMatch[3])),
      };
    }
    const s = raw.trim().replace(/^#/, '');
    if (/^[0-9a-fA-F]{6}$/.test(s)) {
      return {
        r: parseInt(s.slice(0, 2), 16),
        g: parseInt(s.slice(2, 4), 16),
        b: parseInt(s.slice(4, 6), 16),
      };
    }
    if (/^[0-9a-fA-F]{8}$/.test(s)) {
      return {
        r: parseInt(s.slice(0, 2), 16),
        g: parseInt(s.slice(2, 4), 16),
        b: parseInt(s.slice(4, 6), 16),
        a: parseInt(s.slice(6, 8), 16),
      };
    }
    return null;
  }

  function formatColor3Rgb(raw: string): string {
    const p = parseHexColor(raw);
    return p ? `${p.r}, ${p.g}, ${p.b}` : '163, 162, 165';
  }

  function parseStrictNumber(raw: string, min: number, max: number): number | null {
    const trimmed = raw.trim();
    if (!trimmed || !/^[+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?$/.test(trimmed)) return null;
    const n = Number(trimmed);
    if (!Number.isFinite(n)) return null;
    return Math.max(min, Math.min(max, n));
  }

  function parseVec2(raw: string, min = -100000, max = 100000): [number, number] | null {
    const parts = raw.split(/[\s,]+/).filter(Boolean);
    if (parts.length !== 2) return null;
    const a = parseStrictNumber(parts[0], min, max);
    const b = parseStrictNumber(parts[1], min, max);
    if (a === null || b === null) return null;
    return [a, b];
  }

  function parseCFrame6(raw: string): [number, number, number, number, number, number] | null {
    const parts = raw.split(/[\s,]+/).filter(Boolean);
    if (parts.length !== 6 && parts.length !== 3) return null;
    const nums: number[] = [];
    for (let i = 0; i < parts.length; i++) {
      const bound = i < 3 ? 100000 : 360;
      const n = parseStrictNumber(parts[i], -bound, bound);
      if (n === null) return null;
      nums.push(n);
    }
    while (nums.length < 6) nums.push(0);
    return nums as [number, number, number, number, number, number];
  }

  function hsvToRgb(h: number, s: number, v: number): { r: number; g: number; b: number } {
    const c = v * s;
    const x = c * (1 - Math.abs(((h / 60) % 2) - 1));
    const m = v - c;
    let r1 = 0, g1 = 0, b1 = 0;
    if (h < 60) [r1, g1, b1] = [c, x, 0];
    else if (h < 120) [r1, g1, b1] = [x, c, 0];
    else if (h < 180) [r1, g1, b1] = [0, c, x];
    else if (h < 240) [r1, g1, b1] = [0, x, c];
    else if (h < 300) [r1, g1, b1] = [x, 0, c];
    else [r1, g1, b1] = [c, 0, x];
    return {
      r: Math.round((r1 + m) * 255),
      g: Math.round((g1 + m) * 255),
      b: Math.round((b1 + m) * 255),
    };
  }

  function rgbToHsv(r: number, g: number, b: number): { h: number; s: number; v: number } {
    const rn = r / 255, gn = g / 255, bn = b / 255;
    const max = Math.max(rn, gn, bn);
    const min = Math.min(rn, gn, bn);
    const d = max - min;
    let h = 0;
    if (d !== 0) {
      if (max === rn) h = 60 * (((gn - bn) / d) % 6);
      else if (max === gn) h = 60 * ((bn - rn) / d + 2);
      else h = 60 * ((rn - gn) / d + 4);
    }
    if (h < 0) h += 360;
    const s = max === 0 ? 0 : d / max;
    return { h, s, v: max };
  }

  let activeSpectrumPop: HTMLElement | null = null;
  function closeSpectrumColorPicker(): void {
    if (activeSpectrumPop) {
      activeSpectrumPop.remove();
      activeSpectrumPop = null;
    }
  }

  function openSpectrumColorPicker(
    anchorEl: HTMLElement,
    initialHex: string,
    onApply: (r: number, g: number, b: number, a?: number) => void,
  ): void {
    closeSpectrumColorPicker();
    const parsed = parseHexColor(initialHex) || { r: 163, g: 162, b: 165 };
    let hsv = rgbToHsv(parsed.r, parsed.g, parsed.b);

    const pop = document.createElement('div');
    pop.className = 'st-spectrum-pop';
    pop.dataset.spectrumPicker = '1';
    const rect = anchorEl.getBoundingClientRect();
    pop.style.left = `${Math.max(8, Math.min(window.innerWidth - 236, Math.round(rect.left - 180)))}px`;
    pop.style.top = `${Math.max(8, Math.min(window.innerHeight - 280, Math.round(rect.bottom + 4)))}px`;

    pop.innerHTML = `
      <div style="display:flex;align-items:center;justify-content:space-between;font-weight:600">
        <span>Color Picker</span>
        <button type="button" class="st-doctab-close" data-sp-close="1" title="Close"><img class="st-doctab-close-img" src="/studio-icons/shared_close.png" width="10" height="10" alt="" draggable="false" /></button>
      </div>
      <canvas class="st-spectrum-canvas" width="206" height="126"></canvas>
      <input type="range" class="st-spectrum-hue" min="0" max="359" value="${Math.round(hsv.h)}" aria-label="Hue" style="background:linear-gradient(to right,#f00,#ff0,#0f0,#0ff,#00f,#f0f,#f00)" />
      <div style="display:flex;align-items:center;gap:6px">
        <span data-sp-preview="1" style="width:22px;height:20px;border:1px solid var(--st-input-border);border-radius:2px;background:${rgbToHex(parsed.r, parsed.g, parsed.b)};flex:0 0 22px"></span>
        <input type="text" class="st-prop-input st-prop-hex-input" data-sp-hex="1" value="${rgbToHex(parsed.r, parsed.g, parsed.b)}" placeholder="#RRGGBB" style="border:1px solid var(--st-input-border)" />
      </div>
      <div class="st-spectrum-swatches">
        ${BRICK_COLOR_PRESETS.map((c) => `<button type="button" class="st-spectrum-sw" data-sp-sw="${c.hex}" title="${escapeHtml(c.name)}" style="background:${c.hex}"></button>`).join('')}
      </div>
    `;

    const svCanvas = pop.querySelector('.st-spectrum-canvas') as HTMLCanvasElement;
    const hueSlider = pop.querySelector('.st-spectrum-hue') as HTMLInputElement;
    const hexInput = pop.querySelector('[data-sp-hex]') as HTMLInputElement;
    const previewEl = pop.querySelector('[data-sp-preview]') as HTMLElement;

    const drawSv = () => {
      const ctx = svCanvas.getContext('2d');
      if (!ctx) return;
      const w = svCanvas.width;
      const h = svCanvas.height;
      const pure = hsvToRgb(hsv.h, 1, 1);
      ctx.fillStyle = `rgb(${pure.r},${pure.g},${pure.b})`;
      ctx.fillRect(0, 0, w, h);
      const gradW = ctx.createLinearGradient(0, 0, w, 0);
      gradW.addColorStop(0, '#ffffff');
      gradW.addColorStop(1, 'rgba(255,255,255,0)');
      ctx.fillStyle = gradW;
      ctx.fillRect(0, 0, w, h);
      const gradB = ctx.createLinearGradient(0, 0, 0, h);
      gradB.addColorStop(0, 'rgba(0,0,0,0)');
      gradB.addColorStop(1, '#000000');
      ctx.fillStyle = gradB;
      ctx.fillRect(0, 0, w, h);
      const cx = Math.round(hsv.s * w);
      const cy = Math.round((1 - hsv.v) * h);
      ctx.beginPath();
      ctx.arc(cx, cy, 5, 0, Math.PI * 2);
      ctx.strokeStyle = '#ffffff';
      ctx.lineWidth = 2;
      ctx.stroke();
      ctx.beginPath();
      ctx.arc(cx, cy, 6, 0, Math.PI * 2);
      ctx.strokeStyle = '#000000';
      ctx.lineWidth = 1;
      ctx.stroke();
    };

    const emitCurrent = () => {
      const rgb = hsvToRgb(hsv.h, hsv.s, hsv.v);
      const hex = rgbToHex(rgb.r, rgb.g, rgb.b);
      previewEl.style.background = hex;
      hexInput.value = hex;
      onApply(rgb.r, rgb.g, rgb.b);
    };

    let draggingSv = false;
    const pickSv = (ev: MouseEvent) => {
      const r = svCanvas.getBoundingClientRect();
      hsv.s = Math.max(0, Math.min(1, (ev.clientX - r.left) / Math.max(1, r.width)));
      hsv.v = Math.max(0, Math.min(1, 1 - (ev.clientY - r.top) / Math.max(1, r.height)));
      drawSv();
      emitCurrent();
    };
    svCanvas.addEventListener('mousedown', (ev) => {
      draggingSv = true;
      pickSv(ev);
    });
    const onWinMove = (ev: MouseEvent) => {
      if (draggingSv) pickSv(ev);
    };
    const onWinUp = () => {
      draggingSv = false;
    };
    window.addEventListener('mousemove', onWinMove);
    window.addEventListener('mouseup', onWinUp);

    hueSlider.addEventListener('input', () => {
      hsv.h = Number(hueSlider.value) || 0;
      drawSv();
      emitCurrent();
    });

    const applyHexField = () => {
      const p = parseHexColor(hexInput.value);
      if (p) {
        hsv = rgbToHsv(p.r, p.g, p.b);
        hueSlider.value = String(Math.round(hsv.h));
        previewEl.style.background = rgbToHex(p.r, p.g, p.b);
        drawSv();
        onApply(p.r, p.g, p.b, p.a);
      } else {
        const cur = hsvToRgb(hsv.h, hsv.s, hsv.v);
        hexInput.value = rgbToHex(cur.r, cur.g, cur.b);
      }
    };
    hexInput.addEventListener('keydown', (ev) => {
      if (ev.key === 'Enter') {
        ev.preventDefault();
        applyHexField();
      }
    });
    hexInput.addEventListener('blur', applyHexField);

    pop.querySelectorAll<HTMLButtonElement>('[data-sp-sw]').forEach((sw) => {
      sw.addEventListener('click', () => {
        const p = parseHexColor(sw.dataset.spSw || '');
        if (!p) return;
        hsv = rgbToHsv(p.r, p.g, p.b);
        hueSlider.value = String(Math.round(hsv.h));
        drawSv();
        emitCurrent();
      });
    });

    const cleanup = () => {
      window.removeEventListener('mousemove', onWinMove);
      window.removeEventListener('mouseup', onWinUp);
      document.removeEventListener('mousedown', onDocDown, true);
      closeSpectrumColorPicker();
    };
    const onDocDown = (ev: MouseEvent) => {
      if (!pop.contains(ev.target as Node) && ev.target !== anchorEl) cleanup();
    };
    pop.querySelector('[data-sp-close]')?.addEventListener('click', cleanup);
    document.addEventListener('mousedown', onDocDown, true);

    drawSv();
    document.body.appendChild(pop);
    activeSpectrumPop = pop;
  }

  function schemaForInstance(className: string, isService: boolean, isBasePart: boolean): PropFieldDef[] {
    const baseData: PropFieldDef[] = [
      { key: 'Name', label: 'Name', category: 'Data', kind: isService ? 'readonly' : 'name', readOnly: isService },
      { key: 'ClassName', label: 'ClassName', category: 'Data', kind: 'readonly', readOnly: true },
      { key: 'Parent', label: 'Parent', category: 'Data', kind: 'readonly', readOnly: true },
      { key: 'Archivable', label: 'Archivable', category: 'Data', kind: 'boolean', defaultValue: true },
      { key: 'Tags', label: 'Tags', category: 'Tags', kind: 'string', defaultValue: '' },
    ];

    if (isBasePart) {
      return [
        { key: 'Color', label: 'Color', category: 'Appearance', kind: 'color3', defaultValue: '#a3a2a5' },
        { key: 'Material', label: 'Material', category: 'Appearance', kind: 'material', options: STUDIO_MATERIALS, defaultValue: 'Plastic' },
        { key: 'MaterialVariant', label: 'MaterialVariant', category: 'Appearance', kind: 'string', defaultValue: '' },
        { key: 'Transparency', label: 'Transparency', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0 },
        { key: 'Reflectance', label: 'Reflectance', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0 },
        { key: 'CastShadow', label: 'CastShadow', category: 'Appearance', kind: 'boolean', defaultValue: true },
        ...baseData,
        { key: 'Position', label: 'Position', category: 'Transform', kind: 'vector3', min: -100000, max: 100000, defaultValue: '0, 0, 0' },
        { key: 'Size', label: 'Size', category: 'Transform', kind: 'vector3', min: 0.05, max: 2048, defaultValue: '4, 1, 2' },
        { key: 'Orientation', label: 'Orientation', category: 'Transform', kind: 'vector3', min: -360, max: 360, defaultValue: '0, 0, 0' },
        { key: 'CFrame', label: 'CFrame', category: 'Transform', kind: 'cframe', defaultValue: '0, 0, 0, 0, 0, 0' },
        { key: 'Anchored', label: 'Anchored', category: 'Part', kind: 'boolean', defaultValue: true },
        { key: 'CanCollide', label: 'CanCollide', category: 'Part', kind: 'boolean', defaultValue: true },
        { key: 'CanTouch', label: 'CanTouch', category: 'Part', kind: 'boolean', defaultValue: true },
        { key: 'CanQuery', label: 'CanQuery', category: 'Part', kind: 'boolean', defaultValue: true },
        { key: 'CollisionGroup', label: 'CollisionGroup', category: 'Part', kind: 'string', defaultValue: 'Default' },
        { key: 'Locked', label: 'Locked', category: 'Part', kind: 'boolean', defaultValue: false },
        { key: 'Massless', label: 'Massless', category: 'Part', kind: 'boolean', defaultValue: false },
        { key: 'Mass', label: 'Mass', category: 'Part', kind: 'readonly', readOnly: true, defaultValue: '0.00' },
        { key: 'Shape', label: 'Shape', category: 'Part', kind: 'enum', options: ['Block', 'Ball', 'Cylinder', 'Wedge', 'CornerWedge', 'Capsule'], defaultValue: 'Block' },
        { key: 'PivotOffset', label: 'PivotOffset', category: 'Pivot', kind: 'vector3', min: -10000, max: 10000, defaultValue: '0, 0, 0' },
        { key: 'TopSurface', label: 'TopSurface', category: 'Surface', kind: 'enum', options: ['Smooth', 'Studs', 'Inlet', 'Universal', 'Weld', 'Glue', 'Hinge', 'Motor', 'SteppingMotor', 'SmoothNoOutlines'], defaultValue: 'Smooth' },
        { key: 'BottomSurface', label: 'BottomSurface', category: 'Surface', kind: 'enum', options: ['Smooth', 'Studs', 'Inlet', 'Universal', 'Weld', 'Glue', 'Hinge', 'Motor', 'SteppingMotor', 'SmoothNoOutlines'], defaultValue: 'Smooth' },
        { key: 'FrontSurface', label: 'FrontSurface', category: 'Surface', kind: 'enum', options: ['Smooth', 'Studs', 'Inlet', 'Universal', 'Weld', 'Glue', 'Hinge', 'Motor', 'SteppingMotor', 'SmoothNoOutlines'], defaultValue: 'Smooth' },
        { key: 'BackSurface', label: 'BackSurface', category: 'Surface', kind: 'enum', options: ['Smooth', 'Studs', 'Inlet', 'Universal', 'Weld', 'Glue', 'Hinge', 'Motor', 'SteppingMotor', 'SmoothNoOutlines'], defaultValue: 'Smooth' },
        { key: 'LeftSurface', label: 'LeftSurface', category: 'Surface', kind: 'enum', options: ['Smooth', 'Studs', 'Inlet', 'Universal', 'Weld', 'Glue', 'Hinge', 'Motor', 'SteppingMotor', 'SmoothNoOutlines'], defaultValue: 'Smooth' },
        { key: 'RightSurface', label: 'RightSurface', category: 'Surface', kind: 'enum', options: ['Smooth', 'Studs', 'Inlet', 'Universal', 'Weld', 'Glue', 'Hinge', 'Motor', 'SteppingMotor', 'SmoothNoOutlines'], defaultValue: 'Smooth' },
        { key: 'Face', label: 'Face', category: 'Texture / UDIM', kind: 'enum', options: ['Top', 'Bottom', 'Front', 'Back', 'Left', 'Right'], defaultValue: 'Front' },
        { key: 'Texture', label: 'Texture', category: 'Texture / UDIM', kind: 'string', defaultValue: '' },
        { key: 'UDIMTile', label: 'UDIM Tile', category: 'Texture / UDIM', kind: 'udim', min: 0, max: 99, defaultValue: 0 },
        { key: 'StudsPerTile', label: 'StudsPerTile', category: 'Texture / UDIM', kind: 'vector2', min: 0.01, max: 1024, defaultValue: '2, 2' },
      ];
    }

    if (SCRIPT_CLASSES.has(className)) {
      const rows: PropFieldDef[] = [
        ...baseData,
        { key: 'LinkedSource', label: 'LinkedSource', category: 'Data', kind: 'string', defaultValue: '' },
        { key: 'SourceLength', label: 'SourceLength', category: 'Script', kind: 'readonly', readOnly: true },
      ];
      if (className !== 'ModuleScript') {
        rows.push(
          { key: 'Enabled', label: 'Enabled', category: 'Behavior', kind: 'boolean', defaultValue: true },
          { key: 'Disabled', label: 'Disabled', category: 'Behavior', kind: 'boolean', defaultValue: false },
        );
      }
      if (className === 'Script') {
        rows.push({ key: 'RunContext', label: 'RunContext', category: 'Behavior', kind: 'enum', options: ['Legacy', 'Server', 'Client', 'Plugin'], defaultValue: 'Legacy' });
      }
      return rows;
    }

    if (className === 'Model' || className === 'Tool') {
      const rows: PropFieldDef[] = [
        ...baseData,
        { key: 'PrimaryPart', label: 'PrimaryPart', category: 'Data', kind: 'readonly', readOnly: true },
        { key: 'Position', label: 'Position', category: 'Transform', kind: 'vector3', min: -100000, max: 100000, defaultValue: '0, 0, 0' },
        { key: 'Size', label: 'Size', category: 'Transform', kind: 'readonly', readOnly: true, defaultValue: '0, 0, 0' },
      ];
      if (className === 'Model') {
        rows.push(
          { key: 'LevelOfDetail', label: 'LevelOfDetail', category: 'Behavior', kind: 'enum', options: ['Automatic', 'Disabled', 'StreamingMesh', 'SLIM'], defaultValue: 'Automatic' },
          { key: 'WorldPivot', label: 'WorldPivot', category: 'Transform', kind: 'cframe', defaultValue: '0, 0, 0, 0, 0, 0' },
          { key: 'Scale', label: 'Scale', category: 'Transform', kind: 'number', min: 0.01, max: 100, step: 0.1, defaultValue: 1 },
        );
      }
      return rows;
    }

    if (className === 'Decal' || className === 'Texture') {
      const rows: PropFieldDef[] = [
        ...baseData,
        { key: 'Color3', label: 'Color3', category: 'Appearance', kind: 'color3', defaultValue: '#ffffff' },
        { key: 'Transparency', label: 'Transparency', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0 },
        { key: 'Face', label: 'Face', category: 'Texture / UDIM', kind: 'enum', options: ['Top', 'Bottom', 'Front', 'Back', 'Left', 'Right'], defaultValue: 'Front' },
        { key: 'Texture', label: 'Texture', category: 'Texture / UDIM', kind: 'string', defaultValue: '' },
        { key: 'UDIMTile', label: 'UDIM Tile', category: 'Texture / UDIM', kind: 'udim', min: 0, max: 99, defaultValue: 0 },
      ];
      if (className === 'Texture') {
        rows.push({ key: 'StudsPerTile', label: 'StudsPerTile', category: 'Texture / UDIM', kind: 'vector2', min: 0.01, max: 1024, defaultValue: '2, 2' });
      }
      return rows;
    }

    if (className === 'ParticleEmitter') {
      return [
        ...baseData,
        { key: 'Color', label: 'Color', category: 'Appearance', kind: 'color3', defaultValue: '#ffffff' },
        { key: 'Texture', label: 'Texture', category: 'Texture / UDIM', kind: 'string', defaultValue: '' },
        { key: 'UDIMTile', label: 'UDIM Tile', category: 'Texture / UDIM', kind: 'udim', min: 0, max: 99, defaultValue: 0 },
        { key: 'Lifetime', label: 'Lifetime', category: 'Emission', kind: 'numberRange', min: 0, max: 100, defaultValue: [5, 10] },
        { key: 'Speed', label: 'Speed', category: 'Emission', kind: 'numberRange', min: 0, max: 500, defaultValue: [5, 5] },
        { key: 'Rate', label: 'Rate', category: 'Emission', kind: 'number', min: 0, max: 500, step: 1, defaultValue: 20 },
        { key: 'LightEmission', label: 'LightEmission', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0 },
        { key: 'Enabled', label: 'Enabled', category: 'Emission', kind: 'boolean', defaultValue: true },
      ];
    }

    if (className === 'Sound') {
      return [
        ...baseData,
        { key: 'SoundId', label: 'SoundId', category: 'Sound', kind: 'string', defaultValue: '' },
        { key: 'Volume', label: 'Volume', category: 'Sound', kind: 'number', min: 0, max: 10, step: 0.1, defaultValue: 0.5 },
        { key: 'PlaybackSpeed', label: 'PlaybackSpeed', category: 'Sound', kind: 'number', min: 0, max: 20, step: 0.1, defaultValue: 1 },
        { key: 'TimeRange', label: 'TimeRange', category: 'Sound', kind: 'numberRange', min: 0, max: 3600, defaultValue: [0, 10] },
        { key: 'Looped', label: 'Looped', category: 'Sound', kind: 'boolean', defaultValue: false },
        { key: 'Playing', label: 'Playing', category: 'Sound', kind: 'boolean', defaultValue: false },
        { key: 'RollOffMode', label: 'RollOffMode', category: 'Sound', kind: 'enum', options: ['Inverse', 'InverseTapered', 'Linear', 'LinearSquare'], defaultValue: 'Inverse' },
      ];
    }

    if (className === 'PointLight' || className === 'SpotLight' || className === 'SurfaceLight') {
      const rows: PropFieldDef[] = [
        ...baseData,
        { key: 'Color', label: 'Color', category: 'Appearance', kind: 'color3', defaultValue: '#ffffff' },
        { key: 'Brightness', label: 'Brightness', category: 'Appearance', kind: 'number', min: 0, max: 40, step: 0.1, defaultValue: 1 },
        { key: 'Range', label: 'Range', category: 'Appearance', kind: 'number', min: 0, max: 60, step: 1, defaultValue: 8 },
        { key: 'Enabled', label: 'Enabled', category: 'Appearance', kind: 'boolean', defaultValue: true },
        { key: 'Shadows', label: 'Shadows', category: 'Appearance', kind: 'boolean', defaultValue: false },
      ];
      if (className === 'SpotLight' || className === 'SurfaceLight') {
        rows.push(
          { key: 'Angle', label: 'Angle', category: 'Appearance', kind: 'number', min: 0, max: 180, step: 1, defaultValue: 90 },
          { key: 'Face', label: 'Face', category: 'Appearance', kind: 'enum', options: ['Top', 'Bottom', 'Front', 'Back', 'Left', 'Right'], defaultValue: 'Front' },
        );
      }
      return rows;
    }

    if (className === 'Lighting') {
      return [
        ...baseData,
        { key: 'Ambient', label: 'Ambient', category: 'Appearance', kind: 'color3', defaultValue: '#464646' },
        { key: 'OutdoorAmbient', label: 'OutdoorAmbient', category: 'Appearance', kind: 'color3', defaultValue: '#808080' },
        { key: 'Brightness', label: 'Brightness', category: 'Appearance', kind: 'number', min: 0, max: 10, step: 0.1, defaultValue: 2 },
        { key: 'ClockTime', label: 'ClockTime', category: 'Data', kind: 'number', min: 0, max: 24, step: 0.25, defaultValue: 14 },
        { key: 'GeographicLatitude', label: 'GeographicLatitude', category: 'Data', kind: 'number', min: -90, max: 90, step: 1, defaultValue: 41.73 },
        { key: 'GlobalShadows', label: 'GlobalShadows', category: 'Appearance', kind: 'boolean', defaultValue: true },
        { key: 'ShadowSoftness', label: 'ShadowSoftness', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, defaultValue: 0.5 },
        { key: 'Technology', label: 'Technology', category: 'Appearance', kind: 'enum', options: ['Legacy', 'Voxel', 'Compatibility', 'ShadowMap', 'Future', 'Unified'], defaultValue: 'ShadowMap' },
        { key: 'ExposureCompensation', label: 'ExposureCompensation', category: 'Exposure', kind: 'number', min: -3, max: 3, step: 0.1, defaultValue: 0 },
        { key: 'EnvironmentDiffuseScale', label: 'EnvironmentDiffuseScale', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, defaultValue: 0 },
        { key: 'EnvironmentSpecularScale', label: 'EnvironmentSpecularScale', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, defaultValue: 0 },
        { key: 'FogColor', label: 'FogColor', category: 'Fog', kind: 'color3', defaultValue: '#c0c0c0' },
        { key: 'FogStart', label: 'FogStart', category: 'Fog', kind: 'number', min: 0, max: 100000, step: 10, defaultValue: 0 },
        { key: 'FogEnd', label: 'FogEnd', category: 'Fog', kind: 'number', min: 0, max: 100000, step: 10, defaultValue: 100000 },
      ];
    }

    if (className === 'SoundService') {
      return [
        ...baseData,
        {
          key: 'AmbientReverb',
          label: 'AmbientReverb',
          category: 'Audio',
          kind: 'enum',
          options: [
            'NoReverb', 'GenericReverb', 'PaddedCell', 'Room', 'Bathroom', 'LivingRoom', 'StoneRoom',
            'Auditorium', 'ConcertHall', 'Cave', 'Arena', 'Hangar', 'CarpettedHallway', 'Hallway',
            'StoneCorridor', 'Alley', 'Forest', 'City', 'Mountains', 'Quarry', 'Plain', 'ParkingLot',
            'SewerPipe', 'UnderWater',
          ],
          defaultValue: 'NoReverb',
        },
        { key: 'RespectFilteringEnabled', label: 'RespectFilteringEnabled', category: 'Behavior', kind: 'boolean', defaultValue: true },
      ];
    }

    if (className === 'AudioPlayer') {
      return [
        ...baseData,
        { key: 'Asset', label: 'Asset', category: 'Audio', kind: 'string', defaultValue: '' },
        { key: 'Volume', label: 'Volume', category: 'Audio', kind: 'number', min: 0, max: 10, step: 0.1, defaultValue: 1 },
        { key: 'PlaybackSpeed', label: 'PlaybackSpeed', category: 'Audio', kind: 'number', min: 0, max: 20, step: 0.1, defaultValue: 1 },
        { key: 'Looping', label: 'Looping', category: 'Audio', kind: 'boolean', defaultValue: false },
        { key: 'AutoLoad', label: 'AutoLoad', category: 'Audio', kind: 'boolean', defaultValue: true },
      ];
    }

    if (className === 'Wire') {
      return [
        ...baseData,
        { key: 'SourceName', label: 'SourceName', category: 'Data', kind: 'string', defaultValue: '' },
        { key: 'TargetName', label: 'TargetName', category: 'Data', kind: 'string', defaultValue: '' },
      ];
    }

    if (className === 'StyleRule') {
      return [
        ...baseData,
        { key: 'Selector', label: 'Selector', category: 'Data', kind: 'string', defaultValue: '' },
        { key: 'Priority', label: 'Priority', category: 'Data', kind: 'number', min: -1000, max: 1000, step: 1, defaultValue: 1 },
      ];
    }

    if (className === 'StyleDerive' || className === 'StyleLink') {
      return [
        ...baseData,
        { key: 'Priority', label: 'Priority', category: 'Data', kind: 'number', min: -1000, max: 1000, step: 1, defaultValue: 1 },
      ];
    }

    if (className === 'MaterialVariant') {
      return [
        ...baseData,
        { key: 'BaseMaterial', label: 'BaseMaterial', category: 'Appearance', kind: 'material', options: STUDIO_MATERIALS, defaultValue: 'Plastic' },
        { key: 'ColorMap', label: 'ColorMap', category: 'Appearance', kind: 'string', defaultValue: '' },
        { key: 'MetalnessMap', label: 'MetalnessMap', category: 'Appearance', kind: 'string', defaultValue: '' },
        { key: 'NormalMap', label: 'NormalMap', category: 'Appearance', kind: 'string', defaultValue: '' },
        { key: 'RoughnessMap', label: 'RoughnessMap', category: 'Appearance', kind: 'string', defaultValue: '' },
        { key: 'StudsPerTile', label: 'StudsPerTile', category: 'Appearance', kind: 'number', min: 0.1, max: 1024, step: 0.5, defaultValue: 10 },
      ];
    }

    if (className === 'Team') {
      return [
        ...baseData,
        { key: 'AutoAssignable', label: 'AutoAssignable', category: 'Behavior', kind: 'boolean', defaultValue: true },
        { key: 'TeamColor', label: 'TeamColor', category: 'Appearance', kind: 'color3', defaultValue: '#0d69ac' },
      ];
    }

    if (className === 'Clouds') {
      return [
        ...baseData,
        { key: 'Enabled', label: 'Enabled', category: 'Appearance', kind: 'boolean', defaultValue: true },
        { key: 'Cover', label: 'Cover', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0.5 },
        { key: 'Density', label: 'Density', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0.7 },
        { key: 'Color', label: 'Color', category: 'Appearance', kind: 'color3', defaultValue: '#ffffff' },
      ];
    }

    if (className === 'Highlight') {
      return [
        ...baseData,
        { key: 'Enabled', label: 'Enabled', category: 'Appearance', kind: 'boolean', defaultValue: true },
        { key: 'DepthMode', label: 'DepthMode', category: 'Appearance', kind: 'enum', options: ['AlwaysOnTop', 'Occluded'], defaultValue: 'AlwaysOnTop' },
        { key: 'FillColor', label: 'FillColor', category: 'Appearance', kind: 'color3', defaultValue: '#ff0000' },
        { key: 'FillTransparency', label: 'FillTransparency', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0.5 },
        { key: 'OutlineColor', label: 'OutlineColor', category: 'Appearance', kind: 'color3', defaultValue: '#ffffff' },
        { key: 'OutlineTransparency', label: 'OutlineTransparency', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0 },
      ];
    }

    if (className === 'SelectionBox' || className === 'SelectionSphere' || className === 'SurfaceSelection') {
      const rows: PropFieldDef[] = [
        ...baseData,
        { key: 'Visible', label: 'Visible', category: 'Appearance', kind: 'boolean', defaultValue: true },
        { key: 'Color3', label: 'Color3', category: 'Appearance', kind: 'color3', defaultValue: '#00a2ff' },
        { key: 'Transparency', label: 'Transparency', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0 },
        { key: 'SurfaceColor3', label: 'SurfaceColor3', category: 'Appearance', kind: 'color3', defaultValue: '#0d69ac' },
        { key: 'SurfaceTransparency', label: 'SurfaceTransparency', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 1 },
      ];
      if (className === 'SelectionBox') {
        rows.push({ key: 'LineThickness', label: 'LineThickness', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.01, defaultValue: 0.15 });
      }
      if (className === 'SurfaceSelection') {
        rows.push({ key: 'TargetSurface', label: 'TargetSurface', category: 'Data', kind: 'enum', options: ['Top', 'Bottom', 'Front', 'Back', 'Left', 'Right'], defaultValue: 'Front' });
      }
      return rows;
    }

    if (className === 'WrapLayer' || className === 'WrapTarget') {
      const rows: PropFieldDef[] = [
        ...baseData,
        { key: 'CageMeshId', label: 'CageMeshId', category: 'Appearance', kind: 'string', defaultValue: '' },
        { key: 'CageOrigin', label: 'CageOrigin', category: 'Transform', kind: 'cframe', defaultValue: '0, 0, 0, 0, 0, 0' },
        { key: 'ImportOrigin', label: 'ImportOrigin', category: 'Transform', kind: 'cframe', defaultValue: '0, 0, 0, 0, 0, 0' },
        { key: 'Stiffness', label: 'Stiffness', category: 'Behavior', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0 },
      ];
      if (className === 'WrapLayer') {
        rows.push(
          { key: 'Enabled', label: 'Enabled', category: 'Behavior', kind: 'boolean', defaultValue: true },
          { key: 'Order', label: 'Order', category: 'Appearance', kind: 'number', min: 0, max: 100, step: 1, defaultValue: 1 },
          { key: 'ReferenceMeshId', label: 'ReferenceMeshId', category: 'Appearance', kind: 'string', defaultValue: '' },
        );
      }
      return rows;
    }

    if (className === 'TextChatService') {
      return [
        ...baseData,
        { key: 'ChatVersion', label: 'ChatVersion', category: 'Behavior', kind: 'enum', options: ['LegacyChatService', 'TextChatService'], defaultValue: 'TextChatService' },
        { key: 'CreateDefaultTextChannels', label: 'CreateDefaultTextChannels', category: 'Behavior', kind: 'boolean', defaultValue: true },
        { key: 'CreateDefaultCommands', label: 'CreateDefaultCommands', category: 'Behavior', kind: 'boolean', defaultValue: true },
      ];
    }

    if (className === 'TextChannel') {
      return [
        ...baseData,
        { key: 'DirectChatRequester', label: 'DirectChatRequester', category: 'Data', kind: 'readonly', readOnly: true, defaultValue: '(nil)' },
      ];
    }

    if (className === 'TextChatCommand') {
      return [
        ...baseData,
        { key: 'Enabled', label: 'Enabled', category: 'Behavior', kind: 'boolean', defaultValue: true },
        { key: 'PrimaryAlias', label: 'PrimaryAlias', category: 'Data', kind: 'string', defaultValue: '' },
        { key: 'SecondaryAlias', label: 'SecondaryAlias', category: 'Data', kind: 'string', defaultValue: '' },
      ];
    }

    if (className === 'Atmosphere') {
      return [
        ...baseData,
        { key: 'Density', label: 'Density', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0.3 },
        { key: 'Offset', label: 'Offset', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0.25 },
        { key: 'Color', label: 'Color', category: 'Appearance', kind: 'color3', defaultValue: '#c7b8aa' },
        { key: 'Decay', label: 'Decay', category: 'Appearance', kind: 'color3', defaultValue: '#6a7180' },
        { key: 'Glare', label: 'Glare', category: 'Appearance', kind: 'number', min: 0, max: 10, step: 0.1, defaultValue: 0 },
        { key: 'Haze', label: 'Haze', category: 'Appearance', kind: 'number', min: 0, max: 10, step: 0.1, defaultValue: 0 },
      ];
    }

    if (className === 'BloomEffect') {
      return [
        ...baseData,
        { key: 'Enabled', label: 'Enabled', category: 'State', kind: 'boolean', defaultValue: true },
        { key: 'Intensity', label: 'Intensity', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 1 },
        { key: 'Size', label: 'Size', category: 'Appearance', kind: 'number', min: 0, max: 56, step: 1, defaultValue: 24 },
        { key: 'Threshold', label: 'Threshold', category: 'Appearance', kind: 'number', min: 0, max: 4, step: 0.05, defaultValue: 2 },
      ];
    }

    if (className === 'BlurEffect') {
      return [
        ...baseData,
        { key: 'Enabled', label: 'Enabled', category: 'State', kind: 'boolean', defaultValue: true },
        { key: 'Size', label: 'Size', category: 'Appearance', kind: 'number', min: 0, max: 56, step: 1, defaultValue: 24 },
      ];
    }

    if (className === 'ColorCorrectionEffect') {
      return [
        ...baseData,
        { key: 'Enabled', label: 'Enabled', category: 'State', kind: 'boolean', defaultValue: true },
        { key: 'Brightness', label: 'Brightness', category: 'Appearance', kind: 'number', min: -1, max: 1, step: 0.05, slider: true, defaultValue: 0 },
        { key: 'Contrast', label: 'Contrast', category: 'Appearance', kind: 'number', min: -1, max: 1, step: 0.05, slider: true, defaultValue: 0 },
        { key: 'Saturation', label: 'Saturation', category: 'Appearance', kind: 'number', min: -1, max: 1, step: 0.05, slider: true, defaultValue: 0 },
        { key: 'TintColor', label: 'TintColor', category: 'Appearance', kind: 'color3', defaultValue: '#ffffff' },
      ];
    }

    if (className === 'ColorGradingEffect') {
      return [
        ...baseData,
        { key: 'Enabled', label: 'Enabled', category: 'State', kind: 'boolean', defaultValue: true },
        { key: 'TonemapperPreset', label: 'TonemapperPreset', category: 'Appearance', kind: 'enum', options: ['Default', 'Retro'], defaultValue: 'Default' },
      ];
    }

    if (className === 'DepthOfFieldEffect') {
      return [
        ...baseData,
        { key: 'Enabled', label: 'Enabled', category: 'State', kind: 'boolean', defaultValue: true },
        { key: 'FocusDistance', label: 'FocusDistance', category: 'Appearance', kind: 'number', min: 0, max: 200, step: 1, defaultValue: 0.05 },
        { key: 'InFocusRadius', label: 'InFocusRadius', category: 'Appearance', kind: 'number', min: 0, max: 50, step: 1, defaultValue: 30 },
        { key: 'NearIntensity', label: 'NearIntensity', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0.75 },
        { key: 'FarIntensity', label: 'FarIntensity', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0.1 },
      ];
    }

    if (className === 'SunRaysEffect') {
      return [
        ...baseData,
        { key: 'Enabled', label: 'Enabled', category: 'State', kind: 'boolean', defaultValue: true },
        { key: 'Intensity', label: 'Intensity', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0.01 },
        { key: 'Spread', label: 'Spread', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0.1 },
      ];
    }

    if (className === 'Sky') {
      return [
        ...baseData,
        { key: 'CelestialBodiesShown', label: 'CelestialBodiesShown', category: 'Appearance', kind: 'boolean', defaultValue: true },
        { key: 'StarCount', label: 'StarCount', category: 'Appearance', kind: 'number', min: 0, max: 5000, step: 100, defaultValue: 3000 },
        { key: 'SunAngularSize', label: 'SunAngularSize', category: 'Appearance', kind: 'number', min: 0, max: 60, step: 1, defaultValue: 21 },
        { key: 'MoonAngularSize', label: 'MoonAngularSize', category: 'Appearance', kind: 'number', min: 0, max: 60, step: 1, defaultValue: 11 },
      ];
    }

    if (className === 'FileMesh' || className === 'SpecialMesh') {
      const rows: PropFieldDef[] = [
        ...baseData,
        { key: 'MeshId', label: 'MeshId', category: 'Data', kind: 'string', defaultValue: '' },
        { key: 'TextureId', label: 'TextureId', category: 'Data', kind: 'string', defaultValue: '' },
        { key: 'Scale', label: 'Scale', category: 'Data', kind: 'vector3', min: -10000, max: 10000, defaultValue: '1, 1, 1' },
        { key: 'Offset', label: 'Offset', category: 'Data', kind: 'vector3', min: -10000, max: 10000, defaultValue: '0, 0, 0' },
        { key: 'VertexColor', label: 'VertexColor', category: 'Data', kind: 'vector3', min: 0, max: 10, defaultValue: '1, 1, 1' },
      ];
      if (className === 'SpecialMesh') {
        rows.push({
          key: 'MeshType',
          label: 'MeshType',
          category: 'Data',
          kind: 'enum',
          options: ['Head', 'Torso', 'Wedge', 'Sphere', 'Cylinder', 'FileMesh', 'Brick', 'Prism', 'Pyramid', 'ParallelRamp', 'RightAngleRamp', 'CornerWedge'],
          defaultValue: 'Head',
        });
      }
      return rows;
    }

    if (className === 'Shirt' || className === 'Pants' || className === 'ShirtGraphic') {
      const templateKey = className === 'Shirt' ? 'ShirtTemplate' : className === 'Pants' ? 'PantsTemplate' : 'Graphic';
      return [
        ...baseData,
        { key: templateKey, label: templateKey, category: 'Appearance', kind: 'string', defaultValue: '' },
        { key: 'Color3', label: 'Color3', category: 'Appearance', kind: 'color3', defaultValue: '#ffffff' },
      ];
    }

    if (className === 'Workspace') {
      return [
        ...baseData,
        { key: 'Gravity', label: 'Gravity', category: 'Data', kind: 'number', min: 0, max: 1000, step: 0.2, defaultValue: 196.2 },
        { key: 'FallenPartsDestroyHeight', label: 'FallenPartsDestroyHeight', category: 'Behavior', kind: 'number', min: -50000, max: 0, step: 10, defaultValue: -500 },
        { key: 'StreamingEnabled', label: 'StreamingEnabled', category: 'Streaming', kind: 'boolean', defaultValue: true },
      ];
    }

    if (className === 'Terrain') {
      return [
        ...baseData,
        { key: 'WaterColor', label: 'WaterColor', category: 'Appearance', kind: 'color3', defaultValue: '#0c545b' },
        { key: 'WaterReflectance', label: 'WaterReflectance', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 1 },
        { key: 'WaterTransparency', label: 'WaterTransparency', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0.3 },
        { key: 'WaterWaveSize', label: 'WaterWaveSize', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0.15 },
        { key: 'WaterWaveSpeed', label: 'WaterWaveSpeed', category: 'Appearance', kind: 'number', min: 0, max: 100, step: 1, defaultValue: 10 },
        { key: 'Decoration', label: 'Decoration', category: 'Appearance', kind: 'boolean', defaultValue: false },
      ];
    }

    if (className === 'Camera') {
      return [
        ...baseData,
        { key: 'FieldOfView', label: 'FieldOfView', category: 'Data', kind: 'number', min: 1, max: 120, step: 1, defaultValue: 70 },
        { key: 'CameraType', label: 'CameraType', category: 'Data', kind: 'enum', options: ['Fixed', 'Attach', 'Watch', 'Track', 'Follow', 'Custom', 'Scriptable', 'Orbital'], defaultValue: 'Custom' },
        { key: 'CFrame', label: 'CFrame', category: 'Data', kind: 'cframe', defaultValue: '0, 10, 20, 0, 0, 0' },
        { key: 'ZoomDistance', label: 'ZoomDistance', category: 'Data', kind: 'numberRange', min: 0.5, max: 400, defaultValue: [0.5, 128] },
      ];
    }

    if (className === 'ProximityPrompt') {
      return [
        ...baseData,
        { key: 'Enabled', label: 'Enabled', category: 'Behavior', kind: 'boolean', defaultValue: true },
        { key: 'ActionText', label: 'ActionText', category: 'Data', kind: 'string', defaultValue: 'Interact' },
        { key: 'ObjectText', label: 'ObjectText', category: 'Data', kind: 'string', defaultValue: '' },
        { key: 'KeyboardKeyCode', label: 'KeyboardKeyCode', category: 'Behavior', kind: 'string', defaultValue: 'E' },
        { key: 'HoldDuration', label: 'HoldDuration', category: 'Behavior', kind: 'number', min: 0, max: 30, step: 0.1, defaultValue: 0 },
        { key: 'MaxActivationDistance', label: 'MaxActivationDistance', category: 'Behavior', kind: 'number', min: 0, max: 100, step: 1, defaultValue: 10 },
        { key: 'RequiresLineOfSight', label: 'RequiresLineOfSight', category: 'Behavior', kind: 'boolean', defaultValue: true },
      ];
    }

    if (className === 'ClickDetector') {
      return [
        ...baseData,
        { key: 'MaxActivationDistance', label: 'MaxActivationDistance', category: 'Behavior', kind: 'number', min: 0, max: 1000, step: 1, defaultValue: 32 },
        { key: 'CursorIcon', label: 'CursorIcon', category: 'Appearance', kind: 'string', defaultValue: '' },
      ];
    }

    if (className === 'Attachment') {
      return [
        ...baseData,
        { key: 'Visible', label: 'Visible', category: 'Appearance', kind: 'boolean', defaultValue: false },
        { key: 'Position', label: 'Position', category: 'Transform', kind: 'vector3', min: -100000, max: 100000, defaultValue: '0, 0, 0' },
        { key: 'Orientation', label: 'Orientation', category: 'Transform', kind: 'vector3', min: -360, max: 360, defaultValue: '0, 0, 0' },
        { key: 'CFrame', label: 'CFrame', category: 'Transform', kind: 'cframe', defaultValue: '0, 0, 0, 0, 0, 0' },
      ];
    }

    if (className === 'BillboardGui' || className === 'SurfaceGui') {
      const rows: PropFieldDef[] = [
        ...baseData,
        { key: 'Enabled', label: 'Enabled', category: 'Data', kind: 'boolean', defaultValue: true },
        { key: 'AlwaysOnTop', label: 'AlwaysOnTop', category: 'Data', kind: 'boolean', defaultValue: false },
        { key: 'LightInfluence', label: 'LightInfluence', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0 },
        { key: 'MaxDistance', label: 'MaxDistance', category: 'Behavior', kind: 'number', min: 0, max: 10000, step: 10, defaultValue: 0 },
      ];
      if (className === 'BillboardGui') {
        rows.push(
          { key: 'Size', label: 'Size', category: 'Data', kind: 'vector2', min: 0, max: 10000, defaultValue: '200, 50' },
          { key: 'StudsOffset', label: 'StudsOffset', category: 'Data', kind: 'vector3', min: -1000, max: 1000, defaultValue: '0, 0, 0' },
        );
      } else {
        rows.push(
          { key: 'Face', label: 'Face', category: 'Data', kind: 'enum', options: ['Top', 'Bottom', 'Front', 'Back', 'Left', 'Right'], defaultValue: 'Front' },
          { key: 'CanvasSize', label: 'CanvasSize', category: 'Data', kind: 'vector2', min: 1, max: 10000, defaultValue: '800, 600' },
          { key: 'SizingMode', label: 'SizingMode', category: 'Data', kind: 'enum', options: ['FixedSize', 'PixelsPerStud'], defaultValue: 'PixelsPerStud' },
        );
      }
      return rows;
    }

    if (
      className === 'Frame' ||
      className === 'ScrollingFrame' ||
      className === 'CanvasGroup' ||
      className === 'ViewportFrame' ||
      className === 'TextLabel' ||
      className === 'TextButton' ||
      className === 'TextBox' ||
      className === 'ImageLabel' ||
      className === 'ImageButton' ||
      className === 'ScreenGui'
    ) {
      const rows: PropFieldDef[] = [...baseData];
      if (className === 'ScreenGui') {
        rows.push(
          { key: 'Enabled', label: 'Enabled', category: 'Data', kind: 'boolean', defaultValue: true },
          { key: 'ResetOnSpawn', label: 'ResetOnSpawn', category: 'Behavior', kind: 'boolean', defaultValue: true },
          { key: 'DisplayOrder', label: 'DisplayOrder', category: 'Data', kind: 'number', min: -1000, max: 1000, step: 1, defaultValue: 0 },
        );
        return rows;
      }
      rows.push(
        { key: 'BackgroundColor3', label: 'BackgroundColor3', category: 'Appearance', kind: 'color3', defaultValue: '#ffffff' },
        { key: 'BackgroundTransparency', label: 'BackgroundTransparency', category: 'Appearance', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0 },
        { key: 'Position', label: 'Position', category: 'Data', kind: 'vector2', min: -10000, max: 10000, defaultValue: '0, 0' },
        { key: 'Size', label: 'Size', category: 'Data', kind: 'vector2', min: 0, max: 10000, defaultValue: '100, 100' },
        { key: 'Visible', label: 'Visible', category: 'Data', kind: 'boolean', defaultValue: true },
        { key: 'ZIndex', label: 'ZIndex', category: 'Data', kind: 'number', min: -1000, max: 1000, step: 1, defaultValue: 1 },
      );
      if (className === 'TextLabel' || className === 'TextButton' || className === 'TextBox') {
        rows.push(
          { key: 'Text', label: 'Text', category: 'Text', kind: 'string', defaultValue: className },
          { key: 'TextColor3', label: 'TextColor3', category: 'Text', kind: 'color3', defaultValue: '#1b2a35' },
          { key: 'TextSize', label: 'TextSize', category: 'Text', kind: 'number', min: 1, max: 100, step: 1, defaultValue: 14 },
        );
      }
      if (className === 'ImageLabel' || className === 'ImageButton') {
        rows.push(
          { key: 'Image', label: 'Image', category: 'Image', kind: 'string', defaultValue: '' },
          { key: 'ImageColor3', label: 'ImageColor3', category: 'Image', kind: 'color3', defaultValue: '#ffffff' },
          { key: 'ImageTransparency', label: 'ImageTransparency', category: 'Image', kind: 'number', min: 0, max: 1, step: 0.05, slider: true, defaultValue: 0 },
        );
      }
      return rows;
    }

    return baseData;
  }

  function getDescendantParts(st: StudioUiState, rootId: number): StudioPart[] {
    const childrenByParent = new Map<number, number[]>();
    for (const n of st.explorer || []) {
      const list = childrenByParent.get(n.parentId) || [];
      list.push(n.id);
      childrenByParent.set(n.parentId, list);
    }
    const visited = new Set<number>([rootId]);
    const stack = [rootId];
    while (stack.length > 0) {
      const cur = stack.pop()!;
      const kids = childrenByParent.get(cur);
      if (!kids) continue;
      for (const kid of kids) {
        if (!visited.has(kid)) {
          visited.add(kid);
          stack.push(kid);
        }
      }
    }
    return (st.parts || []).filter((p) => visited.has(p.id));
  }

  function computePartsBounds(parts: StudioPart[]): { cx: number; cy: number; cz: number; sx: number; sy: number; sz: number } {
    if (parts.length === 0) return { cx: 0, cy: 0, cz: 0, sx: 0, sy: 0, sz: 0 };
    let minX = Infinity, minY = Infinity, minZ = Infinity;
    let maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity;
    for (const p of parts) {
      const hx = (Number(p.sx) || 0) * 0.5;
      const hy = (Number(p.sy) || 0) * 0.5;
      const hz = (Number(p.sz) || 0) * 0.5;
      if (p.x - hx < minX) minX = p.x - hx;
      if (p.y - hy < minY) minY = p.y - hy;
      if (p.z - hz < minZ) minZ = p.z - hz;
      if (p.x + hx > maxX) maxX = p.x + hx;
      if (p.y + hy > maxY) maxY = p.y + hy;
      if (p.z + hz > maxZ) maxZ = p.z + hz;
    }
    return {
      cx: (minX + maxX) * 0.5,
      cy: (minY + maxY) * 0.5,
      cz: (minZ + maxZ) * 0.5,
      sx: Math.max(0, maxX - minX),
      sy: Math.max(0, maxY - minY),
      sz: Math.max(0, maxZ - minZ),
    };
  }

  function renderProperties(st: StudioUiState, force = false): void {
    const effectiveSelId =
      st.selectedId > 0
        ? st.selectedId
        : !playMode && selectedIds.size === 1
          ? Array.from(selectedIds)[0]
          : 0;
    const selKeyNow = `${playMode ? 1 : 0}|${selectedLiveNodeKey || ''}|${selectedLivePartId ?? ''}|${effectiveSelId}|${Array.from(selectedIds).sort((a, b) => a - b).join(',')}`;
    const selChanged = selKeyNow !== lastPropsSelKey;
    const activeEl = document.activeElement;
    const editingInput =
      activeEl instanceof HTMLElement &&
      propsBody.contains(activeEl) &&
      (activeEl.tagName === 'INPUT' || activeEl.tagName === 'SELECT' || activeEl.tagName === 'TEXTAREA');
    if (!force && !selChanged && editingInput) return;
    const prevScrollTop = propsBody.scrollTop;
    const selPartForCache = (st.parts || []).find((p) => p.id === effectiveSelId);
    const selNodeForCache = (st.explorer || []).find((n) => n.id === effectiveSelId);
    const containerPartsForCache =
      !selPartForCache && (selNodeForCache?.className === 'Model' || selNodeForCache?.className === 'Tool')
        ? getDescendantParts(st, effectiveSelId)
        : [];
    const liveSelPartForCache =
      playMode && selectedLivePartId !== null
        ? liveDynParts.find((p) => p.id === selectedLivePartId) ?? null
        : null;
    const liveSelPlayerForCache =
      playMode && selectedLiveNodeKey !== null
        ? (() => {
            const pKey = selectedLiveNodeKey.split(':')[1] || '';
            return livePlayers.find(
              (p, idx) => String(p.accountId || p.sessionId || p.slot || `${p.label}-${idx}`) === pKey,
            ) ?? null;
          })()
        : null;
    const propsKey = JSON.stringify({
      selKeyNow,
      overlay: sceneOverlayVersion,
      theme: st.theme,
      filter: propFilterText,
      collapsed: Array.from(collapsedPropCats).sort(),
      node: selNodeForCache ? [selNodeForCache.name, selNodeForCache.className, selNodeForCache.parentId] : null,
      part: selPartForCache
        ? [
            selPartForCache.name,
            selPartForCache.x, selPartForCache.y, selPartForCache.z,
            selPartForCache.sx, selPartForCache.sy, selPartForCache.sz,
            selPartForCache.rx, selPartForCache.ry, selPartForCache.rz,
            selPartForCache.r, selPartForCache.g, selPartForCache.b,
            selPartForCache.material,
            selPartForCache.anchored,
            selPartForCache.canCollide,
            selPartForCache.transparency,
            selPartForCache.reflectance,
            selPartForCache.castShadow,
            selPartForCache.massless,
            selPartForCache.shape,
            selPartForCache.collisionGroup,
            selPartForCache.archivable,
            selPartForCache.canTouch,
            selPartForCache.canQuery,
            selPartForCache.topSurface,
            selPartForCache.bottomSurface,
            selPartForCache.frontSurface,
            selPartForCache.backSurface,
            selPartForCache.leftSurface,
            selPartForCache.rightSurface,
            selPartForCache.pivotOffset,
            selPartForCache.mass,
            selPartForCache.tags,
            selPartForCache.materialVariant,
            Boolean(selPartForCache.locked) || lockedPartIds.has(selPartForCache.id),
          ]
        : null,
      cparts: containerPartsForCache.map((p) => [p.id, p.name, p.x, p.y, p.z, p.sx, p.sy, p.sz]),
      props: st.properties,
      playMode,
      liveLen: playMode ? liveDynParts.length + livePlayers.length : 0,
      livePart: liveSelPartForCache
        ? [
            liveSelPartForCache.id,
            liveSelPartForCache.name,
            liveSelPartForCache.className,
            liveSelPartForCache.x, liveSelPartForCache.y, liveSelPartForCache.z,
            liveSelPartForCache.sx, liveSelPartForCache.sy, liveSelPartForCache.sz,
            liveSelPartForCache.r, liveSelPartForCache.g, liveSelPartForCache.b,
            liveSelPartForCache.anchored,
            liveSelPartForCache.canCollide,
            liveSelPartForCache.material || 'Plastic',
            liveSelPartForCache.transparency ?? 0,
          ]
        : null,
      livePlayer: liveSelPlayerForCache
        ? [
            selectedLiveNodeKey,
            liveSelPlayerForCache.label,
            liveSelPlayerForCache.x,
            liveSelPlayerForCache.y,
            liveSelPlayerForCache.z,
            liveSelPlayerForCache.equippedTool,
          ]
        : null,
    });
    if (!force && !selChanged && propsKey === lastPropsKey && propsBody.children.length > 0) return;
    lastPropsSelKey = selKeyNow;
    lastPropsKey = propsKey;
    if (playMode && selectedLiveNodeKey !== null) {
      const parts = selectedLiveNodeKey.split(':');
      const kind = parts[0];
      const pKey = parts[1] || '';
      const sub = parts[2] || '';
      const player = livePlayers.find(
        (p, idx) => String(p.accountId || p.sessionId || p.slot || `${p.label}-${idx}`) === pKey,
      );
      if (player) {
        const posStr = `${fmtNum(player.x)}, ${fmtNum(player.y)}, ${fmtNum(player.z)}`;
        const mkRow = (k: string, v: string) =>
          `<div class="st-prop-row"><div class="st-prop-key">${escapeHtml(k)}</div><div class="st-prop-val"><span class="st-prop-readonly" data-prop-readonly="true" aria-readonly="true">${escapeHtml(v)}</span></div></div>`;
        if (kind === 'player' && !sub) {
          propsBody.innerHTML =
            `<div class="st-prop-cat">Data</div>` +
            mkRow('Name', player.label) +
            mkRow('ClassName', 'Player') +
            mkRow('Parent', 'Players') +
            mkRow('UserId', String(player.accountId ?? 0)) +
            mkRow('EquippedTool', player.equippedTool || 'None');
          return;
        }
        if (kind === 'char' && !sub) {
          propsBody.innerHTML =
            `<div class="st-prop-cat">Data</div>` +
            mkRow('Name', player.label) +
            mkRow('ClassName', 'Model') +
            mkRow('Parent', 'Workspace') +
            mkRow('Position', posStr) +
            mkRow('EquippedTool', player.equippedTool || 'None');
          return;
        }
        if (sub === 'Humanoid') {
          propsBody.innerHTML =
            `<div class="st-prop-cat">Data</div>` +
            mkRow('Name', 'Humanoid') +
            mkRow('ClassName', 'Humanoid') +
            mkRow('Parent', player.label) +
            mkRow('Health', '100') +
            mkRow('MaxHealth', '100') +
            mkRow('WalkSpeed', '16');
          return;
        }
        if (sub === 'Tool') {
          propsBody.innerHTML =
            `<div class="st-prop-cat">Data</div>` +
            mkRow('Name', player.equippedTool || 'Tool') +
            mkRow('ClassName', 'Tool') +
            mkRow('Parent', player.label) +
            mkRow('Equipped', 'true');
          return;
        }
        propsBody.innerHTML =
          `<div class="st-prop-cat">Data</div>` +
          mkRow('Name', sub || player.label) +
          mkRow('ClassName', kind === 'player' ? sub : 'Part') +
          mkRow('Parent', player.label) +
          (kind === 'char' ? mkRow('Position', posStr) : '');
        return;
      }
      selectedLiveNodeKey = null;
    }

    if (playMode && selectedLivePartId !== null) {
      const live = liveDynParts.find((p) => p.id === selectedLivePartId);
      if (live) {
        const propsTitleEl = dockProperties.querySelector('.st-dock-titlebar > span');
        if (propsTitleEl) {
          propsTitleEl.textContent = 'Properties';
          propsTitleEl.setAttribute('title', `Properties - ${live.className || 'Part'} "${live.name}"`);
        }
        if (propsTitlebarEl) {
          const liveCls = live.className || 'Part';
          const iconHtml = classSpriteHtml(liveCls, live.name, 'st-props-tb-icon');
          propsTitlebarEl.innerHTML = `${iconHtml}<span class="st-props-tb-title">${escapeHtml(live.name)}</span><span class="st-props-tb-cls">${escapeHtml(liveCls)}</span>`;
        }
        const hex = rgbToHex(live.r, live.g, live.b);
        const posStr = `${fmtNum(live.x)}, ${fmtNum(live.y)}, ${fmtNum(live.z)}`;
        const sizeStr = `${fmtNum(live.sx)}, ${fmtNum(live.sy)}, ${fmtNum(live.sz)}`;
        const curMat = live.material || 'Plastic';
        const curTrans = Math.max(0, Math.min(1, Number(live.transparency ?? 0) || 0));
        const matOpts = STUDIO_MATERIALS.map(
          (m) => `<option value="${escapeHtml(m)}"${m === curMat ? ' selected' : ''}>${escapeHtml(m)}</option>`,
        ).join('');
        propsBody.innerHTML = `
          <div class="st-prop-cat">Data</div>
          <div class="st-prop-row"><div class="st-prop-key">Name</div><div class="st-prop-val"><input class="st-prop-input" data-live-prop-name="1" value="${escapeHtml(live.name)}" /></div></div>
          <div class="st-prop-row"><div class="st-prop-key">ClassName</div><div class="st-prop-val"><span class="st-prop-readonly" data-prop-readonly="true" aria-readonly="true">${escapeHtml(live.className || 'Part')}</span></div></div>
          <div class="st-prop-row"><div class="st-prop-key">Parent</div><div class="st-prop-val"><span class="st-prop-readonly" data-prop-readonly="true" aria-readonly="true">Workspace</span></div></div>
          <div class="st-prop-row"><div class="st-prop-key">Position</div><div class="st-prop-val"><input class="st-prop-input" data-live-prop-vec="pos" value="${escapeHtml(posStr)}" /></div></div>
          <div class="st-prop-row"><div class="st-prop-key">Size</div><div class="st-prop-val"><input class="st-prop-input" data-live-prop-vec="size" value="${escapeHtml(sizeStr)}" /></div></div>
          <div class="st-prop-row"><div class="st-prop-key">Color</div><div class="st-prop-val"><div class="st-prop-color-row"><button type="button" class="st-prop-swatch-btn" id="st-live-prop-swatch"><span style="background:${hex}"></span></button><input class="st-prop-input st-prop-hex-input" id="st-live-prop-hex" value="${hex}" /></div></div></div>
          <div class="st-prop-row"><div class="st-prop-key">Material</div><div class="st-prop-val"><select class="st-prop-select" id="st-live-prop-material">${matOpts}</select></div></div>
          <div class="st-prop-row"><div class="st-prop-key">Transparency</div><div class="st-prop-val"><input type="number" min="0" max="1" step="0.05" class="st-prop-input" id="st-live-prop-transparency" value="${curTrans.toFixed(2)}" /></div></div>
          <div class="st-prop-row"><div class="st-prop-key">Anchored</div><div class="st-prop-val"><input type="checkbox" id="st-live-prop-anchored"${live.anchored ? ' checked' : ''} /></div></div>
          <div class="st-prop-row"><div class="st-prop-key">CanCollide</div><div class="st-prop-val"><input type="checkbox" id="st-live-prop-collide"${live.canCollide ? ' checked' : ''} /></div></div>
        `;
        const lid = live.id;
        propsBody.querySelector('[data-live-prop-name]')?.addEventListener('change', (ev) => {
          const val = (ev.target as HTMLInputElement).value.trim();
          if (val) void updateLivePart(lid, { name: val });
        });
        propsBody.querySelector('[data-live-prop-vec="pos"]')?.addEventListener('change', (ev) => {
          const v = parseVec3((ev.target as HTMLInputElement).value);
          if (v) void updateLivePart(lid, { x: v[0], y: v[1], z: v[2] });
        });
        propsBody.querySelector('[data-live-prop-vec="size"]')?.addEventListener('change', (ev) => {
          const v = parseVec3((ev.target as HTMLInputElement).value);
          if (v) {
            void updateLivePart(lid, {
              sx: Math.max(0.05, v[0]),
              sy: Math.max(0.05, v[1]),
              sz: Math.max(0.05, v[2]),
            });
          }
        });
        const liveHexEl = document.getElementById('st-live-prop-hex') as HTMLInputElement | null;
        const applyLiveHex = () => {
          if (!liveHexEl) return;
          const p = parseHexColor(liveHexEl.value);
          if (p) void updateLivePart(lid, { r: p.r, g: p.g, b: p.b });
          else liveHexEl.value = hex;
        };
        liveHexEl?.addEventListener('keydown', (ev) => {
          if (ev.key === 'Enter') { ev.preventDefault(); applyLiveHex(); }
        });
        liveHexEl?.addEventListener('blur', applyLiveHex);
        document.getElementById('st-live-prop-swatch')?.addEventListener('click', (ev) => {
          openSpectrumColorPicker(ev.currentTarget as HTMLElement, hex, (r, g, b) => {
            void updateLivePart(lid, { r, g, b });
          });
        });
        document.getElementById('st-live-prop-material')?.addEventListener('change', (ev) => {
          const mat = (ev.target as HTMLSelectElement).value;
          if (mat) void updateLivePart(lid, { material: mat });
        });
        document.getElementById('st-live-prop-transparency')?.addEventListener('change', (ev) => {
          const t = Number((ev.target as HTMLInputElement).value);
          if (Number.isFinite(t)) void updateLivePart(lid, { transparency: Math.max(0, Math.min(1, t)) });
        });
        document.getElementById('st-live-prop-anchored')?.addEventListener('change', (ev) => {
          void updateLivePart(lid, { anchored: (ev.target as HTMLInputElement).checked });
        });
        document.getElementById('st-live-prop-collide')?.addEventListener('change', (ev) => {
          void updateLivePart(lid, { canCollide: (ev.target as HTMLInputElement).checked });
        });
        return;
      }
      selectedLivePartId = null;
    }

    const selPart = (st.parts || []).find((p) => p.id === effectiveSelId);
    const selNode = (st.explorer || []).find((n) => n.id === effectiveSelId);
    if (!selPart && !selNode) {
      const propsTitleEl = dockProperties.querySelector('.st-dock-titlebar > span');
      if (propsTitleEl) {
        propsTitleEl.textContent = 'Properties';
        propsTitleEl.setAttribute('title', 'Properties');
      }
      if (propsTitlebarEl) {
        propsTitlebarEl.innerHTML = `<span class="st-props-tb-title">No selection</span>`;
      }
      propsBody.innerHTML = '<div class="st-tb-empty">Select an instance in Explorer or the 3D viewport.</div>';
      return;
    }

    const selId = effectiveSelId;
    const className = selPart?.className || selNode?.className || 'Instance';
    const selDisplayName = selPart?.name || selNode?.name || className;
    const propsTitleEl = dockProperties.querySelector('.st-dock-titlebar > span');
    if (propsTitleEl) {
      let tipTitle = 'Properties';
      if (selectedIds.size > 1) {
        tipTitle = `Properties (${selectedIds.size} selected)`;
      } else if (
        className !== 'Instance' &&
        className !== 'Workspace' &&
        className !== 'DataModel' &&
        selDisplayName !== 'Workspace' &&
        (selPart || selNode)
      ) {
        tipTitle = `Properties - ${className} "${selDisplayName}"`;
      }
      propsTitleEl.textContent = 'Properties';
      propsTitleEl.setAttribute('title', tipTitle);
    }
    const isService = selId < 100;
    const isBasePart =
      BASE_PART_CLASSES.has(className) ||
      (Boolean(selPart) &&
        !SCRIPT_CLASSES.has(className) &&
        !isService &&
        className !== 'Model' &&
        className !== 'Tool' &&
        className !== 'Folder' &&
        className !== 'Decal' &&
        className !== 'Texture' &&
        className !== 'Sound' &&
        className !== 'ParticleEmitter' &&
        className !== 'PointLight' &&
        className !== 'SpotLight' &&
        className !== 'SurfaceLight' &&
        className !== 'Lighting');
    const parentNode = selNode ? (st.explorer || []).find((n) => n.id === selNode.parentId) : undefined;
    const parentName = parentNode ? parentNode.name : isService ? 'DataModel' : 'Workspace';

    const selParts =
      selectedIds.size > 1
        ? (st.parts || []).filter((p) => selectedIds.has(p.id))
        : selPart
          ? [selPart]
          : [];
    const isMultiParts = selParts.length > 1;
    const allSame = <T,>(arr: T[]): boolean => arr.length > 0 && arr.every((v) => v === arr[0]);
    const selNodes =
      selectedIds.size > 1
        ? (st.explorer || []).filter((n) => selectedIds.has(n.id))
        : selNode
          ? [selNode]
          : [];
    const isMultiNodes = selNodes.length > 1;
    const mixedMap: Record<string, boolean> = {
      Name: isMultiParts && !allSame(selParts.map((p) => p.name)),
      ClassName: isMultiNodes && !allSame(selNodes.map((n) => n.className)),
      Parent: isMultiNodes && !allSame(selNodes.map((n) => n.parentId)),
      Color: isMultiParts && !allSame(selParts.map((p) => `${p.r},${p.g},${p.b}`)),
      Material: isMultiParts && !allSame(selParts.map((p) => p.material || 'Plastic')),
      MaterialVariant: isMultiParts && !allSame(selParts.map((p) => p.materialVariant || '')),
      Anchored: isMultiParts && !allSame(selParts.map((p) => Boolean(p.anchored))),
      CanCollide: isMultiParts && !allSame(selParts.map((p) => Boolean(p.canCollide))),
      CanTouch: isMultiParts && !allSame(selParts.map((p) => (p.canTouch ?? true))),
      CanQuery: isMultiParts && !allSame(selParts.map((p) => (p.canQuery ?? true))),
      CastShadow: isMultiParts && !allSame(selParts.map((p) => (p.castShadow ?? true))),
      Massless: isMultiParts && !allSame(selParts.map((p) => Boolean(p.massless))),
      Archivable: isMultiParts && !allSame(selParts.map((p) => (p.archivable ?? true))),
      Shape: isMultiParts && !allSame(selParts.map((p) => p.shape || 'Block')),
      TopSurface: isMultiParts && !allSame(selParts.map((p) => p.topSurface || 'Smooth')),
      BottomSurface: isMultiParts && !allSame(selParts.map((p) => p.bottomSurface || 'Smooth')),
      FrontSurface: isMultiParts && !allSame(selParts.map((p) => p.frontSurface || 'Smooth')),
      BackSurface: isMultiParts && !allSame(selParts.map((p) => p.backSurface || 'Smooth')),
      LeftSurface: isMultiParts && !allSame(selParts.map((p) => p.leftSurface || 'Smooth')),
      RightSurface: isMultiParts && !allSame(selParts.map((p) => p.rightSurface || 'Smooth')),
      PivotOffset: isMultiParts && !allSame(selParts.map((p) => (Array.isArray(p.pivotOffset) ? p.pivotOffset.map((n) => fmtNum(n)).join(', ') : '0, 0, 0'))),
      Tags: isMultiParts && !allSame(selParts.map((p) => (Array.isArray(p.tags) ? p.tags.join(',') : ''))),
      CollisionGroup: isMultiParts && !allSame(selParts.map((p) => p.collisionGroup || 'Default')),
      Locked: isMultiParts && !allSame(selParts.map((p) => Boolean(p.locked) || lockedPartIds.has(p.id))),
      Transparency: isMultiParts && !allSame(selParts.map((p) => (Number(p.transparency ?? 0) || 0).toFixed(2))),
      Reflectance: isMultiParts && !allSame(selParts.map((p) => (Number(p.reflectance ?? getOverlayProp(p.id, 'Reflectance', 0)) || 0).toFixed(2))),
      Position: isMultiParts && !allSame(selParts.map((p) => `${fmtNum(p.x)}, ${fmtNum(p.y)}, ${fmtNum(p.z)}`)),
      Size: isMultiParts && !allSame(selParts.map((p) => `${fmtNum(p.sx)}, ${fmtNum(p.sy)}, ${fmtNum(p.sz)}`)),
      Orientation: isMultiParts && !allSame(selParts.map((p) => `${fmtNum(p.rx ?? 0)}, ${fmtNum(p.ry ?? 0)}, ${fmtNum(p.rz ?? 0)}`)),
    };

    const wasmPropMap = new Map<string, string>();
    for (const wp of st.properties || []) wasmPropMap.set(wp.name, wp.value);

    const fields = schemaForInstance(className, isService, isBasePart);
    const filterQ = propFilterText.trim().toLowerCase();
    const visibleFields = filterQ
      ? fields.filter((f) => f.label.toLowerCase().includes(filterQ) || f.category.toLowerCase().includes(filterQ))
      : fields;

    const getFieldVal = (f: PropFieldDef): unknown => {
      if (f.key === 'Name') return selPart ? selPart.name : selNode ? selNode.name : wasmPropMap.get('Name') || '';
      if (f.key === 'ClassName') return className;
      if (f.key === 'Parent') return parentName;
      if (f.key === 'SourceLength') {
        const src = scriptSourceStore.get(selId) ?? defaultScriptSource(className);
        return `${src.length} chars (${src.split('\n').length} lines)`;
      }
      if (f.key === 'PrimaryPart') {
        const descParts = getDescendantParts(st, selId).filter((p) => p.id !== selId);
        return descParts.length > 0 ? descParts[0].name : '(none)';
      }
      if (!selPart && (className === 'Model' || className === 'Tool')) {
        const descParts = getDescendantParts(st, selId);
        const bounds = computePartsBounds(descParts);
        if (f.key === 'Position') return `${fmtNum(bounds.cx)}, ${fmtNum(bounds.cy)}, ${fmtNum(bounds.cz)}`;
        if (f.key === 'Size') return `${fmtNum(bounds.sx)}, ${fmtNum(bounds.sy)}, ${fmtNum(bounds.sz)}`;
      }
      if (selPart) {
        if (f.key === 'Color') return rgbToHex(selPart.r, selPart.g, selPart.b);
        if (f.key === 'Material') return selPart.material || 'Plastic';
        if (f.key === 'MaterialVariant') return selPart.materialVariant ?? String(getOverlayProp(selPart.id, 'MaterialVariant', ''));
        if (f.key === 'Transparency') return Math.max(0, Math.min(1, Number(selPart.transparency ?? 0) || 0));
        if (f.key === 'Reflectance') return Math.max(0, Math.min(1, Number(selPart.reflectance ?? getOverlayProp(selPart.id, 'Reflectance', 0)) || 0));
        if (f.key === 'CastShadow') return selPart.castShadow !== undefined ? Boolean(selPart.castShadow) : Boolean(getOverlayProp(selPart.id, 'CastShadow', true));
        if (f.key === 'Massless') return selPart.massless !== undefined ? Boolean(selPart.massless) : Boolean(getOverlayProp(selPart.id, 'Massless', false));
        if (f.key === 'Shape') return selPart.shape || String(getOverlayProp(selPart.id, 'Shape', 'Block'));
        if (f.key === 'TopSurface') return selPart.topSurface || String(getOverlayProp(selPart.id, 'TopSurface', 'Smooth'));
        if (f.key === 'BottomSurface') return selPart.bottomSurface || String(getOverlayProp(selPart.id, 'BottomSurface', 'Smooth'));
        if (f.key === 'FrontSurface') return selPart.frontSurface || String(getOverlayProp(selPart.id, 'FrontSurface', 'Smooth'));
        if (f.key === 'BackSurface') return selPart.backSurface || String(getOverlayProp(selPart.id, 'BackSurface', 'Smooth'));
        if (f.key === 'LeftSurface') return selPart.leftSurface || String(getOverlayProp(selPart.id, 'LeftSurface', 'Smooth'));
        if (f.key === 'RightSurface') return selPart.rightSurface || String(getOverlayProp(selPart.id, 'RightSurface', 'Smooth'));
        if (f.key === 'Mass') return wasmPropMap.get('Mass') ?? (selPart.mass !== undefined ? selPart.mass.toFixed(2) : '0.00');
        if (f.key === 'Tags') return Array.isArray(selPart.tags) ? selPart.tags.join(', ') : (wasmPropMap.get('Tags') ?? '');
        if (f.key === 'PivotOffset') {
          return Array.isArray(selPart.pivotOffset) && selPart.pivotOffset.length >= 3
            ? `${fmtNum(selPart.pivotOffset[0])}, ${fmtNum(selPart.pivotOffset[1])}, ${fmtNum(selPart.pivotOffset[2])}`
            : String(getOverlayProp(selPart.id, 'PivotOffset', '0, 0, 0'));
        }
        if (f.key === 'CollisionGroup') return selPart.collisionGroup || String(getOverlayProp(selPart.id, 'CollisionGroup', 'Default'));
        if (f.key === 'Archivable') return selPart.archivable !== undefined ? Boolean(selPart.archivable) : Boolean(getOverlayProp(selPart.id, 'Archivable', true));
        if (f.key === 'CanTouch') return selPart.canTouch !== undefined ? Boolean(selPart.canTouch) : Boolean(getOverlayProp(selPart.id, 'CanTouch', true));
        if (f.key === 'CanQuery') return selPart.canQuery !== undefined ? Boolean(selPart.canQuery) : Boolean(getOverlayProp(selPart.id, 'CanQuery', true));
        if (f.key === 'Anchored') return Boolean(selPart.anchored);
        if (f.key === 'CanCollide') return Boolean(selPart.canCollide);
        if (f.key === 'Locked') return Boolean(selPart.locked) || lockedPartIds.has(selPart.id);
        if (f.key === 'Position') return `${fmtNum(selPart.x)}, ${fmtNum(selPart.y)}, ${fmtNum(selPart.z)}`;
        if (f.key === 'Size') return `${fmtNum(selPart.sx)}, ${fmtNum(selPart.sy)}, ${fmtNum(selPart.sz)}`;
        if (f.key === 'Orientation') return `${fmtNum(selPart.rx ?? 0)}, ${fmtNum(selPart.ry ?? 0)}, ${fmtNum(selPart.rz ?? 0)}`;
        if (f.key === 'CFrame') {
          return `${fmtNum(selPart.x)}, ${fmtNum(selPart.y)}, ${fmtNum(selPart.z)}, ${fmtNum(selPart.rx ?? 0)}, ${fmtNum(selPart.ry ?? 0)}, ${fmtNum(selPart.rz ?? 0)}`;
        }
      }
      if (f.key === 'Texture' && wasmPropMap.has('Texture')) return wasmPropMap.get('Texture');
      if (f.key === 'SoundId' && wasmPropMap.has('SoundId')) return wasmPropMap.get('SoundId');
      return getOverlayProp(selId, f.key, f.defaultValue ?? '');
    };

    const categories: string[] = [];
    const byCat = new Map<string, PropFieldDef[]>();
    for (const f of visibleFields) {
      if (!byCat.has(f.category)) {
        categories.push(f.category);
        byCat.set(f.category, []);
      }
      byCat.get(f.category)!.push(f);
    }

    const renderRow = (f: PropFieldDef): string => {
      const val = getFieldVal(f);
      const isMixed = Boolean(mixedMap[f.key]);
      const ph = isMixed ? ' placeholder="(mixed)"' : '';

      if (playMode || f.readOnly || f.kind === 'readonly') {
        const displayVal = isMixed ? '(mixed)' : f.kind === 'boolean' ? (val ? 'true' : 'false') : String(val);
        return `<div class="st-prop-row" data-prop-key="${escapeHtml(f.key)}"><div class="st-prop-key" title="${escapeHtml(f.label)}">${escapeHtml(f.label)}</div><div class="st-prop-val"><span class="st-prop-readonly" data-prop-readonly="true" aria-readonly="true" title="Read-only${playMode ? ' during Play' : ''}">${escapeHtml(displayVal)}</span></div></div>`;
      }

      if (f.kind === 'color3') {
        const hex = typeof val === 'string' && parseHexColor(val) ? val : '#a3a2a5';
        const rgbLabel = formatColor3Rgb(hex);
        const swBg = isMixed ? 'linear-gradient(135deg,#888 50%,#ccc 50%)' : hex;
        return `<div class="st-prop-row" data-prop-key="${escapeHtml(f.key)}"><div class="st-prop-key" title="${escapeHtml(f.label)}">${escapeHtml(f.label)}</div><div class="st-prop-val"><div class="st-prop-color-row"><button type="button" class="st-prop-swatch-btn" data-prop-color-btn="${escapeHtml(f.key)}" title="Open Color Picker"><span style="background:${swBg}"></span></button><input type="text" class="st-prop-input st-prop-hex-input" data-prop-hex="${escapeHtml(f.key)}" value="${isMixed ? '' : escapeHtml(rgbLabel)}"${ph || ' placeholder="R, G, B"'} aria-label="${escapeHtml(f.label)} RGB" /></div></div></div>`;
      }

      if (f.kind === 'material' || f.kind === 'enum') {
        const opts = f.options || STUDIO_MATERIALS;
        const cur = String(val || opts[0] || '');
        const optsHtml = (isMixed ? `<option value="" selected>(mixed)</option>` : '') +
          opts.map((o) => `<option value="${escapeHtml(o)}"${!isMixed && o === cur ? ' selected' : ''}>${escapeHtml(o)}</option>`).join('');
        return `<div class="st-prop-row" data-prop-key="${escapeHtml(f.key)}"><div class="st-prop-key" title="${escapeHtml(f.label)}">${escapeHtml(f.label)}</div><div class="st-prop-val"><select class="st-prop-select" data-prop-enum="${escapeHtml(f.key)}" aria-label="${escapeHtml(f.label)}">${optsHtml}</select></div></div>`;
      }

      if (f.kind === 'boolean') {
        const checked = !isMixed && Boolean(val);
        return `<div class="st-prop-row" data-prop-key="${escapeHtml(f.key)}"><div class="st-prop-key" title="${escapeHtml(f.label)}">${escapeHtml(f.label)}</div><div class="st-prop-val"><input type="checkbox" data-prop-bool="${escapeHtml(f.key)}"${checked ? ' checked' : ''}${isMixed ? ' data-mixed="1"' : ''} aria-label="${escapeHtml(f.label)}" />${isMixed ? '<span style="opacity:0.7">(mixed)</span>' : ''}</div></div>`;
      }

      if (f.kind === 'number') {
        const num = Number(val) || 0;
        const min = f.min ?? -100000;
        const max = f.max ?? 100000;
        const step = f.step ?? 0.1;
        const disp = isMixed ? '' : Number.isInteger(step) ? String(Math.round(num)) : num.toFixed(2);
        if (f.slider) {
          return `<div class="st-prop-row" data-prop-key="${escapeHtml(f.key)}"><div class="st-prop-key" title="${escapeHtml(f.label)}">${escapeHtml(f.label)}</div><div class="st-prop-val" style="display:flex;align-items:center;gap:4px"><input type="range" data-prop-range="${escapeHtml(f.key)}" min="${min}" max="${max}" step="${step}" value="${num.toFixed(2)}" style="flex:1;min-width:44px" /><input type="text" inputmode="decimal" class="st-prop-input" data-prop-num="${escapeHtml(f.key)}" data-min="${min}" data-max="${max}" value="${disp}"${ph} style="width:52px" aria-label="${escapeHtml(f.label)}" /></div></div>`;
        }
        return `<div class="st-prop-row" data-prop-key="${escapeHtml(f.key)}"><div class="st-prop-key" title="${escapeHtml(f.label)}">${escapeHtml(f.label)}</div><div class="st-prop-val"><input type="text" inputmode="decimal" class="st-prop-input" data-prop-num="${escapeHtml(f.key)}" data-min="${min}" data-max="${max}" value="${disp}"${ph} aria-label="${escapeHtml(f.label)}" /></div></div>`;
      }

      if (f.kind === 'numberRange') {
        const pair = Array.isArray(val) && val.length >= 2 ? [Number(val[0]) || 0, Number(val[1]) || 0] : [0, 10];
        const min = f.min ?? 0;
        const max = f.max ?? 1000;
        return `<div class="st-prop-row" data-prop-key="${escapeHtml(f.key)}"><div class="st-prop-key" title="${escapeHtml(f.label)}">${escapeHtml(f.label)}</div><div class="st-prop-val"><div class="st-prop-range-pair"><input type="text" inputmode="decimal" class="st-prop-input" data-prop-nr-min="${escapeHtml(f.key)}" data-min="${min}" data-max="${max}" value="${fmtNum(pair[0])}" title="Min" aria-label="${escapeHtml(f.label)} Min" /><span>-</span><input type="text" inputmode="decimal" class="st-prop-input" data-prop-nr-max="${escapeHtml(f.key)}" data-min="${min}" data-max="${max}" value="${fmtNum(pair[1])}" title="Max" aria-label="${escapeHtml(f.label)} Max" /></div></div></div>`;
      }

      if (f.kind === 'udim') {
        const tile = Math.max(0, Math.min(99, Math.floor(Number(val) || 0)));
        const cells: string[] = [];
        for (let t = 0; t < 16; t++) {
          cells.push(`<button type="button" class="st-prop-udim-cell${t === tile ? ' is-active' : ''}" data-udim-cell="${t}" title="Tile ${t} (UDIM ${1001 + t})">${t}</button>`);
        }
        return `<div class="st-prop-row" data-prop-key="${escapeHtml(f.key)}"><div class="st-prop-key" title="${escapeHtml(f.label)}">${escapeHtml(f.label)}</div><div class="st-prop-val"><div class="st-prop-udim-wrap"><div class="st-prop-udim-top"><span>Tile</span><input type="text" inputmode="numeric" class="st-prop-input" data-udim-tile-input="${escapeHtml(f.key)}" value="${tile}" style="width:48px;border:1px solid var(--st-input-border)" aria-label="Tile" /><span style="color:var(--st-muted);font-size:10px">(${1001 + tile})</span></div><div class="st-prop-udim-grid" data-udim-grid="${escapeHtml(f.key)}">${cells.join('')}</div></div></div></div>`;
      }

      if (f.kind === 'vector2' || f.kind === 'vector3' || f.kind === 'cframe') {
        const isAxisVec =
          f.kind === 'vector3' ||
          f.key === 'position' ||
          f.key === 'size' ||
          f.key === 'orientation' ||
          f.key === 'pivotOffset';
        const axisBadges = isAxisVec
          ? `<span class="st-prop-vec-badges" aria-hidden="true"><span class="st-prop-vec-x">X</span><span class="st-prop-vec-y">Y</span><span class="st-prop-vec-z">Z</span></span>`
          : '';
        const dispVal = isMixed ? '' : String(val);
        return `<div class="st-prop-row" data-prop-key="${escapeHtml(f.key)}"><div class="st-prop-key" title="${escapeHtml(f.label)}">${escapeHtml(f.label)}</div><div class="st-prop-val">${axisBadges}<input type="text" class="st-prop-input" data-prop-vec-kind="${f.kind}" data-prop-vec-key="${escapeHtml(f.key)}" data-min="${f.min ?? -100000}" data-max="${f.max ?? 100000}" value="${escapeHtml(dispVal)}" title="${escapeHtml(dispVal)}"${ph} aria-label="${escapeHtml(f.label)}" /></div></div>`;
      }

      // name or string
      return `<div class="st-prop-row" data-prop-key="${escapeHtml(f.key)}"><div class="st-prop-key" title="${escapeHtml(f.label)}">${escapeHtml(f.label)}</div><div class="st-prop-val"><input type="text" class="st-prop-input" data-prop-str="${escapeHtml(f.key)}" data-is-name="${f.kind === 'name' ? '1' : '0'}" value="${isMixed ? '' : escapeHtml(String(val))}"${ph} aria-label="${escapeHtml(f.label)}" /></div></div>`;
    };

    const headerSuffix = selectedIds.size > 1 ? ` (${selectedIds.size} selected)` : '';
    const themeKey = st.theme === 'dark' ? 'dark' : 'light';
    if (propsTitlebarEl) {
      const iconHtml = classSpriteHtml(className, selNode?.icon || '', 'st-props-tb-icon');
      const displayTarget = selNode || selPart;
      if (selectedIds.size > 1) {
        propsTitlebarEl.innerHTML = `${iconHtml}<span class="st-props-tb-title">${selectedIds.size} selected</span>`;
      } else if (displayTarget) {
        const targetId = displayTarget.id;
        const targetName = displayTarget.name;
        const showClassSuffix = className && className !== targetName;
        propsTitlebarEl.innerHTML = `${iconHtml}<input type="text" class="st-props-tb-name" id="st-props-tb-name" value="${escapeHtml(targetName)}" aria-label="Selected instance name" />${showClassSuffix ? `<span class="st-props-tb-cls">${escapeHtml(className)}</span>` : ''}`;
        const tbNameInp = document.getElementById('st-props-tb-name') as HTMLInputElement | null;
        tbNameInp?.addEventListener('change', () => {
          const nextName = tbNameInp.value.trim();
          if (nextName && nextName !== targetName) {
            dispatchEvent(16, targetId, nextName);
          }
        });
      } else {
        propsTitlebarEl.innerHTML = `<span class="st-props-tb-title">No selection</span>`;
      }
    }
    const filteredCategories = categories.filter((cat) => {
      if (activePropsTab === 'all') return true;
      const cl = cat.toLowerCase();
      if (activePropsTab === 'appearance') return cl.includes('appear') || cl.includes('light') || cl.includes('material') || cl.includes('color');
      if (activePropsTab === 'data') return cl.includes('data') || cl.includes('behavior') || cl.includes('part') || cl.includes('collision') || cl.includes('physics');
      if (activePropsTab === 'transform') return cl.includes('transform') || cl.includes('position') || cl.includes('cframe') || cl.includes('pivot');
      return true;
    });
    const visibleCategories = filteredCategories.length > 0 ? filteredCategories : categories;
    const catsHtml = visibleCategories
      .map((cat) => {
        const collapsed = collapsedPropCats.has(cat);
        const rows = collapsed ? '' : (byCat.get(cat) || []).map(renderRow).join('');
        return `<button type="button" class="st-prop-cat st-prop-cat-btn" data-prop-cat="${escapeHtml(cat)}"><img class="st-prop-twisty" src="/studio-icons/nextgen/explorer/${themeKey}/${collapsed ? 'collapsed' : 'expanded'}.png" alt="" /><span>${escapeHtml(cat)}${cat === visibleCategories[0] ? escapeHtml(headerSuffix) : ''}</span></button>${rows}`;
      })
      .join('');

    const openScriptBtnHtml = SCRIPT_CLASSES.has(className) && selNode
      ? `<div style="padding:6px"><button type="button" class="st-modal-btn st-modal-btn-primary" id="st-prop-open-script" style="width:100%">Open in Script Editor</button></div>`
      : '';

    propsBody.innerHTML = `
      ${catsHtml}
      ${openScriptBtnHtml}
    `;

    // Wire collapsible categories
    propsBody.querySelectorAll<HTMLButtonElement>('[data-prop-cat]').forEach((btn) => {
      btn.addEventListener('click', () => {
        const cat = btn.dataset.propCat || '';
        if (collapsedPropCats.has(cat)) collapsedPropCats.delete(cat);
        else collapsedPropCats.add(cat);
        renderProperties(st, true);
      });
    });

    // Wire Open Script button
    document.getElementById('st-prop-open-script')?.addEventListener('click', () => {
      if (selNode) openScriptTab(selNode);
    });

    // Indeterminate checkboxes for mixed multi-select
    propsBody.querySelectorAll<HTMLInputElement>('input[type="checkbox"][data-mixed="1"]').forEach((cb) => {
      cb.indeterminate = true;
    });

    const applyColorProp = (key: string, r: number, g: number, b: number, a?: number) => {
      const hex = rgbToHex(r, g, b);
      if (selParts.length > 0 && key === 'Color') {
        dispatchEvent(17, selParts[0].id, `${r},${g},${b}`);
        if (a !== undefined) {
          const tr = Math.max(0, Math.min(1, 1 - a / 255));
          dispatchEvent(19, selParts[0].id, `transparency=${tr.toFixed(2)}`);
        }
      } else {
        setOverlayProp(selId, key, hex);
      }
      const row = propsBody.querySelector(`[data-prop-key="${key}"]`);
      const sw = row?.querySelector('.st-prop-swatch-btn > span') as HTMLElement | null;
      if (sw) sw.style.background = hex;
      const hexInp = row?.querySelector(`[data-prop-hex="${key}"]`) as HTMLInputElement | null;
      if (hexInp && document.activeElement !== hexInp) hexInp.value = `${r}, ${g}, ${b}`;
    };

    // Wire Color3 swatch + RGB/hex input (Enter or blur)
    propsBody.querySelectorAll<HTMLButtonElement>('[data-prop-color-btn]').forEach((btn) => {
      btn.addEventListener('click', (ev) => {
        ev.stopPropagation();
        const key = btn.dataset.propColorBtn || 'Color';
        const hexInp = propsBody.querySelector(`[data-prop-hex="${key}"]`) as HTMLInputElement | null;
        const parsedInit = parseHexColor(hexInp?.value || '');
        const initHex = parsedInit ? rgbToHex(parsedInit.r, parsedInit.g, parsedInit.b) : '#a3a2a5';
        openSpectrumColorPicker(btn, initHex, (r, g, b, a) => {
          applyColorProp(key, r, g, b, a);
        });
      });
    });
    propsBody.querySelectorAll<HTMLInputElement>('[data-prop-hex]').forEach((inp) => {
      const key = inp.dataset.propHex || 'Color';
      const commitHex = () => {
        const parsed = parseHexColor(inp.value);
        if (parsed) {
          applyColorProp(key, parsed.r, parsed.g, parsed.b, parsed.a);
        } else {
          const fallback = selPart && key === 'Color' ? rgbToHex(selPart.r, selPart.g, selPart.b) : String(getOverlayProp(selId, key, '#a3a2a5'));
          inp.value = formatColor3Rgb(fallback);
        }
      };
      inp.addEventListener('keydown', (ev) => {
        if (ev.key === 'Enter') { ev.preventDefault(); commitHex(); }
      });
      inp.addEventListener('change', commitHex);
      inp.addEventListener('blur', commitHex);
    });

    // Wire Material & Enum dropdowns
    propsBody.querySelectorAll<HTMLSelectElement>('[data-prop-enum]').forEach((sel) => {
      const key = sel.dataset.propEnum || '';
      sel.addEventListener('change', () => {
        const v = sel.value;
        if (!v) return;
        if (selParts.length > 0 && key === 'Material') {
          dispatchEvent(18, selParts[0].id, v);
        } else if (selParts.length > 0 && key === 'Shape') {
          dispatchEvent(19, selParts[0].id, `shape=${v}`);
        } else if (selParts.length > 0 && key === 'TopSurface') {
          dispatchEvent(19, selParts[0].id, `topSurface=${v}`);
        } else if (selParts.length > 0 && key === 'BottomSurface') {
          dispatchEvent(19, selParts[0].id, `bottomSurface=${v}`);
        } else if (selParts.length > 0 && key === 'FrontSurface') {
          dispatchEvent(19, selParts[0].id, `frontSurface=${v}`);
        } else if (selParts.length > 0 && key === 'BackSurface') {
          dispatchEvent(19, selParts[0].id, `backSurface=${v}`);
        } else if (selParts.length > 0 && key === 'LeftSurface') {
          dispatchEvent(19, selParts[0].id, `leftSurface=${v}`);
        } else if (selParts.length > 0 && key === 'RightSurface') {
          dispatchEvent(19, selParts[0].id, `rightSurface=${v}`);
        } else if (selParts.length > 0 && key === 'Face') {
          dispatchEvent(19, selParts[0].id, `face=${v}`);
        } else {
          setOverlayProp(selId, key, v);
        }
      });
    });

    // Wire Boolean checkboxes
    const WASM_BOOL_PROP_MAP: Record<string, string> = {
      Anchored: 'anchored',
      CanCollide: 'canCollide',
      CastShadow: 'castShadow',
      Massless: 'massless',
      Archivable: 'archivable',
      CanTouch: 'canTouch',
      CanQuery: 'canQuery',
    };
    propsBody.querySelectorAll<HTMLInputElement>('[data-prop-bool]').forEach((cb) => {
      const key = cb.dataset.propBool || '';
      cb.addEventListener('change', () => {
        const val = cb.checked;
        const wasmKey = WASM_BOOL_PROP_MAP[key];
        if (selParts.length > 0 && wasmKey) {
          dispatchEvent(19, selParts[0].id, `${wasmKey}=${val ? '1' : '0'}`);
        } else if (selParts.length > 0 && key === 'Locked') {
          for (const sp of selParts) {
            if (val) lockedPartIds.add(sp.id);
            else lockedPartIds.delete(sp.id);
          }
          dispatchEvent(19, selParts[0].id, `locked=${val ? '1' : '0'}`);
          applyViewportRenderOptions();
          setOverlayProp(selId, key, val, false);
        } else {
          setOverlayProp(selId, key, val);
          if (key === 'Enabled') setOverlayProp(selId, 'Disabled', !val, false);
          if (key === 'Disabled') setOverlayProp(selId, 'Enabled', !val, false);
        }
      });
    });

    // Wire Number inputs & paired sliders (strict validation + clamping)
    propsBody.querySelectorAll<HTMLInputElement>('[data-prop-num]').forEach((inp) => {
      const key = inp.dataset.propNum || '';
      const min = Number(inp.dataset.min ?? -100000);
      const max = Number(inp.dataset.max ?? 100000);
      const slider = propsBody.querySelector(`[data-prop-range="${key}"]`) as HTMLInputElement | null;
      const applyNum = (raw: string) => {
        const parsed = parseStrictNumber(raw, min, max);
        if (parsed === null) {
          const cur =
            selPart && key === 'Transparency'
              ? (selPart.transparency ?? 0)
              : selPart && key === 'Reflectance'
                ? (selPart.reflectance ?? 0)
                : Number(getOverlayProp(selId, key, 0));
          inp.value = cur.toFixed(2);
          return;
        }
        inp.value = Number.isInteger(parsed) && max > 1 ? String(parsed) : parsed.toFixed(2);
        if (slider) slider.value = parsed.toFixed(2);
        if (selParts.length > 0 && key === 'Transparency') {
          dispatchEvent(19, selParts[0].id, `transparency=${parsed.toFixed(2)}`);
        } else if (selParts.length > 0 && key === 'Reflectance') {
          dispatchEvent(19, selParts[0].id, `reflectance=${parsed.toFixed(2)}`);
        } else if (key === 'Gravity') {
          dispatchEvent(23, 0, `gravity=${parsed}`);
          setOverlayProp(selId, key, parsed);
        } else {
          setOverlayProp(selId, key, parsed);
        }
      };
      inp.addEventListener('keydown', (ev) => {
        if (ev.key === 'Enter') { ev.preventDefault(); applyNum(inp.value); }
      });
      inp.addEventListener('change', () => applyNum(inp.value));
      inp.addEventListener('blur', () => applyNum(inp.value));
      slider?.addEventListener('input', () => applyNum(slider.value));
    });

    // Wire NumberRange inputs (min <= max validation + clamping)
    propsBody.querySelectorAll<HTMLInputElement>('[data-prop-nr-min]').forEach((minInp) => {
      const key = minInp.dataset.propNrMin || '';
      const maxInp = propsBody.querySelector(`[data-prop-nr-max="${key}"]`) as HTMLInputElement | null;
      if (!maxInp) return;
      const lo = Number(minInp.dataset.min ?? 0);
      const hi = Number(minInp.dataset.max ?? 1000);
      const commitRange = () => {
        const cur = getOverlayProp(selId, key, [lo, hi]) as [number, number];
        const a = parseStrictNumber(minInp.value, lo, hi);
        const b = parseStrictNumber(maxInp.value, lo, hi);
        if (a === null || b === null) {
          minInp.value = fmtNum(cur[0]);
          maxInp.value = fmtNum(cur[1]);
          return;
        }
        const finalMin = Math.min(a, b);
        const finalMax = Math.max(a, b);
        minInp.value = fmtNum(finalMin);
        maxInp.value = fmtNum(finalMax);
        setOverlayProp(selId, key, [finalMin, finalMax]);
      };
      for (const el of [minInp, maxInp]) {
        el.addEventListener('keydown', (ev) => {
          if (ev.key === 'Enter') { ev.preventDefault(); commitRange(); }
        });
        el.addEventListener('blur', commitRange);
      }
    });

    // Wire UDIM grid selector + direct numeric Tile input
    propsBody.querySelectorAll<HTMLInputElement>('[data-udim-tile-input]').forEach((tileInp) => {
      const key = tileInp.dataset.udimTileInput || 'UDIMTile';
      const grid = propsBody.querySelector(`[data-udim-grid="${key}"]`) as HTMLElement | null;
      const udimLabel = tileInp.nextElementSibling as HTMLElement | null;
      const applyTile = (raw: string | number) => {
        const parsed = parseStrictNumber(String(raw), 0, 99);
        const cur = Math.max(0, Math.min(99, Math.floor(Number(getOverlayProp(selId, key, 0)) || 0)));
        if (parsed === null) {
          tileInp.value = String(cur);
          return;
        }
        const t = Math.floor(parsed);
        tileInp.value = String(t);
        if (udimLabel) udimLabel.textContent = `(${1001 + t})`;
        grid?.querySelectorAll<HTMLButtonElement>('[data-udim-cell]').forEach((c) => {
          c.classList.toggle('is-active', Number(c.dataset.udimCell) === t);
        });
        setOverlayProp(selId, key, t);
      };
      tileInp.addEventListener('keydown', (ev) => {
        if (ev.key === 'Enter') { ev.preventDefault(); applyTile(tileInp.value); }
      });
      tileInp.addEventListener('blur', () => applyTile(tileInp.value));
      grid?.querySelectorAll<HTMLButtonElement>('[data-udim-cell]').forEach((cell) => {
        cell.addEventListener('click', () => {
          applyTile(Number(cell.dataset.udimCell || 0));
        });
      });
    });

    // Wire Vector2 / Vector3 / CFrame inputs
    propsBody.querySelectorAll<HTMLInputElement>('[data-prop-vec-key]').forEach((inp) => {
      const key = inp.dataset.propVecKey || '';
      const kind = inp.dataset.propVecKind || 'vector3';
      const min = Number(inp.dataset.min ?? -100000);
      const max = Number(inp.dataset.max ?? 100000);
      const commitVec = () => {
        if (kind === 'vector2') {
          const v = parseVec2(inp.value, min, max);
          if (!v) {
            inp.value = String(getOverlayProp(selId, key, '0, 0'));
            return;
          }
          const formatted = `${fmtNum(v[0])}, ${fmtNum(v[1])}`;
          inp.value = formatted;
          setOverlayProp(selId, key, formatted);
          return;
        }
        if (kind === 'cframe') {
          const cf = parseCFrame6(inp.value);
          if (!cf) {
            inp.value = selPart
              ? `${fmtNum(selPart.x)}, ${fmtNum(selPart.y)}, ${fmtNum(selPart.z)}, ${fmtNum(selPart.rx ?? 0)}, ${fmtNum(selPart.ry ?? 0)}, ${fmtNum(selPart.rz ?? 0)}`
              : String(getOverlayProp(selId, key, '0, 0, 0, 0, 0, 0'));
            return;
          }
          const formatted = cf.map((n) => fmtNum(n)).join(', ');
          inp.value = formatted;
          if (selPart && key === 'CFrame') {
            exp?.rbx_studio_wasm_ui_event(28, 1, 0);
            try {
              dispatchEvent(19, selPart.id, `pos=${cf[0].toFixed(2)},${cf[1].toFixed(2)},${cf[2].toFixed(2)}`);
              dispatchEvent(19, selPart.id, `rot=${cf[3].toFixed(2)},${cf[4].toFixed(2)},${cf[5].toFixed(2)}`);
            } finally {
              exp?.rbx_studio_wasm_ui_event(28, 0, 0);
            }
            setOverlayProp(selId, 'Orientation', `${fmtNum(cf[3])}, ${fmtNum(cf[4])}, ${fmtNum(cf[5])}`, false);
          } else {
            setOverlayProp(selId, key, formatted);
          }
          return;
        }
        // vector3
        const rawParts = inp.value.split(/[\s,]+/).filter(Boolean);
        if (rawParts.length !== 3) {
          inp.value = selPart && key === 'Position'
            ? `${fmtNum(selPart.x)}, ${fmtNum(selPart.y)}, ${fmtNum(selPart.z)}`
            : selPart && key === 'Size'
              ? `${fmtNum(selPart.sx)}, ${fmtNum(selPart.sy)}, ${fmtNum(selPart.sz)}`
              : selPart && key === 'Orientation'
                ? `${fmtNum(selPart.rx ?? 0)}, ${fmtNum(selPart.ry ?? 0)}, ${fmtNum(selPart.rz ?? 0)}`
                : String(getOverlayProp(selId, key, '0, 0, 0'));
          return;
        }
        const x = parseStrictNumber(rawParts[0], min, max);
        const y = parseStrictNumber(rawParts[1], min, max);
        const z = parseStrictNumber(rawParts[2], min, max);
        if (x === null || y === null || z === null) {
          inp.value = selPart && key === 'Position'
            ? `${fmtNum(selPart.x)}, ${fmtNum(selPart.y)}, ${fmtNum(selPart.z)}`
            : selPart && key === 'Size'
              ? `${fmtNum(selPart.sx)}, ${fmtNum(selPart.sy)}, ${fmtNum(selPart.sz)}`
              : selPart && key === 'Orientation'
                ? `${fmtNum(selPart.rx ?? 0)}, ${fmtNum(selPart.ry ?? 0)}, ${fmtNum(selPart.rz ?? 0)}`
                : String(getOverlayProp(selId, key, '0, 0, 0'));
          return;
        }
        const formatted = `${fmtNum(x)}, ${fmtNum(y)}, ${fmtNum(z)}`;
        inp.value = formatted;
        if (selPart && key === 'Position') {
          const msg = `pos=${x.toFixed(2)},${y.toFixed(2)},${z.toFixed(2)}`;
          if (isMultiParts) {
            exp?.rbx_studio_wasm_ui_event(28, 1, 0);
            try {
              for (const sp of selParts) dispatchEvent(19, sp.id, msg);
            } finally {
              exp?.rbx_studio_wasm_ui_event(28, 0, 0);
            }
          } else {
            dispatchEvent(19, selPart.id, msg);
          }
        } else if (selPart && key === 'Size') {
          const msg = `size=${Math.max(0.05, x).toFixed(2)},${Math.max(0.05, y).toFixed(2)},${Math.max(0.05, z).toFixed(2)}`;
          if (isMultiParts) {
            exp?.rbx_studio_wasm_ui_event(28, 1, 0);
            try {
              for (const sp of selParts) dispatchEvent(19, sp.id, msg);
            } finally {
              exp?.rbx_studio_wasm_ui_event(28, 0, 0);
            }
          } else {
            dispatchEvent(19, selPart.id, msg);
          }
        } else if (selPart && key === 'Orientation') {
          const msg = `rot=${x.toFixed(2)},${y.toFixed(2)},${z.toFixed(2)}`;
          if (isMultiParts) {
            exp?.rbx_studio_wasm_ui_event(28, 1, 0);
            try {
              for (const sp of selParts) dispatchEvent(19, sp.id, msg);
            } finally {
              exp?.rbx_studio_wasm_ui_event(28, 0, 0);
            }
          } else {
            dispatchEvent(19, selPart.id, msg);
          }
          setOverlayProp(selId, 'Orientation', formatted, false);
        } else if (selPart && key === 'PivotOffset') {
          const msg = `pivotOffset=${x.toFixed(2)},${y.toFixed(2)},${z.toFixed(2)}`;
          dispatchEvent(19, selParts[0].id, msg);
          setOverlayProp(selId, 'PivotOffset', formatted, false);
        } else if (!selPart && (className === 'Model' || className === 'Tool') && key === 'Position') {
          const descParts = getDescendantParts(st, selId);
          if (descParts.length > 0) {
            const bounds = computePartsBounds(descParts);
            const dx = x - bounds.cx;
            const dy = y - bounds.cy;
            const dz = z - bounds.cz;
            exp?.rbx_studio_wasm_ui_event(28, 1, 0);
            try {
              for (const dp of descParts) {
                dispatchEvent(19, dp.id, `pos=${(dp.x + dx).toFixed(2)},${(dp.y + dy).toFixed(2)},${(dp.z + dz).toFixed(2)}`);
              }
            } finally {
              exp?.rbx_studio_wasm_ui_event(28, 0, 0);
            }
            viewportDirty = true;
            glViewport.markDirty();
          }
        } else {
          setOverlayProp(selId, key, formatted);
        }
      };
      inp.addEventListener('keydown', (ev) => {
        if (ev.key === 'Enter') { ev.preventDefault(); commitVec(); }
      });
      inp.addEventListener('change', commitVec);
      inp.addEventListener('blur', commitVec);
    });

    // Wire Name & String inputs
    propsBody.querySelectorAll<HTMLInputElement>('[data-prop-str]').forEach((inp) => {
      const key = inp.dataset.propStr || '';
      const isName = inp.dataset.isName === '1';
      const commitStr = () => {
        const val = isName ? inp.value.trim() : inp.value;
        if (isName) {
          if (!val || selId < 100) return;
          if (selectedIds.size > 1) {
            exp?.rbx_studio_wasm_ui_event(28, 1, 0);
            try {
              for (const sid of selectedIds) {
                if (sid >= 100) {
                  dispatchEvent(16, sid, val);
                  const tab = openScriptTabs.find((t) => t.id === sid);
                  if (tab) tab.name = val;
                }
              }
            } finally {
              exp?.rbx_studio_wasm_ui_event(28, 0, 0);
            }
            renderDocTabs();
          } else {
            dispatchEvent(16, selId, val);
            const tab = openScriptTabs.find((t) => t.id === selId);
            if (tab) {
              tab.name = val;
              renderDocTabs();
            }
          }
          return;
        }
        if (selPart && key === 'Texture') {
          dispatchEvent(19, selPart.id, `texture=${val}`);
        } else if (selParts.length > 0 && key === 'MaterialVariant') {
          dispatchEvent(19, selParts[0].id, `materialVariant=${val.trim()}`);
        } else if (selParts.length > 0 && key === 'Tags') {
          const csv = val
            .split(',')
            .map((t) => t.trim())
            .filter(Boolean)
            .join(',');
          dispatchEvent(19, selParts[0].id, `tags=${csv}`);
        } else if (selParts.length > 0 && key === 'CollisionGroup') {
          dispatchEvent(19, selParts[0].id, `collisionGroup=${val.trim() || 'Default'}`);
        } else if (key === 'SoundId') {
          dispatchEvent(19, selId, `soundId=${val}`);
        } else {
          setOverlayProp(selId, key, val);
        }
      };
      inp.addEventListener('keydown', (ev) => {
        if (ev.key === 'Enter') { ev.preventDefault(); commitStr(); }
      });
      inp.addEventListener('change', commitStr);
      inp.addEventListener('blur', commitStr);
    });

    propsBody.scrollTop = prevScrollTop;
  }

  let activePluginModalKey = '';
  let activePluginModalCleanup: (() => void) | null = null;
  let pluginGameSettingsDraft: GameSettingsState | null = null;
  let pendingGameSettingsCategory: GameSettingsCategory | null = null;

  function openGameSettingsTab(cat: GameSettingsCategory): void {
    pendingGameSettingsCategory = cat;
    if (pluginGameSettingsDraft) {
      pluginGameSettingsDraft = { ...pluginGameSettingsDraft, activeCategory: cat };
    }
    clearModalAnchor();
    if (activePluginModalKey === 'game_settings' && !modalLayer.hidden) {
      clearPluginModal();
    }
    dispatchEvent(14, 0, 'game_settings');
  }

  function clearPluginModal(): void {
    if (activePluginModalCleanup) {
      try {
        activePluginModalCleanup();
      } catch {
        // Ignore teardown errors during rapid modal switching.
      }
      activePluginModalCleanup = null;
    }
    activePluginModalKey = '';
  }

  function closePluginModal(): void {
    if (activePluginModalKey === 'game_settings') {
      pluginGameSettingsDraft = null;
    }
    clearPluginModal();
    localActiveModal = '';
    dispatchEvent(14, 0, '');
  }

  function importPluginMeshToWorkspace(
    mesh: {
      name: string;
      vertices: Float32Array;
      normals: Float32Array;
      bounds: { sx: number; sy: number; sz: number };
    },
    anchored = true,
  ): number | null {
    const beforeIds = new Set((state?.parts || []).map((p) => p.id));
    dispatchEvent(24, 1, 'Part');
    const afterParts = state?.parts || [];
    const created = afterParts.find((p) => !beforeIds.has(p.id));
    if (!created) {
      logOutput(`Import 3D: failed to create part for "${mesh.name}".`);
      return null;
    }
    const newId = created.id;
    const sx = Math.max(0.2, mesh.bounds.sx || 4);
    const sy = Math.max(0.2, mesh.bounds.sy || 4);
    const sz = Math.max(0.2, mesh.bounds.sz || 4);
    dispatchEvent(19, newId, `name=${mesh.name}`);
    dispatchEvent(19, newId, `size=${sx.toFixed(2)}, ${sy.toFixed(2)}, ${sz.toFixed(2)}`);
    dispatchEvent(19, newId, `anchored=${anchored ? '1' : '0'}`);
    glViewport.setCustomPartGeometry(newId, mesh.vertices, mesh.normals);
    applySelectionClick(newId);
    viewportDirty = true;
    glViewport.markDirty();
    return newId;
  }

  function insertRigIntoWorkspace(payload: RigInsertPayload): void {
    const cam = glViewport.getCameraState();
    const spawnDist = 14;
    const baseX = Math.round(cam.x - Math.sin(cam.yaw) * spawnDist);
    const baseZ = Math.round(cam.z - Math.cos(cam.yaw) * spawnDist);
    const baseY = 0;

    const beforeModelIds = new Set((state?.explorer || []).map((n) => n.id));
    exp?.rbx_studio_wasm_ui_event(28, 1, 0);
    let createdFirstId: number | null = null;
    try {
      dispatchEvent(24, 1, 'Model');
      const afterNodes = state?.explorer || [];
      const modelNode = afterNodes.find((n) => !beforeModelIds.has(n.id) && n.className === 'Model');
      const parentId = modelNode ? modelNode.id : 1;
      if (modelNode) {
        dispatchEvent(16, modelNode.id, payload.modelName || `${payload.rigType} Rig`);
      }
      dispatchEvent(24, parentId, 'Humanoid');

      const limbColor =
        payload.bodyShape === 'Block Avatar'
          ? '163,162,165'
          : payload.bodyShape === 'Man'
            ? '234,184,146'
            : payload.bodyShape === 'Woman'
              ? '245,205,175'
              : '215,197,154';
      const torsoColor =
        payload.bodyShape === 'Mesh Avatar' || payload.bodyShape === 'Skinned Avatar'
          ? '75,115,175'
          : '13,105,172';

      const specs: Array<{ name: string; dx: number; dy: number; dz: number; sx: number; sy: number; sz: number; color: string }> =
        payload.rigType === 'R6'
          ? [
              { name: 'HumanoidRootPart', dx: 0, dy: 3, dz: 0, sx: 2, sy: 2, sz: 1, color: torsoColor },
              { name: 'Torso', dx: 0, dy: 3, dz: 0, sx: 2, sy: 2, sz: 1, color: torsoColor },
              { name: 'Head', dx: 0, dy: 4.5, dz: 0, sx: 1.2, sy: 1.2, sz: 1.2, color: limbColor },
              { name: 'Left Arm', dx: -1.5, dy: 3, dz: 0, sx: 1, sy: 2, sz: 1, color: limbColor },
              { name: 'Right Arm', dx: 1.5, dy: 3, dz: 0, sx: 1, sy: 2, sz: 1, color: limbColor },
              { name: 'Left Leg', dx: -0.5, dy: 1, dz: 0, sx: 1, sy: 2, sz: 1, color: '100,120,140' },
              { name: 'Right Leg', dx: 0.5, dy: 1, dz: 0, sx: 1, sy: 2, sz: 1, color: '100,120,140' },
            ]
          : [
              { name: 'HumanoidRootPart', dx: 0, dy: 3, dz: 0, sx: 2, sy: 2, sz: 1, color: torsoColor },
              { name: 'UpperTorso', dx: 0, dy: 3.4, dz: 0, sx: 2, sy: 1.2, sz: 1, color: torsoColor },
              { name: 'LowerTorso', dx: 0, dy: 2.4, dz: 0, sx: 2, sy: 0.8, sz: 1, color: torsoColor },
              { name: 'Head', dx: 0, dy: 4.6, dz: 0, sx: 1.2, sy: 1.2, sz: 1.2, color: limbColor },
              { name: 'LeftUpperArm', dx: -1.5, dy: 3.6, dz: 0, sx: 1, sy: 0.8, sz: 1, color: limbColor },
              { name: 'LeftLowerArm', dx: -1.5, dy: 2.8, dz: 0, sx: 1, sy: 0.8, sz: 1, color: limbColor },
              { name: 'LeftHand', dx: -1.5, dy: 2.2, dz: 0, sx: 1, sy: 0.4, sz: 1, color: limbColor },
              { name: 'RightUpperArm', dx: 1.5, dy: 3.6, dz: 0, sx: 1, sy: 0.8, sz: 1, color: limbColor },
              { name: 'RightLowerArm', dx: 1.5, dy: 2.8, dz: 0, sx: 1, sy: 0.8, sz: 1, color: limbColor },
              { name: 'RightHand', dx: 1.5, dy: 2.2, dz: 0, sx: 1, sy: 0.4, sz: 1, color: limbColor },
              { name: 'LeftUpperLeg', dx: -0.5, dy: 1.6, dz: 0, sx: 1, sy: 0.8, sz: 1, color: '100,120,140' },
              { name: 'LeftLowerLeg', dx: -0.5, dy: 0.8, dz: 0, sx: 1, sy: 0.8, sz: 1, color: '100,120,140' },
              { name: 'LeftFoot', dx: -0.5, dy: 0.2, dz: 0, sx: 1, sy: 0.4, sz: 1, color: '100,120,140' },
              { name: 'RightUpperLeg', dx: 0.5, dy: 1.6, dz: 0, sx: 1, sy: 0.8, sz: 1, color: '100,120,140' },
              { name: 'RightLowerLeg', dx: 0.5, dy: 0.8, dz: 0, sx: 1, sy: 0.8, sz: 1, color: '100,120,140' },
              { name: 'RightFoot', dx: 0.5, dy: 0.2, dz: 0, sx: 1, sy: 0.4, sz: 1, color: '100,120,140' },
            ];

      const createdByName = new Map<string, number>();
      for (const sp of specs) {
        const beforeIds = new Set((state?.parts || []).map((p) => p.id));
        dispatchEvent(24, parentId, 'Part');
        const created = (state?.parts || []).find((p) => !beforeIds.has(p.id));
        if (!created) continue;
        if (createdFirstId === null) createdFirstId = created.id;
        createdByName.set(sp.name, created.id);
        dispatchEvent(19, created.id, `name=${sp.name}`);
        dispatchEvent(19, created.id, `pos=${(baseX + sp.dx).toFixed(2)},${(baseY + sp.dy).toFixed(2)},${(baseZ + sp.dz).toFixed(2)}`);
        dispatchEvent(19, created.id, `size=${sp.sx.toFixed(2)},${sp.sy.toFixed(2)},${sp.sz.toFixed(2)}`);
        dispatchEvent(19, created.id, `color=${sp.color}`);
        dispatchEvent(19, created.id, 'anchored=1');
      }
      if (payload.rigType !== 'R6') {
        const r15Joints: Array<[string, string, string]> = [
          ['Root', 'HumanoidRootPart', 'LowerTorso'],
          ['Waist', 'LowerTorso', 'UpperTorso'],
          ['Neck', 'UpperTorso', 'Head'],
          ['LeftShoulder', 'UpperTorso', 'LeftUpperArm'],
          ['LeftElbow', 'LeftUpperArm', 'LeftLowerArm'],
          ['LeftWrist', 'LeftLowerArm', 'LeftHand'],
          ['RightShoulder', 'UpperTorso', 'RightUpperArm'],
          ['RightElbow', 'RightUpperArm', 'RightLowerArm'],
          ['RightWrist', 'RightLowerArm', 'RightHand'],
          ['LeftHip', 'LowerTorso', 'LeftUpperLeg'],
          ['LeftKnee', 'LeftUpperLeg', 'LeftLowerLeg'],
          ['LeftAnkle', 'LeftLowerLeg', 'LeftFoot'],
          ['RightHip', 'LowerTorso', 'RightUpperLeg'],
          ['RightKnee', 'RightUpperLeg', 'RightLowerLeg'],
          ['RightAnkle', 'RightLowerLeg', 'RightFoot'],
        ];
        for (const [jName, p0Name, p1Name] of r15Joints) {
          const p1Id = createdByName.get(p1Name);
          if (!p1Id) continue;
          const beforeJ = new Set((state?.explorer || []).map((n) => n.id));
          dispatchEvent(24, p1Id, 'Motor6D');
          state = syncState() || state;
          const createdJ = (state?.explorer || []).find((n) => !beforeJ.has(n.id) && n.className === 'Motor6D');
          if (createdJ) {
            dispatchEvent(16, createdJ.id, jName);
            dispatchEvent(19, createdJ.id, `Part0=${p0Name}`);
            dispatchEvent(19, createdJ.id, `Part1=${p1Name}`);
          }
        }
      }
    } finally {
      exp?.rbx_studio_wasm_ui_event(28, 0, 0);
    }
    if (createdFirstId !== null) {
      applySelectionClick(createdFirstId);
    }
    viewportDirty = true;
    glViewport.markDirty();
    logOutput(`Rig Builder: inserted ${payload.rigType} (${payload.bodyShape}) rig "${payload.modelName}".`);
  }

  function buildGameSettingsState(st: StudioUiState): GameSettingsState {
    const targetCat: GameSettingsCategory =
      pendingGameSettingsCategory || pluginGameSettingsDraft?.activeCategory || 'basic_info';
    pendingGameSettingsCategory = null;
    if (pluginGameSettingsDraft) {
      return { ...pluginGameSettingsDraft, activeCategory: targetCat };
    }
    const raw = (st.gameSettings && typeof st.gameSettings === 'object' ? st.gameSettings : {}) as Record<string, any>;
    const creator = st.user || 'Creator';
    const title = st.placeTitle || 'Baseplate';
    return {
      activeCategory: targetCat,
      title: `Game Settings - ${title}`,
      isDirty: false,
      validationError: null,
      basicInfo: {
        name: String(raw.name || title),
        description: String(raw.description || ''),
        creator,
        genre: String(raw.genre || 'All'),
        playableDevices: {
          Computer: true,
          Phone: true,
          Tablet: true,
          Console: false,
          VR: false,
        },
      },
      permissions: {
        playability: (raw.playability as GameSettingsState['permissions']['playability']) || 'Private',
        collaborators: [creator],
      },
      monetization: {
        paidAccessEnabled: false,
        paidAccessPrice: 25,
        privateServersEnabled: Boolean(raw.allowPrivateServers ?? raw.privateServersEnabled),
        privateServerPrice: 0,
        subscriptionsEnabled: false,
      },
      security: {
        allowHttpRequests: Boolean(raw.httpEnabled ?? raw.allowHttpRequests),
        enableStudioAccessToApiServices: Boolean(raw.apiAccess ?? raw.enableStudioAccessToApiServices),
        allowThirdPartySales: Boolean(raw.thirdPartySales ?? raw.allowThirdPartySales),
        allowThirdPartyTeleports: Boolean(raw.thirdPartyTeleports ?? raw.allowThirdPartyTeleports),
      },
      places: [
        {
          id: activePlaceId || '0',
          name: title,
          maxPlayers: Number(raw.maxPlayers) || 50,
          isStartPlace: true,
        },
      ],
      localization: {
        sourceLocale: 'en-us',
        autoTextCapture: false,
        autoTranslate: false,
      },
      avatar: {
        avatarType: (raw.avatarType as GameSettingsState['avatar']['avatarType']) || 'PlayerChoice',
        animation: (raw.avatarAnimation as GameSettingsState['avatar']['animation']) || 'PlayerChoice',
        collision: (raw.avatarCollision as GameSettingsState['avatar']['collision']) || 'OuterBox',
        scale: {
          height: 100,
          width: 100,
          head: 100,
          bodyType: 0,
          proportions: 0,
        },
      },
      world: {
        preset: null,
        gravity: Number.isFinite(Number(raw.gravity)) && raw.gravity !== undefined ? Number(raw.gravity) : 196.2,
        useJumpPower: raw.useJumpPower !== undefined ? Boolean(raw.useJumpPower) : true,
        jumpHeight: Number.isFinite(Number(raw.jumpHeight)) && raw.jumpHeight !== undefined ? Number(raw.jumpHeight) : 7.2,
        jumpPower: Number.isFinite(Number(raw.jumpPower)) && raw.jumpPower !== undefined ? Number(raw.jumpPower) : 50,
        walkSpeed: Number.isFinite(Number(raw.walkSpeed)) && raw.walkSpeed !== undefined ? Number(raw.walkSpeed) : 16,
        maxSlopeAngle: Number.isFinite(Number(raw.maxSlopeAngle)) && raw.maxSlopeAngle !== undefined ? Number(raw.maxSlopeAngle) : 89,
      },
      other: {
        allowCopying: Boolean(raw.allowCopying),
        collaborativeEditing: Boolean(raw.teamCreateEnabled),
        draftsMode: false,
      },
    };
  }

  function buildPublishPlaceAsState(st: StudioUiState): PublishPlaceAsState {
    const raw = (st.gameSettings && typeof st.gameSettings === 'object' ? st.gameSettings : {}) as Record<string, any>;
    const creator = st.user || 'Creator';
    return {
      mode: 'create',
      name: String(raw.name || st.placeTitle || 'Baseplate'),
      description: String(raw.description || ''),
      creator,
      creators: [creator],
      genre: String(raw.genre || 'All'),
      playableDevices: {
        Computer: true,
        Phone: true,
        Tablet: true,
        Console: false,
        VR: false,
      },
      teamCreate: Boolean(raw.teamCreateEnabled),
      playability: (raw.playability as PublishPlaceAsState['playability']) || 'Private',
      existingPlaces: (st.games || []).map((g) => ({
        id: String(g.placeId),
        name: g.name || `Place ${g.placeId}`,
        creator,
      })),
      selectedTargetId: null,
    };
  }

  function renderPluginModalIfMatched(modalName: string, st: StudioUiState): boolean {
    const supported =
      modalName === 'asset_importer' ||
      modalName === 'rig_builder' ||
      modalName === 'manage_collaborators' ||
      modalName === 'game_settings' ||
      modalName === 'publish_to_roblox';
    if (!supported) {
      if (activePluginModalKey) clearPluginModal();
      return false;
    }
    if (activePluginModalKey === modalName && !modalLayer.hidden) {
      return true;
    }
    clearPluginModal();
    activePluginModalKey = modalName;
    modalLayer.hidden = false;
    modalLayer.innerHTML = '';

    const backdrop = document.createElement('div');
    backdrop.className = 'st-modal-backdrop';
    backdrop.style.cssText =
      'position:fixed;inset:0;background:rgba(0,0,0,0.45);display:flex;align-items:center;justify-content:center;z-index:9000;padding:16px;';

    const frame = document.createElement('div');
    frame.className = 'st-plugin-modal-frame';
    frame.style.cssText =
      'max-width:min(960px,94vw);max-height:88vh;min-width:min(420px,92vw);overflow:auto;background:var(--st-surface-100,#202227);color:var(--st-text-standard,#e5e7eb);border:1px solid var(--st-divider,#3f3f46);border-radius:6px;box-shadow:0 18px 48px rgba(0,0,0,0.45);display:flex;flex-direction:column;';
    frame.addEventListener('click', (ev) => ev.stopPropagation());
    frame.addEventListener('contextmenu', (ev) => ev.preventDefault());

    const bodyHost = document.createElement('div');
    bodyHost.style.cssText = 'flex:1 1 auto;min-height:0;overflow:auto;';

    if (modalName === 'rig_builder') {
      const header = document.createElement('div');
      header.style.cssText =
        'display:flex;align-items:center;justify-content:space-between;padding:8px 12px;border-bottom:1px solid var(--st-divider,#3f3f46);font-weight:600;font-size:13px;color:var(--st-text-standard,#e5e7eb);background:var(--st-surface-0,#2b2b2b);';
      const titleSpan = document.createElement('span');
      titleSpan.textContent = 'Rig Builder';
      const closeBtn = document.createElement('button');
      closeBtn.type = 'button';
      closeBtn.className = 'st-modal-close';
      closeBtn.setAttribute('aria-label', 'Close');
      closeBtn.textContent = 'x';
      closeBtn.style.cssText =
        'border:none;background:transparent;color:var(--st-text-standard,#e5e7eb);cursor:pointer;font-size:15px;line-height:1;padding:2px 6px;';
      closeBtn.addEventListener('click', () => closePluginModal());
      header.appendChild(titleSpan);
      header.appendChild(closeBtn);
      frame.appendChild(header);
    }

    frame.appendChild(bodyHost);
    backdrop.appendChild(frame);
    backdrop.addEventListener('click', () => closePluginModal());
    modalLayer.appendChild(backdrop);

    let innerDestroy: (() => void) | null = null;
    if (modalName === 'asset_importer') {
      const handle: AssetImporterHandle = renderAssetImporterDialog(bodyHost, {
        onImport: (result) => {
          const wanted = new Set(result.selectedNodeIds || []);
          const meshesToImport = result.meshes.filter(
            (m, idx) => wanted.size === 0 || wanted.has(`mesh-${idx}`) || wanted.has(m.name),
          );
          const list = meshesToImport.length > 0 ? meshesToImport : result.meshes;
          let count = 0;
          for (const mesh of list) {
            const id = importPluginMeshToWorkspace(mesh, result.settings.anchored);
            if (id !== null) count++;
          }
          logOutput(`Import 3D: imported ${count} mesh(es) from ${result.fileName}.`);
          if (state) renderProperties(state);
          closePluginModal();
        },
        onCancel: () => closePluginModal(),
      });
      if (pendingAssetImportFile) {
        const queuedFile = pendingAssetImportFile;
        pendingAssetImportFile = null;
        void handle.loadFile(queuedFile);
      }
      innerDestroy = () => handle.destroy();
    } else if (modalName === 'rig_builder') {
      const disposeRig = renderRigGeneratorDialog(bodyHost, {
        currentUsername: st.user || 'Creator',
        onInsertRig: (payload) => {
          insertRigIntoWorkspace(payload);
          closePluginModal();
        },
        onClose: () => closePluginModal(),
      });
      innerDestroy = disposeRig;
    } else if (modalName === 'manage_collaborators') {
      renderManageCollaboratorsDialog(bodyHost, {
        dispatchEvent,
        getState: () => state,
        logOutput,
        onCloseDialog: () => closePluginModal(),
        launchPlayMode,
        getLiveRoomInfo: () => ({
          roomId: liveRoomId,
          placeId: String(Number(activePlaceId) > 0 ? activePlaceId : '1818'),
          owned: liveRoomOwnedByMe,
          teamTestRoomId,
          players: livePlayers.map((p) => ({
            label: p.label,
            accountId: p.accountId,
            sessionId: p.sessionId,
          })),
        }),
        startTeamTest: () => startTeamTestSession(),
        cleanupTeamTest: () => {
          teamTestRoomId = '';
          stopPlayViewport({ deleteRoom: true });
          dispatchEvent(9, 25);
        },
        activePlaceId,
      });
    } else if (modalName === 'game_settings') {
      const gsState = buildGameSettingsState(st);
      const gsHandle: StudioDialogHandle = renderGameSettingsDialog(bodyHost, gsState, {
        onChange: (next) => {
          pluginGameSettingsDraft = next;
        },
        onSave: (saved) => {
          pluginGameSettingsDraft = saved;
          const startPlace = saved.places.find((p) => p.isStartPlace) || saved.places[0];
          dispatchEvent(23, 0, `name=${saved.basicInfo.name}`);
          dispatchEvent(23, 0, `description=${saved.basicInfo.description}`);
          dispatchEvent(23, 0, `genre=${saved.basicInfo.genre}`);
          dispatchEvent(23, 0, `playability=${saved.permissions.playability}`);
          dispatchEvent(23, 0, `avatarType=${saved.avatar.avatarType}`);
          dispatchEvent(23, 0, `avatarCollision=${saved.avatar.collision}`);
          dispatchEvent(23, 0, `avatarAnimation=${saved.avatar.animation}`);
          if (startPlace && startPlace.maxPlayers !== undefined) {
            dispatchEvent(23, 0, `maxPlayers=${startPlace.maxPlayers}`);
          }
          dispatchEvent(23, 0, `allowPrivateServers=${saved.monetization.privateServersEnabled ? '1' : '0'}`);
          dispatchEvent(23, 0, `allowCopying=${saved.other.allowCopying ? '1' : '0'}`);
          dispatchEvent(23, 0, `teamCreateEnabled=${saved.other.collaborativeEditing ? '1' : '0'}`);
          dispatchEvent(23, 0, `gravity=${saved.world.gravity}`);
          dispatchEvent(23, 0, `walkSpeed=${saved.world.walkSpeed}`);
          dispatchEvent(23, 0, `jumpPower=${saved.world.jumpPower}`);
          dispatchEvent(23, 0, `jumpHeight=${saved.world.jumpHeight}`);
          dispatchEvent(23, 0, `maxSlopeAngle=${saved.world.maxSlopeAngle}`);
          dispatchEvent(23, 0, `useJumpPower=${saved.world.useJumpPower ? '1' : '0'}`);
          dispatchEvent(23, 0, `httpEnabled=${saved.security.allowHttpRequests ? '1' : '0'}`);
          dispatchEvent(23, 0, `apiAccess=${saved.security.enableStudioAccessToApiServices ? '1' : '0'}`);
          dispatchEvent(23, 0, `thirdPartySales=${saved.security.allowThirdPartySales ? '1' : '0'}`);
          dispatchEvent(23, 0, `thirdPartyTeleports=${saved.security.allowThirdPartyTeleports ? '1' : '0'}`);
          logOutput(`Game Settings: saved settings for "${saved.basicInfo.name}".`);
          closePluginModal();
        },
        onCancel: () => closePluginModal(),
      });
      innerDestroy = () => gsHandle.destroy();
    } else if (modalName === 'publish_to_roblox') {
      const pubState = buildPublishPlaceAsState(st);
      const syncPublishSettings = (next: PublishPlaceAsState) => {
        const title = next.name || st.placeTitle || 'Baseplate';
        dispatchEvent(23, 0, `name=${title}`);
        dispatchEvent(23, 0, `description=${next.description || ''}`);
        dispatchEvent(23, 0, `genre=${next.genre || 'All'}`);
        if (next.playability) dispatchEvent(23, 0, `playability=${next.playability}`);
        dispatchEvent(23, 0, `teamCreateEnabled=${next.teamCreate ? '1' : '0'}`);
        dispatchEvent(26, 0, title);
      };
      const pubHandle: StudioDialogHandle = renderPublishPlaceAsDialog(bodyHost, pubState, {
        onCreate: (next) => {
          syncPublishSettings(next);
          logOutput(`Publish to Roblox: queued "${next.name}" (${next.playability || 'Private'}).`);
          closePluginModal();
        },
        onOverwrite: (next, targetId) => {
          syncPublishSettings(next);
          logOutput(`Publish to Roblox: updated place ${targetId} ("${next.name}").`);
          closePluginModal();
        },
        onSaveToFile: () => {
          void nativeInput?.saveFile(false);
          closePluginModal();
        },
        onCancel: () => closePluginModal(),
      });
      innerDestroy = () => pubHandle.destroy();
    }

    const onKeyDown = (ev: KeyboardEvent): void => {
      if (ev.key === 'Escape') {
        ev.preventDefault();
        closePluginModal();
      }
    };
    window.addEventListener('keydown', onKeyDown);

    activePluginModalCleanup = () => {
      window.removeEventListener('keydown', onKeyDown);
      if (innerDestroy) innerDestroy();
      modalLayer.innerHTML = '';
      modalLayer.hidden = true;
    };
    return true;
  }

  function renderUi(): void {
    const st = syncState();
    if (!st) return;
    appEl.dataset.screen = st.screen === 0 ? 'start' : 'editor';

    const renderKey = JSON.stringify({
      screen: st.screen,
      theme: st.theme,
      user: st.user,
      authUser: authenticatedUserName,
      authAvatar: authenticatedAvatarUrl,
      fileMenuOpen: st.fileMenuOpen,
      accountMenuOpen: st.accountMenuOpen,
      startNav: st.startNav,
      startSubtab: st.startSubtab,
      search: st.search,
      placeTitle: st.placeTitle,
      activeTab: st.activeTab,
      docks: st.docks,
      selectedId: st.selectedId,
      selectedIdsCount: selectedIds.size,
      output: st.output,
      partsLen: st.parts?.length || 0,
      gamesLen: st.games?.length || 0,
      activeModal: st.activeModal || localActiveModal || '',
      ctx: st.contextMenu,
      canUndo: st.canUndo,
      canRedo: st.canRedo,
      undoCount: st.undoCount ?? 0,
      redoCount: st.redoCount ?? 0,
      dirty: st.dirty,
      running: isSimulationRunning(st),
      gizmoTool: st.gizmoTool,
      props: st.properties,
      recent: st.recent,
    });
    if (renderKey === lastRenderKey) return;
    lastRenderKey = renderKey;

    fileBtn.setAttribute('aria-expanded', st.fileMenuOpen ? 'true' : 'false');
    accountBtn.setAttribute('aria-expanded', st.accountMenuOpen ? 'true' : 'false');
    const accountDisplayName = authenticatedUserName || st.user || 'Account';
    accountLabel.textContent = accountDisplayName;
    accountBtn.title = accountDisplayName;
    const mezAvImg = accountBtn.querySelector('.st-mez-avatar') as HTMLImageElement | null;
    if (mezAvImg) {
      bindAvatarFallback(mezAvImg);
      if (authenticatedAvatarUrl && mezAvImg.getAttribute('src') !== authenticatedAvatarUrl) {
        mezAvImg.src = authenticatedAvatarUrl;
      }
    }
    const curThemeKey = st.theme === 'dark' ? 'dark' : 'light';
    if (curThemeKey !== lastThemeChromeKey) {
      lastThemeChromeKey = curThemeKey;
      const qabCaretImg = qabEl.querySelector('img.st-split-caret-img') as HTMLImageElement | null;
      if (qabCaretImg) qabCaretImg.src = `/studio-icons/dropdown_arrow_${curThemeKey}.png`;
      const ribMinImg = document.getElementById('st-ribbon-min-img') as HTMLImageElement | null;
      if (ribMinImg) ribMinImg.src = `/studio-icons/dropdown_arrow_${curThemeKey}.png`;
      outputToolbar.querySelectorAll<HTMLImageElement>('img.st-output-dd-caret').forEach((img) => {
        img.src = `/studio-icons/dropdown_arrow_${curThemeKey}.png`;
      });
    }
    syncThemedStudioIcons(curThemeKey === 'dark');

    // QAB Undo/Redo and Play/Stop mutual exclusivity
    const undoBtn = qabEl.querySelector('[data-qab="undo"]') as HTMLButtonElement | null;
    const redoBtn = qabEl.querySelector('[data-qab="redo"]') as HTMLButtonElement | null;
    const qabPlayBtn = qabEl.querySelector('[data-qab="play"]') as HTMLButtonElement | null;
    const qabStopBtn = qabEl.querySelector('[data-qab="stop"]') as HTMLButtonElement | null;
    const qabPauseBtn = qabEl.querySelector('[data-qab="pause"]') as HTMLButtonElement | null;
    const running = isSimulationRunning(st);
    const desiredTestMode = mezLocalServerSelected ? 'server' : selectedPlayMode;
    if (mezTestModeSel && mezTestModeSel.value !== desiredTestMode) {
      mezTestModeSel.value = desiredTestMode;
    }
    if (mezCtxBtn) {
      mezCtxBtn.textContent = playContextMode;
      mezCtxBtn.disabled = !running;
    }
    if (qabPauseBtn) {
      qabPauseBtn.disabled = !running || playState === 'paused';
      qabPauseBtn.setAttribute('aria-disabled', qabPauseBtn.disabled ? 'true' : 'false');
    }
    const wasmCanUndo = Boolean(st.canUndo || (st.undoCount ?? 0) > 0);
    const wasmCanRedo = Boolean(st.canRedo || (st.redoCount ?? 0) > 0);
    if (undoBtn) undoBtn.disabled = !(wasmCanUndo || propUndoStack.length > 0 || (playMode && liveUndoStack.length > 0));
    if (redoBtn) redoBtn.disabled = !(wasmCanRedo || propRedoStack.length > 0 || (playMode && liveRedoStack.length > 0));
    const qabPlayMenuBtn = qabEl.querySelector('[data-qab="play-menu"]') as HTMLButtonElement | null;
    if (qabPlayBtn) {
      const playDisabled = running && playState !== 'paused';
      qabPlayBtn.disabled = playDisabled;
      qabPlayBtn.setAttribute('aria-disabled', playDisabled ? 'true' : 'false');
      qabPlayBtn.title = running && playState === 'paused' ? 'Resume (F5)' : playModeMeta(selectedPlayMode).desc;
    }
    if (qabPlayMenuBtn) {
      qabPlayMenuBtn.disabled = running;
      qabPlayMenuBtn.setAttribute('aria-disabled', running ? 'true' : 'false');
    }
    if (qabStopBtn) {
      qabStopBtn.disabled = !running;
      qabStopBtn.setAttribute('aria-disabled', !running ? 'true' : 'false');
    }

    // Tabs
    renderRibbonTabs(st);

    // Screen toggle (hide QAB, tabs, and Collaborate on Start Page or while Opening Place)
    const onStart = st.screen === 0;
    startSection.hidden = !onStart;
    editorSection.hidden = onStart;
    syncTopbarChromeVisibility(st);
    if (!onStart && qabEl.dataset.qabShown !== '1') {
      qabEl.dataset.qabShown = '1';
      // Ensure QAB icons are freshly mounted after leaving display:none using themed NextGen icons.
      const qabIconUrls: Record<string, string | undefined> = {
        undo: getNextGenClipboardIcon('Undo', curThemeKey) || ICON_MAP.qab.undoAction?.icon16,
        redo: getNextGenClipboardIcon('Redo', curThemeKey) || ICON_MAP.qab.redoAction?.icon16,
        play: getNextGenRibbonIcon('playGameActionGroup', curThemeKey, 'standard') || playModeMeta(selectedPlayMode).icon16,
        pause: getNextGenRibbonIcon('simulationPauseActionV2', curThemeKey, 'standard') || ICON_MAP.ribbon.simulationPauseActionV2?.icon16,
        stop: getNextGenRibbonIcon('simulationResetAction', curThemeKey, 'standard') || ICON_MAP.qab.simulationStopAction?.icon16,
      };
      for (const [key, iconUrl] of Object.entries(qabIconUrls)) {
        const btn = qabEl.querySelector(`[data-qab="${key}"]`) as HTMLButtonElement | null;
        if (btn && iconUrl) {
          btn.innerHTML = imgIcon(iconUrl, 16);
          const im = btn.querySelector('img');
          if (im) {
            im.decoding = 'sync';
            im.loading = 'eager';
          }
        }
      }
      syncThemedStudioIcons(curThemeKey === 'dark');
    }

    const selArr = Array.from(selectedIds).sort((a, b) => a - b);
    if (selArr.length === 0 && st.selectedId > 0) {
      selectedIds.add(st.selectedId);
    }
    if (onStart) {
      if (playMode) stopPlayViewport();
      if (document.activeElement !== startSearch) startSearch.value = st.search || '';
      renderStartPage(st);
      document.title = 'Roblox Studio';
    } else {
      const dirtyMark = st.dirty ? ' *' : '';
      updatePlayChrome();
      document.title = `${currentPlaceBaseTitle(st)}${dirtyMark} - Roblox Studio`;
      renderDocTabs();
      renderRibbon(st);

      // Docks
      renderToolbox();
      dockExplorer.hidden = !st.docks.explorer;
      dockProperties.hidden = !st.docks.properties;
      splitProps.hidden = !(st.docks.explorer && st.docks.properties);
      const anyRight = st.docks.explorer || st.docks.properties;
      rightCol.hidden = !anyRight;
      splitRight.hidden = !anyRight;
      rightCol.style.flexBasis = `${rightDockWidth}px`;
      rightCol.style.width = `${rightDockWidth}px`;
      dockExplorer.style.flex = `1 1 ${explorerPct}%`;
      dockProperties.style.flex = `1 1 ${100 - explorerPct}%`;

      dockOutput.hidden = !st.docks.output;
      splitOutput.hidden = !st.docks.output;
      dockDebugger.hidden = !debuggerOpen;
      if (debuggerOpen) renderDebuggerDock();
      cmdBar.hidden = !st.docks.commandBar;

      if (!skipExplorerInRenderUi) {
        renderExplorer(st);
      }
      renderProperties(st);

      syncWasmOutputLines(st.output || []);
      renderOutputDock();
      wmRef?.sync();
    }

    renderFileMenu(st);
    renderAccountMenu(st);

    const activeModalName = st.activeModal || localActiveModal || '';
    if (!activeModalName || (modalAnchorRect && modalAnchorRect.modalName !== activeModalName)) {
      modalAnchorRect = null;
    }
    let modalState: StudioUiState =
      activeModalName && st.activeModal !== activeModalName
        ? { ...st, activeModal: activeModalName }
        : st;
    if (activeModalName === 'studio_settings') {
      const liveOverrides: Record<string, boolean> = {
        showOutputTimestamps: outputShowTimestamp,
        darkTheme: currentThemeKey() === 'dark',
        showGrid: showGridActive,
        collisionCheck: collisionsEnabled,
        joinSurfaces: joinSurfacesEnabled,
        showConstraintDetails: constraintDetailsActive,
        showWelds: showWeldsActive,
        wireframeRendering: wireframeActive,
        uiVisibility: uiVisibilityActive,
        gridMaterial: gridMaterialActive,
        showBoundingBoxes: boundingBoxesActive,
        snapToGrid: snapMoveEnabled,
        snapRotate: snapRotateEnabled,
      };
      const rawSettings = modalState.studioSettings ?? (modalState as unknown as { settings?: unknown }).settings;
      if (Array.isArray(rawSettings)) {
        const merged = rawSettings.map((item) => {
          const rec = item as Record<string, unknown>;
          const k = typeof rec.key === 'string' ? rec.key : '';
          if (k && Object.prototype.hasOwnProperty.call(liveOverrides, k)) {
            return { ...rec, value: String(liveOverrides[k]), enabled: liveOverrides[k] };
          }
          return item;
        });
        modalState = { ...modalState, studioSettings: merged };
      } else if (rawSettings && typeof rawSettings === 'object') {
        modalState = {
          ...modalState,
          studioSettings: Object.entries({ ...(rawSettings as Record<string, unknown>), ...liveOverrides }).map(
            ([key, val]) => ({ key, label: key, type: typeof val === 'boolean' ? 'bool' : 'string', value: String(val) }),
          ),
        };
      }
    }
    if (!renderPluginModalIfMatched(activeModalName, modalState)) {
      renderStudioModal(modalLayer, modalState, dispatchEvent, {
        wasmBytes: wasmByteLength,
        onOpenFile: () => void nativeInput?.openFile(),
        onSaveFile: () => {
          void nativeInput?.saveFile(false);
          dispatchEvent(26, 0, state?.placeTitle || 'Baseplate');
        },
        anchorRect: modalAnchorRect?.modalName === activeModalName ? modalAnchorRect.rect : null,
      });
    }
    renderContextMenu(ctxLayer, st, dispatchEvent, {
      onCopy: () => void nativeInput?.copySelection(),
      onCut: () => void nativeInput?.cutSelection(),
      onPaste: () => void nativeInput?.pasteSelection(),
      onRename: (id: number) => beginInlineRename(id),
      onFocusCamera: () => focusSelectedPart(),
      onSelectAll: () => selectAllParts(),
      onOpenScript: (node) => openScriptTab(node),
    });
  }

  function focusSelectedPart(): void {
    if (!state) return;
    const parts = state.parts || [];
    if (selectedIds.size > 1) {
      const selParts = parts.filter((p) => selectedIds.has(p.id));
      if (selParts.length > 0) {
        let minX = Infinity, minY = Infinity, minZ = Infinity;
        let maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity;
        for (const p of selParts) {
          minX = Math.min(minX, p.x - p.sx * 0.5);
          maxX = Math.max(maxX, p.x + p.sx * 0.5);
          minY = Math.min(minY, p.y - p.sy * 0.5);
          maxY = Math.max(maxY, p.y + p.sy * 0.5);
          minZ = Math.min(minZ, p.z - p.sz * 0.5);
          maxZ = Math.max(maxZ, p.z + p.sz * 0.5);
        }
        glViewport.focusPart({
          ...selParts[0],
          x: (minX + maxX) * 0.5,
          y: (minY + maxY) * 0.5,
          z: (minZ + maxZ) * 0.5,
          sx: Math.max(1, maxX - minX),
          sy: Math.max(1, maxY - minY),
          sz: Math.max(1, maxZ - minZ),
        });
        return;
      }
    }
    const sel = parts.find((p) => p.id === state!.selectedId) || null;
    glViewport.focusPart(sel);
  }

  /* ---- Authentic Studio 0.578 Debugger Dock ---- */
  type DebuggerTabKey = 'callstack' | 'watch' | 'breakpoints' | 'remote';
  interface DebuggerBreakpoint {
    id: number;
    scriptId: number;
    scriptName: string;
    line: number;
    enabled: boolean;
  }
  let debuggerOpen = false;
  let debuggerTab: DebuggerTabKey = 'callstack';
  let debuggerPaused = false;
  let debuggerStepCount = 0;
  let remoteDbgAttached = false;
  let lastPollRttMs: number | null = null;
  let nextBreakpointId = 1;
  const debuggerBreakpoints: DebuggerBreakpoint[] = [];
  const debuggerWatches: string[] = [];

  function toggleDebuggerDock(tab?: DebuggerTabKey): void {
    if (tab && debuggerOpen && debuggerTab === tab) {
      debuggerOpen = false;
    } else {
      if (tab) debuggerTab = tab;
      debuggerOpen = true;
    }
    dockDebugger.hidden = !debuggerOpen;
    if (debuggerOpen) renderDebuggerDock();
    wmRef?.sync();
    if (state) renderRibbon(state);
  }

  function toggleBreakpoint(scriptId: number, scriptName: string, line: number): void {
    const idx = debuggerBreakpoints.findIndex((bp) => bp.scriptId === scriptId && bp.line === line);
    if (idx >= 0) {
      debuggerBreakpoints.splice(idx, 1);
    } else {
      debuggerBreakpoints.push({
        id: nextBreakpointId++,
        scriptId,
        scriptName,
        line,
        enabled: true,
      });
    }
    syncScriptGutter();
    if (debuggerOpen && debuggerTab === 'breakpoints') renderDebuggerDock();
  }

  function getActiveScriptTab() {
    const byDoc = activeDocTab !== 'place' ? openScriptTabs.find((t) => t.id === activeDocTab) : undefined;
    if (byDoc) return byDoc;
    const domId = Number(scriptTextareaEl.dataset.scriptId || 0);
    if (domId > 0) return openScriptTabs.find((t) => t.id === domId);
    return undefined;
  }

  function toggleActiveScriptBreakpoint(targetLine?: number): boolean {
    const activeTab = getActiveScriptTab();
    if (!activeTab) return false;
    const totalLines = Math.max(1, (scriptTextareaEl.value || activeTab.source || '').split('\n').length);
    const rawLine =
      typeof targetLine === 'number' && Number.isFinite(targetLine)
        ? Math.floor(targetLine)
        : scriptTextareaEl.value.slice(0, scriptTextareaEl.selectionStart || 0).split('\n').length;
    const line = Math.max(1, Math.min(totalLines, rawLine));
    toggleBreakpoint(activeTab.id, activeTab.name, line);
    return true;
  }

  function evalWatchExpr(expr: string): { value: string; type: string } {
    const trimmed = expr.trim();
    if (!trimmed) return { value: 'nil', type: 'nil' };
    const st = state;
    const lower = trimmed.toLowerCase();
    if (lower === 'workspace.parts' || lower === '#workspace:getchildren()') {
      const n = st?.parts?.length ?? 0;
      return { value: String(n), type: 'number' };
    }
    if (lower === 'players.count' || lower === '#players:getplayers()') {
      return { value: String(livePlayers.length), type: 'number' };
    }
    if (lower === 'livedynparts' || lower === '#livedynparts') {
      return { value: String(liveDynParts.length), type: 'number' };
    }
    if (lower === 'liveroomid') {
      return { value: liveRoomId || '(none)', type: 'string' };
    }
    if (lower === 'selection.count' || lower === '#selection') {
      return { value: String(selectedIds.size || (st?.selectedId ? 1 : 0)), type: 'number' };
    }
    const selPart = (st?.parts || []).find((p) => p.id === st?.selectedId);
    if (selPart) {
      if (lower === 'selected.name') return { value: selPart.name, type: 'string' };
      if (lower === 'selected.position') return { value: `${fmtNum(selPart.x)}, ${fmtNum(selPart.y)}, ${fmtNum(selPart.z)}`, type: 'Vector3' };
      if (lower === 'selected.size') return { value: `${fmtNum(selPart.sx)}, ${fmtNum(selPart.sy)}, ${fmtNum(selPart.sz)}`, type: 'Vector3' };
      if (lower === 'selected.anchored') return { value: String(selPart.anchored), type: 'boolean' };
      if (lower === 'selected.cancollide') return { value: String(selPart.canCollide), type: 'boolean' };
      if (lower === 'selected.transparency') return { value: fmtNum(selPart.transparency ?? 0), type: 'number' };
    }
    const evalLua = (window as any).__kiemfpEvalLua;
    if (typeof evalLua === 'function') {
      try {
        const res = evalLua(trimmed);
        if (res && typeof res === 'object') {
          const val = String(res.text ?? (res.ok ? 'nil' : 'error'));
          return { value: val, type: res.ok ? typeof res.value : 'error' };
        }
        return { value: String(res ?? 'nil'), type: typeof res };
      } catch (e) {
        return { value: String(e), type: 'error' };
      }
    }
    // Live DataModel property lookup: e.g. "Workspace.Baseplate.Position"
    if (st?.parts && /^workspace\./i.test(trimmed)) {
      const segs = trimmed.split('.');
      const targetName = segs[1];
      const prop = segs[2]?.toLowerCase();
      const part = st.parts.find((p) => p.name.toLowerCase() === String(targetName || '').toLowerCase());
      if (part) {
        if (!prop) return { value: part.name, type: 'Instance' };
        if (prop === 'position') return { value: `${fmtNum(part.x)}, ${fmtNum(part.y)}, ${fmtNum(part.z)}`, type: 'Vector3' };
        if (prop === 'size') return { value: `${fmtNum(part.sx)}, ${fmtNum(part.sy)}, ${fmtNum(part.sz)}`, type: 'Vector3' };
        if (prop === 'anchored') return { value: String(part.anchored), type: 'boolean' };
        if (prop === 'cancollide') return { value: String(part.canCollide), type: 'boolean' };
        if (prop === 'transparency') return { value: fmtNum(part.transparency ?? 0), type: 'number' };
        if (prop === 'classname') return { value: part.className, type: 'string' };
        if (prop === 'name') return { value: part.name, type: 'string' };
      }
    }
    if (exp) {
      const ptr = writeScratchString(trimmed);
      exp.rbx_studio_wasm_ui_event(26, 0, ptr);
      wasmStateDirty = true;
    }
    return { value: '(evaluated)', type: 'expr' };
  }

  function renderDebuggerDock(): void {
    const tabLabels: Record<DebuggerTabKey, string> = {
      callstack: 'Call Stack',
      watch: 'Watch',
      breakpoints: 'Breakpoints',
      remote: 'Remote Debugger',
    };
    dbgTitleEl.textContent = `Debugger - ${tabLabels[debuggerTab]}`;
    dockDebugger.querySelectorAll<HTMLButtonElement>('[data-dbg-tab]').forEach((btn) => {
      btn.classList.toggle('is-active', btn.dataset.dbgTab === debuggerTab);
    });

    const running = isSimulationRunning(state) || playMode;
    if (debuggerTab === 'callstack') {
      const stateLabel = debuggerPaused ? 'Paused' : running ? 'Running' : 'Edit Mode';
      const dotColor = debuggerPaused ? '#d98a00' : running ? '#2e9e44' : '#8a8a8a';
      dbgToolbarEl.innerHTML = `
        <span class="st-dbg-status-dot" style="background:${dotColor}"></span>
        <span>${stateLabel}</span>
        <button type="button" class="st-dbg-btn" data-dbg-act="pause" ${!running || debuggerPaused ? 'disabled' : ''}>Pause</button>
        <button type="button" class="st-dbg-btn" data-dbg-act="continue" ${!debuggerPaused ? 'disabled' : ''}>Continue</button>
        <button type="button" class="st-dbg-btn" data-dbg-act="step-into" ${!running ? 'disabled' : ''}>Step Into</button>
        <button type="button" class="st-dbg-btn" data-dbg-act="step-over" ${!running ? 'disabled' : ''}>Step Over</button>
        <button type="button" class="st-dbg-btn" data-dbg-act="step-out" ${!running ? 'disabled' : ''}>Step Out</button>
      `;
      const activeScript =
        activeDocTab !== 'place' ? openScriptTabs.find((t) => t.id === activeDocTab) : openScriptTabs[0];
      const frames: { idx: number; name: string; src: string; line: number; what: string }[] = [];
      if (debuggerPaused || running) {
        if (activeScript) {
          const lineCount = Math.max(1, activeScript.source.split('\n').length);
          const curLine = Math.min(lineCount, 1 + (debuggerStepCount % lineCount));
          frames.push({ idx: 0, name: '<chunk>', src: activeScript.name, line: curLine, what: activeScript.className });
        }
        frames.push({
          idx: frames.length,
          name: playMode ? 'RCC.Heartbeat' : 'Studio.Step',
          src: liveRoomId || `${state?.placeTitle || 'Baseplate'}.rbxl`,
          line: 1,
          what: playMode ? 'Server' : 'Edit',
        });
      }
      dbgBodyEl.innerHTML = frames.length
        ? `<table class="st-dbg-table"><thead><tr><th>#</th><th>Function</th><th>Script</th><th>Line</th><th>Context</th></tr></thead><tbody>${frames
            .map(
              (f) =>
                `<tr class="st-dbg-row"><td>${f.idx}</td><td>${escapeHtml(f.name)}</td><td>${escapeHtml(f.src)}</td><td>${f.line}</td><td>${escapeHtml(f.what)}</td></tr>`,
            )
            .join('')}</tbody></table>`
        : `<div class="st-dbg-row">Not running: press Play (F5) or open a Script to inspect execution frames.</div>`;
    } else if (debuggerTab === 'watch') {
      dbgToolbarEl.innerHTML = `
        <input type="text" class="st-dbg-input" id="st-dbg-watch-input" placeholder="Add watch expression (e.g. Workspace.Baseplate.Position)" />
        <button type="button" class="st-dbg-btn" data-dbg-act="add-watch">Add</button>
        <button type="button" class="st-dbg-btn" data-dbg-act="refresh-watch">Refresh</button>
      `;
      const rows = debuggerWatches
        .map((expr, idx) => {
          const r = evalWatchExpr(expr);
          return `<tr class="st-dbg-row"><td>${escapeHtml(expr)}</td><td>${escapeHtml(r.value)}</td><td>${escapeHtml(r.type)}</td><td><button type="button" class="st-dbg-btn" data-dbg-rm-watch="${idx}">×</button></td></tr>`;
        })
        .join('');
      dbgBodyEl.innerHTML = debuggerWatches.length
        ? `<table class="st-dbg-table"><thead><tr><th>Expression</th><th>Value</th><th>Type</th><th></th></tr></thead><tbody>${rows}</tbody></table>`
        : `<div class="st-dbg-row">No watch expressions. Add one above (e.g. selected.position, players.count).</div>`;
      const inp = document.getElementById('st-dbg-watch-input') as HTMLInputElement | null;
      inp?.addEventListener('keydown', (ev) => {
        if (ev.key === 'Enter') {
          const v = inp.value.trim();
          if (v && !debuggerWatches.includes(v)) {
            debuggerWatches.push(v);
            renderDebuggerDock();
          }
        }
      });
    } else if (debuggerTab === 'breakpoints') {
      const activeScript = activeDocTab !== 'place' ? openScriptTabs.find((t) => t.id === activeDocTab) : undefined;
      dbgToolbarEl.innerHTML = `
        <button type="button" class="st-dbg-btn" data-dbg-act="add-bp" ${activeScript ? '' : 'disabled'}>Toggle at Line</button>
        <button type="button" class="st-dbg-btn" data-dbg-act="clear-bp" ${debuggerBreakpoints.length ? '' : 'disabled'}>Delete All</button>
      `;
      const rows = debuggerBreakpoints
        .map(
          (bp) =>
            `<tr class="st-dbg-row">
              <td><input type="checkbox" data-dbg-bp-toggle="${bp.id}"${bp.enabled ? ' checked' : ''} /></td>
              <td><button type="button" class="st-dbg-btn" data-dbg-bp-jump="${bp.id}">${escapeHtml(bp.scriptName)}:${bp.line}</button></td>
              <td><button type="button" class="st-dbg-btn" data-dbg-bp-rm="${bp.id}">Remove</button></td>
            </tr>`,
        )
        .join('');
      dbgBodyEl.innerHTML = debuggerBreakpoints.length
        ? `<table class="st-dbg-table"><thead><tr><th>On</th><th>Location</th><th></th></tr></thead><tbody>${rows}</tbody></table>`
        : `<div class="st-dbg-row">No breakpoints set. Open a Script and click the line gutter to toggle one.</div>`;
    } else {
      const placeRoom = liveRoomId || (state?.placeTitle ? `studio-${state.placeTitle}` : 'studio-0');
      const connected = Boolean(liveRoomId && playMode);
      const dotColor = remoteDbgAttached && connected ? '#2e9e44' : connected ? '#d98a00' : '#8a8a8a';
      dbgToolbarEl.innerHTML = `
        <span class="st-dbg-status-dot" style="background:${dotColor}"></span>
        <span>${remoteDbgAttached ? 'Attached' : 'Detached'}</span>
        <button type="button" class="st-dbg-btn" data-dbg-act="remote-attach">${remoteDbgAttached ? 'Detach' : 'Attach'}</button>
        <button type="button" class="st-dbg-btn" data-dbg-act="remote-refresh" ${connected ? '' : 'disabled'}>Refresh Snapshot</button>
      `;
      const rttText = lastPollRttMs !== null ? `${lastPollRttMs} ms` : '-';
      dbgBodyEl.innerHTML = `<table class="st-dbg-table"><tbody>
        <tr class="st-dbg-row"><td>Room Session</td><td>${escapeHtml(placeRoom)}</td></tr>
        <tr class="st-dbg-row"><td>Connection</td><td>${connected ? 'Connected (RCC)' : 'Idle (Edit Mode)'}</td></tr>
        <tr class="st-dbg-row"><td>Client Peers</td><td>${livePlayers.length}</td></tr>
        <tr class="st-dbg-row"><td>Server Peers</td><td>${connected ? 1 : 0}</td></tr>
        <tr class="st-dbg-row"><td>Dynamic Parts</td><td>${liveDynParts.length}</td></tr>
        <tr class="st-dbg-row"><td>Poll RTT</td><td>${rttText}</td></tr>
      </tbody></table>`;
    }
  }

  dockDebugger.addEventListener('click', (ev) => {
    const target = ev.target as HTMLElement;
    const tabBtn = target.closest('[data-dbg-tab]') as HTMLElement | null;
    if (tabBtn) {
      debuggerTab = (tabBtn.dataset.dbgTab as DebuggerTabKey) || 'callstack';
      renderDebuggerDock();
      if (state) renderRibbon(state);
      return;
    }
    const rmWatch = target.closest('[data-dbg-rm-watch]') as HTMLElement | null;
    if (rmWatch) {
      const idx = Number(rmWatch.dataset.dbgRmWatch || -1);
      if (idx >= 0) debuggerWatches.splice(idx, 1);
      renderDebuggerDock();
      return;
    }
    const bpJump = target.closest('[data-dbg-bp-jump]') as HTMLElement | null;
    if (bpJump) {
      const bp = debuggerBreakpoints.find((b) => b.id === Number(bpJump.dataset.dbgBpJump));
      if (bp) {
        const node = (state?.explorer || []).find((n) => n.id === bp.scriptId);
        if (node) openScriptTab(node);
      }
      return;
    }
    const bpRm = target.closest('[data-dbg-bp-rm]') as HTMLElement | null;
    if (bpRm) {
      const id = Number(bpRm.dataset.dbgBpRm || 0);
      const idx = debuggerBreakpoints.findIndex((b) => b.id === id);
      if (idx >= 0) debuggerBreakpoints.splice(idx, 1);
      syncScriptGutter();
      renderDebuggerDock();
      return;
    }
    const actBtn = target.closest('[data-dbg-act]') as HTMLElement | null;
    if (!actBtn) return;
    const act = actBtn.dataset.dbgAct;
    if (act === 'pause') {
      debuggerPaused = true;
      if (playMode && playState === 'playing') {
        togglePlayPause();
      }
      renderDebuggerDock();
    } else if (act === 'continue') {
      debuggerPaused = false;
      if (playMode && playState === 'paused') {
        togglePlayPause();
      }
      renderDebuggerDock();
    } else if (act === 'step-into' || act === 'step-over' || act === 'step-out') {
      debuggerStepCount++;
      renderDebuggerDock();
    } else if (act === 'add-watch') {
      const inp = document.getElementById('st-dbg-watch-input') as HTMLInputElement | null;
      const v = inp?.value.trim() || '';
      if (v && !debuggerWatches.includes(v)) {
        debuggerWatches.push(v);
        renderDebuggerDock();
      }
    } else if (act === 'refresh-watch') {
      renderDebuggerDock();
    } else if (act === 'add-bp') {
      const activeScript = activeDocTab !== 'place' ? openScriptTabs.find((t) => t.id === activeDocTab) : undefined;
      if (activeScript) {
        const pos = scriptTextareaEl.selectionStart || 0;
        const line = activeScript.source.slice(0, pos).split('\n').length;
        toggleBreakpoint(activeScript.id, activeScript.name, line);
      }
    } else if (act === 'clear-bp') {
      debuggerBreakpoints.length = 0;
      syncScriptGutter();
      renderDebuggerDock();
    } else if (act === 'remote-attach') {
      remoteDbgAttached = !remoteDbgAttached;
      renderDebuggerDock();
    } else if (act === 'remote-refresh') {
      void pollLiveRoom();
      renderDebuggerDock();
    }
  });

  dockDebugger.addEventListener('change', (ev) => {
    const target = ev.target as HTMLInputElement;
    const bpId = target.dataset.dbgBpToggle;
    if (bpId) {
      const bp = debuggerBreakpoints.find((b) => b.id === Number(bpId));
      if (bp) {
        bp.enabled = target.checked;
        syncScriptGutter();
      }
    }
  });

  function beginInlineRename(id: number): void {
    if (!state || id < 100) return;
    if (state.selectedId !== id) dispatchEvent(10, id);
    const node = (state.explorer || []).find((n) => n.id === id);
    if (!node) return;
    const row = explorerTree.querySelector(`.st-exp-row[data-exp-id="${id}"]`) as HTMLElement | null;
    if (!row) {
      const inp = propsBody.querySelector('[data-prop-name]') as HTMLInputElement | null;
      if (inp) {
        inp.focus();
        inp.select();
      }
      return;
    }
    const nameSpan = row.querySelector('.st-exp-name') as HTMLElement | null;
    if (!nameSpan || row.querySelector('.st-exp-rename-input')) return;
    const input = document.createElement('input');
    input.type = 'text';
    input.className = 'st-exp-rename-input';
    input.value = node.name;
    nameSpan.replaceWith(input);
    input.focus();
    input.select();
    let done = false;
    const commit = (save: boolean) => {
      if (done) return;
      done = true;
      const next = input.value.trim();
      if (save && next && next !== node.name) {
        dispatchEvent(16, id, next);
        const tab = openScriptTabs.find((t) => t.id === id);
        if (tab) {
          tab.name = next;
          renderDocTabs();
        }
      } else if (state) {
        renderExplorer(state);
      }
    };
    input.addEventListener('keydown', (ev) => {
      ev.stopPropagation();
      if (ev.key === 'Enter') {
        ev.preventDefault();
        commit(true);
      } else if (ev.key === 'Escape') {
        ev.preventDefault();
        commit(false);
      }
    });
    input.addEventListener('blur', () => commit(true));
  }

  function selectAllParts(): void {
    if (!state?.parts?.length) return;
    const ids = state.parts.map((p) => p.id).filter((id) => id >= 100);
    if (ids.length) applyMarqueeSelection(ids, false);
  }

  function isDescendantOf(candidateParentId: number, ancestorId: number): boolean {
    if (!state?.explorer) return false;
    const byId = new Map<number, StudioExplorerNode>();
    for (const n of state.explorer) byId.set(n.id, n);
    let cur = byId.get(candidateParentId);
    const seen = new Set<number>();
    while (cur && !seen.has(cur.id)) {
      if (cur.id === ancestorId) return true;
      seen.add(cur.id);
      cur = cur.parentId ? byId.get(cur.parentId) : undefined;
    }
    return false;
  }

  let draggedExpIds: number[] = [];
  let dragExpandTimer: number | null = null;
  let dragExpandTargetId = 0;
  let explorerClipboardIds: number[] = [];
  let explorerClipboardCut = false;

  const clearDragExpandTimer = () => {
    if (dragExpandTimer !== null) {
      window.clearTimeout(dragExpandTimer);
      dragExpandTimer = null;
    }
    dragExpandTargetId = 0;
  };

  const clearDragVisuals = () => {
    clearDragExpandTimer();
    explorerTree.querySelectorAll('.is-drop-target').forEach((el) => el.classList.remove('is-drop-target'));
    explorerTree.querySelectorAll('.is-dragging').forEach((el) => el.classList.remove('is-dragging'));
  };

  const getDraggableTargetIds = (fallbackId?: number): number[] => {
    if (selectedIds.size > 0) {
      const sel = Array.from(selectedIds).filter((id) => id >= 100);
      if (sel.length > 0 && (!fallbackId || selectedIds.has(fallbackId))) return sel;
    }
    if (fallbackId && fallbackId >= 100) return [fallbackId];
    if (state?.selectedId && state.selectedId >= 100) return [state.selectedId];
    return [];
  };

  function copyExplorerIds(ids: number[]): void {
    const valid = ids.filter((id) => id >= 100);
    if (!valid.length) return;
    explorerClipboardIds = [...valid];
    explorerClipboardCut = false;
    void nativeInput?.copySelection();
  }

  function cutExplorerIds(ids: number[]): void {
    const valid = ids.filter((id) => id >= 100);
    if (!valid.length) return;
    explorerClipboardIds = [...valid];
    explorerClipboardCut = true;
    void nativeInput?.cutSelection();
  }

  function duplicateExplorerIds(ids: number[]): void {
    const valid = ids.filter((id) => id >= 100);
    if (!valid.length) return;
    const dupIds: number[] = [];
    for (const sid of valid) {
      const before = new Set((state?.explorer || []).map((n) => n.id));
      dispatchEvent(10, sid);
      dispatchEvent(9, 27);
      state = syncState() || state;
      const created = (state?.explorer || []).find((n) => !before.has(n.id));
      if (created) dupIds.push(created.id);
    }
    if (dupIds.length > 0) {
      selectedIds.clear();
      for (const did of dupIds) selectedIds.add(did);
      dispatchEvent(10, dupIds[dupIds.length - 1], dupIds.length > 1 ? dupIds.join(',') : '');
      notifyExplorerInserted(dupIds[dupIds.length - 1]);
    }
    state = syncState() || state;
    if (state) {
      renderExplorer(state);
      renderProperties(state);
    }
    glViewport.markDirty();
    viewportDirty = true;
  }

  function pasteIntoTarget(targetId: number): void {
    if (!state || targetId <= 0) return;
    const srcIds = (
      explorerClipboardIds.length > 0
        ? explorerClipboardIds
        : getDraggableTargetIds()
    ).filter((id) => id >= 100);
    if (!srcIds.length) {
      return;
    }
    const resultIds: number[] = [];
    expandedNodes.add(targetId);
    exp?.rbx_studio_wasm_ui_event(28, 1, 0);
    try {
      if (explorerClipboardCut) {
        for (const srcId of srcIds) {
          if (srcId === targetId || isDescendantOf(targetId, srcId)) continue;
          dispatchEvent(19, srcId, `parent=${targetId}`);
          resultIds.push(srcId);
        }
        explorerClipboardCut = false;
        explorerClipboardIds = [];
      } else {
        for (const srcId of srcIds) {
          if (isDescendantOf(targetId, srcId)) continue;
          const before = new Set((state?.explorer || []).map((n) => n.id));
          dispatchEvent(10, srcId);
          dispatchEvent(9, 27);
          state = syncState() || state;
          const created = (state?.explorer || []).find((n) => !before.has(n.id));
          if (created) {
            if (created.parentId !== targetId) {
              dispatchEvent(19, created.id, `parent=${targetId}`);
            }
            resultIds.push(created.id);
          }
        }
      }
    } finally {
      exp?.rbx_studio_wasm_ui_event(28, 0, 0);
    }
    state = syncState() || state;
    if (resultIds.length > 0) {
      selectedIds.clear();
      for (const rid of resultIds) selectedIds.add(rid);
      dispatchEvent(10, resultIds[resultIds.length - 1], resultIds.length > 1 ? resultIds.join(',') : '');
    }
    if (state) {
      renderExplorer(state);
      renderProperties(state);
    }
    viewportDirty = true;
    glViewport.markDirty();
  }

  function groupExplorerIds(ids: number[], className: 'Model' | 'Folder' = 'Model'): void {
    /* Bracket compound insert+reparent mutations so Undo reverts the whole Group in one step. */
    exp?.rbx_studio_wasm_ui_event(28, 1, 0);
    try {
      const valid = ids.filter((id) => id >= 100);
      if (!valid.length || !state) return;
      const firstNode = (state.explorer || []).find((n) => n.id === valid[0]);
      const targetParent = firstNode?.parentId || 1;
      const beforeExp = new Set((state.explorer || []).map((n) => n.id));
      dispatchEvent(24, targetParent, className);
      state = syncState() || state;
      const createdModel = (state?.explorer || []).find((n) => !beforeExp.has(n.id));
      const modelId =
        createdModel?.id ||
        (state?.selectedId && state.selectedId >= 100 && !valid.includes(state.selectedId)
          ? state.selectedId
          : 0);
      if (modelId >= 100) {
        expandedNodes.add(targetParent);
        expandedNodes.add(modelId);
        for (const sid of valid) {
          if (sid !== modelId) dispatchEvent(19, sid, `parent=${modelId}`);
        }
        selectedIds.clear();
        selectedIds.add(modelId);
        dispatchEvent(10, modelId);
        state = syncState() || state;
        if (state) {
          renderExplorer(state);
          renderProperties(state);
        }
        glViewport.markDirty();
        viewportDirty = true;
      }
    } finally {
      exp?.rbx_studio_wasm_ui_event(28, 0, 0);
    }
  }

  function ungroupExplorerIds(ids: number[]): void {
    /* Bracket compound reparent+delete mutations so Undo reverts the whole Ungroup in one step. */
    exp?.rbx_studio_wasm_ui_event(28, 1, 0);
    try {
      if (!state) return;
      const valid = ids.filter((id) => id >= 100);
      const modelIds = valid.filter((id) => {
        const cls = (state?.explorer || []).find((n) => n.id === id)?.className;
        return cls === 'Model' || cls === 'Folder';
      });
      if (!modelIds.length) return;
      const movedIds: number[] = [];
      for (const modelId of modelIds) {
        const modelNode = (state?.explorer || []).find((n) => n.id === modelId);
        const targetParent = modelNode?.parentId || 1;
        const children = (state?.explorer || []).filter((n) => n.parentId === modelId);
        for (const ch of children) {
          dispatchEvent(19, ch.id, `parent=${targetParent}`);
          movedIds.push(ch.id);
        }
        dispatchEvent(10, modelId);
        dispatchEvent(9, 26, '');
        selectedIds.delete(modelId);
      }
      state = syncState() || state;
      if (movedIds.length > 0) {
        selectedIds.clear();
        for (const mid of movedIds) selectedIds.add(mid);
        dispatchEvent(10, movedIds[movedIds.length - 1], movedIds.length > 1 ? movedIds.join(',') : '');
      }
      if (state) {
        renderExplorer(state);
        renderProperties(state);
      }
      glViewport.markDirty();
      viewportDirty = true;
    } finally {
      exp?.rbx_studio_wasm_ui_event(28, 0, 0);
    }
  }

  function selectChildrenOf(targetId: number): void {
    if (!state || targetId <= 0) return;
    const children = (state.explorer || []).filter((n) => n.parentId === targetId);
    if (!children.length) {
      return;
    }
    expandedNodes.add(targetId);
    const childIds = children.map((c) => c.id);
    applyMarqueeSelection(childIds, false);
    state = syncState() || state;
    if (state) {
      renderExplorer(state);
      renderProperties(state);
    }
    viewportDirty = true;
    glViewport.markDirty();
  }

  function openExplorerContextMenu(targetId: number, clientX: number, clientY: number): void {
    if (!state) return;
    const targetNode = (state.explorer || []).find((n) => n.id === targetId);
    if (!targetNode) return;
    const isScriptNode = SCRIPT_CLASSES.has(targetNode.className);
    const isService = targetId < 100;
    const canModify = !isService;
    const actionIds = getDraggableTargetIds(targetId);
    const hasChildren = (state.explorer || []).some((n) => n.parentId === targetId);
    const hasModelTarget = actionIds.some((id) => {
      const cls = (state?.explorer || []).find((n) => n.id === id)?.className;
      return cls === 'Model' || cls === 'Folder';
    });
    const isPartTarget = (state.parts || []).some((p) => p.id === targetId);

    if (!selectedIds.has(targetId)) {
      selectedIds.clear();
      selectedIds.add(targetId);
      dispatchEvent(10, targetId);
      renderExplorer(state);
      renderProperties(state);
    }

    closeOutputCtxMenu();
    closeOutputOptsMenu();
    const menu = document.createElement('div');
    menu.className = 'st-ctx-menu';
    menu.setAttribute('role', 'menu');
    menu.style.left = `${Math.max(12, clientX)}px`;
    menu.style.top = `${Math.max(12, clientY)}px`;

    const addSep = () => {
      const s = document.createElement('div');
      s.className = 'st-ctx-sep';
      menu.appendChild(s);
    };
    const addItem = (
      label: string,
      shortcut: string,
      onClick: () => void,
      opts?: { disabled?: boolean; icon?: string },
    ) => {
      const b = document.createElement('button');
      b.type = 'button';
      b.className = 'st-ctx-item';
      b.setAttribute('role', 'menuitem');
      if (opts?.disabled) {
        b.disabled = true;
        b.style.cursor = 'default';
      }
      const ico = document.createElement('span');
      ico.className = 'st-ctx-icon';
      ico.setAttribute('aria-hidden', 'true');
      if (opts?.icon) {
        const im = document.createElement('img');
        im.src = bustStudioIconUrl(themedStudioIconUrl(opts.icon, state?.theme === 'dark'));
        im.width = 16;
        im.height = 16;
        im.alt = '';
        im.draggable = false;
        ico.appendChild(im);
      }
      b.appendChild(ico);
      const lbl = document.createElement('span');
      lbl.className = 'st-ctx-label';
      lbl.textContent = label;
      b.appendChild(lbl);
      if (shortcut) {
        const sc = document.createElement('span');
        sc.className = 'st-ctx-shortcut';
        sc.textContent = shortcut;
        b.appendChild(sc);
      }
      if (!opts?.disabled) {
        b.addEventListener('click', (ev) => {
          ev.stopPropagation();
          closeOutputCtxMenu();
          onClick();
        });
      }
      menu.appendChild(b);
    };

    if (isScriptNode) {
      addItem('Open', '', () => openScriptTab(targetNode), { icon: '/studio-icons/ribbon_script_16.png' });
      addSep();
    }
    addItem('Cut', 'Ctrl+X', () => cutExplorerIds(actionIds), { disabled: !canModify, icon: '/studio-icons/ribbon_cut_16.png' });
    addItem('Copy', 'Ctrl+C', () => copyExplorerIds(actionIds), { disabled: !canModify, icon: '/studio-icons/ribbon_copy_16.png' });
    addItem('Paste Into', 'Ctrl+Shift+V', () => pasteIntoTarget(targetId), {
      disabled: explorerClipboardIds.length === 0 && !canModify,
      icon: '/studio-icons/ribbon_paste_16.png',
    });
    addItem('Duplicate', 'Ctrl+D', () => duplicateExplorerIds(actionIds), { disabled: !canModify, icon: '/studio-icons/ribbon_duplicate_16.png' });
    addItem('Delete', 'Del', () => deleteSelectedItems(), { disabled: !canModify, icon: '/studio-icons/ctx_delete.png' });
    addSep();
    addItem('Rename', 'F2', () => beginInlineRename(targetId), { disabled: !canModify, icon: '/studio-icons/ribbon_textbox_16.png' });
    addSep();
    addItem('Group', 'Ctrl+G', () => groupExplorerIds(actionIds), { disabled: !canModify, icon: '/studio-icons/ribbon_group_16.png' });
    addItem('Ungroup', 'Ctrl+U', () => ungroupExplorerIds(actionIds), { disabled: !hasModelTarget, icon: '/studio-icons/ribbon_ungroup_16.png' });
    addSep();
    addItem('Select Children', '', () => selectChildrenOf(targetId), { disabled: !hasChildren, icon: '/studio-icons/ribbon_selectchildren_16.png' });
    addItem('Zoom To', 'F', () => {
      if (isPartTarget) {
        focusSelectedPart();
      } else {
        const kids = (state?.explorer || []).filter((n) => n.parentId === targetId).map((c) => c.id);
        const firstPart = (state?.parts || []).find((p) => p.id === targetId || kids.includes(p.id));
        if (firstPart) {
          glViewport.focusPart(firstPart);
          glViewport.markDirty();
          viewportDirty = true;
        }
      }
    }, { disabled: !isPartTarget && !hasChildren, icon: '/studio-icons/ctx_zoomto.png' });
    addSep();
    addItem('Insert Object...', 'Ctrl+I', () => {
      selectedLivePartId = null;
      selectedLiveNodeKey = null;
      dispatchEvent(10, targetId);
      modalAnchorRect = {
        modalName: 'insert_object',
        rect: { left: clientX, top: clientY, right: clientX, bottom: clientY, width: 0, height: 0 },
      };
      dispatchEvent(14, 0, 'insert_object');
    }, { icon: '/studio-icons/ribbon_insertobject_16.png' });

    document.body.appendChild(menu);
    const expMenuRect = menu.getBoundingClientRect();
    const expClampedX = Math.max(12, Math.min(clientX, window.innerWidth - expMenuRect.width - 12));
    const expClampedY = Math.max(12, Math.min(clientY, window.innerHeight - expMenuRect.height - 12));
    menu.style.left = `${Math.round(expClampedX)}px`;
    menu.style.top = `${Math.round(expClampedY)}px`;
    outputCtxMenu = menu;
  }

  /* ---- Interactive 2-Click Constraint Tool Hint & Picking ---- */
  const constraintHintEl = document.createElement('div');
  constraintHintEl.className = 'st-constraint-hint';
  constraintHintEl.id = 'st-constraint-hint';
  constraintHintEl.hidden = true;
  constraintHintEl.innerHTML = `<span id="st-constraint-hint-text"></span><button type="button" id="st-constraint-cancel">Cancel</button>`;
  viewportWrap.appendChild(constraintHintEl);
  const constraintHintTextEl = constraintHintEl.querySelector('#st-constraint-hint-text') as HTMLElement;
  constraintHintEl.querySelector('#st-constraint-cancel')?.addEventListener('click', (ev) => {
    ev.stopPropagation();
    constraintTool.cancel();
    updateConstraintHint();
  });

  function updateConstraintHint(): void {
    const phase = constraintTool.getPhase();
    const cls = constraintTool.getActiveClass();
    if (phase === 'idle' || !cls) {
      constraintHintEl.hidden = true;
      canvas.style.cursor = '';
      return;
    }
    constraintHintEl.hidden = false;
    canvas.style.cursor = 'crosshair';
    constraintHintTextEl.textContent =
      phase === 'pick_first_attachment'
        ? `${cls}: Click first part surface for Attachment0 (Esc to cancel)`
        : `${cls}: Click second part surface for Attachment1 (Esc to cancel)`;
  }
  updateConstraintHintFn = updateConstraintHint;

  window.addEventListener('keydown', (ev) => {
    if (ev.key === 'Escape' && constraintTool.getPhase() !== 'idle') {
      constraintTool.cancel();
      updateConstraintHint();
    }
  });

  /* ---- 60 FPS Hardware WebGL2 3D Viewport (idle-gated rAF) ---- */
  canvas.addEventListener('pointerdown', (ev) => {
    if (ev.button === 0 && constraintTool.getPhase() !== 'idle' && state) {
      const hit = glViewport.raycastSurface(ev.clientX, ev.clientY);
      if (hit && hit.hitId >= 100) {
        const part = (state.parts || []).find((p) => p.id === hit.hitId);
        if (part) {
          const emitted = constraintTool.pick({
            partId: part.id,
            worldPoint: { x: hit.x, y: hit.y, z: hit.z },
            worldNormal: { x: hit.nx, y: hit.ny, z: hit.nz },
            part,
          });
          updateConstraintHint();
          if (emitted) {
            const targetId = emitted.constraint.part0Id || part.id;
            dispatchEvent(24, targetId, emitted.constraint.className);
            expandedNodes.add(1);
            if (targetId >= 100) expandedNodes.add(targetId);
            const nextState = syncState();
            if (nextState) {
              if (nextState.selectedId >= 100) notifyExplorerInserted(nextState.selectedId);
              renderExplorer(nextState);
              renderProperties(nextState, true);
            }
            logOutput(
              `Created ${emitted.constraint.className} between #${emitted.constraint.part0Id} and #${emitted.constraint.part1Id ?? emitted.constraint.part0Id}`,
            );
          }
          ev.stopPropagation();
          ev.preventDefault();
          viewportDirty = true;
          glViewport.markDirty();
          return;
        }
      }
    }
    viewportDirty = true;
    glViewport.markDirty();
  }, { passive: false });
  canvas.addEventListener('pointerup', () => { viewportDirty = true; }, { passive: true });
  canvas.addEventListener('wheel', () => { viewportDirty = true; glViewport.markDirty(); }, { passive: true });
  window.addEventListener('resize', () => { viewportDirty = true; glViewport.markDirty(); }, { passive: true });
  let viewportResizeObserver: ResizeObserver | null = null;
  if (typeof ResizeObserver !== 'undefined' && viewportWrap) {
    viewportResizeObserver = new ResizeObserver(() => {
      viewportDirty = true;
      glViewport.markDirty();
    });
    viewportResizeObserver.observe(viewportWrap);
  }
  let webglUnavailableLogged = false;

  function drawViewport(now: number): void {
    if (pageTornDown) return;
    try {
      const rawMs = Math.max(1, now - lastTs);
      const dt = Math.min(0.1, Math.max(0.001, rawMs / 1000));
      lastTs = now;
      lastFrameMs = rawMs;
      const instFps = Math.min(240, 1000 / rawMs);
      smoothedFps = smoothedFps * 0.9 + instFps * 0.1;
      if (exp && !(playMode && playState === 'paused')) {
        exp.rbx_studio_wasm_step(dt);
      }
      if (!webglUnavailableLogged && glViewport.getStats().backend === 'unavailable') {
        webglUnavailableLogged = true;
        logOutput('WebGL2 context unavailable on viewport canvas');
      }
      if (state && state.screen === 1 && (!playMode || playContextMode === 'Server') && activeDocTab === 'place') {
        const serverLive = playMode && playContextMode === 'Server' && playState !== 'paused';
        const interpMoving = serverLive ? stepLivePlayerInterpolation(now) : false;
        if (viewportDirty || interpMoving || serverLive || glViewport.isAnimating()) {
          viewportDirty = false;
          const st = wasmStateDirty || serverLive ? syncState() || state : state;
          glViewport.render(buildRenderStateForViewport(st), selectedIds);
        }
      }
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      logOutput(`Viewport render error: ${msg}`);
    } finally {
      if (!pageTornDown) {
        viewportRafId = window.requestAnimationFrame(drawViewport);
      }
    }
  }

  /* ---- Persistent 1:1 Explorer event delegation & keyboard navigation ---- */
  const activateExplorerNode = (id: number) => {
    if (!state) return;
    const node = (state.explorer || []).find((n) => n.id === id);
    if (!node) return;
    if (SCRIPT_CLASSES.has(node.className)) {
      openScriptTab(node);
      return;
    }
    const hasKids = (state.explorer || []).some((c) => c.parentId === id);
    if (hasKids) {
      if (expandedNodes.has(id)) expandedNodes.delete(id);
      else expandedNodes.add(id);
      renderExplorer(state);
      return;
    }
    activeDocTab = 'place';
    renderDocTabs();
    const part = (state.parts || []).find((p) => p.id === id) || null;
    if (part) glViewport.focusPart(part);
  };

  explorerFilterInput?.addEventListener('input', () => {
    explorerFilter = explorerFilterInput.value;
    if (state) renderExplorer(state);
  });

  explorerTree.addEventListener('click', (ev) => {
    const target = ev.target as HTMLElement;
    const addBtn = target.closest('[data-exp-add]') as HTMLElement | null;
    if (addBtn) {
      ev.stopPropagation();
      const id = Number(addBtn.dataset.expAdd || 0);
      const r = addBtn.getBoundingClientRect();
      selectedLivePartId = null;
      selectedLiveNodeKey = null;
      dispatchEvent(10, id);
      if (r.width > 0 && r.height > 0) {
        modalAnchorRect = {
          modalName: 'insert_object',
          rect: { left: r.left, top: r.top, right: r.right, bottom: r.bottom, width: r.width, height: r.height },
        };
      }
      dispatchEvent(14, 0, 'insert_object');
      return;
    }
    const liveTwisty = target.closest('[data-live-twisty]') as HTMLElement | null;
    if (liveTwisty) {
      ev.stopPropagation();
      const key = String(liveTwisty.dataset.liveTwisty || '');
      if (key) {
        if (expandedLiveNodes.has(key)) expandedLiveNodes.delete(key);
        else expandedLiveNodes.add(key);
        if (state) renderExplorer(state);
      }
      return;
    }
    const twisty = target.closest('[data-twisty-id]') as HTMLElement | null;
    if (twisty) {
      ev.stopPropagation();
      const id = Number(twisty.dataset.twistyId || 0);
      if (expandedNodes.has(id)) expandedNodes.delete(id);
      else expandedNodes.add(id);
      if (state) renderExplorer(state);
      return;
    }
    const liveNodeRow = target.closest('[data-live-node]') as HTMLElement | null;
    if (liveNodeRow) {
      const key = String(liveNodeRow.dataset.liveNode || '');
      if (key) {
        selectedLiveNodeKey = key;
        selectedLivePartId = null;
        selectedIds.clear();
        if (playContextMode === 'Server') {
          viewportDirty = true;
          glViewport.markDirty();
        }
        if (state) {
          renderExplorer(state);
          renderProperties(state);
          renderRibbon(state);
        }
      }
      return;
    }
    const liveRow = target.closest('[data-live-part-id]') as HTMLElement | null;
    if (liveRow) {
      const lid = Number(liveRow.dataset.livePartId || 0);
      if (lid > 0) {
        selectedLivePartId = lid;
        selectedLiveNodeKey = null;
        selectedIds.clear();
        selectedIds.add(lid);
        if (playContextMode === 'Server') {
          viewportDirty = true;
          glViewport.markDirty();
        }
        if (state) {
          renderExplorer(state);
          renderProperties(state);
          renderRibbon(state);
          if (playContextMode === 'Server') {
            glViewport.render(buildRenderStateForViewport(state), selectedIds);
          }
        }
      }
      return;
    }
    const row = target.closest('[data-exp-id]') as HTMLElement | null;
    if (!row) {
      selectedLivePartId = null;
      selectedLiveNodeKey = null;
      dispatchEvent(10, 0);
      return;
    }
    selectedLiveNodeKey = null;
    const id = Number(row.dataset.expId || 0);
    const now = performance.now();
    const isDbl = id === lastExpClickId && now - lastExpClickTs < 400;
    lastExpClickId = isDbl ? 0 : id;
    lastExpClickTs = now;
    applySelectionClick(id, { ctrlKey: ev.ctrlKey, shiftKey: ev.shiftKey, metaKey: ev.metaKey });
    if (isDbl) {
      activateExplorerNode(id);
    }
  });

  explorerTree.addEventListener('contextmenu', (ev) => {
    const liveNodeRow = (ev.target as HTMLElement | null)?.closest('[data-live-node]') as HTMLElement | null;
    if (liveNodeRow) {
      ev.preventDefault();
      ev.stopPropagation();
      return;
    }
    const liveRow = (ev.target as HTMLElement | null)?.closest('[data-live-part-id]') as HTMLElement | null;
    if (!liveRow) {
      const expRow = (ev.target as HTMLElement | null)?.closest('[data-exp-id]') as HTMLElement | null;
      if (expRow) {
        ev.preventDefault();
        ev.stopPropagation();
        const expId = Number(expRow.dataset.expId || 0);
        if (expId > 0) {
          openExplorerContextMenu(expId, ev.clientX, ev.clientY);
        }
      }
      return;
    }
    ev.preventDefault();
    ev.stopPropagation();
    const lid = Number(liveRow.dataset.livePartId || 0);
    const live = liveDynParts.find((p) => p.id === lid);
    if (!live) return;
    selectedLivePartId = lid;
    selectedLiveNodeKey = null;
    selectedIds.clear();
    selectedIds.add(lid);
    if (state) {
      renderExplorer(state);
      renderProperties(state);
      renderRibbon(state);
    }
    closeOutputCtxMenu();
    closeOutputOptsMenu();
    const menu = document.createElement('div');
    menu.className = 'st-output-ctx-menu';
    menu.style.left = `${Math.min(window.innerWidth - 160, ev.clientX)}px`;
    menu.style.top = `${Math.min(window.innerHeight - 104, ev.clientY)}px`;
    const addItem = (label: string, onClick: () => void) => {
      const b = document.createElement('button');
      b.type = 'button';
      b.className = 'st-output-ctx-item';
      b.textContent = label;
      b.addEventListener('click', () => {
        closeOutputCtxMenu();
        onClick();
      });
      menu.appendChild(b);
    };
    addItem('Rename', () => {
      const targetRow = explorerTree.querySelector(`.st-exp-row[data-live-part-id="${lid}"]`) as HTMLElement | null;
      const nameSpan = targetRow?.querySelector('.st-exp-name') as HTMLElement | null;
      if (!nameSpan) {
        const inp = propsBody.querySelector('[data-live-prop-name]') as HTMLInputElement | null;
        if (inp) { inp.focus(); inp.select(); }
        return;
      }
      const inp = document.createElement('input');
      inp.type = 'text';
      inp.className = 'st-exp-rename-input';
      inp.value = live.name;
      nameSpan.replaceWith(inp);
      inp.focus();
      inp.select();
      let done = false;
      const commit = (save: boolean) => {
        if (done) return;
        done = true;
        const nextName = inp.value.trim();
        if (save && nextName && nextName !== live.name) {
          void updateLivePart(lid, { name: nextName });
        } else if (state) {
          renderExplorer(state);
        }
      };
      inp.addEventListener('keydown', (ke) => {
        if (ke.key === 'Enter') { ke.preventDefault(); commit(true); }
        else if (ke.key === 'Escape') { ke.preventDefault(); commit(false); }
      });
      inp.addEventListener('blur', () => commit(true));
    });
    addItem('Duplicate', () => {
      void duplicateLivePart(live);
    });
    addItem('Delete', () => {
      void deleteLivePart(lid);
    });
    document.body.appendChild(menu);
    const liveMenuRect = menu.getBoundingClientRect();
    const pad = 4;
    const liveClampedX = Math.max(pad, Math.min(ev.clientX, Math.max(pad, window.innerWidth - liveMenuRect.width - pad)));
    const liveClampedY = Math.max(pad, Math.min(ev.clientY, Math.max(pad, window.innerHeight - liveMenuRect.height - pad)));
    menu.style.left = `${Math.round(liveClampedX)}px`;
    menu.style.top = `${Math.round(liveClampedY)}px`;
    outputCtxMenu = menu;
  });

  explorerTree.addEventListener('keydown', (ev) => {
    if (!state || state.screen !== 1) return;
    const rows = Array.from(explorerTree.querySelectorAll('[data-exp-id]')) as HTMLElement[];
    if (!rows.length) return;
    const curIdx = rows.findIndex((r) => Number(r.dataset.expId) === state!.selectedId);
    if (ev.key === 'ArrowDown') {
      ev.preventDefault();
      const next = rows[Math.min(rows.length - 1, curIdx + 1)];
      if (next) dispatchEvent(10, Number(next.dataset.expId));
    } else if (ev.key === 'ArrowUp') {
      ev.preventDefault();
      const prev = rows[Math.max(0, curIdx - 1)];
      if (prev) dispatchEvent(10, Number(prev.dataset.expId));
    } else if (ev.key === 'ArrowRight' && state.selectedId > 0) {
      ev.preventDefault();
      expandedNodes.add(state.selectedId);
      if (explorerCtrl && !playMode) explorerCtrl.updateSubtree(state.selectedId);
      else renderExplorer(state);
    } else if (ev.key === 'ArrowLeft' && state.selectedId > 0) {
      ev.preventDefault();
      expandedNodes.delete(state.selectedId);
      if (explorerCtrl && !playMode) explorerCtrl.updateSubtree(state.selectedId);
      else renderExplorer(state);
    } else if (ev.key === 'F2' && state.selectedId >= 100) {
      ev.preventDefault();
      beginInlineRename(state.selectedId);
    } else if (ev.key === 'Delete' && (state.selectedId > 0 || selectedIds.size > 0 || selectedLivePartId !== null)) {
      ev.preventDefault();
      deleteSelectedItems();
    } else if (ev.key === 'Enter' && state.selectedId > 0) {
      ev.preventDefault();
      activateExplorerNode(state.selectedId);
    }
  });

  /* ---- Wire static controls ---- */
  fileBtn.addEventListener('click', (ev) => {
    ev.stopPropagation();
    closeSysMenu();
    closeRibbonCtxMenu();
    if (footerQueueOpen) {
      footerQueueOpen = false;
      renderFooterQueuePopup();
    }
    dispatchEvent(1);
  });
  document.getElementById('st-start-avatar-btn')?.addEventListener('click', (ev) => {
    ev.stopPropagation();
    closeSysMenu();
    closeRibbonCtxMenu();
    if (footerQueueOpen) {
      footerQueueOpen = false;
      renderFooterQueuePopup();
    }
    accountMenuAnchor = 'top';
    dispatchEvent(2);
  });
  accountBtn.addEventListener('click', (ev) => {
    ev.stopPropagation();
    closeSysMenu();
    closeRibbonCtxMenu();
    if (footerQueueOpen) {
      footerQueueOpen = false;
      renderFooterQueuePopup();
    }
    accountMenuAnchor = 'top';
    dispatchEvent(2);
  });
  collabBtn.addEventListener('click', () => {
    openLocalModal('manage_collaborators');
  });
  docTabClose.addEventListener('click', () => {
    requestClosePlaceTab();
  });

  window.addEventListener('dragend', () => {
    setPlayIframeDragBypass(false);
  });
  window.addEventListener('drop', () => {
    setPlayIframeDragBypass(false);
  });

  viewportWrap.addEventListener('dragover', (ev) => {
    if (!ev.dataTransfer?.types?.includes('application/x-roblox-toolbox')) return;
    ev.preventDefault();
    ev.dataTransfer.dropEffect = 'copy';
  });
  viewportWrap.addEventListener('drop', (ev) => {
    setPlayIframeDragBypass(false);
    const raw = ev.dataTransfer?.getData('application/x-roblox-toolbox');
    if (!raw) return;
    ev.preventDefault();
    try {
      const item = JSON.parse(raw) as ToolboxItem;
      if (playMode) {
        if (playContextMode === 'Server') {
          const hit = glViewport.raycastSurface
            ? glViewport.raycastSurface(ev.clientX, ev.clientY)
            : { ...raycastGroundPlane(ev.clientX, ev.clientY), nx: 0, ny: 1, nz: 0, hitId: 0 };
          void insertToolboxItem(item, hit.x, hit.y, hit.z);
          return;
        }
        const rect = viewportWrap.getBoundingClientRect();
        const u = rect.width > 0 ? Math.max(0, Math.min(1, (ev.clientX - rect.left) / rect.width)) : 0.5;
        const v = rect.height > 0 ? Math.max(0, Math.min(1, (ev.clientY - rect.top) / rect.height)) : 0.5;
        const cat = item.category || toolboxCtrl?.getState().category || 'models';
        const assetId = Number(item.assetId || 0);
        const cleanName = String(item.name || '').trim().slice(0, 63);
        sendBridgeMessage('insert_rbxm', {
          u,
          v,
          ...(assetId > 0 ? { assetId } : {}),
          name: cleanName || (assetId > 0 ? `Asset_${assetId}` : 'InsertedModel'),
          item: {
            ...item,
            category: cat,
            assetId,
            name: cleanName || item.name,
          },
        });
        toolboxCtrl?.recordRecent({ ...item, category: cat });
        return;
      }
      const hit = glViewport.raycastSurface
        ? glViewport.raycastSurface(ev.clientX, ev.clientY)
        : { ...raycastGroundPlane(ev.clientX, ev.clientY), nx: 0, ny: 1, nz: 0, hitId: 0 };
      void insertToolboxItem(item, hit.x, hit.y, hit.z);
    } catch {
      logOutput('Failed to parse dropped Toolbox item payload');
    }
  });

  qabEl.addEventListener('click', (ev) => {
    const btn = (ev.target as HTMLElement).closest('[data-qab]') as HTMLButtonElement | null;
    if (!btn || btn.disabled || btn.hasAttribute('disabled')) return;
    const cmd = btn.dataset.qab;
    const running = isSimulationRunning(state);
    if (cmd === 'new') {
      requestClosePlaceTab();
    } else if (cmd === 'undo') {
      performUndo();
    } else if (cmd === 'redo') {
      performRedo();
    } else if (cmd === 'play') {
      if (playMode && playState === 'paused') {
        togglePlayPause();
      } else if (mezLocalServerSelected) {
        void startLocalServerAndPlayers();
      } else {
        launchPlayMode(selectedPlayMode);
      }
    } else if (cmd === 'play-menu') {
      ev.stopPropagation();
      openRibbonSplitMenu('playGameActionGroup', btn);
    } else if (cmd === 'pause') {
      if (!running) return;
      togglePlayPause();
    } else if (cmd === 'sim-context') {
      getRibbonDispatchContext().togglePlaySimContext?.();
      if (mezCtxBtn) mezCtxBtn.textContent = playContextMode;
    } else if (cmd === 'stop') {
      if (!running) return;
      stopPlayViewport();
      dispatchEvent(9, 25);
    }
  });

  startSearch.addEventListener('input', () => {
    dispatchEvent(13, 0, startSearch.value);
  });
  startSearch.addEventListener('keydown', (ev) => {
    if (ev.key === 'Escape') {
      ev.preventDefault();
      ev.stopPropagation();
      if (startSearch.value) {
        startSearch.value = '';
        dispatchEvent(13, 0, '');
      } else {
        startSearch.blur();
      }
    }
  });

    appEl.querySelectorAll('[data-close-dock]').forEach((el) => {
    el.addEventListener('click', () => {
      const dock = (el as HTMLElement).dataset.closeDock;
      if (dock === 'toolbox') toggleToolbox(false);
      else if (dock === 'terrain') toggleTerrainEditor(false);
      else if (dock === 'utility') toggleUtilityDock(null);
      else if (dock === 'explorer') dispatchEvent(9, 20);
      else if (dock === 'properties') dispatchEvent(9, 21);
      else if (dock === 'output') dispatchEvent(9, 22);
      else if (dock === 'debugger') toggleDebuggerDock();
    });
  });

  explorerTree.addEventListener('dragstart', (ev) => {
    const row = (ev.target as HTMLElement | null)?.closest('.st-exp-row[data-exp-id]') as HTMLElement | null;
    const id = Number(row?.dataset.expId || 0);
    if (id < 100) {
      ev.preventDefault();
      return;
    }
    const ids =
      selectedIds.size > 0 && selectedIds.has(id)
        ? Array.from(selectedIds).filter((sid) => sid >= 100)
        : [id];
    draggedExpIds = ids;
    for (const sid of ids) {
      explorerTree.querySelector(`.st-exp-row[data-exp-id="${sid}"]`)?.classList.add('is-dragging');
    }
    if (ev.dataTransfer) {
      ev.dataTransfer.effectAllowed = 'move';
      ev.dataTransfer.setData('text/plain', ids.join(','));
    }
  });
  explorerTree.addEventListener('dragover', (ev) => {
    if (!draggedExpIds.length) return;
    const row = (ev.target as HTMLElement | null)?.closest('.st-exp-row[data-exp-id]') as HTMLElement | null;
    const targetId = Number(row?.dataset.expId || 0);
    explorerTree.querySelectorAll('.is-drop-target').forEach((el) => {
      if (el !== row) el.classList.remove('is-drop-target');
    });
    const isInvalid =
      !row ||
      targetId <= 0 ||
      draggedExpIds.some((srcId) => targetId === srcId || isDescendantOf(targetId, srcId));
    if (isInvalid) {
      clearDragExpandTimer();
      row?.classList.remove('is-drop-target');
      return;
    }
    ev.preventDefault();
    if (ev.dataTransfer) ev.dataTransfer.dropEffect = 'move';
    row.classList.add('is-drop-target');
    if (dragExpandTargetId !== targetId) {
      clearDragExpandTimer();
      const targetNode = (state?.explorer || []).find((n) => n.id === targetId);
      const isExpandable =
        targetNode &&
        !expandedNodes.has(targetId) &&
        (targetId < 100 ||
          targetNode.className === 'Folder' ||
          targetNode.className === 'Model' ||
          targetNode.className === 'Tool' ||
          (state?.explorer || []).some((c) => c.parentId === targetId));
      if (isExpandable) {
        dragExpandTargetId = targetId;
        dragExpandTimer = window.setTimeout(() => {
          dragExpandTimer = null;
          if (dragExpandTargetId === targetId && !expandedNodes.has(targetId)) {
            expandedNodes.add(targetId);
            if (state) renderExplorer(state);
          }
        }, 450);
      }
    }
  });
  explorerTree.addEventListener('dragleave', (ev) => {
    const row = (ev.target as HTMLElement | null)?.closest('.st-exp-row[data-exp-id]') as HTMLElement | null;
    if (!row) return;
    const related = ev.relatedTarget as Node | null;
    if (related && row.contains(related)) return;
    row.classList.remove('is-drop-target');
    const rowId = Number(row.dataset.expId || 0);
    if (rowId === dragExpandTargetId) {
      clearDragExpandTimer();
    }
  });
  explorerTree.addEventListener('drop', (ev) => {
    const srcIds = [...draggedExpIds];
    draggedExpIds = [];
    clearDragVisuals();
    if (!srcIds.length) return;
    const row = (ev.target as HTMLElement | null)?.closest('.st-exp-row[data-exp-id]') as HTMLElement | null;
    const targetId = Number(row?.dataset.expId || 0);
    if (targetId <= 0) return;
    const validSrcIds = srcIds.filter((srcId) => srcId >= 100 && srcId !== targetId && !isDescendantOf(targetId, srcId));
    if (!validSrcIds.length) return;
    ev.preventDefault();
    expandedNodes.add(targetId);
    for (const srcId of validSrcIds) {
      dispatchEvent(19, srcId, `parent=${targetId}`);
    }
    state = syncState() || state;
    if (state) {
      renderExplorer(state);
      renderProperties(state);
    }
    viewportDirty = true;
    glViewport.markDirty();
  });
  explorerTree.addEventListener('dragend', () => {
    draggedExpIds = [];
    clearDragVisuals();
  });

  function parseLuauVec3(val: unknown): [number, number, number] | null {
    if (Array.isArray(val) && val.length >= 3) {
      const x = Number(val[0]);
      const y = Number(val[1]);
      const z = Number(val[2]);
      if (Number.isFinite(x) && Number.isFinite(y) && Number.isFinite(z)) return [x, y, z];
    } else if (val && typeof val === 'object') {
      const o = val as Record<string, unknown>;
      const x = Number(o.x ?? o.X);
      const y = Number(o.y ?? o.Y);
      const z = Number(o.z ?? o.Z);
      if (Number.isFinite(x) && Number.isFinite(y) && Number.isFinite(z)) return [x, y, z];
    } else if (typeof val === 'string') {
      const parts = val.split(',').map((s) => Number(s.trim()));
      if (parts.length >= 3 && parts.slice(0, 3).every((n) => Number.isFinite(n))) {
        return [parts[0], parts[1], parts[2]];
      }
    }
    return null;
  }

  function parseLuauColor(val: unknown): [number, number, number] | null {
    let r = NaN;
    let g = NaN;
    let b = NaN;
    if (Array.isArray(val) && val.length >= 3) {
      r = Number(val[0]);
      g = Number(val[1]);
      b = Number(val[2]);
    } else if (val && typeof val === 'object') {
      const o = val as Record<string, unknown>;
      r = Number(o.r ?? o.R);
      g = Number(o.g ?? o.G);
      b = Number(o.b ?? o.B);
    } else {
      return null;
    }
    if (!Number.isFinite(r) || !Number.isFinite(g) || !Number.isFinite(b)) return null;
    if (r >= 0 && r <= 1 && g >= 0 && g <= 1 && b >= 0 && b <= 1) {
      r = Math.round(r * 255);
      g = Math.round(g * 255);
      b = Math.round(b * 255);
    }
    return [
      Math.max(0, Math.min(255, Math.round(r))),
      Math.max(0, Math.min(255, Math.round(g))),
      Math.max(0, Math.min(255, Math.round(b))),
    ];
  }

  function applyLuauMutationProp(
    pid: number,
    prop: string,
    value: unknown,
    vmIdToWasmId: Map<number, number>,
  ): void {
    const key = prop.trim().toLowerCase();
    const enumTail = (v: unknown): string => {
      const s = String(v ?? '').trim();
      const dot = s.lastIndexOf('.');
      return dot >= 0 ? s.slice(dot + 1) : s;
    };
    if (key === 'name') {
      dispatchEvent(16, pid, String(value ?? ''));
    } else if (key === 'position') {
      const v = parseLuauVec3(value);
      if (v) dispatchEvent(19, pid, `pos=${v[0].toFixed(2)},${v[1].toFixed(2)},${v[2].toFixed(2)}`);
    } else if (key === 'size') {
      const v = parseLuauVec3(value);
      if (v) dispatchEvent(19, pid, `size=${v[0].toFixed(2)},${v[1].toFixed(2)},${v[2].toFixed(2)}`);
    } else if (key === 'rotation' || key === 'orientation') {
      const v = parseLuauVec3(value);
      if (v) dispatchEvent(19, pid, `rot=${v[0].toFixed(2)},${v[1].toFixed(2)},${v[2].toFixed(2)}`);
    } else if (key === 'color' || key === 'color3') {
      const c = parseLuauColor(value);
      if (c) dispatchEvent(19, pid, `color=${c[0]},${c[1]},${c[2]}`);
    } else if (key === 'material') {
      const m = enumTail(value);
      if (m) dispatchEvent(18, pid, m);
    } else if (key === 'materialvariant') {
      dispatchEvent(19, pid, `materialVariant=${String(value ?? '').trim()}`);
    } else if (key === 'shape') {
      const sh = enumTail(value);
      if (sh) dispatchEvent(19, pid, `shape=${sh}`);
    } else if (key === 'topsurface') {
      const sf = enumTail(value);
      if (sf) dispatchEvent(19, pid, `topSurface=${sf}`);
    } else if (key === 'bottomsurface') {
      const sf = enumTail(value);
      if (sf) dispatchEvent(19, pid, `bottomSurface=${sf}`);
    } else if (key === 'frontsurface') {
      const sf = enumTail(value);
      if (sf) dispatchEvent(19, pid, `frontSurface=${sf}`);
    } else if (key === 'backsurface') {
      const sf = enumTail(value);
      if (sf) dispatchEvent(19, pid, `backSurface=${sf}`);
    } else if (key === 'leftsurface') {
      const sf = enumTail(value);
      if (sf) dispatchEvent(19, pid, `leftSurface=${sf}`);
    } else if (key === 'rightsurface') {
      const sf = enumTail(value);
      if (sf) dispatchEvent(19, pid, `rightSurface=${sf}`);
    } else if (key === 'pivotoffset') {
      const v = parseLuauVec3(value);
      if (v) dispatchEvent(19, pid, `pivotOffset=${v[0].toFixed(2)},${v[1].toFixed(2)},${v[2].toFixed(2)}`);
    } else if (key === 'tags') {
      dispatchEvent(19, pid, `tags=${String(value ?? '').trim()}`);
    } else if (key === 'addtag') {
      const t = String(value ?? '').trim();
      if (t) dispatchEvent(19, pid, `addTag=${t}`);
    } else if (key === 'removetag') {
      const t = String(value ?? '').trim();
      if (t) dispatchEvent(19, pid, `removeTag=${t}`);
    } else if (key === 'face') {
      const fc = enumTail(value);
      if (fc) dispatchEvent(19, pid, `face=${fc}`);
    } else if (key === 'texture') {
      dispatchEvent(19, pid, `texture=${String(value ?? '')}`);
    } else if (key === 'collisiongroup') {
      dispatchEvent(19, pid, `collisionGroup=${String(value ?? 'Default').trim() || 'Default'}`);
    } else if (key === 'anchored') {
      dispatchEvent(19, pid, `anchored=${value ? '1' : '0'}`);
    } else if (key === 'cancollide') {
      dispatchEvent(19, pid, `canCollide=${value ? '1' : '0'}`);
    } else if (key === 'cantouch') {
      dispatchEvent(19, pid, `canTouch=${value ? '1' : '0'}`);
    } else if (key === 'canquery') {
      dispatchEvent(19, pid, `canQuery=${value ? '1' : '0'}`);
    } else if (key === 'castshadow') {
      dispatchEvent(19, pid, `castShadow=${value ? '1' : '0'}`);
    } else if (key === 'massless') {
      dispatchEvent(19, pid, `massless=${value ? '1' : '0'}`);
    } else if (key === 'archivable') {
      dispatchEvent(19, pid, `archivable=${value ? '1' : '0'}`);
    } else if (key === 'locked') {
      const lv = Boolean(value);
      if (lv) lockedPartIds.add(pid);
      else lockedPartIds.delete(pid);
      dispatchEvent(19, pid, `locked=${lv ? '1' : '0'}`);
    } else if (key === 'transparency') {
      const t = Number(value);
      if (Number.isFinite(t)) dispatchEvent(19, pid, `transparency=${Math.max(0, Math.min(1, t))}`);
    } else if (key === 'reflectance') {
      const rf = Number(value);
      if (Number.isFinite(rf)) dispatchEvent(19, pid, `reflectance=${Math.max(0, Math.min(1, rf))}`);
    } else if (key === 'parent') {
      const rawPid = Number(value);
      const mapped = vmIdToWasmId.get(rawPid) ?? rawPid;
      if (Number.isFinite(mapped) && mapped > 0) {
        dispatchEvent(19, pid, `parent=${mapped}`);
      }
    }
  }

  function resolveLuauTargetId(
    rawId: unknown,
    rawName: unknown,
    vmIdToWasmId: Map<number, number>,
  ): number {
    const idNum = Number(rawId);
    if (Number.isFinite(idNum) && vmIdToWasmId.has(idNum)) {
      return vmIdToWasmId.get(idNum)!;
    }
    if (Number.isFinite(idNum) && idNum >= 100) {
      const existsInParts = (state?.parts || []).some((p) => p.id === idNum);
      const existsInExp = (state?.explorer || []).some((n) => n.id === idNum);
      if (existsInParts || existsInExp) return idNum;
    }
    const nameStr = typeof rawName === 'string' ? rawName.trim() : '';
    if (nameStr) {
      const partHit = (state?.parts || []).find((p) => p.name === nameStr);
      if (partHit && partHit.id >= 100) return partHit.id;
      const expHit = (state?.explorer || []).find((n) => n.name === nameStr);
      if (expHit && expHit.id >= 100) return expHit.id;
    }
    return 0;
  }

  function execCommandBarLuau(cmd: string): void {
    if (playMode && playContextMode === 'Server' && liveRoomId) {
      const roomId = liveRoomId;
      logOutput(`> ${cmd}`);
      void (async () => {
        try {
          const resp = await fetch(`/rcc/rooms/${encodeURIComponent(roomId)}/exec`, {
            method: 'POST',
            credentials: 'same-origin',
            headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
            body: JSON.stringify({ code: cmd }),
          });
          const data = await resp.json().catch(() => null);
          if (!resp.ok) {
            const errMsg =
              typeof data?.error === 'string' && data.error.trim()
                ? data.error.trim()
                : `HTTP ${resp.status}`;
            logOutput(`[Server:ERROR] ${errMsg}`);
            return;
          }
          if (data && typeof data.output === 'string' && data.output.length > 0) {
            for (const line of data.output.split('\n')) {
              if (line.length > 0) logOutput(`[Server] ${line}`);
            }
          } else if (data && Array.isArray(data.output)) {
            for (const entry of data.output) {
              if (typeof entry === 'string') {
                if (entry.length > 0) logOutput(`[Server] ${entry}`);
              } else if (entry && typeof entry === 'object') {
                const msg = String(
                  (entry as { msg?: unknown; text?: unknown }).msg ??
                    (entry as { text?: unknown }).text ??
                    '',
                );
                if (msg) logOutput(`[Server] ${msg}`);
              }
            }
          }
          if (data && typeof data.error === 'string' && data.error.trim()) {
            logOutput(`[Server:ERROR] ${data.error.trim()}`);
          }
        } catch (err) {
          logOutput(`[Server:ERROR] ${err instanceof Error ? err.message : String(err)}`);
        }
      })();
      return;
    }
    const studioLuau = (window as any).__studioLuau;
    if (studioLuau?.ready && typeof studioLuau.exec === 'function') {
      logOutput(`> ${cmd}`);
      if (typeof studioLuau.syncScene === 'function' && state) {
        studioLuau.syncScene({
          parts: state.parts || [],
          explorer: state.explorer || [],
          selectedIds: Array.from(selectedIds),
          snapMove: snapMoveEnabled ? snapMoveStep : 0,
          snapRotate: snapRotateEnabled ? snapRotateStep : 0,
          useLocalSpace: localSpaceMode,
          collisionsEnabled,
          jointsEnabled: joinSurfacesEnabled,
        });
      }
      const res = studioLuau.exec(cmd);
      if (res && Array.isArray(res.output)) {
        for (const entry of res.output) {
          const lvl = String(entry?.level || 'print').toLowerCase();
          const txt = String(entry?.text ?? '');
          if (lvl === 'warn' || lvl === 'warning') logOutput(`WARN: ${txt}`);
          else if (lvl === 'error') logOutput(`ERROR: ${txt}`);
          else logOutput(txt);
        }
      }
      if (res && !res.ok && res.error) {
        logOutput(`Lua error: ${String(res.error)}`);
      }
      const mutations = Array.isArray(res?.mutations) ? res.mutations : [];
      if (playMode) {
        const vmIdToLive = new Map<number, number>();
        const patchFromLuauProp = (prop: string, val: unknown): Record<string, unknown> => {
          const key = prop.trim().toLowerCase();
          if (key === 'name') return { name: String(val ?? '') };
          if (key === 'position') {
            const v = parseLuauVec3(val);
            return v ? { x: v[0], y: v[1], z: v[2] } : {};
          }
          if (key === 'size') {
            const v = parseLuauVec3(val);
            return v ? { sx: Math.max(0.05, v[0]), sy: Math.max(0.05, v[1]), sz: Math.max(0.05, v[2]) } : {};
          }
          if (key === 'rotation' || key === 'orientation') {
            const v = parseLuauVec3(val);
            return v ? { yaw: (v[1] * Math.PI) / 180 } : {};
          }
          if (key === 'color' || key === 'color3') {
            const c = parseLuauColor(val);
            return c ? { r: c[0], g: c[1], b: c[2] } : {};
          }
          if (key === 'anchored') return { anchored: Boolean(val) };
          if (key === 'cancollide') return { canCollide: Boolean(val) };
          if (key === 'material') return { material: String(val ?? 'Plastic') };
          if (key === 'transparency') {
            const t = Number(val);
            return Number.isFinite(t) ? { transparency: Math.max(0, Math.min(1, t)) } : {};
          }
          return {};
        };
        const resolveLiveId = (rawId: unknown, rawName: unknown): number | null => {
          const idNum = Number(rawId);
          if (Number.isFinite(idNum) && vmIdToLive.has(idNum)) return vmIdToLive.get(idNum)!;
          if (Number.isFinite(idNum) && liveDynParts.some((p) => p.id === idNum)) return idNum;
          const nameStr = typeof rawName === 'string' ? rawName.trim() : '';
          if (nameStr) {
            const hit = liveDynParts.find((p) => p.name === nameStr);
            if (hit) return hit.id;
          }
          return null;
        };
        for (const m of mutations) {
          if (!m || typeof m !== 'object') continue;
          const op = String(m.op || '').toLowerCase();
          if (op === 'create') {
            const cls = String(m.className || 'Part');
            const spawnOpts: Record<string, unknown> = {
              name: typeof m.name === 'string' && m.name.trim() ? m.name.trim() : cls,
              shape: partShapeCode(cls),
              nearPlayer: true,
            };
            if (typeof m.prop === 'string' && m.value !== undefined) {
              Object.assign(spawnOpts, patchFromLuauProp(m.prop, m.value));
            }
            for (const [k, v] of Object.entries(m)) {
              if (k === 'op' || k === 'id' || k === 'className' || k === 'parentId' || k === 'Parent' || k === 'prop' || k === 'value') continue;
              Object.assign(spawnOpts, patchFromLuauProp(k, v));
            }
            if (spawnOpts.x !== undefined && spawnOpts.y !== undefined && spawnOpts.z !== undefined) {
              spawnOpts.nearPlayer = false;
            }
            void spawnLivePart(spawnOpts as Parameters<typeof spawnLivePart>[0]);
          } else if (op === 'set') {
            const lid = resolveLiveId(m.id, m.name);
            if (lid !== null && typeof m.prop === 'string') {
              const patch = patchFromLuauProp(m.prop, m.value);
              if (Object.keys(patch).length > 0) void updateLivePart(lid, patch);
            }
          } else if (op === 'delete') {
            const lid = resolveLiveId(m.id, m.name);
            if (lid !== null) void deleteLivePart(lid);
          }
        }
        return;
      }
      const vmIdToWasmId = new Map<number, number>();
      let touchedScene = false;
      if (mutations.length > 0) exp?.rbx_studio_wasm_ui_event(28, 1, 0);
      try {
        for (const m of mutations) {
          if (!m || typeof m !== 'object') continue;
          const op = String(m.op || '').toLowerCase();
          if (op === 'create') {
            const cls = String(m.className || 'Part');
            const beforeIds = new Set<number>([
              ...(state?.parts || []).map((p) => p.id),
              ...(state?.explorer || []).map((n) => n.id),
            ]);
            const parentNum = Number(m.parentId ?? m.Parent ?? 0);
            const resolvedParent =
              Number.isFinite(parentNum) && parentNum > 0
                ? vmIdToWasmId.get(parentNum) ?? parentNum
                : 0;
            dispatchEvent(24, resolvedParent, cls);
            state = syncState() || state;
            const createdPart = (state?.parts || []).find((p) => !beforeIds.has(p.id));
            const createdNode = (state?.explorer || []).find((n) => !beforeIds.has(n.id));
            const newId =
              createdPart?.id ||
              createdNode?.id ||
              (state?.selectedId && state.selectedId >= 100 ? state.selectedId : 0);
            if (newId >= 100) {
              if (typeof m.id === 'number') vmIdToWasmId.set(m.id, newId);
              if (typeof m.name === 'string' && m.name.trim()) {
                dispatchEvent(16, newId, m.name.trim());
              }
              if (typeof m.prop === 'string' && m.value !== undefined) {
                applyLuauMutationProp(newId, m.prop, m.value, vmIdToWasmId);
              }
              const inlineProps: Array<[string, string[]]> = [
                ['Position', ['Position', 'position']],
                ['Size', ['Size', 'size']],
                ['Rotation', ['Rotation', 'rotation']],
                ['Orientation', ['Orientation', 'orientation']],
                ['Color', ['Color', 'color']],
                ['Color3', ['Color3', 'color3']],
                ['Material', ['Material', 'material']],
                ['MaterialVariant', ['MaterialVariant', 'materialVariant']],
                ['Shape', ['Shape', 'shape']],
                ['Anchored', ['Anchored', 'anchored']],
                ['CanCollide', ['CanCollide', 'canCollide']],
                ['CanTouch', ['CanTouch', 'canTouch']],
                ['CanQuery', ['CanQuery', 'canQuery']],
                ['CastShadow', ['CastShadow', 'castShadow']],
                ['Massless', ['Massless', 'massless']],
                ['Locked', ['Locked', 'locked']],
                ['Archivable', ['Archivable', 'archivable']],
                ['CollisionGroup', ['CollisionGroup', 'collisionGroup']],
                ['TopSurface', ['TopSurface', 'topSurface']],
                ['BottomSurface', ['BottomSurface', 'bottomSurface']],
                ['Transparency', ['Transparency', 'transparency']],
                ['Reflectance', ['Reflectance', 'reflectance']],
              ];
              for (const [pName, keys] of inlineProps) {
                for (const k of keys) {
                  if (m[k] !== undefined) {
                    applyLuauMutationProp(newId, pName, m[k], vmIdToWasmId);
                    break;
                  }
                }
              }
              touchedScene = true;
            }
          } else if (op === 'set') {
            const pid = resolveLuauTargetId(m.id, m.name, vmIdToWasmId);
            if (pid >= 100 && typeof m.prop === 'string') {
              applyLuauMutationProp(pid, m.prop, m.value, vmIdToWasmId);
              touchedScene = true;
            }
          } else if (op === 'delete') {
            const pid = resolveLuauTargetId(m.id, m.name, vmIdToWasmId);
            if (pid >= 100) {
              dispatchEvent(10, pid);
              dispatchEvent(9, 26, '');
              selectedIds.delete(pid);
              touchedScene = true;
            }
          } else if (op === 'select' || op === 'selection') {
            const rawList = Array.isArray(m.ids)
              ? m.ids
              : Array.isArray(m.selection)
                ? m.selection
                : [];
            const nextIds: number[] = [];
            for (const raw of rawList) {
              const rid = resolveLuauTargetId(raw, undefined, vmIdToWasmId);
              if (rid >= 100) nextIds.push(rid);
            }
            selectedIds.clear();
            for (const rid of nextIds) selectedIds.add(rid);
            if (nextIds.length > 0) {
              dispatchEvent(10, nextIds[nextIds.length - 1], nextIds.length > 1 ? nextIds.join(',') : '');
            } else {
              dispatchEvent(10, 0);
            }
            touchedScene = true;
          }
        }
      } finally {
        if (mutations.length > 0) exp?.rbx_studio_wasm_ui_event(28, 0, 0);
      }
      if (touchedScene) {
        state = syncState() || state;
        if (state) {
          renderExplorer(state);
          renderProperties(state);
        }
      }
      if (Array.isArray(res?.adornments)) {
        glViewport.setLuauAdornments?.(res.adornments);
      }
      glViewport.markDirty();
      viewportDirty = true;
      return;
    }
    const evalLua = (window as any).__kiemfpEvalLua;
    if (typeof evalLua === 'function') {
      logOutput(`> ${cmd}`);
      const res = evalLua(cmd);
      if (res && typeof res === 'object') {
        logOutput(String(res.text ?? (res.ok ? '(nil)' : 'Lua error')));
      } else {
        logOutput(String(res ?? '(nil)'));
      }
    } else {
      dispatchEvent(11, 0, cmd);
    }
  }

  cmdBarChevron?.addEventListener('click', () => {
    if (cmdHistory.length > 0) {
      cmdHistIdx = (cmdHistIdx + 1) % cmdHistory.length;
      cmdInput.value = cmdHistory[cmdHistIdx];
    }
    cmdInput.focus();
  });

  cmdInput.addEventListener('keydown', (ev) => {
    if (!ev.key || ev.isComposing || ev.keyCode === 229) return;
    if (ev.key === 'Escape') {
      ev.preventDefault();
      ev.stopPropagation();
      if (cmdInput.value) {
        cmdInput.value = '';
        cmdHistIdx = -1;
      } else {
        cmdInput.blur();
      }
      return;
    }
    if (ev.key === 'Enter') {
      const cmd = cmdInput.value.trim();
      if (cmd) {
        if (cmdHistory[0] !== cmd) {
          cmdHistory.unshift(cmd);
          if (cmdHistory.length > 100) cmdHistory.length = 100;
        }
        cmdHistIdx = -1;
        execCommandBarLuau(cmd);
        cmdInput.value = '';
      }
    } else if (ev.key === 'ArrowUp') {
      if (cmdHistory.length > 0) {
        cmdHistIdx = Math.min(cmdHistory.length - 1, cmdHistIdx + 1);
        cmdInput.value = cmdHistory[cmdHistIdx];
        ev.preventDefault();
      }
    } else if (ev.key === 'ArrowDown') {
      if (cmdHistIdx > 0) {
        cmdHistIdx--;
        cmdInput.value = cmdHistory[cmdHistIdx];
      } else {
        cmdHistIdx = -1;
        cmdInput.value = '';
      }
      ev.preventDefault();
    }
  });

  // Picking and deselection are handled natively by WebGL2 raycasting in studio-webgl-viewport.ts

  // Draggable vertical splitter (Left Toolbox dock / Viewport)
  splitLeft.addEventListener('pointerdown', (ev) => {
    ev.preventDefault();
    const startX = ev.clientX;
    const startW = leftDockWidth;
    const onMove = (me: PointerEvent) => {
      leftDockWidth = Math.max(240, Math.min(440, startW + (me.clientX - startX)));
      leftCol.style.flexBasis = `${leftDockWidth}px`;
      leftCol.style.width = `${leftDockWidth}px`;
    };
    const onUp = () => {
      window.removeEventListener('pointermove', onMove);
      window.removeEventListener('pointerup', onUp);
    };
    window.addEventListener('pointermove', onMove);
    window.addEventListener('pointerup', onUp);
  });

  // Draggable vertical splitter (Viewport / Right dock)
  splitRight.addEventListener('pointerdown', (ev) => {
    ev.preventDefault();
    const startX = ev.clientX;
    const startW = rightDockWidth;
    const onMove = (me: PointerEvent) => {
      rightDockWidth = Math.max(150, Math.min(500, startW - (me.clientX - startX)));
      rightCol.style.flexBasis = `${rightDockWidth}px`;
      rightCol.style.width = `${rightDockWidth}px`;
    };
    const onUp = () => {
      window.removeEventListener('pointermove', onMove);
      window.removeEventListener('pointerup', onUp);
    };
    window.addEventListener('pointermove', onMove);
    window.addEventListener('pointerup', onUp);
  });

  // Draggable horizontal splitter (Explorer / Properties)
  splitProps.addEventListener('pointerdown', (ev) => {
    ev.preventDefault();
    const rect = rightCol.getBoundingClientRect();
    const onMove = (me: PointerEvent) => {
      if (rect.height < 80) return;
      explorerPct = Math.max(20, Math.min(80, ((me.clientY - rect.top) / rect.height) * 100));
      dockExplorer.style.flex = `1 1 ${explorerPct}%`;
      dockProperties.style.flex = `1 1 ${100 - explorerPct}%`;
    };
    const onUp = () => {
      window.removeEventListener('pointermove', onMove);
      window.removeEventListener('pointerup', onUp);
    };
    window.addEventListener('pointermove', onMove);
    window.addEventListener('pointerup', onUp);
  });

  // Draggable horizontal splitter (Viewport / Output)
  splitOutput.addEventListener('pointerdown', (ev) => {
    ev.preventDefault();
    const startY = ev.clientY;
    const startH = dockOutput.getBoundingClientRect().height;
    const onMove = (me: PointerEvent) => {
      const h = Math.max(80, Math.min(360, startH - (me.clientY - startY)));
      dockOutput.style.flex = `0 0 ${h}px`;
      dockOutput.style.height = `${h}px`;
    };
    const onUp = () => {
      window.removeEventListener('pointermove', onMove);
      window.removeEventListener('pointerup', onUp);
    };
    window.addEventListener('pointermove', onMove);
    window.addEventListener('pointerup', onUp);
  });

  // Output dock toolbar & right-click context menu
  let outputCtxMenu: HTMLElement | null = null;
  function closeOutputCtxMenu(): void {
    if (outputCtxMenu) {
      outputCtxMenu.remove();
      outputCtxMenu = null;
    }
  }
  function closeOutputOptsMenu(): void {
    outputOptsMenu.hidden = true;
    outputOptsBtn.setAttribute('aria-expanded', 'false');
    outputMsgMenu.hidden = true;
    outputMsgBtn.setAttribute('aria-expanded', 'false');
    outputCtxMenuDrop.hidden = true;
    outputCtxBtn.setAttribute('aria-expanded', 'false');
  }

  function updateOutputFilterLabels(): void {
    const levelLabels: Record<OutputLevel, string> = {
      print: 'Output',
      info: 'Information',
      warning: 'Warning',
      error: 'Error',
    };
    if (outputEnabledLevels.size === 4) {
      outputMsgLabel.textContent = 'All Messages';
    } else if (outputEnabledLevels.size === 0) {
      outputMsgLabel.textContent = 'None';
    } else if (outputEnabledLevels.size === 1) {
      const only = Array.from(outputEnabledLevels)[0];
      outputMsgLabel.textContent = levelLabels[only];
    } else {
      outputMsgLabel.textContent = `${outputEnabledLevels.size} selected`;
    }

    if (outputEnabledContexts.size === 3) {
      outputCtxLabel.textContent = 'All Contexts';
    } else if (outputEnabledContexts.size === 0) {
      outputCtxLabel.textContent = 'None';
    } else if (outputEnabledContexts.size === 1) {
      outputCtxLabel.textContent = Array.from(outputEnabledContexts)[0];
    } else {
      outputCtxLabel.textContent = `${outputEnabledContexts.size} selected`;
    }
  }

  outputFilterInput.addEventListener('input', () => {
    outputFilterText = outputFilterInput.value;
    renderOutputDock();
  });
  outputFilterInput.addEventListener('keydown', (ev) => {
    if (ev.key === 'Escape') {
      ev.preventDefault();
      ev.stopPropagation();
      if (outputFilterInput.value) {
        outputFilterInput.value = '';
        outputFilterText = '';
        renderOutputDock();
      } else {
        outputFilterInput.blur();
      }
    }
  });

  outputMsgBtn.addEventListener('click', (ev) => {
    ev.stopPropagation();
    const nextOpen = outputMsgMenu.hidden;
    closeOutputOptsMenu();
    outputMsgMenu.hidden = !nextOpen;
    outputMsgBtn.setAttribute('aria-expanded', nextOpen ? 'true' : 'false');
  });

  outputMsgMenu.addEventListener('click', (ev) => {
    ev.stopPropagation();
  });

  outputMsgMenu.querySelectorAll<HTMLInputElement>('input[data-out-lvl]').forEach((cb) => {
    cb.addEventListener('change', () => {
      const lvl = cb.dataset.outLvl as OutputLevel;
      if (cb.checked) outputEnabledLevels.add(lvl);
      else outputEnabledLevels.delete(lvl);
      updateOutputFilterLabels();
      renderOutputDock();
    });
  });

  outputCtxBtn.addEventListener('click', (ev) => {
    ev.stopPropagation();
    const nextOpen = outputCtxMenuDrop.hidden;
    closeOutputOptsMenu();
    outputCtxMenuDrop.hidden = !nextOpen;
    outputCtxBtn.setAttribute('aria-expanded', nextOpen ? 'true' : 'false');
  });

  outputCtxMenuDrop.addEventListener('click', (ev) => {
    ev.stopPropagation();
  });

  outputCtxMenuDrop.querySelectorAll<HTMLInputElement>('input[data-out-ctx]').forEach((cb) => {
    cb.addEventListener('change', () => {
      const ctx = cb.dataset.outCtx as OutputContext;
      if (cb.checked) outputEnabledContexts.add(ctx);
      else outputEnabledContexts.delete(ctx);
      updateOutputFilterLabels();
      renderOutputDock();
    });
  });

  outputClearBtn.addEventListener('click', () => {
    closeOutputOptsMenu();
    clearOutputEntries();
  });

  outputOptsBtn.addEventListener('click', (ev) => {
    ev.stopPropagation();
    const nextOpen = outputOptsMenu.hidden;
    closeOutputOptsMenu();
    outputOptsMenu.hidden = !nextOpen;
    outputOptsBtn.setAttribute('aria-expanded', nextOpen ? 'true' : 'false');
  });

  outputOptsMenu.addEventListener('click', (ev) => {
    ev.stopPropagation();
  });

  outputOptTs.addEventListener('change', () => {
    outputShowTimestamp = outputOptTs.checked;
    renderOutputDock();
  });

  outputOptCtx.addEventListener('change', () => {
    outputShowContext = outputOptCtx.checked;
    renderOutputDock();
  });

  outputOptClearPlay.addEventListener('change', () => {
    outputClearOnPlay = outputOptClearPlay.checked;
  });

  // Global fallback so native browser context menus never leak inside Studio.
  appEl.addEventListener('contextmenu', (ev) => {
    ev.preventDefault();
  });
  document.addEventListener('contextmenu', (ev) => {
    const t = ev.target as HTMLElement | null;
    if (
      t &&
      t.closest(
        '.st-play-dropdown-menu, .st-color-popover, .st-material-popover, .st-file-menu, .st-file-menu-backdrop, .st-account-menu',
      )
    ) {
      ev.preventDefault();
    }
  });

  propsBody.addEventListener('contextmenu', (ev) => {
    const row = (ev.target as HTMLElement | null)?.closest('.st-prop-row') as HTMLElement | null;
    ev.preventDefault();
    ev.stopPropagation();
    closeOutputCtxMenu();
    closeOutputOptsMenu();
    closeStudioContextMenu();

    const propName = row ? (row.querySelector('.st-prop-key')?.textContent || '').trim() : '';
    const valEl = row ? (row.querySelector('.st-prop-val') as HTMLElement | null) : null;
    const inpEl = valEl
      ? (valEl.querySelector(
          'input[data-prop-name], input[data-prop-vec], input[data-live-prop-name], input[data-live-prop-vec], input[type="number"], input.st-prop-input',
        ) as HTMLInputElement | null)
      : null;
    const chkEl = valEl ? (valEl.querySelector('input[type="checkbox"]') as HTMLInputElement | null) : null;
    const isReadOnly = Boolean(valEl?.querySelector('[data-prop-readonly="true"]')) || (!inpEl && !chkEl);

    let copyVal = '';
    if (chkEl) {
      copyVal = chkEl.indeterminate ? '(mixed)' : String(chkEl.checked);
    } else if (inpEl) {
      copyVal = inpEl.value || inpEl.placeholder || '';
    } else if (valEl) {
      copyVal = (valEl.textContent || '').trim();
    }

    const canResetLive =
      Boolean(row) &&
      playMode &&
      selectedLivePartId !== null &&
      liveDynParts.some((p) => p.id === selectedLivePartId) &&
      ['Name', 'Position', 'Size', 'Color', 'BrickColor', 'Anchored', 'CanCollide'].includes(propName);
    const editParts =
      !playMode && state
        ? selectedIds.size > 1
          ? (state.parts || []).filter((p) => selectedIds.has(p.id))
          : (state.parts || []).filter((p) => p.id === state!.selectedId)
        : [];
    const canResetEdit =
      Boolean(row) &&
      editParts.length > 0 &&
      ['Name', 'Position', 'Size', 'Orientation', 'Color', 'BrickColor', 'Material', 'Anchored', 'CanCollide', 'Locked', 'Transparency'].includes(propName);
    const canReset = canResetLive || canResetEdit;

    const items = buildPropertiesContextMenu(
      {
        hasProperty: Boolean(row),
        readOnly: isReadOnly,
        hasClipboardValue: Boolean(lastPropClipboardValue) || Boolean(navigator.clipboard),
        isDefaultValue: !canReset,
      },
      {
        onCopyValue: () => {
          if (!copyVal) return;
          lastPropClipboardValue = copyVal;
          if (navigator.clipboard?.writeText) {
            void navigator.clipboard.writeText(copyVal).catch(() => {});
          }
        },
        onPasteValue: () => {
          if (!inpEl || isReadOnly) return;
          const apply = (txt: string) => {
            if (!txt) return;
            inpEl.value = txt;
            inpEl.dispatchEvent(new Event('change', { bubbles: true }));
          };
          if (navigator.clipboard?.readText) {
            void navigator.clipboard.readText().then(apply).catch(() => apply(lastPropClipboardValue));
          } else {
            apply(lastPropClipboardValue);
          }
        },
        onResetToDefault: () => {
          if (canResetLive && selectedLivePartId !== null) {
            const lid = selectedLivePartId;
            if (propName === 'Name') void updateLivePart(lid, { name: 'Part' });
            else if (propName === 'Position') void updateLivePart(lid, { x: 0, y: 5, z: 0 });
            else if (propName === 'Size') void updateLivePart(lid, { sx: 4, sy: 1, sz: 2 });
            else if (propName === 'Color' || propName === 'BrickColor') void updateLivePart(lid, { r: 163, g: 162, b: 165 });
            else if (propName === 'Anchored') void updateLivePart(lid, { anchored: true });
            else if (propName === 'CanCollide') void updateLivePart(lid, { canCollide: true });
          } else if (canResetEdit) {
            const primaryId = editParts[0].id;
            if (propName === 'Name') {
              for (const sp of editParts) dispatchEvent(16, sp.id, sp.className || 'Part');
            } else if (propName === 'Position') {
              for (const sp of editParts) dispatchEvent(19, sp.id, 'pos=0.00,5.00,0.00');
            } else if (propName === 'Size') {
              for (const sp of editParts) dispatchEvent(19, sp.id, 'size=4.00,1.00,2.00');
            } else if (propName === 'Orientation') {
              for (const sp of editParts) dispatchEvent(19, sp.id, 'rot=0.00,0.00,0.00');
            } else if (propName === 'Color' || propName === 'BrickColor') {
              dispatchEvent(19, primaryId, 'color=163,162,165');
            } else if (propName === 'Material') {
              dispatchEvent(19, primaryId, 'material=Plastic');
            } else if (propName === 'Anchored') {
              dispatchEvent(19, primaryId, 'anchored=1');
            } else if (propName === 'CanCollide') {
              dispatchEvent(19, primaryId, 'canCollide=1');
            } else if (propName === 'Locked') {
              for (const sp of editParts) {
                lockedPartIds.delete(sp.id);
                dispatchEvent(19, sp.id, 'locked=0');
              }
            } else if (propName === 'Transparency') {
              dispatchEvent(19, primaryId, 'transparency=0.00');
            }
          }
        },
        onCollapseAllCategories: () => {
          propsBody.querySelectorAll<HTMLButtonElement>('[data-prop-cat]').forEach((btn) => {
            const cat = btn.dataset.propCat || '';
            if (cat) collapsedPropCats.add(cat);
          });
          if (state) renderProperties(state, true);
        },
        onExpandAllCategories: () => {
          collapsedPropCats.clear();
          if (state) renderProperties(state, true);
        },
      },
    );
    openStudioContextMenu(ev.clientX, ev.clientY, items, { menuId: 'properties' });
  });

  outputList.addEventListener('contextmenu', (ev) => {
    ev.preventDefault();
    ev.stopPropagation();
    closeOutputCtxMenu();
    closeOutputOptsMenu();
    closeStudioContextMenu();
    const targetLine = (ev.target as HTMLElement | null)?.closest('.st-output-line') as HTMLElement | null;
    const lineText = targetLine ? (targetLine.textContent || '').trim() : '';
    const sel = window.getSelection();
    const selectedText = sel ? sel.toString() : '';
    const hasAnyOutput = Boolean(outputList.textContent?.trim());

    const items = buildOutputContextMenu(
      {
        isEmpty: !hasAnyOutput,
        hasSelection: Boolean(selectedText || lineText),
        showTimestamp: outputShowTimestamp,
        showContext: outputShowContext,
        wordWrap: outputWordWrap,
      },
      {
        onCopy: () => {
          const text = selectedText || lineText || outputList.innerText || '';
          if (text && navigator.clipboard?.writeText) {
            void navigator.clipboard.writeText(text).catch(() => {});
          }
        },
        onSelectAll: () => {
          const range = document.createRange();
          range.selectNodeContents(outputList);
          const s = window.getSelection();
          if (s) {
            s.removeAllRanges();
            s.addRange(range);
          }
        },
        onClearOutput: () => {
          clearOutputEntries();
        },
        onToggleShowTimestamp: () => {
          outputShowTimestamp = !outputShowTimestamp;
          outputOptTs.checked = outputShowTimestamp;
          renderOutputDock();
        },
        onToggleShowContext: () => {
          outputShowContext = !outputShowContext;
          outputOptCtx.checked = outputShowContext;
          renderOutputDock();
        },
        onToggleWordWrap: () => {
          outputWordWrap = !outputWordWrap;
          outputList.classList.toggle('is-wrap', outputWordWrap);
        },
      },
    );
    openStudioContextMenu(ev.clientX, ev.clientY, items, { menuId: 'output' });
  });

  // Script Editor 1:1 Studio 0.578 context menu
  scriptEditorEl.addEventListener('contextmenu', (ev) => {
    ev.preventDefault();
    ev.stopPropagation();
    closeOutputCtxMenu();
    closeOutputOptsMenu();
    closeStudioContextMenu();
    const start = scriptTextareaEl.selectionStart ?? 0;
    const end = scriptTextareaEl.selectionEnd ?? start;
    const hasSel = end > start;
    const val = scriptTextareaEl.value || '';
    const totalLines = Math.max(1, val.split('\n').length);
    const cursorLine = Math.max(1, Math.min(totalLines, val.slice(0, start).split('\n').length));
    let clickedLine = cursorLine;
    const targetEl = ev.target as HTMLElement | null;
    if (targetEl && (targetEl === scriptTextareaEl || scriptGutterEl.contains(targetEl))) {
      const gutterLineEl = targetEl.closest('[data-line]') as HTMLElement | null;
      const explicitLine = gutterLineEl ? Number(gutterLineEl.dataset.line || 0) : 0;
      if (explicitLine > 0 && Number.isFinite(explicitLine)) {
        clickedLine = Math.max(1, Math.min(totalLines, explicitLine));
      } else {
        const refEl = targetEl === scriptTextareaEl ? scriptTextareaEl : scriptGutterEl;
        const rect = refEl.getBoundingClientRect();
        const cs = window.getComputedStyle(refEl);
        const lineH = Math.max(12, parseFloat(cs.lineHeight) || 20);
        const padTop = parseFloat(cs.paddingTop) || 0;
        const relY = ev.clientY - rect.top - padTop + refEl.scrollTop;
        clickedLine = Math.max(1, Math.min(totalLines, Math.floor(relY / lineH) + 1));
      }
    }
    const activeTab = getActiveScriptTab();
    const hasBreakpointAtLine = activeTab
      ? debuggerBreakpoints.some((bp) => bp.scriptId === activeTab.id && bp.line === clickedLine)
      : false;
    const applySourceEdit = (nextText: string, selStart?: number, selEnd?: number) => {
      scriptTextareaEl.value = nextText;
      if (selStart !== undefined) {
        scriptTextareaEl.selectionStart = selStart;
        scriptTextareaEl.selectionEnd = selEnd ?? selStart;
      }
      scriptTextareaEl.dispatchEvent(new Event('input', { bubbles: true }));
    };
    const items = buildScriptEditorContextMenu(
      {
        canUndo: true,
        canRedo: true,
        hasSelection: hasSel,
        hasClipboard: true,
        isEmpty: val.length === 0,
        hasBreakpointAtLine,
        readOnly: scriptTextareaEl.readOnly,
      },
      {
        onUndo: () => {
          scriptTextareaEl.focus();
          document.execCommand('undo');
        },
        onRedo: () => {
          scriptTextareaEl.focus();
          document.execCommand('redo');
        },
        onCut: () => {
          if (!hasSel) return;
          const cutText = scriptTextareaEl.value.slice(start, end);
          if (navigator.clipboard?.writeText) {
            void navigator.clipboard.writeText(cutText).catch(() => {});
          }
          applySourceEdit(scriptTextareaEl.value.slice(0, start) + scriptTextareaEl.value.slice(end), start, start);
        },
        onCopy: () => {
          if (!hasSel) return;
          const copyText = scriptTextareaEl.value.slice(start, end);
          if (navigator.clipboard?.writeText) {
            void navigator.clipboard.writeText(copyText).catch(() => {});
          }
        },
        onPaste: () => {
          scriptTextareaEl.focus();
          if (navigator.clipboard?.readText) {
            void navigator.clipboard.readText().then((txt) => {
              if (!txt) return;
              const s = scriptTextareaEl.selectionStart ?? 0;
              const e = scriptTextareaEl.selectionEnd ?? s;
              applySourceEdit(
                scriptTextareaEl.value.slice(0, s) + txt + scriptTextareaEl.value.slice(e),
                s + txt.length,
                s + txt.length,
              );
            }).catch(() => {
              document.execCommand('paste');
            });
          } else {
            document.execCommand('paste');
          }
        },
        onDelete: () => {
          if (!hasSel) return;
          applySourceEdit(scriptTextareaEl.value.slice(0, start) + scriptTextareaEl.value.slice(end), start, start);
        },
        onSelectAll: () => {
          scriptTextareaEl.focus();
          scriptTextareaEl.select();
        },
        onGoToDeclaration: () => {
          const decl = findLuauDeclaration(scriptTextareaEl.value, start);
          if (decl && decl.offset >= 0) {
            scriptTextareaEl.focus();
            scriptTextareaEl.setSelectionRange(decl.offset, decl.offset + decl.name.length);
          }
        },
        onFind: () => {
          if (activeUtilityDock !== 'find_replace') toggleUtilityDock('find_replace');
          const findInput = document.getElementById('st-fr-find') as HTMLInputElement | null;
          if (findInput) {
            if (hasSel) {
              const selectedText = scriptTextareaEl.value.slice(start, end);
              if (selectedText && !selectedText.includes('\n')) {
                findInput.value = selectedText;
                findInput.dispatchEvent(new Event('input', { bubbles: true }));
              }
            }
            findInput.focus();
            findInput.select();
          }
        },
        onReplace: () => {
          if (activeUtilityDock !== 'find_replace') toggleUtilityDock('find_replace');
          const repInput = document.getElementById('st-fr-rep') as HTMLInputElement | null;
          if (repInput) {
            repInput.focus();
            repInput.select();
          }
        },
        onToggleBreakpoint: () => {
          if (!toggleActiveScriptBreakpoint(clickedLine)) {
            toggleDebuggerDock('breakpoints');
          }
        },
        onToggleComment: () => {
          const res = toggleLuauCommentSelection(scriptTextareaEl.value, start, end);
          applySourceEdit(res.source, res.selStart, res.selEnd);
        },
        onFormatSelection: () => {
          if (!hasSel) return;
          const res = formatLuauSelection(scriptTextareaEl.value, start, end);
          applySourceEdit(res.source, res.selStart, res.selEnd);
        },
        onFormatDocument: () => {
          const formatted = formatLuauDocument(scriptTextareaEl.value);
          applySourceEdit(formatted, start, start);
        },
        onExpandAllFolds: () => {
          scriptEditorEl.dataset.folds = 'expanded';
          logOutput('Script Editor: expanded all folds');
        },
        onCollapseAllFolds: () => {
          scriptEditorEl.dataset.folds = 'collapsed';
          logOutput('Script Editor: collapsed all folds');
        },
      },
    );
    openStudioContextMenu(ev.clientX, ev.clientY, items, { menuId: 'script_editor' });
  });

  // Document Tab strip 1:1 Studio 0.578 context menu
  docStripEl.addEventListener('contextmenu', (ev) => {
    const tabEl = (ev.target as HTMLElement | null)?.closest('.st-doctab') as HTMLElement | null;
    ev.preventDefault();
    ev.stopPropagation();
    closeOutputCtxMenu();
    closeOutputOptsMenu();
    closeStudioContextMenu();
    if (!tabEl) return;
    const isPlaceTab = tabEl.dataset.doctab === 'place';
    const scriptId = isPlaceTab ? 0 : Number(tabEl.dataset.scriptTabId || 0);
    const idx = isPlaceTab ? -1 : openScriptTabs.findIndex((t) => t.id === scriptId);
    const tabObj = idx >= 0 ? openScriptTabs[idx] : undefined;
    const pathLabel = isPlaceTab
      ? (docTabTitle.textContent || currentPlaceBaseTitle(state))
      : (tabObj?.name || 'Script');
    const hasTabsToRight = isPlaceTab ? openScriptTabs.length > 0 : idx >= 0 && idx < openScriptTabs.length - 1;
    const hasOtherTabs = isPlaceTab ? openScriptTabs.length > 0 : openScriptTabs.length > 1;
    const items = buildDocTabContextMenu(
      {
        hasTabsToRight,
        hasOtherTabs,
        canClose: !isPlaceTab,
        canCloseOthers: hasOtherTabs,
        canCloseAll: openScriptTabs.length > 0,
        canCloseRight: hasTabsToRight,
        path: pathLabel,
      },
      {
        onClose: () => {
          if (!isPlaceTab && scriptId > 0) closeScriptTab(scriptId);
        },
        onCloseOtherTabs: () => {
          const ids = openScriptTabs.map((t) => t.id).filter((id) => isPlaceTab || id !== scriptId);
          for (const id of ids) closeScriptTab(id);
        },
        onCloseAllTabs: () => {
          const ids = openScriptTabs.map((t) => t.id);
          for (const id of ids) closeScriptTab(id);
        },
        onCloseTabsToRight: () => {
          const startIdx = isPlaceTab ? 0 : idx + 1;
          const ids = openScriptTabs.slice(startIdx).map((t) => t.id);
          for (const id of ids) closeScriptTab(id);
        },
        onCopyPath: () => {
          if (pathLabel && navigator.clipboard?.writeText) {
            void navigator.clipboard.writeText(pathLabel).catch(() => {});
          }
        },
      },
    );
    openStudioContextMenu(ev.clientX, ev.clientY, items, { menuId: 'doc_tab' });
  });

  // Command Bar input 1:1 Studio 0.578 context menu
  cmdInput.addEventListener('contextmenu', (ev) => {
    ev.preventDefault();
    ev.stopPropagation();
    closeOutputCtxMenu();
    closeOutputOptsMenu();
    closeStudioContextMenu();
    const start = cmdInput.selectionStart ?? 0;
    const end = cmdInput.selectionEnd ?? start;
    const hasSel = end > start;
    const items = buildCommandBarContextMenu(
      {
        hasSelection: hasSel,
        isEmpty: cmdInput.value.length === 0,
      },
      {
        onCut: () => {
          if (!hasSel) return;
          const t = cmdInput.value.slice(start, end);
          if (navigator.clipboard?.writeText) {
            void navigator.clipboard.writeText(t).catch(() => {});
          }
          cmdInput.value = cmdInput.value.slice(0, start) + cmdInput.value.slice(end);
          cmdInput.setSelectionRange(start, start);
          cmdInput.focus();
        },
        onCopy: () => {
          if (!hasSel) return;
          const t = cmdInput.value.slice(start, end);
          if (navigator.clipboard?.writeText) {
            void navigator.clipboard.writeText(t).catch(() => {});
          }
        },
        onPaste: () => {
          cmdInput.focus();
          if (navigator.clipboard?.readText) {
            void navigator.clipboard.readText().then((txt) => {
              if (!txt) return;
              const s = cmdInput.selectionStart ?? 0;
              const e = cmdInput.selectionEnd ?? s;
              cmdInput.value = cmdInput.value.slice(0, s) + txt + cmdInput.value.slice(e);
              cmdInput.setSelectionRange(s + txt.length, s + txt.length);
            }).catch(() => {});
          }
        },
        onSelectAll: () => {
          cmdInput.focus();
          cmdInput.select();
        },
        onClear: () => {
          cmdInput.value = '';
          cmdInput.focus();
        },
      },
    );
    openStudioContextMenu(ev.clientX, ev.clientY, items, { menuId: 'cmd_bar' });
  });

  document.addEventListener('mousedown', (ev) => {
    const t = ev.target as Node | null;
    if (ribbonSplitMenuEl && t && !ribbonSplitMenuEl.contains(t)) {
      const toggle = (t as HTMLElement).closest?.('[data-split-menu],[data-play-menu-toggle]');
      if (!toggle) closeRibbonSplitMenu();
    }
    if (outputCtxMenu && t && !outputCtxMenu.contains(t)) {
      closeOutputCtxMenu();
    }
    if (!outputOptsMenu.hidden && t && !outputOptsMenu.contains(t) && !outputOptsBtn.contains(t)) {
      closeOutputOptsMenu();
    }
    if (!outputMsgMenu.hidden && t && !outputMsgMenu.contains(t) && !outputMsgBtn.contains(t)) {
      closeOutputOptsMenu();
    }
    if (!outputCtxMenuDrop.hidden && t && !outputCtxMenuDrop.contains(t) && !outputCtxBtn.contains(t)) {
      closeOutputOptsMenu();
    }
  }, true);
  document.addEventListener('click', () => {
    closeOutputOptsMenu();
    closeOutputCtxMenu();
    closeRibbonSplitMenu();
  });

  const CUSTOM_SHORTCUT_STORAGE_KEY = 'rbx-studio-shortcuts-v1';
  let customShortcuts: Record<string, string> = {};
  const loadCustomShortcuts = (): Record<string, string> => {
    try {
      const raw = window.localStorage.getItem(CUSTOM_SHORTCUT_STORAGE_KEY);
      if (!raw) return {};
      const parsed = JSON.parse(raw);
      return parsed && typeof parsed === 'object' ? (parsed as Record<string, string>) : {};
    } catch {
      return {};
    }
  };
  const refreshCustomShortcuts = (): void => {
    customShortcuts = loadCustomShortcuts();
  };
  refreshCustomShortcuts();
  window.addEventListener('studio-shortcuts-changed', refreshCustomShortcuts);
  window.addEventListener('storage', (ev) => {
    if (ev.key === CUSTOM_SHORTCUT_STORAGE_KEY || ev.key === null) refreshCustomShortcuts();
  });

  const formatShortcutChord = (ev: KeyboardEvent): string | null => {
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
  };

  const runCustomShortcutAction = (action: string): boolean => {
    if (!state) return false;
    switch (action) {
      case 'New Place / Start Page':
        if (state.screen === 1) requestClosePlaceTab();
        else {
          activeLocalFileName = null;
          dispatchEvent(6, 0, 'Baseplate');
        }
        return true;
      case 'Open from File...':
        void nativeInput?.openFile();
        return true;
      case 'Save to File':
        void nativeInput?.saveFile(false);
        if (state.screen === 1) dispatchEvent(26, 0, state.placeTitle || 'Baseplate');
        return true;
      case 'Close Place':
        if (state.screen === 1) requestClosePlaceTab();
        return true;
      case 'Undo':
        if (state.screen !== 1) return false;
        performUndo();
        return true;
      case 'Redo':
        if (state.screen !== 1) return false;
        performRedo();
        return true;
      case 'Copy': {
        if (state.screen !== 1 || playMode || activeDocTab !== 'place') return false;
        const ids = getDraggableTargetIds();
        if (ids.length > 0) {
          explorerClipboardIds = [...ids];
          explorerClipboardCut = false;
        }
        return true;
      }
      case 'Cut': {
        if (state.screen !== 1 || playMode || activeDocTab !== 'place') return false;
        const ids = getDraggableTargetIds();
        if (ids.length > 0) {
          explorerClipboardIds = [...ids];
          explorerClipboardCut = true;
        }
        return true;
      }
      case 'Paste': {
        if (state.screen !== 1 || playMode || activeDocTab !== 'place') return false;
        const selNode = (state.explorer || []).find((n) => n.id === state!.selectedId);
        const pasteParentId = selNode && selNode.id >= 100 && selNode.parentId > 0 ? selNode.parentId : state.selectedId > 0 ? state.selectedId : 1;
        pasteIntoTarget(pasteParentId);
        return true;
      }
      case 'Duplicate': {
        if (state.screen !== 1 || playMode || activeDocTab !== 'place') return false;
        const ids = getDraggableTargetIds();
        if (ids.length > 0) duplicateExplorerIds(ids);
        return true;
      }
      case 'Delete Selected':
        if (state.screen !== 1 || activeDocTab !== 'place') return false;
        deleteSelectedItems();
        return true;
      case 'Insert Object...':
        if (state.screen !== 1) return false;
        dispatchEvent(14, 0, 'insert_object');
        return true;
      case 'Select Tool':
        if (state.screen !== 1) return false;
        transformGizmoActive = false;
        dispatchEvent(25, 0);
        return true;
      case 'Move Tool':
        if (state.screen !== 1) return false;
        transformGizmoActive = false;
        dispatchEvent(25, 1);
        return true;
      case 'Scale Tool':
        if (state.screen !== 1) return false;
        transformGizmoActive = false;
        dispatchEvent(25, 2);
        return true;
      case 'Rotate Tool':
        if (state.screen !== 1) return false;
        transformGizmoActive = false;
        dispatchEvent(25, 3);
        return true;
      case 'Focus Camera':
        if (state.screen !== 1) return false;
        focusSelectedPart();
        return true;
      case 'Play / Stop Test':
        if (state.screen !== 1) return false;
        if (playMode || isSimulationRunning(state)) {
          stopPlayViewport();
          dispatchEvent(9, 25);
        } else {
          launchPlayMode('play');
        }
        return true;
      case 'Close Modal / Menu':
        closeOutputOptsMenu();
        closeOutputCtxMenu();
        closeRibbonSplitMenu();
        if (state.activeModal || localActiveModal) dispatchEvent(14, 0, '');
        return true;
      default:
        return false;
    }
  };

  document.addEventListener('keydown', (ev) => {
    if (!ev.key || ev.isComposing || ev.keyCode === 229) return;
    if (ev.key === 'Escape') {
      closeSpectrumColorPicker();
      closeSysMenu();
      closeRibbonCtxMenu();
      closeStudioContextMenu();
      closeOutputOptsMenu();
      closeOutputCtxMenu();
      closeRibbonSplitMenu();
      document.querySelectorAll('.st-color-popover, .st-material-popover').forEach((el) => el.remove());
      if (state?.fileMenuOpen) {
        dispatchEvent(1, 0, '0');
      }
      if (state?.accountMenuOpen) {
        dispatchEvent(2, 0, '0');
      }
      return;
    }
    if (ev.defaultPrevented) return;
    const ae = document.activeElement as HTMLElement | null;
    const isEditable =
      ae && (ae.tagName === 'INPUT' || ae.tagName === 'TEXTAREA' || ae.tagName === 'SELECT' || ae.isContentEditable);
    if (!isEditable && state && !state.activeModal && !localActiveModal) {
      const chord = formatShortcutChord(ev);
      if (chord) {
        const chordLower = chord.toLowerCase();
        for (const [action, bound] of Object.entries(customShortcuts)) {
          if (typeof bound === 'string' && bound.trim().toLowerCase() === chordLower) {
            if (runCustomShortcutAction(action)) {
              ev.preventDefault();
              return;
            }
          }
        }
      }
    }
    const mod = ev.ctrlKey || ev.metaKey;
    const codeLetterMatch = /^Key([A-Z])$/.exec(ev.code || '');
    const keyLower =
      (ev.altKey || mod) && codeLetterMatch
        ? codeLetterMatch[1].toLowerCase()
        : ev.key.toLowerCase();

    // Alt-modified Studio 0.578 chrome shortcuts (allowed even while inputs are focused)
    if (ev.altKey && !mod && !ev.shiftKey) {
      const digitMatch = /^Digit([1-6])$/.exec(ev.code);
      const digitIdx = digitMatch
        ? Number(digitMatch[1]) - 1
        : /^[1-6]$/.test(ev.key)
          ? Number(ev.key) - 1
          : -1;
      if (digitIdx >= 0 && state && state.screen === 1) {
        ev.preventDefault();
        dispatchEvent(1, 0, '0');
        dispatchEvent(2, 0, '0');
        activeContextualTabId = null;
        if (digitIdx < NEXTGEN_TAB_ORDER.length) {
          activeNextGenTab = NEXTGEN_TAB_ORDER[digitIdx];
        }
        dispatchEvent(8, digitIdx);
        renderRibbonTabs(state);
        lastRibbonKey = '';
        renderRibbon(state);
        return;
      }
      if (keyLower === 'f') {
        ev.preventDefault();
        dispatchEvent(1, 0, state?.fileMenuOpen ? '0' : '1');
        return;
      }
      if (keyLower === 's') {
        ev.preventDefault();
        dispatchEvent(1, 0, '0');
        dispatchEvent(14, 0, 'studio_settings');
        return;
      }
      if (keyLower === 'p') {
        ev.preventDefault();
        dispatchEvent(1, 0, '0');
        dispatchEvent(14, 0, 'publish_to_roblox');
        return;
      }
      if (keyLower === 'a' && !isEditable && state && state.screen === 1) {
        ev.preventDefault();
        if (playMode && selectedLivePartId !== null) {
          const live = liveDynParts.find((p) => p.id === selectedLivePartId);
          if (live) void updateLivePart(live.id, { anchored: !live.anchored });
        } else {
          const ids =
            selectedIds.size > 0
              ? Array.from(selectedIds).filter((id) => id >= 100)
              : state.selectedId >= 100
                ? [state.selectedId]
                : [];
          if (ids.length > 0) {
            const firstPart = (state.parts || []).find((p) => p.id === ids[0]);
            const nextVal = firstPart?.anchored ? '0' : '1';
            exp?.rbx_studio_wasm_ui_event(28, 1, 0);
            try {
              for (const pid of ids) dispatchEvent(19, pid, `anchored=${nextVal}`);
            } finally {
              exp?.rbx_studio_wasm_ui_event(28, 0, 0);
            }
            renderRibbon(state);
          }
        }
        return;
      }
      if (keyLower === 'l' && !isEditable && state && state.screen === 1 && !playMode) {
        ev.preventDefault();
        const ids =
          selectedIds.size > 0
            ? Array.from(selectedIds).filter((id) => id >= 100)
            : state.selectedId >= 100
              ? [state.selectedId]
              : [];
        if (ids.length > 0) {
          const firstPart = (state.parts || []).find((p) => p.id === ids[0]);
          const nextLocked = !(firstPart?.locked || lockedPartIds.has(ids[0]));
          exp?.rbx_studio_wasm_ui_event(28, 1, 0);
          try {
            for (const pid of ids) {
              if (nextLocked) lockedPartIds.add(pid);
              else lockedPartIds.delete(pid);
              dispatchEvent(19, pid, `locked=${nextLocked ? '1' : '0'}`);
            }
          } finally {
            exp?.rbx_studio_wasm_ui_event(28, 0, 0);
          }
        } else {
          lockModeActive = !lockModeActive;
        }
        applyViewportRenderOptions();
        renderRibbon(state);
        return;
      }
    }

    if (ev.key === 'F11' && !mod && !ev.altKey && !ev.shiftKey && state && state.screen === 1) {
      ev.preventDefault();
      if (document.fullscreenElement) void document.exitFullscreen().catch(() => {});
      else void document.documentElement.requestFullscreen().catch(() => {});
      return;
    }

    // Ctrl+Alt+V / Ctrl+Shift+Alt+V: Paste at Original Location / Paste Into at Original Location
    if (
      mod &&
      ev.altKey &&
      !isEditable &&
      state &&
      state.screen === 1 &&
      !playMode &&
      activeDocTab === 'place' &&
      keyLower === 'v'
    ) {
      ev.preventDefault();
      dispatchEvent(9, ev.shiftKey ? 38 : 37);
      return;
    }

    // Alt+Shift+L: Unlock All
    if (ev.altKey && ev.shiftKey && !mod && !isEditable && state && state.screen === 1 && !playMode && keyLower === 'l') {
      ev.preventDefault();
      lockedPartIds.clear();
      lockModeActive = false;
      dispatchEvent(9, 39);
      applyViewportRenderOptions();
      renderRibbon(state);
      setStatus('Unlocked all parts');
      return;
    }

    // Ctrl+Shift+W: Toggle Wireframe Rendering
    if (mod && ev.shiftKey && !ev.altKey && !isEditable && state && state.screen === 1 && keyLower === 'w') {
      ev.preventDefault();
      wireframeActive = !wireframeActive;
      dispatchEvent(9, 51);
      applyViewportRenderOptions();
      renderRibbon(state);
      return;
    }

    // Ctrl+F1: Minimize / Expand Ribbon
    if (mod && !ev.altKey && !ev.shiftKey && ev.key === 'F1' && state && state.screen === 1) {
      ev.preventDefault();
      setRibbonMinimized(!ribbonMinimized);
      return;
    }

    // Function key simulation shortcuts (F5, Shift+F5, F7, F8)
    if (ev.key === 'F5' && !mod && !ev.altKey && state && state.screen === 1) {
      ev.preventDefault();
      if (ev.shiftKey) {
        if (playMode || isSimulationRunning(state)) {
          stopPlayViewport();
          dispatchEvent(9, 25);
        }
      } else if (!playMode && !isSimulationRunning(state)) {
        launchPlayMode('play');
      } else if (playState === 'paused') {
        togglePlayPause();
      }
      return;
    }
    if (ev.key === 'F8' && !mod && !ev.altKey && !ev.shiftKey && state && state.screen === 1) {
      ev.preventDefault();
      if (!playMode && !isSimulationRunning(state)) launchPlayMode('run');
      return;
    }
    if (ev.key === 'F7' && !mod && !ev.altKey && !ev.shiftKey && state && state.screen === 1) {
      ev.preventDefault();
      if (!playMode && !isSimulationRunning(state)) launchPlayMode('playHere');
      return;
    }

    // Global file / tab shortcuts (Ctrl+N, Ctrl+O, Ctrl+S, Ctrl+Shift+S, Ctrl+Tab)
    if (mod && !ev.altKey) {
      if (keyLower === 'n' && !ev.shiftKey) {
        ev.preventDefault();
        if (state && state.screen === 1) requestClosePlaceTab();
        else {
          activeLocalFileName = null;
          dispatchEvent(6, 0, 'Baseplate');
        }
        return;
      }
      if (keyLower === 'o' && !ev.shiftKey) {
        ev.preventDefault();
        void nativeInput?.openFile();
        return;
      }
      if (keyLower === 's') {
        ev.preventDefault();
        void nativeInput?.saveFile(ev.shiftKey);
        if (state && state.screen === 1) {
          dispatchEvent(26, 0, state.placeTitle || 'Baseplate');
        }
        return;
      }
      if (ev.key === 'Tab' && state && state.screen === 1) {
        const tabs: Array<'place' | number> = ['place', ...openScriptTabs.map((t) => t.id)];
        if (tabs.length > 1) {
          ev.preventDefault();
          const curIdx = tabs.indexOf(activeDocTab);
          const nextIdx = (curIdx + (ev.shiftKey ? -1 : 1) + tabs.length) % tabs.length;
          switchDocTab(tabs[nextIdx]);
        }
        return;
      }
      if (keyLower === 'i' && !ev.shiftKey && !isEditable && state && state.screen === 1) {
        ev.preventDefault();
        dispatchEvent(14, 0, 'insert_object');
        return;
      }
      if (keyLower === 'f' && ev.shiftKey && state && state.screen === 1) {
        ev.preventDefault();
        if (activeUtilityDock !== 'find_replace') toggleUtilityDock('find_replace');
        const findInput = document.getElementById('st-fr-find') as HTMLInputElement | null;
        if (findInput) {
          findInput.focus();
          findInput.select();
        }
        return;
      }
      if (keyLower === 'p' && ev.shiftKey && state && state.screen === 1) {
        const pf = document.getElementById('st-prop-filter') as HTMLInputElement | null;
        if (pf) {
          ev.preventDefault();
          pf.hidden = false;
          propsTabbarEl?.classList.add('is-searching');
          pf.focus();
          pf.select();
        }
        return;
      }
      if (keyLower === 'w' && !ev.shiftKey && state && state.screen === 1) {
        ev.preventDefault();
        closeDocumentTab(activeDocTab);
        return;
      }
    }

    // Ctrl+1..5: Select, Move, Scale, Rotate, Transform
    if (mod && !ev.altKey && !ev.shiftKey && !isEditable && state && state.screen === 1) {
      const toolMatch = /^Digit([1-5])$/.exec(ev.code);
      const toolNum = toolMatch
        ? Number(toolMatch[1])
        : /^[1-5]$/.test(ev.key)
          ? Number(ev.key)
          : 0;
      if (toolNum >= 1 && toolNum <= 5) {
        ev.preventDefault();
        const gizmoMap: Record<number, number> = { 1: 0, 2: 1, 3: 2, 4: 3, 5: 4 };
        transformGizmoActive = toolNum === 5;
        dispatchEvent(25, gizmoMap[toolNum]);
        if (toolNum === 5) {
          viewportDirty = true;
          glViewport.markDirty();
          if (state) renderRibbon(state);
        }
        return;
      }
    }

    // Ctrl+Shift+G / Ctrl+Alt+G: Group as Folder
    if (
      mod &&
      !isEditable &&
      state &&
      state.screen === 1 &&
      !playMode &&
      activeDocTab === 'place' &&
      keyLower === 'g' &&
      (ev.shiftKey || ev.altKey)
    ) {
      const ids = getDraggableTargetIds();
      if (ids.length > 0) {
        ev.preventDefault();
        groupExplorerIds(ids, 'Folder');
        return;
      }
    }

    // Undo / Redo / Select All / Delete (non-editable)
    if (mod && !ev.altKey && !isEditable && state && state.screen === 1) {
      if (keyLower === 'z' && !ev.shiftKey) {
        ev.preventDefault();
        performUndo();
        return;
      }
      if ((keyLower === 'y' && !ev.shiftKey) || (keyLower === 'z' && ev.shiftKey)) {
        ev.preventDefault();
        performRedo();
        return;
      }
      if (keyLower === 'a' && !ev.shiftKey && activeDocTab === 'place') {
        ev.preventDefault();
        selectAllParts();
        return;
      }
    }
    if (
      (ev.key === 'Delete' || ev.key === 'Backspace') &&
      !mod &&
      !ev.altKey &&
      !isEditable &&
      state &&
      state.screen === 1 &&
      activeDocTab === 'place'
    ) {
      ev.preventDefault();
      deleteSelectedItems();
      return;
    }

    if (mod && !ev.altKey && !isEditable && state && state.screen === 1 && keyLower === 'l') {
      ev.preventDefault();
      localSpaceMode = !localSpaceMode;
      glViewport.setRenderOptions?.({ localSpace: localSpaceMode });
      glViewport.markDirty();
      viewportDirty = true;
      setStatus(`Transform Space: ${localSpaceMode ? 'Local' : 'World'}`);
      renderRibbon(state);
      return;
    }
    if (
      mod &&
      !ev.altKey &&
      !isEditable &&
      state &&
      state.screen === 1 &&
      playMode
    ) {
      if (keyLower === 'c' && !ev.shiftKey && selectedLivePartId !== null) {
        const live = liveDynParts.find((p) => p.id === selectedLivePartId);
        if (live) {
          ev.preventDefault();
          copiedLivePart = { ...live };
          return;
        }
      } else if (keyLower === 'x' && !ev.shiftKey && selectedLivePartId !== null) {
        const live = liveDynParts.find((p) => p.id === selectedLivePartId);
        if (live) {
          ev.preventDefault();
          copiedLivePart = { ...live };
          void deleteLivePart(live.id);
          return;
        }
      } else if (keyLower === 'v' && !ev.shiftKey) {
        const src =
          copiedLivePart ||
          (selectedLivePartId !== null ? liveDynParts.find((p) => p.id === selectedLivePartId) : null);
        if (src) {
          ev.preventDefault();
          void duplicateLivePart(src);
          return;
        }
      } else if (keyLower === 'd' && selectedLivePartId !== null) {
        const live = liveDynParts.find((p) => p.id === selectedLivePartId);
        if (live) {
          ev.preventDefault();
          void duplicateLivePart(live);
          return;
        }
      }
    }
    if (
      mod &&
      !ev.altKey &&
      !isEditable &&
      state &&
      state.screen === 1 &&
      !playMode &&
      activeDocTab === 'place'
    ) {
      if (keyLower === 'c' && !ev.shiftKey) {
        const ids = getDraggableTargetIds();
        if (ids.length > 0) {
          explorerClipboardIds = [...ids];
          explorerClipboardCut = false;
        }
      } else if (keyLower === 'x' && !ev.shiftKey) {
        const ids = getDraggableTargetIds();
        if (ids.length > 0) {
          explorerClipboardIds = [...ids];
          explorerClipboardCut = true;
        }
      } else if (keyLower === 'v') {
        ev.preventDefault();
        if (ev.shiftKey) {
          // Ctrl+Shift+V: Paste Into selected instance
          const targetId = state.selectedId > 0 ? state.selectedId : 1;
          pasteIntoTarget(targetId);
        } else {
          // Ctrl+V: Paste as sibling under selected instance's parent (or Workspace if service/none)
          const selNode = (state.explorer || []).find((n) => n.id === state!.selectedId);
          const targetId =
            selNode && selNode.id >= 100 && selNode.parentId > 0
              ? selNode.parentId
              : state.selectedId > 0
                ? state.selectedId
                : 1;
          pasteIntoTarget(targetId);
        }
        return;
      } else if (keyLower === 'd') {
        const ids = getDraggableTargetIds();
        if (ids.length > 0) {
          ev.preventDefault();
          duplicateExplorerIds(ids);
          return;
        }
      } else if (keyLower === 'g') {
        const ids = getDraggableTargetIds();
        if (ids.length > 0) {
          ev.preventDefault();
          groupExplorerIds(ids);
          return;
        }
      } else if (keyLower === 'r') {
        const hasUnlocked =
          (selectedIds.size > 0 &&
            Array.from(selectedIds).some((id) => id >= 100 && !lockedPartIds.has(id))) ||
          (state.selectedId >= 100 && !lockedPartIds.has(state.selectedId));
        if (hasUnlocked) {
          ev.preventDefault();
          const verb = ev.shiftKey ? 57 : 56;
          dispatchEvent(9, verb);
          setStatus(`Rotated selection ${ev.shiftKey ? '-90' : '90'}° (Y)`);
          return;
        }
      } else if (keyLower === 't') {
        const hasUnlocked =
          (selectedIds.size > 0 &&
            Array.from(selectedIds).some((id) => id >= 100 && !lockedPartIds.has(id))) ||
          (state.selectedId >= 100 && !lockedPartIds.has(state.selectedId));
        if (hasUnlocked) {
          ev.preventDefault();
          const verb = ev.shiftKey ? 59 : 58;
          dispatchEvent(9, verb);
          setStatus(`Tilted selection ${ev.shiftKey ? '-90' : '90'}° (Z)`);
          return;
        }
      } else if (keyLower === 'u') {
        const ids = getDraggableTargetIds();
        const modelIds = ids.filter((id) => {
          const cls = (state?.explorer || []).find((n) => n.id === id)?.className;
          return cls === 'Model' || cls === 'Folder';
        });
        if (modelIds.length > 0) {
          ev.preventDefault();
          ungroupExplorerIds(ids);
          return;
        }
      }
    }
    if (ev.key === 'F2' && state && state.screen === 1 && state.selectedId >= 100) {
      if (!isEditable) {
        ev.preventDefault();
        beginInlineRename(state.selectedId);
      }
    } else if (
      (ev.key === 'f' || ev.key === 'F') &&
      !ev.ctrlKey &&
      !ev.metaKey &&
      !ev.altKey &&
      !isEditable &&
      state &&
      state.screen === 1 &&
      activeDocTab === 'place'
    ) {
      ev.preventDefault();
      if (ev.shiftKey) {
        focusLoadedPlace(state.parts);
        return;
      }
      if (playMode && selectedLiveNodeKey !== null) {
        const parts = selectedLiveNodeKey.split(':');
        const pKey = parts[1] || '';
        const target = livePlayers.find((p, idx) => resolveLivePlayerStableKey(p, idx) === pKey);
        if (target) {
          const tIdx = livePlayers.indexOf(target);
          const pos = getInterpolatedLivePlayer(target, tIdx);
          glViewport.focusPart({
            id: 900000,
            name: target.label,
            className: 'Model',
            x: pos.x,
            y: pos.y,
            z: pos.z,
            sx: 4,
            sy: 5.5,
            sz: 2,
            r: 200,
            g: 200,
            b: 200,
            anchored: true,
            canCollide: false,
          });
          glViewport.markDirty();
          viewportDirty = true;
          return;
        }
      } else if (playMode && selectedLivePartId !== null) {
        const lp = liveDynParts.find((p) => p.id === selectedLivePartId);
        if (lp) {
          glViewport.focusPart({
            id: lp.id,
            name: lp.name,
            className: lp.className,
            x: lp.x,
            y: lp.y,
            z: lp.z,
            sx: lp.sx,
            sy: lp.sy,
            sz: lp.sz,
            r: lp.r,
            g: lp.g,
            b: lp.b,
            anchored: lp.anchored,
            canCollide: lp.canCollide,
          });
          glViewport.markDirty();
          viewportDirty = true;
          return;
        }
      }
      if (!playMode) {
        glViewport.focusSelection();
        glViewport.markDirty();
        viewportDirty = true;
      }
    }
  });

  async function fetchAccountAndGames(): Promise<void> {
    if (!exp) return;
    let resolvedAuthed = false;
    try {
      const sResp = await fetch('/roblox/account/session', { credentials: 'same-origin' });
      if (sResp.ok) {
        const s = await sResp.json();
        const name = String(s?.username || s?.displayName || '').trim();
        const uid = Number(s?.accountId || s?.userId || 0);
        const rawThumb = String(s?.thumbnail || s?.avatar?.thumbnailUrl || '').trim();
        if (name) {
          authenticatedUserName = name;
          if (uid > 0 && Number.isFinite(uid)) authenticatedUserId = uid;
          authenticatedAvatarUrl = resolveAvatarUrl(rawThumb, uid || name);
          resolvedAuthed = true;
          exp.rbx_studio_wasm_set_user(writeScratchString(name));
        }
      }
    } catch {
      // fall through to legacy compat endpoint
    }
    if (!resolvedAuthed) {
      try {
        const uResp = await fetch('/v1/users/authenticated', { credentials: 'same-origin' });
        if (uResp.ok) {
          const u = await uResp.json();
          const name = String(u?.name || u?.displayName || '').trim();
          const uid = Number(u?.id || u?.userId || 0);
          if (name && (authenticatedUserName === '' || (name !== 'Roblox' && name !== 'Creator'))) {
            authenticatedUserName = name;
            if (uid > 0 && Number.isFinite(uid)) authenticatedUserId = uid;
            if (!authenticatedAvatarUrl || authenticatedAvatarUrl.includes('shared_default_user.png')) {
              authenticatedAvatarUrl = resolveAvatarUrl('', uid || name);
            }
            exp.rbx_studio_wasm_set_user(writeScratchString(name));
          }
        }
      } catch {
        // anonymous / offline
      }
    }
    if (authenticatedUserName) {
      exp.rbx_studio_wasm_set_user(writeScratchString(authenticatedUserName));
      wasmStateDirty = true;
    }
    try {
      const gResp = await fetch('/v1/user/universes', { credentials: 'same-origin' });
      if (gResp.ok) {
        const json = await gResp.json();
        const rows = Array.isArray(json) ? json : Array.isArray(json?.data) ? json.data : [];
        if (rows.length > 0) {
          exp.rbx_studio_wasm_clear_games();
          for (const g of rows.slice(0, 32)) {
            const rawPid = g.rootPlaceId || g.placeId || g.id || 0;
            const pidStr = String(rawPid);
            const name = String(g.name || 'Untitled Place');
            const desc = String(g.description || '');
            const nPtr = writeTempString(name, 0);
            const dPtr = writeTempString(desc, 256);
            if (typeof exp.rbx_studio_wasm_add_game_str === 'function') {
              const idPtr = writeTempString(pidStr, 512);
              exp.rbx_studio_wasm_add_game_str(idPtr, nPtr, dPtr);
            } else {
              exp.rbx_studio_wasm_add_game(Number(rawPid) || 0, nPtr, dPtr);
            }
          }
        }
      }
    } catch {
      // offline
    }
    renderUi();
  }

  async function boot(): Promise<void> {
    const t0 = performance.now();
    if (loaderStatus) loaderStatus.textContent = 'Loading Roblox Studio...';

    let result: WebAssembly.WebAssemblyInstantiatedSource;
    try {
      if (typeof WebAssembly.instantiateStreaming === 'function') {
        const resp = await fetch(WASM_URL);
        wasmByteLength = Number(resp.headers.get('content-length') || 0);
        result = await WebAssembly.instantiateStreaming(resp, {});
      } else {
        const ab = await (await fetch(WASM_URL)).arrayBuffer();
        wasmByteLength = ab.byteLength;
        result = await WebAssembly.instantiate(ab, {});
      }
    } catch {
      const ab = await (await fetch(WASM_URL)).arrayBuffer();
      wasmByteLength = ab.byteLength;
      result = await WebAssembly.instantiate(ab, {});
    }

    exp = result.instance.exports as unknown as WasmExports;
    mem = exp.memory;
    exp.rbx_studio_wasm_init();
    wasmStateDirty = true;
    bootMs = Math.round(performance.now() - t0);
    try {
      const storedTheme = window.localStorage.getItem('rbx-theme');
      const initDark = storedTheme !== 'light';
      const themeName = initDark ? 'dark' : 'light';
      document.documentElement.dataset.studioTheme = themeName;
      document.documentElement.style.colorScheme = themeName;
      exp.rbx_studio_wasm_ui_event(12, initDark ? 1 : 0, writeScratchString(themeName));
      exp.rbx_studio_wasm_ui_event(22, 0, writeScratchString(`darkTheme=${initDark ? 'true' : 'false'}`));
      if (ribbonCollapsedPref) {
        setRibbonMinimized(true);
      }
    } catch {
      // ignore storage restrictions
    }

    nativeInput = installStudioNativeInput({
      shellEl: appEl,
      viewportEl: viewportWrap,
      canvasEl: canvas,
      explorerEl: explorerTree,
      dispatchEvent,
      cameraOrbit: (dyaw, dpitch) => glViewport.orbit(dyaw, dpitch),
      cameraMove: (fwd, right, up) => glViewport.move(fwd, right, up),
      cameraZoom: (delta) => glViewport.zoom(delta),
      openRbxlBytes: (bytes, name) => loadPlaceBytes(bytes, name, undefined, true),
      getPlaceName: () => state?.placeTitle || 'Baseplate',
      getSelectedId: () => state?.selectedId || 0,
      isDirty: () => hasAnyDirtyDocument(),
      hasActivePopup: () =>
        Boolean(
          state?.activeModal ||
            localActiveModal ||
            state?.fileMenuOpen ||
            state?.accountMenuOpen ||
            state?.contextMenu?.open ||
            ribbonSplitMenuEl ||
            outputCtxMenu ||
            !outputOptsMenu.hidden ||
            !outputMsgMenu.hidden ||
            !outputCtxMenuDrop.hidden,
        ),
      isRunning: () => isSimulationRunning(state),
      isPlayIframeActive: () => playMode && playContextMode === 'Client' && Boolean(playIframe),
      onStartPlay: () => launchPlayMode(selectedPlayMode),
      onStopPlay: () => {
        stopPlayViewport();
        dispatchEvent(9, 25);
      },
      onFocusCamera: () => focusSelectedPart(),
      onNotify: (msg) => setStatus(msg),
    });

    // Resolve deep-link place target BEFORE first renderUi() and BEFORE hiding #studio-loader
    // so /studio/<placeId>, /studio/place/<placeId>, /studio/<templateSlug>, and ?placeId=<id>
    // open straight into the editor with zero Start Page flash.
    const url = new URL(window.location.href);
    let initialPlaceId = url.searchParams.get('placeId') || '';
    let initialTitle = url.searchParams.get('title') || undefined;
    if (!initialPlaceId) {
      const mPlace = url.pathname.match(/^\/studio\/(?:place\/)?([^/?#]+)/i);
      if (mPlace) {
        const seg = decodeURIComponent(mPlace[1]).trim();
        if (/^\d+$/.test(seg)) {
          initialPlaceId = seg;
        } else {
          const slugKey = seg.toLowerCase().replace(/-/g, ' ');
          const tmplPid = TEMPLATE_PLACE_IDS[slugKey];
          if (tmplPid) {
            initialPlaceId = String(tmplPid);
            if (!initialTitle) {
              initialTitle = seg
                .split('-')
                .map((w) => (w ? w[0].toUpperCase() + w.slice(1) : ''))
                .join(' ');
            }
          }
        }
      }
    }
    if (initialPlaceId) {
      openPlaceInEditor(initialPlaceId, initialTitle);
    } else {
      renderUi();
    }

    // Hide loader instantly with zero fade transition (matches native Roblox Studio)
    if (loaderEl) {
      loaderEl.classList.add('is-hidden');
      loaderEl.setAttribute('hidden', '');
    }

    // Expose handle for debugging / E2E checks & native-input lane tab-close integration
    (window as any).__STUDIO_WASM__ = {
      exports: exp,
      memory: mem,
      bootMs,
      dispatchEvent,
      loadPlaceBytes,
      glViewport,
      getState: () => state,
      launchPlayMode,
      getLiveRoomInfo: () => ({
        roomId: liveRoomId,
        placeId: String(Number(activePlaceId) > 0 ? activePlaceId : '1818'),
        owned: liveRoomOwnedByMe,
        teamTestRoomId,
        players: livePlayers.map((p) => ({
          label: p.label,
          accountId: p.accountId,
          sessionId: p.sessionId,
        })),
      }),
      closeDocumentTab,
      closeTabAtPoint,
      saveScriptTab,
      hasAnyDirtyDocument,
      isPlaceDirty,
      getHighlighterStatus: () => ({
        loaded: luauHighlightLoaded,
        found: luauHighlightFound,
        path: './studio-syntax-highlight',
      }),
    };

    window.addEventListener(
      'pagehide',
      () => {
        pageTornDown = true;
        if (viewportRafId) {
          window.cancelAnimationFrame(viewportRafId);
          viewportRafId = 0;
        }
        if (livePollTimer !== null) {
          window.clearInterval(livePollTimer);
          livePollTimer = null;
        }
        if (playIframe) {
          try {
            playIframe.src = 'about:blank';
            playIframe.remove();
          } catch {}
          playIframe = null;
        }
        try {
          viewportResizeObserver?.disconnect();
          viewportResizeObserver = null;
        } catch {}
        try {
          wmRef?.destroy();
        } catch {}
        try {
          glViewport.destroy();
        } catch {}
        try {
          nativeInput?.destroy();
        } catch {}
      },
      { once: true },
    );

    void ensureSiblingModules();
    void fetchAccountAndGames();
    viewportRafId = window.requestAnimationFrame(drawViewport);
  }

  boot().catch((err) => {
    const msg = err && err.message ? err.message : String(err);
    if (loaderStatus) loaderStatus.textContent = `Failed to load Roblox Studio: ${msg}`;
  });
}
