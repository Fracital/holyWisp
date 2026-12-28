/* Studio 3D Viewport - interactive DataModel renderer reusing studio-wasm-ui.ts math */
import './studio-viewport.css';

export interface Vec3 {
  x: number;
  y: number;
  z: number;
}

export interface StudioColorRgb {
  r: number;
  g: number;
  b: number;
}

export interface StudioSceneInstance {
  id: number;
  name: string;
  className: string;
  cf: Vec3;
  size: Vec3;
  color?: StudioColorRgb;
  transparency?: number;
  rotation?: Vec3;
}

export interface StudioViewportScene {
  instances: StudioSceneInstance[];
}

export interface StudioViewportApi {
  getScene(): StudioViewportScene;
  onSelect(id: number): void;
  onTransform(id: number, cf: unknown): void;
  state: Record<string, unknown>;
}

export interface StudioViewportHandle {
  destroy(): void;
  refresh(): void;
  focus(id: number): void;
}

type CameraMode = 'explorer' | 'orbit' | 'pan' | 'zoom';
type GizmoTool = 0 | 1 | 2 | 3; // 0=Select, 1=Move, 2=Scale, 3=Rotate
type ViewportTheme = 'light' | 'dark';

interface ScreenPt {
  x: number;
  y: number;
  depth: number;
}

interface CameraState {
  target: Vec3;
  yaw: number;
  pitch: number;
  distance: number;
  fovY: number;
  ortho: boolean;
}

interface PickedBound {
  id: number;
  minX: number;
  minY: number;
  maxX: number;
  maxY: number;
  depth: number;
  isBase: boolean;
}

interface GizmoHandleHit {
  tool: 1 | 2 | 3;
  axis: 'x' | 'y' | 'z';
  sign: 1 | -1;
  px: number;
  py: number;
  rad: number;
  dir: Vec3;
}

interface LuauVmDomOpLike {
  op?: string;
  id?: number;
  className?: string;
  name?: string;
  key?: string;
  value?: string;
}

interface LuauVmHandleLike {
  ok?: boolean;
  steps?: number;
  domOps?: LuauVmDomOpLike[];
}

/* Complete reflection class map from /home/dev/src/roblox-studio-recon/Lua/Reflection/api_summary.json (410 entries, 409 unique classes) */
const REFLECTION_CLASSES_BY_CATEGORY: Record<string, readonly string[]> = {
  '3D Interfaces': ['ClickDetector', 'Decal', 'Dialog', 'DialogChoice', 'DragDetector', 'MaterialVariant', 'ProximityPrompt', 'SurfaceAppearance', 'TerrainDetail', 'Texture'],
  'Adornments': ['ArcHandles', 'BoxHandleAdornment', 'ConeHandleAdornment', 'CylinderHandleAdornment', 'Handles', 'ImageHandleAdornment', 'LineHandleAdornment', 'PathfindingLink', 'PathfindingModifier', 'PyramidHandleAdornment', 'SelectionBox', 'SelectionSphere', 'SphereHandleAdornment', 'SurfaceSelection', 'WireframeHandleAdornment'],
  'Ads': ['AdGui', 'AdPortal'],
  'Animations': ['Animation', 'AnimationController', 'Animator', 'Bone', 'FaceControls', 'HandRigDescription', 'HumanoidRigDescription', 'IKControl', 'Motor6D'],
  'Avatar': ['Accessory', 'AirController', 'BodyColors', 'BuoyancySensor', 'ClimbController', 'ControllerManager', 'ControllerPartSensor', 'ForceField', 'GroundController', 'Hat', 'Humanoid', 'Pants', 'Shirt', 'ShirtGraphic', 'SwimController'],
  'Constraints': ['AlignOrientation', 'AlignPosition', 'AngularVelocity', 'AnimationConstraint', 'Attachment', 'BallSocketConstraint', 'CylindricalConstraint', 'HingeConstraint', 'LineForce', 'LinearVelocity', 'NoCollisionConstraint', 'Plane', 'PlaneConstraint', 'PrismaticConstraint', 'RigidConstraint', 'RodConstraint', 'RopeConstraint', 'SlidingBallConstraint', 'SpringConstraint', 'Torque', 'TorsionSpringConstraint', 'UniversalConstraint', 'VectorForce', 'WeldConstraint'],
  'Effects': ['Beam', 'Explosion', 'Fire', 'Highlight', 'ParticleEmitter', 'Smoke', 'Sparkles', 'Trail', 'WrapDeformer', 'WrapLayer', 'WrapTarget', 'WrapTextureTransfer'],
  'Environment': ['Atmosphere', 'Clouds', 'Sky'],
  'GUI': ['BillboardGui', 'CanvasGroup', 'Frame', 'GuiButton', 'ImageButton', 'ImageLabel', 'InputActionLabel', 'Path2D', 'ScreenGui', 'ScrollingFrame', 'SurfaceGui', 'SurfaceGuiBase', 'TextBox', 'TextButton', 'TextLabel', 'UIAspectRatioConstraint', 'UICorner', 'UIDragDetector', 'UIFlexItem', 'UIGradient', 'UIGridLayout', 'UIGridStyleLayout', 'UIListLayout', 'UIPadding', 'UIPageLayout', 'UIScale', 'UIShadow', 'UISizeConstraint', 'UIStroke', 'UITableLayout', 'UITextSizeConstraint', 'VideoFrame', 'ViewportFrame'],
  'Input': ['InputAction', 'InputBinding', 'InputContext', 'PlayerControlState'],
  'Interaction': ['Seat', 'SpawnLocation', 'Team', 'Tool', 'VehicleSeat'],
  'Legacy Body Movers': ['BodyAngularVelocity', 'BodyForce', 'BodyGyro', 'BodyPosition', 'BodyThrust', 'BodyVelocity', 'RocketPropulsion'],
  'Lights': ['Light', 'PointLight', 'SpotLight', 'SurfaceLight'],
  'Localization': ['LocalizationTable'],
  'Meshes': ['BevelMesh', 'BlockMesh', 'CharacterMesh', 'CylinderMesh', 'SpecialMesh'],
  'Parts': ['CornerWedgePart', 'MeshPart', 'Part', 'TrussPart', 'WedgePart'],
  'Physics': ['Constraint'],
  'Post Processing Effects': ['BloomEffect', 'BlurEffect', 'ColorCorrectionEffect', 'ColorGradingEffect', 'DepthOfFieldEffect', 'SunRaysEffect'],
  'Scripting': ['Actor', 'AuroraScript', 'BindableEvent', 'BindableFunction', 'LocalScript', 'ModuleScript', 'RemoteEvent', 'RemoteFunction', 'RenderingTest', 'Script', 'UnreliableRemoteEvent'],
  'Sensors': ['AtmosphereSensor', 'FluidForceSensor'],
  'Sounds': ['AudioAnalyzer', 'AudioChannelMixer', 'AudioChannelSplitter', 'AudioChorus', 'AudioCompressor', 'AudioDeviceInput', 'AudioDeviceOutput', 'AudioDistortion', 'AudioEcho', 'AudioEmitter', 'AudioEqualizer', 'AudioFDNReverb', 'AudioFader', 'AudioFilter', 'AudioFlanger', 'AudioGate', 'AudioLimiter', 'AudioListener', 'AudioPitchShifter', 'AudioPlayer', 'AudioRecorder', 'AudioReverb', 'AudioSpeechToText', 'AudioTextToSpeech', 'AudioTremolo', 'AudioWindSynthesizer', 'ChorusSoundEffect', 'CompressorSoundEffect', 'DistortionSoundEffect', 'EchoSoundEffect', 'EqualizerSoundEffect', 'FlangeSoundEffect', 'PitchShiftSoundEffect', 'ReverbSoundEffect', 'Sound', 'SoundGroup', 'TremoloSoundEffect', 'Wire'],
  'Styling': ['StyleBase', 'StyleDerive', 'StyleLink', 'StyleQuery', 'StyleRule', 'StyleSheet'],
  'Text Chat': ['BubbleChatConfiguration', 'ChannelTabsConfiguration', 'ChatInputBarConfiguration', 'ChatWindowConfiguration', 'TextChannel', 'TextChannelWindow', 'TextChatCommand', 'TextChatService', 'TextSource'],
  'Uncategorized': ['AccessoryDescription', 'Accoutrement', 'AnalyticsService', 'AnimationTrack', 'AssetService', 'Backpack', 'BackpackItem', 'BadgeService', 'BasePart', 'BodyPartDescription', 'Camera', 'ChangeHistoryService', 'Chat', 'ChatService', 'Clothing', 'CollectionService', 'Configuration', 'ContextActionService', 'CoreGui', 'CorePackages', 'CustomEvent', 'CustomEventReceiver', 'DataModel', 'DataModelMesh', 'DataStoreService', 'Debris', 'DebugSettings', 'DebuggerBreakpoint', 'DebuggerManager', 'DebuggerWatch', 'EditableMesh', 'FaceInstance', 'Feature', 'FileMesh', 'Flag', 'FlagStand', 'FloorWire', 'Folder', 'FunctionalTest', 'GameSettings', 'GeneratedFolder', 'GlobalDataStore', 'GlobalSettings', 'Glue', 'GuiBase2d', 'GuiMain', 'GuiObject', 'GuiService', 'HapticEffect', 'Hint', 'Hole', 'Hopper', 'HopperBin', 'HttpService', 'HumanoidDescription', 'InputObject', 'InsertService', 'Instance', 'Item', 'JointInstance', 'JointsService', 'Keyframe', 'KeyframeMarker', 'LayerCollector', 'Lighting', 'LocalBackpack', 'LocalBackpackItem', 'LocalizationService', 'LogService', 'LuaSourceContainer', 'MakeupDescription', 'MarketplaceService', 'MaterialService', 'Message', 'Model', 'Motor', 'MotorFeature', 'Mouse', 'NegateOperation', 'NetworkClient', 'NetworkMarker', 'NetworkPeer', 'NetworkReplicator', 'NetworkServer', 'NetworkSettings', 'NumberPose', 'OrderedDataStore', 'PVInstance', 'PackageLink', 'Packages', 'ParallelRampPart', 'PartPairLasso', 'Platform', 'PlatformLibraries', 'Player', 'PlayerGui', 'PlayerScripts', 'Players', 'Plugin', 'PluginCapabilities', 'PluginDebugService', 'PluginGuiService', 'PluginManager', 'PluginManagerInterface', 'PluginMouse', 'PointsService', 'Pose', 'PoseBase', 'Preloaded', 'PrismPart', 'ProceduralModel', 'ProfilingItem', 'ProximityPromptService', 'PyramidPart', 'RenderSettings', 'ReplicatedFirst', 'ReplicatedStorage', 'RightAngleRampPart', 'RobloxPluginGuiService', 'RobloxReplicatedStorage', 'RootInstance', 'RotateP', 'RotateV', 'RunService', 'ScriptContext', 'ScriptDebugger', 'Selection', 'SelectionPartLasso', 'SelectionPointLasso', 'ServerScriptService', 'ServerStorage', 'ServiceProvider', 'SkateboardPlatform', 'Skin', 'Snap', 'SoundService', 'StandalonePluginScripts', 'StarterCharacterScripts', 'StarterGear', 'StarterGui', 'StarterPack', 'StarterPlayer', 'StarterPlayerScripts', 'StatsItem', 'Status', 'StockSound', 'Studio', 'StudioService', 'TaskScheduler', 'Teams', 'TeleportService', 'Terrain', 'TerrainRegion', 'TestService', 'TouchTransmitter', 'Tween', 'TweenBase', 'TweenService', 'UnionOperation', 'UserInputService', 'VRService', 'VelocityMotor', 'VideoDisplay', 'VideoPlayer', 'VoiceChatInternal', 'VoiceChatService', 'Weld', 'Workspace'],
  'Values': ['BoolValue', 'BrickColorValue', 'CFrameValue', 'Color3Value', 'DoubleConstrainedValue', 'IntConstrainedValue', 'IntValue', 'NumberValue', 'ObjectValue', 'RayValue', 'StringValue', 'ValueBase', 'Vector3Value'],
  'World': ['WorldModel'],
};

const CLASS_TO_CATEGORY = new Map<string, string>();
for (const [category, names] of Object.entries(REFLECTION_CLASSES_BY_CATEGORY)) {
  for (const name of names) {
    CLASS_TO_CATEGORY.set(name, category);
  }
}

export const REFLECTION_CLASS_COUNT = CLASS_TO_CATEGORY.size;

const CATEGORY_COLORS: Record<string, string> = {
  'Parts': '#6b8cae',
  'Interaction': '#3cb371',
  'Meshes': '#5c9be6',
  '3D Interfaces': '#c7893a',
  'Lights': '#e6b800',
  'Effects': '#e06c4d',
  'Sounds': '#2aa198',
  'Constraints': '#b58900',
  'Legacy Body Movers': '#cb4b16',
  'Scripting': '#4a86e8',
  'Adornments': '#00a2ff',
  'Avatar': '#8e6cd1',
  'Animations': '#9d6bd6',
  'GUI': '#4f9e8e',
  'Environment': '#5e8fd4',
  'Post Processing Effects': '#7f8c8d',
  'Values': '#5a7d9a',
  'Text Chat': '#3c8dc4',
  'World': '#3d8b6f',
  'Uncategorized': '#768390',
};

const BOX_PART_CLASSES = new Set([
  'Part', 'BasePart', 'UnionOperation', 'NegateOperation', 'TrussPart',
  'Platform', 'SkateboardPlatform', 'FlagStand',
]);

const WEDGE_CLASSES = new Set([
  'WedgePart', 'CornerWedgePart', 'ParallelRampPart', 'RightAngleRampPart',
]);

const MESH_CLASSES = new Set([
  'MeshPart', 'SpecialMesh', 'BlockMesh', 'CylinderMesh', 'BevelMesh',
  'CharacterMesh', 'FileMesh', 'EditableMesh',
]);

const VOLUME_CLASSES = new Set([
  'Model', 'WorldModel', 'ProceduralModel', 'Folder', 'Configuration', 'Actor',
]);

const DECAL_CLASSES = new Set(['Decal', 'Texture', 'SurfaceAppearance', 'TerrainDetail']);
const TOOL_CLASSES = new Set(['Tool', 'HopperBin', 'Accessory', 'Hat', 'Accoutrement']);
const TERRAIN_CLASSES = new Set(['Terrain', 'TerrainRegion']);
const SEAT_CLASSES = new Set(['Seat', 'VehicleSeat']);
const LIGHT_CLASSES = new Set(['Light', 'PointLight', 'SpotLight', 'SurfaceLight']);

const NEAR_Z = 0.4;

/* ---- 3D math reused from studio-wasm-ui.ts ---- */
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

function shadeRgb(r: number, g: number, b: number, f: number): string {
  const c = (v: number) => Math.max(0, Math.min(255, Math.round(v * f)));
  return `rgb(${c(r)},${c(g)},${c(b)})`;
}

function hexToRgb(hex: string): [number, number, number] {
  const clean = hex.replace('#', '');
  return [
    parseInt(clean.slice(0, 2), 16) || 0,
    parseInt(clean.slice(2, 4), 16) || 0,
    parseInt(clean.slice(4, 6), 16) || 0,
  ];
}

function makeOrbitBasis(cam: CameraState) {
  const cp = Math.cos(cam.pitch);
  const sp = Math.sin(cam.pitch);
  const cy = Math.cos(cam.yaw);
  const sy = Math.sin(cam.yaw);
  const back: Vec3 = norm3({ x: cp * sy, y: sp, z: cp * cy });
  const worldUp: Vec3 = { x: 0, y: 1, z: 0 };
  const rawRight = cross3(worldUp, back);
  const rightLen = Math.hypot(rawRight.x, rawRight.y, rawRight.z);
  const right: Vec3 = rightLen > 1e-4 ? norm3(rawRight) : { x: 1, y: 0, z: 0 };
  const up: Vec3 = cross3(back, right);
  const forward: Vec3 = { x: -back.x, y: -back.y, z: -back.z };
  const pos: Vec3 = {
    x: cam.target.x + back.x * cam.distance,
    y: cam.target.y + back.y * cam.distance,
    z: cam.target.z + back.z * cam.distance,
  };
  return { pos, right, up, forward, back };
}

function clipSegNear(a: Vec3, b: Vec3): [Vec3, Vec3] | null {
  const da = a.z - NEAR_Z;
  const db = b.z - NEAR_Z;
  if (da < 0 && db < 0) return null;
  if (da >= 0 && db >= 0) return [a, b];
  const t = da / (da - db);
  const mid: Vec3 = {
    x: a.x + (b.x - a.x) * t,
    y: a.y + (b.y - a.y) * t,
    z: NEAR_Z,
  };
  return da < 0 ? [mid, b] : [a, mid];
}

function clipPolyNear(poly: Vec3[]): Vec3[] {
  const out: Vec3[] = [];
  const len = poly.length;
  for (let i = 0; i < len; i++) {
    const cur = poly[i];
    const prev = poly[(i + len - 1) % len];
    const curIn = cur.z >= NEAR_Z;
    const prevIn = prev.z >= NEAR_Z;
    if (curIn !== prevIn) {
      const t = (NEAR_Z - prev.z) / (cur.z - prev.z);
      out.push({
        x: prev.x + (cur.x - prev.x) * t,
        y: prev.y + (cur.y - prev.y) * t,
        z: NEAR_Z,
      });
    }
    if (curIn) out.push(cur);
  }
  return out;
}

function defaultColorForInstance(inst: StudioSceneInstance): StudioColorRgb {
  if (inst.color) return inst.color;
  if (inst.name === 'Baseplate') return { r: 99, g: 95, b: 98 };
  if (inst.className === 'SpawnLocation') return { r: 163, g: 162, b: 165 };
  if (inst.className === 'Seat' || inst.className === 'VehicleSeat') return { r: 72, g: 82, b: 94 };
  if (TERRAIN_CLASSES.has(inst.className)) return { r: 88, g: 148, b: 78 };
  if (inst.className === 'MeshPart') return { r: 132, g: 158, b: 186 };
  const cat = CLASS_TO_CATEGORY.get(inst.className) || 'Uncategorized';
  const [r, g, b] = hexToRgb(CATEGORY_COLORS[cat] || '#8b98a8');
  return { r, g, b };
}

function isBaseplate(inst: StudioSceneInstance): boolean {
  return inst.name === 'Baseplate' || (inst.size.x >= 128 && inst.size.z >= 128 && inst.cf.y <= 1);
}

function makeBoxVerts(p: Vec3, hx: number, hy: number, hz: number): Vec3[] {
  return [
    { x: p.x - hx, y: p.y - hy, z: p.z - hz },
    { x: p.x + hx, y: p.y - hy, z: p.z - hz },
    { x: p.x + hx, y: p.y + hy, z: p.z - hz },
    { x: p.x - hx, y: p.y + hy, z: p.z - hz },
    { x: p.x - hx, y: p.y - hy, z: p.z + hz },
    { x: p.x + hx, y: p.y - hy, z: p.z + hz },
    { x: p.x + hx, y: p.y + hy, z: p.z + hz },
    { x: p.x - hx, y: p.y + hy, z: p.z + hz },
  ];
}

const BOX_EDGES: [number, number][] = [
  [0, 1], [1, 2], [2, 3], [3, 0],
  [4, 5], [5, 6], [6, 7], [7, 4],
  [0, 4], [1, 5], [2, 6], [3, 7],
];

const BOX_FACES: { idx: number[]; n: Vec3 }[] = [
  { idx: [0, 1, 2, 3], n: { x: 0, y: 0, z: -1 } },
  { idx: [4, 5, 6, 7], n: { x: 0, y: 0, z: 1 } },
  { idx: [0, 4, 7, 3], n: { x: -1, y: 0, z: 0 } },
  { idx: [1, 5, 6, 2], n: { x: 1, y: 0, z: 0 } },
  { idx: [3, 2, 6, 7], n: { x: 0, y: 1, z: 0 } },
  { idx: [0, 1, 5, 4], n: { x: 0, y: -1, z: 0 } },
];

const WEDGE_FACES: { idx: number[]; n: Vec3 }[] = [
  { idx: [4, 5, 6, 7], n: { x: 0, y: 0, z: 1 } },
  { idx: [0, 1, 5, 4], n: { x: 0, y: -1, z: 0 } },
  { idx: [0, 4, 7], n: { x: -1, y: 0, z: 0 } },
  { idx: [1, 2, 6, 5], n: { x: 1, y: 0, z: 0 } },
  { idx: [0, 1, 6, 7], n: norm3({ x: 0, y: 1, z: -1 }) },
];

function readLuauVmMetaCount(): number {
  const vm = (window as unknown as { __luauVm?: LuauVmHandleLike }).__luauVm;
  if (!vm || !Array.isArray(vm.domOps)) return 0;
  let count = 0;
  for (const op of vm.domOps) {
    if (op.op === 'createInstance' || op.op === 'getService') count++;
  }
  return count;
}

export function mountStudioViewport(
  host: HTMLElement,
  api: StudioViewportApi,
): StudioViewportHandle {
  const initialTheme: ViewportTheme =
    api.state?.theme === 'dark' || document.documentElement.dataset.studioTheme === 'dark'
      ? 'dark'
      : 'light';

  let theme: ViewportTheme = initialTheme;
  let cameraMode: CameraMode = 'explorer';
  let gizmoTool: GizmoTool =
    typeof api.state?.gizmoTool === 'number' && api.state.gizmoTool >= 0 && api.state.gizmoTool <= 3
      ? (api.state.gizmoTool as GizmoTool)
      : 1;
  let showGrid = true;
  let selectedId: number = typeof api.state?.selectedId === 'number' ? api.state.selectedId : -1;
  let hoveredId = -1;
  let destroyed = false;
  let rafId = 0;
  let needsDraw = true;
  let lastPicked: PickedBound[] = [];
  let lastGizmoHits: GizmoHandleHit[] = [];
  const keysDown = new Set<string>();
  let lastTick = performance.now();
  let cachedCanvasRect: DOMRect | null = null;
  let cachedRootW = 0;
  let cachedRootH = 0;
  let lastHoverTipId = -1;
  let pendingTransform: { id: number; payload: Record<string, unknown> } | null = null;
  let pendingHover: { lx: number; ly: number } | null = null;

  const cam: CameraState = {
    target: { x: 0, y: 2, z: 0 },
    yaw: 0.65,
    pitch: 0.42,
    distance: 42,
    fovY: 1.2217,
    ortho: false,
  };

  // Drag state
  let dragKind: 'none' | 'orbit' | 'pan' | 'zoom' | 'gizmo' = 'none';
  let dragButton = -1;
  let dragStartX = 0;
  let dragStartY = 0;
  let dragLastX = 0;
  let dragLastY = 0;
  let dragMoved = false;
  let activeGizmoHit: GizmoHandleHit | null = null;
  let dragStartInst: StudioSceneInstance | null = null;
  let dragAccum = 0;

  // Build DOM
  const root = document.createElement('div');
  root.className = 'sv-root';
  root.dataset.svTheme = theme;

  const canvas = document.createElement('canvas');
  canvas.className = 'sv-canvas';
  canvas.tabIndex = 0;
  canvas.setAttribute('aria-label', 'Studio 3D Viewport');

  const axisCanvas = document.createElement('canvas');
  axisCanvas.className = 'sv-axis-canvas';
  axisCanvas.width = 184;
  axisCanvas.height = 184;
  axisCanvas.title = 'Click an axis to snap camera view';

  const toolbar = document.createElement('div');
  toolbar.className = 'sv-toolbar';
  toolbar.innerHTML = `
    <div class="sv-tool-group" data-group="cam">
      <button type="button" class="sv-btn" data-sv-mode="explorer" title="Select / Explorer mode">Explorer</button>
      <button type="button" class="sv-btn" data-sv-mode="orbit" title="Orbit camera">Orbit</button>
      <button type="button" class="sv-btn" data-sv-mode="pan" title="Pan camera">Pan</button>
      <button type="button" class="sv-btn" data-sv-mode="zoom" title="Zoom camera">Zoom</button>
      <button type="button" class="sv-btn" data-sv-act="focus" title="Focus selected object (F)">Focus</button>
    </div>
    <div class="sv-tool-group" data-group="gizmo">
      <button type="button" class="sv-btn" data-sv-tool="0" title="Select tool (1)">Select</button>
      <button type="button" class="sv-btn" data-sv-tool="1" title="Move gizmo (2)">Move</button>
      <button type="button" class="sv-btn" data-sv-tool="2" title="Scale gizmo (3)">Scale</button>
      <button type="button" class="sv-btn" data-sv-tool="3" title="Rotate gizmo (4)">Rotate</button>
    </div>
    <div class="sv-tool-group" data-group="view">
      <button type="button" class="sv-btn" data-sv-act="proj" title="Toggle Perspective / Orthographic (P)">Persp</button>
      <button type="button" class="sv-btn is-active" data-sv-act="grid" title="Toggle 3D Grid (G)">Grid</button>
      <button type="button" class="sv-btn" data-sv-act="theme" title="Toggle Lighting / Theme">Light</button>
    </div>
    <div class="sv-status">
      <span class="sv-status-badge" data-sv-mode-label>Explorer</span>
      <span class="sv-status-sel" data-sv-sel-label>Sel: None</span>
    </div>
  `;

  const hud = document.createElement('div');
  hud.className = 'sv-hud';

  const hoverTip = document.createElement('div');
  hoverTip.className = 'sv-hover-tip';
  hoverTip.hidden = true;

  root.appendChild(canvas);
  root.appendChild(toolbar);
  root.appendChild(axisCanvas);
  root.appendChild(hud);
  root.appendChild(hoverTip);
  host.innerHTML = '';
  host.appendChild(root);

  const ctx = canvas.getContext('2d');
  const axisCtx = axisCanvas.getContext('2d');
  const modeLabelEl = toolbar.querySelector('[data-sv-mode-label]') as HTMLElement;
  const selLabelEl = toolbar.querySelector('[data-sv-sel-label]') as HTMLElement;
  const projBtn = toolbar.querySelector('[data-sv-act="proj"]') as HTMLButtonElement;
  const gridBtn = toolbar.querySelector('[data-sv-act="grid"]') as HTMLButtonElement;
  const themeBtn = toolbar.querySelector('[data-sv-act="theme"]') as HTMLButtonElement;

  function syncToolbar(): void {
    root.dataset.svTheme = theme;
    toolbar.querySelectorAll('[data-sv-mode]').forEach((el) => {
      const m = (el as HTMLElement).dataset.svMode;
      el.classList.toggle('is-active', m === cameraMode);
    });
    toolbar.querySelectorAll('[data-sv-tool]').forEach((el) => {
      const t = Number((el as HTMLElement).dataset.svTool);
      el.classList.toggle('is-active', t === gizmoTool);
    });
    projBtn.textContent = cam.ortho ? 'Ortho' : 'Persp';
    projBtn.classList.toggle('is-active', cam.ortho);
    gridBtn.classList.toggle('is-active', showGrid);
    themeBtn.textContent = theme === 'dark' ? 'Dark' : 'Light';
    themeBtn.classList.toggle('is-active', theme === 'dark');

    const modeName = cameraMode.charAt(0).toUpperCase() + cameraMode.slice(1);
    const toolNames = ['Select', 'Move', 'Scale', 'Rotate'];
    modeLabelEl.textContent = `${modeName} | ${toolNames[gizmoTool]}`;

    const scene = safeGetScene();
    const sel = scene.instances.find((i) => i.id === selectedId);
    selLabelEl.textContent = sel ? `Sel: ${sel.name} (${sel.className})` : 'Sel: None';
    canvas.dataset.svCursor = dragKind === 'orbit' ? 'orbiting' : cameraMode === 'explorer' ? 'default' : cameraMode;
  }

  function safeGetScene(): StudioViewportScene {
    try {
      const s = api.getScene();
      if (s && Array.isArray(s.instances)) return s;
    } catch {
      // fall through
    }
    return { instances: [] };
  }

  function focusInstanceById(id: number): void {
    const scene = safeGetScene();
    const inst = scene.instances.find((i) => i.id === id);
    if (!inst) {
      // Frame whole scene (excluding giant baseplate if smaller instances exist)
      const nonBase = scene.instances.filter((i) => !isBaseplate(i));
      const list = nonBase.length > 0 ? nonBase : scene.instances;
      if (list.length === 0) {
        cam.target = { x: 0, y: 2, z: 0 };
        cam.distance = 42;
      } else {
        let minX = Infinity, minY = Infinity, minZ = Infinity;
        let maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity;
        for (const it of list) {
          minX = Math.min(minX, it.cf.x - it.size.x * 0.5);
          minY = Math.min(minY, it.cf.y - it.size.y * 0.5);
          minZ = Math.min(minZ, it.cf.z - it.size.z * 0.5);
          maxX = Math.max(maxX, it.cf.x + it.size.x * 0.5);
          maxY = Math.max(maxY, it.cf.y + it.size.y * 0.5);
          maxZ = Math.max(maxZ, it.cf.z + it.size.z * 0.5);
        }
        cam.target = {
          x: (minX + maxX) * 0.5,
          y: (minY + maxY) * 0.5,
          z: (minZ + maxZ) * 0.5,
        };
        const radius = Math.max(4, Math.hypot(maxX - minX, maxY - minY, maxZ - minZ) * 0.5);
        cam.distance = Math.max(10, Math.min(260, radius * 2.2));
      }
      needsDraw = true;
      return;
    }
    cam.target = { x: inst.cf.x, y: inst.cf.y, z: inst.cf.z };
    const radius = Math.max(1.5, Math.hypot(inst.size.x, inst.size.y, inst.size.z) * 0.5);
    cam.distance = Math.max(6, Math.min(200, radius * 3.1));
    selectedId = inst.id;
    syncToolbar();
    needsDraw = true;
  }

  function getCanvasRect(refresh = false): DOMRect {
    if (refresh || !cachedCanvasRect) {
      cachedCanvasRect = canvas.getBoundingClientRect();
    }
    return cachedCanvasRect;
  }

  function invalidateRects(): void {
    cachedCanvasRect = null;
    cachedRootW = 0;
    cachedRootH = 0;
  }

  function flushPendingTransform(): void {
    if (!pendingTransform) return;
    const pt = pendingTransform;
    pendingTransform = null;
    api.onTransform(pt.id, pt.payload);
  }

  function syncCanvasSize(): { w: number; h: number; dpr: number } {
    if (cachedRootW <= 0 || cachedRootH <= 0) {
      const rect = root.getBoundingClientRect();
      cachedRootW = Math.max(1, Math.round(rect.width));
      cachedRootH = Math.max(1, Math.round(rect.height));
    }
    const w = cachedRootW;
    const h = cachedRootH;
    const dpr = Math.min(2, window.devicePixelRatio || 1);
    const pw = Math.round(w * dpr);
    const ph = Math.round(h * dpr);
    if (canvas.width !== pw || canvas.height !== ph) {
      canvas.width = pw;
      canvas.height = ph;
    }
    return { w, h, dpr };
  }

  function drawAxisGizmo(basis: ReturnType<typeof makeOrbitBasis>): void {
    if (!axisCtx) return;
    const size = 92;
    const dpr = 2;
    axisCtx.save();
    axisCtx.setTransform(dpr, 0, 0, dpr, 0, 0);
    axisCtx.clearRect(0, 0, size, size);

    const cx = size * 0.5;
    const cy = size * 0.5;
    const r = 30;
    const axes: { label: string; vec: Vec3; color: string; negColor: string }[] = [
      { label: 'X', vec: { x: 1, y: 0, z: 0 }, color: '#e03c31', negColor: '#994742' },
      { label: 'Y', vec: { x: 0, y: 1, z: 0 }, color: '#3cb34a', negColor: '#3f7a46' },
      { label: 'Z', vec: { x: 0, y: 0, z: 1 }, color: '#2b7de9', negColor: '#3c6196' },
    ];

    const items = axes.flatMap((a) => [
      {
        label: a.label,
        color: a.color,
        pos: true,
        sx: cx + dot3(a.vec, basis.right) * r,
        sy: cy - dot3(a.vec, basis.up) * r,
        depth: dot3(a.vec, basis.forward),
      },
      {
        label: `-${a.label}`,
        color: a.negColor,
        pos: false,
        sx: cx - dot3(a.vec, basis.right) * r,
        sy: cy + dot3(a.vec, basis.up) * r,
        depth: -dot3(a.vec, basis.forward),
      },
    ]);
    items.sort((a, b) => b.depth - a.depth);

    for (const it of items) {
      axisCtx.strokeStyle = it.color;
      axisCtx.lineWidth = it.pos ? 2.4 : 1.4;
      axisCtx.globalAlpha = it.pos ? 0.96 : 0.45;
      axisCtx.beginPath();
      axisCtx.moveTo(cx, cy);
      axisCtx.lineTo(it.sx, it.sy);
      axisCtx.stroke();

      axisCtx.fillStyle = it.color;
      axisCtx.beginPath();
      axisCtx.arc(it.sx, it.sy, it.pos ? 8.5 : 5, 0, Math.PI * 2);
      axisCtx.fill();

      if (it.pos) {
        axisCtx.fillStyle = '#ffffff';
        axisCtx.font = 'bold 10px sans-serif';
        axisCtx.textAlign = 'center';
        axisCtx.textBaseline = 'middle';
        axisCtx.fillText(it.label, it.sx, it.sy + 0.5);
      }
    }

    axisCtx.globalAlpha = 1;
    axisCtx.fillStyle = theme === 'dark' ? '#d8e3f0' : '#334155';
    axisCtx.beginPath();
    axisCtx.arc(cx, cy, 3.2, 0, Math.PI * 2);
    axisCtx.fill();
    axisCtx.restore();
  }

  function drawLabelBadge(
    c2d: CanvasRenderingContext2D,
    x: number,
    y: number,
    text: string,
    color: string,
    isSel: boolean,
    isHov: boolean,
  ): { minX: number; minY: number; maxX: number; maxY: number } {
    c2d.font = isSel ? '600 10.5px sans-serif' : '500 10px sans-serif';
    const tw = c2d.measureText(text).width;
    const padX = 5;
    const bw = tw + padX * 2;
    const bh = 16;
    const bx = x - bw * 0.5;
    const by = y - bh * 0.5;

    c2d.fillStyle = theme === 'dark' ? 'rgba(20, 27, 38, 0.88)' : 'rgba(255, 255, 255, 0.9)';
    c2d.strokeStyle = isSel ? '#008bea' : isHov ? '#38bdf8' : color;
    c2d.lineWidth = isSel ? 2 : 1.2;
    c2d.beginPath();
    c2d.roundRect(bx, by, bw, bh, 3);
    c2d.fill();
    c2d.stroke();

    c2d.fillStyle = theme === 'dark' ? '#e6edf7' : '#1e293b';
    c2d.textAlign = 'center';
    c2d.textBaseline = 'middle';
    c2d.fillText(text, x, y + 0.5);

    return { minX: bx, minY: by, maxX: bx + bw, maxY: by + bh };
  }

  function drawViewportFrame(): void {
    if (!ctx) return;
    const sz = syncCanvasSize();
    const basis = makeOrbitBasis(cam);
    const focal = (sz.h * 0.5) / Math.max(0.12, Math.tan(cam.fovY * 0.5));
    const orthoScale = sz.h / Math.max(4, cam.distance * 1.15);

    const toCam = (p: Vec3): Vec3 => {
      const rel = { x: p.x - basis.pos.x, y: p.y - basis.pos.y, z: p.z - basis.pos.z };
      return {
        x: dot3(rel, basis.right),
        y: dot3(rel, basis.up),
        z: dot3(rel, basis.forward),
      };
    };

    const projectCam = (c: Vec3): ScreenPt => {
      if (cam.ortho) {
        return {
          x: sz.w * 0.5 + c.x * orthoScale,
          y: sz.h * 0.5 - c.y * orthoScale,
          depth: c.z,
        };
      }
      const inv = focal / c.z;
      return {
        x: sz.w * 0.5 + c.x * inv,
        y: sz.h * 0.5 - c.y * inv,
        depth: c.z,
      };
    };

    const project = (p: Vec3): ScreenPt | null => {
      const c = toCam(p);
      if (!cam.ortho && c.z < NEAR_Z) return null;
      return projectCam(c);
    };

    const segToScreen = (a: Vec3, b: Vec3): [ScreenPt, ScreenPt] | null => {
      const ca = toCam(a);
      const cb = toCam(b);
      if (cam.ortho) return [projectCam(ca), projectCam(cb)];
      const clipped = clipSegNear(ca, cb);
      return clipped ? [projectCam(clipped[0]), projectCam(clipped[1])] : null;
    };

    ctx.save();
    ctx.setTransform(sz.dpr, 0, 0, sz.dpr, 0, 0);

    // Sky/ground horizon matching studio-wasm-ui.ts
    const hLen = Math.hypot(basis.forward.x, basis.forward.z);
    let horizonY: number;
    if (cam.ortho) {
      horizonY = sz.h * 0.5 - basis.forward.y * sz.h * 1.4;
    } else if (hLen > 1e-4) {
      const hFwd: Vec3 = { x: basis.forward.x / hLen, y: 0, z: basis.forward.z / hLen };
      const hz = dot3(hFwd, basis.forward);
      const hy = dot3(hFwd, basis.up);
      horizonY = hz > 1e-4 ? sz.h * 0.5 - (hy / hz) * focal : basis.forward.y > 0 ? sz.h * 2 : -sz.h;
    } else {
      horizonY = basis.forward.y > 0 ? sz.h * 2 : -sz.h;
    }
    const hyClamp = Math.max(0, Math.min(sz.h, horizonY));

    if (hyClamp > 0) {
      const skyTop = Math.min(0, horizonY - sz.h * 0.75);
      const skyGrad = ctx.createLinearGradient(0, skyTop, 0, Math.max(skyTop + 1, horizonY));
      if (theme === 'dark') {
        skyGrad.addColorStop(0, '#131d30');
        skyGrad.addColorStop(0.65, '#253957');
        skyGrad.addColorStop(1, '#3e597c');
      } else {
        skyGrad.addColorStop(0, '#4a85d4');
        skyGrad.addColorStop(0.62, '#8cbdf2');
        skyGrad.addColorStop(1, '#cfe4fa');
      }
      ctx.fillStyle = skyGrad;
      ctx.fillRect(0, 0, sz.w, hyClamp);
    }
    if (hyClamp < sz.h) {
      const groundBot = Math.max(sz.h, horizonY + sz.h * 0.65);
      const groundGrad = ctx.createLinearGradient(0, Math.min(groundBot - 1, horizonY), 0, groundBot);
      if (theme === 'dark') {
        groundGrad.addColorStop(0, '#303f52');
        groundGrad.addColorStop(0.25, '#222c38');
        groundGrad.addColorStop(1, '#19212b');
      } else {
        groundGrad.addColorStop(0, '#d2e2f2');
        groundGrad.addColorStop(0.28, '#bccad8');
        groundGrad.addColorStop(1, '#9fb0c2');
      }
      ctx.fillStyle = groundGrad;
      ctx.fillRect(0, hyClamp, sz.w, sz.h - hyClamp);
    }
    if (horizonY > -2 && horizonY < sz.h + 2) {
      ctx.fillStyle = theme === 'dark' ? 'rgba(130,170,220,0.14)' : 'rgba(255,255,255,0.35)';
      ctx.fillRect(0, horizonY - 1, sz.w, 2);
    }

    const drawGridOnPlane = (gridY: number, minX: number, maxX: number, minZ: number, maxZ: number, step: number) => {
      if (!showGrid) return;
      ctx.strokeStyle = theme === 'dark' ? 'rgba(200,220,255,0.09)' : 'rgba(0,0,0,0.1)';
      ctx.lineWidth = 0.75;
      ctx.beginPath();
      const startX = Math.floor(Math.max(minX, cam.target.x - 160) / step) * step;
      const endX = Math.ceil(Math.min(maxX, cam.target.x + 160) / step) * step;
      const startZ = Math.floor(Math.max(minZ, cam.target.z - 160) / step) * step;
      const endZ = Math.ceil(Math.min(maxZ, cam.target.z + 160) / step) * step;
      for (let x = startX; x <= endX; x += step) {
        const s = segToScreen({ x, y: gridY, z: startZ }, { x, y: gridY, z: endZ });
        if (s) {
          ctx.moveTo(s[0].x, s[0].y);
          ctx.lineTo(s[1].x, s[1].y);
        }
      }
      for (let z = startZ; z <= endZ; z += step) {
        const s = segToScreen({ x: startX, y: gridY, z }, { x: endX, y: gridY, z });
        if (s) {
          ctx.moveTo(s[0].x, s[0].y);
          ctx.lineTo(s[1].x, s[1].y);
        }
      }
      ctx.stroke();

      // Subtle origin axes on grid
      const ox = segToScreen({ x: startX, y: gridY + 0.01, z: 0 }, { x: endX, y: gridY + 0.01, z: 0 });
      if (ox) {
        ctx.strokeStyle = 'rgba(224, 60, 49, 0.35)';
        ctx.lineWidth = 1.2;
        ctx.beginPath();
        ctx.moveTo(ox[0].x, ox[0].y);
        ctx.lineTo(ox[1].x, ox[1].y);
        ctx.stroke();
      }
      const oz = segToScreen({ x: 0, y: gridY + 0.01, z: startZ }, { x: 0, y: gridY + 0.01, z: endZ });
      if (oz) {
        ctx.strokeStyle = 'rgba(43, 125, 233, 0.35)';
        ctx.lineWidth = 1.2;
        ctx.beginPath();
        ctx.moveTo(oz[0].x, oz[0].y);
        ctx.lineTo(oz[1].x, oz[1].y);
        ctx.stroke();
      }
    };

    const drawPartStuds = (inst: StudioSceneInstance, col: StudioColorRgb, isBase: boolean, light: number) => {
      const hy = inst.size.y * 0.5;
      const topY = inst.cf.y + hy;
      if (basis.pos.y <= topY + 0.05) return;
      const hx = inst.size.x * 0.5;
      const hz = inst.size.z * 0.5;
      const segs = 8;
      const rad = 0.27;
      const elev = 0.08;
      const studFill = shadeRgb(col.r, col.g, col.b, Math.min(1.25, light * 1.12));
      const studRim = 'rgba(0,0,0,0.22)';
      const prevAlpha = ctx.globalAlpha;

      const drawSingleStud = (sx: number, szPos: number, alpha: number) => {
        const cc = toCam({ x: sx, y: topY + elev, z: szPos });
        if (!cam.ortho && (cc.z <= 0.35 || cc.z > 65)) return;
        ctx.globalAlpha = alpha;
        ctx.beginPath();
        let started = false;
        for (let i = 0; i < segs; i++) {
          const ang = (i / segs) * Math.PI * 2;
          const c = toCam({
            x: sx + Math.cos(ang) * rad,
            y: topY + elev,
            z: szPos + Math.sin(ang) * rad,
          });
          if (!cam.ortho && c.z <= 0.2) return;
          const sp = projectCam(c);
          if (!started) {
            ctx.moveTo(sp.x, sp.y);
            started = true;
          } else {
            ctx.lineTo(sp.x, sp.y);
          }
        }
        ctx.closePath();
        ctx.fillStyle = studFill;
        ctx.fill();
        ctx.strokeStyle = studRim;
        ctx.lineWidth = 0.8;
        ctx.stroke();
      };

      if (!isBase) {
        const dist = Math.hypot(inst.cf.x - basis.pos.x, topY - basis.pos.y, inst.cf.z - basis.pos.z);
        if (dist >= 65) return;
        const nx = Math.max(1, Math.round(inst.size.x));
        const nz = Math.max(1, Math.round(inst.size.z));
        if (nx * nz > 256) return;
        const stepX = inst.size.x / nx;
        const stepZ = inst.size.z / nz;
        for (let ix = 0; ix < nx; ix++) {
          const wx = inst.cf.x - hx + (ix + 0.5) * stepX;
          for (let iz = 0; iz < nz; iz++) {
            const wz = inst.cf.z - hz + (iz + 0.5) * stepZ;
            drawSingleStud(wx, wz, prevAlpha);
          }
        }
      } else {
        const focusX = Math.max(inst.cf.x - hx + 12, Math.min(inst.cf.x + hx - 12, basis.pos.x + basis.forward.x * 16));
        const focusZ = Math.max(inst.cf.z - hz + 12, Math.min(inst.cf.z + hz - 12, basis.pos.z + basis.forward.z * 16));
        const baseX = Math.floor(focusX);
        const baseZ = Math.floor(focusZ);
        for (let dx = -10; dx <= 10; dx++) {
          const wx = baseX + dx + 0.5;
          if (wx < inst.cf.x - hx + 0.5 || wx > inst.cf.x + hx - 0.5) continue;
          for (let dz = -10; dz <= 10; dz++) {
            const wz = baseZ + dz + 0.5;
            if (wz < inst.cf.z - hz + 0.5 || wz > inst.cf.z + hz - 0.5) continue;
            const d = Math.hypot(wx - basis.pos.x, topY - basis.pos.y, wz - basis.pos.z);
            if (d > 26) continue;
            const fade = Math.max(0.08, Math.min(1, 1 - (d - 10) / 16));
            drawSingleStud(wx, wz, prevAlpha * fade * 0.65);
          }
        }
      }
      ctx.globalAlpha = prevAlpha;
    };

    const sun = norm3({ x: 0.45, y: 0.8, z: 0.4 });
    const scene = safeGetScene();
    const sorted = scene.instances.slice().sort((a, b) => {
      const ab = isBaseplate(a) ? 1 : 0;
      const bb = isBaseplate(b) ? 1 : 0;
      if (ab !== bb) return bb - ab;
      const da = Math.hypot(a.cf.x - basis.pos.x, a.cf.y - basis.pos.y, a.cf.z - basis.pos.z);
      const db = Math.hypot(b.cf.x - basis.pos.x, b.cf.y - basis.pos.y, b.cf.z - basis.pos.z);
      return db - da;
    });

    const picked: PickedBound[] = [];
    let selectedInst: StudioSceneInstance | null = null;
    let drewBaseGrid = false;
    const classesRendered = new Set<string>();

    for (const inst of sorted) {
      const cls = inst.className || 'Instance';
      classesRendered.add(cls);
      const col = defaultColorForInstance(inst);
      const alpha = 1 - Math.max(0, Math.min(1, inst.transparency || 0));
      if (alpha <= 0.01) continue;
      const isSel = inst.id === selectedId;
      const isHov = inst.id === hoveredId && !isSel;
      const isBase = isBaseplate(inst);
      const hx = Math.max(0.1, (inst.size.x || 1) * 0.5);
      const hy = Math.max(0.1, (inst.size.y || 1) * 0.5);
      const hz = Math.max(0.1, (inst.size.z || 1) * 0.5);
      const cat = CLASS_TO_CATEGORY.get(cls) || 'Uncategorized';
      const catColor = CATEGORY_COLORS[cat] || '#768390';

      ctx.globalAlpha = alpha;
      if (isSel) selectedInst = inst;

      // Sphere / Ball
      if (cls === 'Sphere' || cls === 'Ball') {
        const c = project(inst.cf);
        if (!c) continue;
        const rad = cam.ortho
          ? Math.max(4, Math.max(hx, hy, hz) * orthoScale)
          : Math.max(4, (Math.max(hx, hy, hz) * focal) / Math.max(0.25, c.depth));
        const grad = ctx.createRadialGradient(c.x - rad * 0.3, c.y - rad * 0.3, rad * 0.1, c.x, c.y, rad);
        grad.addColorStop(0, shadeRgb(col.r, col.g, col.b, 1.3));
        grad.addColorStop(0.7, shadeRgb(col.r, col.g, col.b, 0.95));
        grad.addColorStop(1, shadeRgb(col.r, col.g, col.b, 0.52));
        ctx.fillStyle = grad;
        ctx.beginPath();
        ctx.arc(c.x, c.y, rad, 0, Math.PI * 2);
        ctx.fill();
        if (isSel || isHov) {
          ctx.strokeStyle = isSel ? '#008bea' : '#38bdf8';
          ctx.lineWidth = isSel ? 2 : 1.5;
          ctx.stroke();
        }
        picked.push({ id: inst.id, minX: c.x - rad, minY: c.y - rad, maxX: c.x + rad, maxY: c.y + rad, depth: c.depth, isBase: false });
        continue;
      }

      // Cylinder
      if (cls === 'Cylinder') {
        const verts = makeBoxVerts(inst.cf, hx, hy, hz);
        const camVerts = verts.map(toCam);
        const faces = BOX_FACES
          .map((f) => {
            const clipped = cam.ortho ? f.idx.map((i) => camVerts[i]) : clipPolyNear(f.idx.map((i) => camVerts[i]));
            if (clipped.length < 3) return null;
            return { n: f.n, clipped, d: clipped.reduce((s, v) => s + v.z, 0) / clipped.length };
          })
          .filter((x): x is { n: Vec3; clipped: Vec3[]; d: number } => x !== null)
          .sort((a, b) => b.d - a.d);
        let minX = Infinity, minY = Infinity, maxX = -Infinity, maxY = -Infinity;
        for (const f of faces) {
          const light = 0.52 + Math.max(0, dot3(f.n, sun)) * 0.56;
          ctx.fillStyle = shadeRgb(col.r, col.g, col.b, light);
          ctx.beginPath();
          const pts = f.clipped.map(projectCam);
          ctx.moveTo(pts[0].x, pts[0].y);
          for (let i = 1; i < pts.length; i++) ctx.lineTo(pts[i].x, pts[i].y);
          ctx.closePath();
          ctx.fill();
          ctx.strokeStyle = isSel ? '#008bea' : isHov ? '#38bdf8' : 'rgba(0,0,0,0.22)';
          ctx.lineWidth = isSel ? 1.8 : 0.9;
          ctx.stroke();
          for (const s of pts) {
            if (s.x < minX) minX = s.x;
            if (s.y < minY) minY = s.y;
            if (s.x > maxX) maxX = s.x;
            if (s.y > maxY) maxY = s.y;
          }
        }
        // Top circular rim
        const cTop = project({ x: inst.cf.x, y: inst.cf.y + hy, z: inst.cf.z });
        if (cTop) {
          const rx = cam.ortho ? hx * orthoScale : (hx * focal) / Math.max(0.4, cTop.depth);
          ctx.strokeStyle = 'rgba(255,255,255,0.45)';
          ctx.lineWidth = 1;
          ctx.beginPath();
          ctx.ellipse(cTop.x, cTop.y, Math.max(2, rx), Math.max(1, rx * 0.4), 0, 0, Math.PI * 2);
          ctx.stroke();
        }
        if (minX < maxX && minY < maxY) {
          picked.push({ id: inst.id, minX, minY, maxX, maxY, depth: toCam(inst.cf).z, isBase: false });
        }
        continue;
      }

      // Box / Wedge / SpawnLocation / Seat / VehicleSeat / MeshPart / Terrain
      if (
        BOX_PART_CLASSES.has(cls) ||
        WEDGE_CLASSES.has(cls) ||
        MESH_CLASSES.has(cls) ||
        TERRAIN_CLASSES.has(cls) ||
        cls === 'SpawnLocation' ||
        SEAT_CLASSES.has(cls)
      ) {
        const verts = makeBoxVerts(inst.cf, hx, hy, hz);
        const camVerts = verts.map(toCam);
        const faceList = WEDGE_CLASSES.has(cls) ? WEDGE_FACES : BOX_FACES;
        const sortedFaces = faceList
          .map((f) => {
            const clipped = cam.ortho ? f.idx.map((i) => camVerts[i]) : clipPolyNear(f.idx.map((i) => camVerts[i]));
            if (clipped.length < 3) return null;
            return { n: f.n, clipped, d: clipped.reduce((s, v) => s + v.z, 0) / clipped.length };
          })
          .filter((x): x is { n: Vec3; clipped: Vec3[]; d: number } => x !== null)
          .sort((a, b) => b.d - a.d);

        let minX = Infinity, minY = Infinity, maxX = -Infinity, maxY = -Infinity;
        for (const f of sortedFaces) {
          const light = isBase
            ? 0.62 + Math.max(0, dot3(f.n, sun)) * 0.42
            : 0.52 + Math.max(0, dot3(f.n, sun)) * 0.56;
          ctx.fillStyle = shadeRgb(col.r, col.g, col.b, light);
          ctx.beginPath();
          const pts = f.clipped.map(projectCam);
          ctx.moveTo(pts[0].x, pts[0].y);
          for (let i = 1; i < pts.length; i++) ctx.lineTo(pts[i].x, pts[i].y);
          ctx.closePath();
          ctx.fill();
          ctx.strokeStyle = isSel ? '#008bea' : isHov ? '#38bdf8' : isBase ? 'rgba(0,0,0,0.08)' : 'rgba(0,0,0,0.18)';
          ctx.lineWidth = isSel ? 1.7 : isHov ? 1.4 : 0.7;
          ctx.stroke();
          for (const s of pts) {
            if (s.x < minX) minX = s.x;
            if (s.y < minY) minY = s.y;
            if (s.x > maxX) maxX = s.x;
            if (s.y > maxY) maxY = s.y;
          }
        }

        if (isBase && !drewBaseGrid) {
          drewBaseGrid = true;
          drawGridOnPlane(inst.cf.y + hy + 0.02, inst.cf.x - hx, inst.cf.x + hx, inst.cf.z - hz, inst.cf.z + hz, 8);
        }

        // Studs on Part / SpawnLocation / Seat / VehicleSeat
        const topLight = isBase
          ? 0.62 + Math.max(0, dot3({ x: 0, y: 1, z: 0 }, sun)) * 0.42
          : 0.52 + Math.max(0, dot3({ x: 0, y: 1, z: 0 }, sun)) * 0.56;
        if (cls === 'Part' || cls === 'SpawnLocation' || SEAT_CLASSES.has(cls)) {
          drawPartStuds(inst, col, isBase, topLight);
        }

        // Class-specific overlays
        if (cls === 'SpawnLocation') {
          const sc = project({ x: inst.cf.x, y: inst.cf.y + hy + 0.05, z: inst.cf.z });
          if (sc) {
            const rr = cam.ortho ? Math.max(4, Math.min(hx, hz) * orthoScale * 0.55) : Math.max(5, 18 / (sc.depth * 0.08 + 0.6));
            ctx.strokeStyle = 'rgba(255,255,255,0.88)';
            ctx.lineWidth = 2;
            ctx.beginPath();
            ctx.arc(sc.x, sc.y, rr, 0, Math.PI * 2);
            ctx.stroke();
          }
        } else if (SEAT_CLASSES.has(cls)) {
          const sc = project({ x: inst.cf.x, y: inst.cf.y + hy + 0.4, z: inst.cf.z });
          if (sc) {
            drawLabelBadge(ctx, sc.x, sc.y, cls === 'VehicleSeat' ? 'VehicleSeat' : 'Seat', '#3cb371', isSel, isHov);
          }
        } else if (MESH_CLASSES.has(cls)) {
          ctx.strokeStyle = 'rgba(255,255,255,0.38)';
          ctx.lineWidth = 0.8;
          ctx.beginPath();
          const diag = segToScreen(verts[0], verts[6]);
          const diag2 = segToScreen(verts[1], verts[7]);
          if (diag) { ctx.moveTo(diag[0].x, diag[0].y); ctx.lineTo(diag[1].x, diag[1].y); }
          if (diag2) { ctx.moveTo(diag2[0].x, diag2[0].y); ctx.lineTo(diag2[1].x, diag2[1].y); }
          ctx.stroke();
        } else if (cls === 'TrussPart') {
          ctx.strokeStyle = 'rgba(20,20,20,0.45)';
          ctx.lineWidth = 1;
          for (let i = 0; i < 4; i++) {
            const a = verts[i];
            const b = verts[(i + 1) % 4];
            const c = verts[i + 4];
            const d = verts[((i + 1) % 4) + 4];
            const s1 = segToScreen(a, d);
            const s2 = segToScreen(b, c);
            ctx.beginPath();
            if (s1) { ctx.moveTo(s1[0].x, s1[0].y); ctx.lineTo(s1[1].x, s1[1].y); }
            if (s2) { ctx.moveTo(s2[0].x, s2[0].y); ctx.lineTo(s2[1].x, s2[1].y); }
            ctx.stroke();
          }
        } else if (TERRAIN_CLASSES.has(cls)) {
          drawGridOnPlane(inst.cf.y + hy + 0.04, inst.cf.x - hx, inst.cf.x + hx, inst.cf.z - hz, inst.cf.z + hz, 4);
        }

        if (minX < maxX && minY < maxY) {
          picked.push({ id: inst.id, minX, minY, maxX, maxY, depth: toCam(inst.cf).z, isBase });
        }
        continue;
      }

      // Model / Folder / WorldModel dashed volume outline + label
      if (VOLUME_CLASSES.has(cls)) {
        const verts = makeBoxVerts(inst.cf, hx, hy, hz);
        ctx.save();
        ctx.setLineDash([4, 3]);
        ctx.strokeStyle = isSel ? '#008bea' : isHov ? '#38bdf8' : catColor;
        ctx.lineWidth = isSel ? 1.8 : 1.1;
        ctx.beginPath();
        for (const [ia, ib] of BOX_EDGES) {
          const s = segToScreen(verts[ia], verts[ib]);
          if (s) {
            ctx.moveTo(s[0].x, s[0].y);
            ctx.lineTo(s[1].x, s[1].y);
          }
        }
        ctx.stroke();
        ctx.restore();
        const lc = project({ x: inst.cf.x, y: inst.cf.y + hy + 0.6, z: inst.cf.z });
        if (lc) {
          const b = drawLabelBadge(ctx, lc.x, lc.y, `${cls}: ${inst.name}`, catColor, isSel, isHov);
          picked.push({ id: inst.id, minX: b.minX, minY: b.minY, maxX: b.maxX, maxY: b.maxY, depth: lc.depth, isBase: false });
        }
        continue;
      }

      // Decal / Texture / SurfaceAppearance quad plane
      if (DECAL_CLASSES.has(cls)) {
        const verts = makeBoxVerts(inst.cf, hx, 0.05, hz);
        const s0 = project(verts[3]);
        const s1 = project(verts[2]);
        const s2 = project(verts[6]);
        const s3 = project(verts[7]);
        if (s0 && s1 && s2 && s3) {
          ctx.fillStyle = 'rgba(199, 137, 58, 0.32)';
          ctx.strokeStyle = isSel ? '#008bea' : isHov ? '#38bdf8' : '#c7893a';
          ctx.lineWidth = isSel ? 2 : 1.3;
          ctx.beginPath();
          ctx.moveTo(s0.x, s0.y);
          ctx.lineTo(s1.x, s1.y);
          ctx.lineTo(s2.x, s2.y);
          ctx.lineTo(s3.x, s3.y);
          ctx.closePath();
          ctx.fill();
          ctx.stroke();
        }
        const lc = project({ x: inst.cf.x, y: inst.cf.y + 0.35, z: inst.cf.z });
        if (lc) {
          const b = drawLabelBadge(ctx, lc.x, lc.y, `${cls}: ${inst.name}`, '#c7893a', isSel, isHov);
          picked.push({ id: inst.id, minX: b.minX, minY: b.minY, maxX: b.maxX, maxY: b.maxY, depth: lc.depth, isBase: false });
        }
        continue;
      }

      // Tool / Accessory / Hat glyph + label
      if (TOOL_CLASSES.has(cls)) {
        const lc = project(inst.cf);
        if (lc) {
          ctx.strokeStyle = isSel ? '#008bea' : '#3cb371';
          ctx.lineWidth = 1.6;
          ctx.beginPath();
          ctx.arc(lc.x, lc.y - 10, 7, 0, Math.PI * 2);
          ctx.stroke();
          const b = drawLabelBadge(ctx, lc.x, lc.y + 6, `${cls}: ${inst.name}`, '#3cb371', isSel, isHov);
          picked.push({ id: inst.id, minX: b.minX, minY: b.minY - 14, maxX: b.maxX, maxY: b.maxY, depth: lc.depth, isBase: false });
        }
        continue;
      }

      // Lights halo
      if (LIGHT_CLASSES.has(cls)) {
        const lc = project(inst.cf);
        if (lc) {
          const glow = ctx.createRadialGradient(lc.x, lc.y, 2, lc.x, lc.y, 22);
          glow.addColorStop(0, 'rgba(255, 224, 102, 0.9)');
          glow.addColorStop(1, 'rgba(255, 224, 102, 0)');
          ctx.fillStyle = glow;
          ctx.beginPath();
          ctx.arc(lc.x, lc.y, 22, 0, Math.PI * 2);
          ctx.fill();
          const b = drawLabelBadge(ctx, lc.x, lc.y + 14, `${cls}: ${inst.name}`, '#e6b800', isSel, isHov);
          picked.push({ id: inst.id, minX: b.minX, minY: Math.min(b.minY, lc.y - 14), maxX: b.maxX, maxY: b.maxY, depth: lc.depth, isBase: false });
        }
        continue;
      }

      // Camera frustum wireframe
      if (cls === 'Camera') {
        const p0 = inst.cf;
        const tip = [
          { x: p0.x - 1.2, y: p0.y + 0.8, z: p0.z - 2.4 },
          { x: p0.x + 1.2, y: p0.y + 0.8, z: p0.z - 2.4 },
          { x: p0.x + 1.2, y: p0.y - 0.8, z: p0.z - 2.4 },
          { x: p0.x - 1.2, y: p0.y - 0.8, z: p0.z - 2.4 },
        ];
        ctx.strokeStyle = isSel ? '#008bea' : '#64748b';
        ctx.lineWidth = isSel ? 1.8 : 1.1;
        ctx.beginPath();
        for (let i = 0; i < 4; i++) {
          const s1 = segToScreen(p0, tip[i]);
          const s2 = segToScreen(tip[i], tip[(i + 1) % 4]);
          if (s1) { ctx.moveTo(s1[0].x, s1[0].y); ctx.lineTo(s1[1].x, s1[1].y); }
          if (s2) { ctx.moveTo(s2[0].x, s2[0].y); ctx.lineTo(s2[1].x, s2[1].y); }
        }
        ctx.stroke();
        const lc = project(p0);
        if (lc) {
          const b = drawLabelBadge(ctx, lc.x, lc.y - 14, `Camera: ${inst.name}`, '#64748b', isSel, isHov);
          picked.push({ id: inst.id, minX: b.minX, minY: b.minY, maxX: b.maxX, maxY: b.maxY, depth: lc.depth, isBase: false });
        }
        continue;
      }

      // Every other reflection class or unknown class: real class name label badge (never a fake generic box)
      const lc = project(inst.cf);
      if (lc) {
        ctx.fillStyle = catColor;
        ctx.beginPath();
        ctx.moveTo(lc.x, lc.y - 12);
        ctx.lineTo(lc.x + 6, lc.y - 6);
        ctx.lineTo(lc.x, lc.y);
        ctx.lineTo(lc.x - 6, lc.y - 6);
        ctx.closePath();
        ctx.fill();
        const labelText = CLASS_TO_CATEGORY.has(cls) ? `${cls}: ${inst.name}` : `[${cls}] ${inst.name}`;
        const b = drawLabelBadge(ctx, lc.x, lc.y + 10, labelText, catColor, isSel, isHov);
        picked.push({ id: inst.id, minX: b.minX, minY: lc.y - 12, maxX: b.maxX, maxY: b.maxY, depth: lc.depth, isBase: false });
      }
    }

    if (!drewBaseGrid) {
      drawGridOnPlane(0.02, -128, 128, -128, 128, 8);
    }
    ctx.globalAlpha = 1;
    lastPicked = picked;

    // Selection wireframe + 3D transform gizmo (reusing studio-wasm-ui.ts math)
    const gizmoHits: GizmoHandleHit[] = [];
    if (selectedInst) {
      const sp = selectedInst;
      const shx = Math.max(0.2, (sp.size.x || 1) * 0.5);
      const shy = Math.max(0.2, (sp.size.y || 1) * 0.5);
      const shz = Math.max(0.2, (sp.size.z || 1) * 0.5);
      const boxVerts = makeBoxVerts(sp.cf, shx, shy, shz);
      ctx.strokeStyle = '#00a2ff';
      ctx.lineWidth = 1.6;
      ctx.beginPath();
      for (const [ia, ib] of BOX_EDGES) {
        const s = segToScreen(boxVerts[ia], boxVerts[ib]);
        if (s) {
          ctx.moveTo(s[0].x, s[0].y);
          ctx.lineTo(s[1].x, s[1].y);
        }
      }
      ctx.stroke();

      if (gizmoTool > 0) {
        const centerWorld = sp.cf;
        const dist = Math.max(2, Math.hypot(sp.cf.x - basis.pos.x, sp.cf.y - basis.pos.y, sp.cf.z - basis.pos.z));
        const arm = Math.max(2.6, dist * 0.16);
        const axes3d: { axis: 'x' | 'y' | 'z'; sign: 1 | -1; dir: Vec3; up: Vec3; right: Vec3; ext: number; color: string }[] = [
          { axis: 'x', sign: 1, dir: { x: 1, y: 0, z: 0 }, up: { x: 0, y: 1, z: 0 }, right: { x: 0, y: 0, z: 1 }, ext: shx, color: '#e03c31' },
          { axis: 'x', sign: -1, dir: { x: -1, y: 0, z: 0 }, up: { x: 0, y: 1, z: 0 }, right: { x: 0, y: 0, z: -1 }, ext: shx, color: '#e03c31' },
          { axis: 'y', sign: 1, dir: { x: 0, y: 1, z: 0 }, up: { x: 0, y: 0, z: 1 }, right: { x: 1, y: 0, z: 0 }, ext: shy, color: '#3cb34a' },
          { axis: 'y', sign: -1, dir: { x: 0, y: -1, z: 0 }, up: { x: 0, y: 0, z: -1 }, right: { x: 1, y: 0, z: 0 }, ext: shy, color: '#3cb34a' },
          { axis: 'z', sign: 1, dir: { x: 0, y: 0, z: 1 }, up: { x: 0, y: 1, z: 0 }, right: { x: -1, y: 0, z: 0 }, ext: shz, color: '#2b7de9' },
          { axis: 'z', sign: -1, dir: { x: 0, y: 0, z: -1 }, up: { x: 0, y: 1, z: 0 }, right: { x: 1, y: 0, z: 0 }, ext: shz, color: '#2b7de9' },
        ];

        if (gizmoTool === 1) {
          // Move tool: 6 world-space 3D shafts with shaded 8-sided 3D cones
          const sortedAxes = axes3d
            .map((a) => {
              const baseStart: Vec3 = {
                x: centerWorld.x + a.dir.x * a.ext,
                y: centerWorld.y + a.dir.y * a.ext,
                z: centerWorld.z + a.dir.z * a.ext,
              };
              const baseEnd: Vec3 = {
                x: baseStart.x + a.dir.x * arm,
                y: baseStart.y + a.dir.y * arm,
                z: baseStart.z + a.dir.z * arm,
              };
              const tip: Vec3 = {
                x: baseEnd.x + a.dir.x * (arm * 0.42),
                y: baseEnd.y + a.dir.y * (arm * 0.42),
                z: baseEnd.z + a.dir.z * (arm * 0.42),
              };
              return { a, baseStart, baseEnd, tip, depth: toCam(tip).z };
            })
            .sort((x, y) => y.depth - x.depth);

          for (const { a, baseStart, baseEnd, tip } of sortedAxes) {
            const seg = segToScreen(baseStart, baseEnd);
            if (seg) {
              ctx.strokeStyle = a.color;
              ctx.lineWidth = 3;
              ctx.beginPath();
              ctx.moveTo(seg[0].x, seg[0].y);
              ctx.lineTo(seg[1].x, seg[1].y);
              ctx.stroke();
            }
            const tipCam = toCam(tip);
            if (!cam.ortho && tipCam.z <= 0.25) continue;
            const tipPt = projectCam(tipCam);
            gizmoHits.push({ tool: 1, axis: a.axis, sign: a.sign, px: tipPt.x, py: tipPt.y, rad: 16, dir: a.dir });

            const coneRad = arm * 0.16;
            const sides = 8;
            const [cr, cg, cb] = hexToRgb(a.color);
            const tris: { p1: ScreenPt; p2: ScreenPt; d: number; shade: number }[] = [];
            for (let i = 0; i < sides; i++) {
              const t0 = (i / sides) * Math.PI * 2;
              const t1 = ((i + 1) / sides) * Math.PI * 2;
              const tm = (t0 + t1) * 0.5;
              const v0: Vec3 = {
                x: baseEnd.x + (a.right.x * Math.cos(t0) + a.up.x * Math.sin(t0)) * coneRad,
                y: baseEnd.y + (a.right.y * Math.cos(t0) + a.up.y * Math.sin(t0)) * coneRad,
                z: baseEnd.z + (a.right.z * Math.cos(t0) + a.up.z * Math.sin(t0)) * coneRad,
              };
              const v1: Vec3 = {
                x: baseEnd.x + (a.right.x * Math.cos(t1) + a.up.x * Math.sin(t1)) * coneRad,
                y: baseEnd.y + (a.right.y * Math.cos(t1) + a.up.y * Math.sin(t1)) * coneRad,
                z: baseEnd.z + (a.right.z * Math.cos(t1) + a.up.z * Math.sin(t1)) * coneRad,
              };
              const c0 = toCam(v0);
              const c1 = toCam(v1);
              if (!cam.ortho && (c0.z <= 0.2 || c1.z <= 0.2)) continue;
              const fn = norm3({
                x: a.dir.x * 0.45 + a.right.x * Math.cos(tm) + a.up.x * Math.sin(tm),
                y: a.dir.y * 0.45 + a.right.y * Math.cos(tm) + a.up.y * Math.sin(tm),
                z: a.dir.z * 0.45 + a.right.z * Math.cos(tm) + a.up.z * Math.sin(tm),
              });
              tris.push({
                p1: projectCam(c0),
                p2: projectCam(c1),
                d: (tipCam.z + c0.z + c1.z) / 3,
                shade: 0.62 + Math.max(0, dot3(fn, sun)) * 0.5,
              });
            }
            tris.sort((x, y) => y.d - x.d);
            for (const tr of tris) {
              ctx.fillStyle = shadeRgb(cr, cg, cb, tr.shade);
              ctx.strokeStyle = 'rgba(0,0,0,0.22)';
              ctx.lineWidth = 0.6;
              ctx.beginPath();
              ctx.moveTo(tipPt.x, tipPt.y);
              ctx.lineTo(tr.p1.x, tr.p1.y);
              ctx.lineTo(tr.p2.x, tr.p2.y);
              ctx.closePath();
              ctx.fill();
              ctx.stroke();
            }
          }
        } else if (gizmoTool === 2) {
          // Scale tool: 6 face-centered 3D shaded spheres with stems
          const sortedHandles = axes3d
            .map((a) => {
              const start: Vec3 = {
                x: centerWorld.x + a.dir.x * a.ext,
                y: centerWorld.y + a.dir.y * a.ext,
                z: centerWorld.z + a.dir.z * a.ext,
              };
              const ball: Vec3 = {
                x: start.x + a.dir.x * 1.4,
                y: start.y + a.dir.y * 1.4,
                z: start.z + a.dir.z * 1.4,
              };
              return { a, start, ball, depth: toCam(ball).z };
            })
            .sort((x, y) => y.depth - x.depth);

          for (const { a, start, ball } of sortedHandles) {
            const seg = segToScreen(start, ball);
            if (seg) {
              ctx.strokeStyle = a.color;
              ctx.lineWidth = 2;
              ctx.beginPath();
              ctx.moveTo(seg[0].x, seg[0].y);
              ctx.lineTo(seg[1].x, seg[1].y);
              ctx.stroke();
            }
            const bc = toCam(ball);
            if (!cam.ortho && bc.z <= 0.25) continue;
            const bp = projectCam(bc);
            const rad = cam.ortho ? 7 : Math.max(5, Math.min(12, (0.45 * focal) / bc.z));
            gizmoHits.push({ tool: 2, axis: a.axis, sign: a.sign, px: bp.x, py: bp.y, rad: rad + 8, dir: a.dir });
            const [cr, cg, cb] = hexToRgb(a.color);
            const grad = ctx.createRadialGradient(bp.x - rad * 0.32, bp.y - rad * 0.32, rad * 0.1, bp.x, bp.y, rad);
            grad.addColorStop(0, shadeRgb(cr, cg, cb, 1.35));
            grad.addColorStop(0.65, shadeRgb(cr, cg, cb, 0.98));
            grad.addColorStop(1, shadeRgb(cr, cg, cb, 0.55));
            ctx.fillStyle = grad;
            ctx.beginPath();
            ctx.arc(bp.x, bp.y, rad, 0, Math.PI * 2);
            ctx.fill();
            ctx.strokeStyle = 'rgba(0,0,0,0.32)';
            ctx.lineWidth = 0.9;
            ctx.stroke();
          }
        } else if (gizmoTool === 3) {
          // Rotate tool: 3 true 3D circles (YZ red, XZ green, XY blue)
          const ringRad = Math.max(shx, shy, shz) + arm * 0.55;
          const centerDepth = toCam(centerWorld).z;
          const rings: { axis: 'x' | 'y' | 'z'; u: Vec3; v: Vec3; color: string }[] = [
            { axis: 'x', u: { x: 0, y: 1, z: 0 }, v: { x: 0, y: 0, z: 1 }, color: '#e03c31' },
            { axis: 'y', u: { x: 1, y: 0, z: 0 }, v: { x: 0, y: 0, z: 1 }, color: '#3cb34a' },
            { axis: 'z', u: { x: 1, y: 0, z: 0 }, v: { x: 0, y: 1, z: 0 }, color: '#2b7de9' },
          ];
          const segCount = 48;
          for (const r of rings) {
            for (let i = 0; i < segCount; i++) {
              const t0 = (i / segCount) * Math.PI * 2;
              const t1 = ((i + 1) / segCount) * Math.PI * 2;
              const w0: Vec3 = {
                x: centerWorld.x + (r.u.x * Math.cos(t0) + r.v.x * Math.sin(t0)) * ringRad,
                y: centerWorld.y + (r.u.y * Math.cos(t0) + r.v.y * Math.sin(t0)) * ringRad,
                z: centerWorld.z + (r.u.z * Math.cos(t0) + r.v.z * Math.sin(t0)) * ringRad,
              };
              const w1: Vec3 = {
                x: centerWorld.x + (r.u.x * Math.cos(t1) + r.v.x * Math.sin(t1)) * ringRad,
                y: centerWorld.y + (r.u.y * Math.cos(t1) + r.v.y * Math.sin(t1)) * ringRad,
                z: centerWorld.z + (r.u.z * Math.cos(t1) + r.v.z * Math.sin(t1)) * ringRad,
              };
              const seg = segToScreen(w0, w1);
              if (!seg) continue;
              const isFront = (seg[0].depth + seg[1].depth) * 0.5 <= centerDepth + 0.05;
              ctx.globalAlpha = isFront ? 0.95 : 0.35;
              ctx.strokeStyle = r.color;
              ctx.lineWidth = isFront ? 2.6 : 1.6;
              ctx.beginPath();
              ctx.moveTo(seg[0].x, seg[0].y);
              ctx.lineTo(seg[1].x, seg[1].y);
              ctx.stroke();
              if (i % 6 === 0 && isFront) {
                gizmoHits.push({ tool: 3, axis: r.axis, sign: 1, px: seg[0].x, py: seg[0].y, rad: 12, dir: r.u });
              }
            }
          }
          ctx.globalAlpha = 1;
        }
      }
    }
    lastGizmoHits = gizmoHits;

    drawAxisGizmo(basis);

    const vmOps = readLuauVmMetaCount();
    hud.textContent = `${cam.ortho ? 'ORTHO' : 'PERSP'} | dist ${cam.distance.toFixed(1)} | ${scene.instances.length} inst (${classesRendered.size}/${REFLECTION_CLASS_COUNT} cls)${vmOps > 0 ? ` | vm:${vmOps}` : ''}`;

    ctx.restore();
  }

  function hitTestGizmo(lx: number, ly: number): GizmoHandleHit | null {
    let best: GizmoHandleHit | null = null;
    let bestD = Infinity;
    for (const h of lastGizmoHits) {
      const d = Math.hypot(lx - h.px, ly - h.py);
      if (d <= h.rad && d < bestD) {
        best = h;
        bestD = d;
      }
    }
    return best;
  }

  function hitTestInstance(lx: number, ly: number): PickedBound | null {
    // Check non-base instances first, smallest box / nearest depth wins
    let best: PickedBound | null = null;
    let bestArea = Infinity;
    for (const b of lastPicked) {
      if (b.isBase) continue;
      if (lx >= b.minX - 3 && lx <= b.maxX + 3 && ly >= b.minY - 3 && ly <= b.maxY + 3) {
        const area = Math.max(1, (b.maxX - b.minX) * (b.maxY - b.minY));
        if (area < bestArea) {
          best = b;
          bestArea = area;
        }
      }
    }
    if (best) return best;
    for (const b of lastPicked) {
      if (b.isBase && lx >= b.minX && lx <= b.maxX && ly >= b.minY && ly <= b.maxY) {
        return b;
      }
    }
    return null;
  }

  function updateHoverTip(lx: number, ly: number, id: number): void {
    if (id < 0) {
      if (lastHoverTipId !== -1) {
        hoverTip.hidden = true;
        lastHoverTipId = -1;
      }
      return;
    }
    if (id !== lastHoverTipId) {
      const inst = safeGetScene().instances.find((i) => i.id === id);
      if (!inst) {
        hoverTip.hidden = true;
        lastHoverTipId = -1;
        return;
      }
      const cat = CLASS_TO_CATEGORY.get(inst.className) || 'External';
      hoverTip.innerHTML = `<div><strong>${inst.name.replace(/</g, '&lt;')}</strong><span class="sv-hover-cls">${inst.className.replace(/</g, '&lt;')}</span></div><div class="sv-hover-meta">${cat} | ${inst.size.x.toFixed(1)}x${inst.size.y.toFixed(1)}x${inst.size.z.toFixed(1)}</div>`;
      lastHoverTipId = id;
    }
    const maxX = Math.max(12, (cachedRootW > 0 ? cachedRootW : root.clientWidth) - 200);
    const maxY = Math.max(12, (cachedRootH > 0 ? cachedRootH : root.clientHeight) - 48);
    hoverTip.style.left = `${Math.min(maxX, lx + 14)}px`;
    hoverTip.style.top = `${Math.min(maxY, ly + 14)}px`;
    hoverTip.hidden = false;
  }

  function processPendingHover(): void {
    if (!pendingHover) return;
    const { lx, ly } = pendingHover;
    pendingHover = null;
    if (dragKind !== 'none') return;
    const gHit = hitTestGizmo(lx, ly);
    if (gHit) {
      canvas.dataset.svCursor = 'gizmo';
      if (lastHoverTipId !== -1) {
        hoverTip.hidden = true;
        lastHoverTipId = -1;
      }
      return;
    }
    const hit = hitTestInstance(lx, ly);
    const newHov = hit ? hit.id : -1;
    if (newHov !== hoveredId) {
      hoveredId = newHov;
      needsDraw = true;
    }
    updateHoverTip(lx, ly, newHov);
    canvas.dataset.svCursor = cameraMode === 'explorer' ? 'default' : cameraMode;
  }

  function onPointerDown(ev: PointerEvent): void {
    const rect = getCanvasRect(true);
    const lx = ev.clientX - rect.left;
    const ly = ev.clientY - rect.top;
    dragStartX = lx;
    dragStartY = ly;
    dragLastX = lx;
    dragLastY = ly;
    dragMoved = false;
    dragButton = ev.button;
    dragAccum = 0;
    canvas.focus();

    if (ev.button === 1) {
      dragKind = 'pan';
    } else if (ev.button === 2) {
      dragKind = 'orbit';
    } else if (ev.button === 0) {
      if (cameraMode === 'orbit') {
        dragKind = 'orbit';
      } else if (cameraMode === 'pan') {
        dragKind = 'pan';
      } else if (cameraMode === 'zoom') {
        dragKind = 'zoom';
      } else {
        const gHit = hitTestGizmo(lx, ly);
        const sel = safeGetScene().instances.find((i) => i.id === selectedId);
        if (gHit && sel) {
          dragKind = 'gizmo';
          activeGizmoHit = gHit;
          dragStartInst = {
            ...sel,
            cf: { ...sel.cf },
            size: { ...sel.size },
            rotation: sel.rotation ? { ...sel.rotation } : { x: 0, y: 0, z: 0 },
          };
        } else {
          dragKind = 'orbit';
        }
      }
    }
    try {
      canvas.setPointerCapture(ev.pointerId);
    } catch {
      // ignore synthetic events
    }
    syncToolbar();
  }

  function onPointerMove(ev: PointerEvent): void {
    const rect = getCanvasRect(false);
    const lx = ev.clientX - rect.left;
    const ly = ev.clientY - rect.top;
    const dx = lx - dragLastX;
    const dy = ly - dragLastY;
    dragLastX = lx;
    dragLastY = ly;

    if (dragKind === 'none') {
      pendingHover = { lx, ly };
      return;
    }

    if (Math.hypot(lx - dragStartX, ly - dragStartY) > 3) {
      dragMoved = true;
    }

    if (dragKind === 'orbit' && (dragButton === 2 || cameraMode === 'orbit' || dragMoved)) {
      cam.yaw -= dx * 0.007;
      cam.pitch = Math.max(-1.45, Math.min(1.45, cam.pitch + dy * 0.007));
      needsDraw = true;
    } else if (dragKind === 'pan') {
      const basis = makeOrbitBasis(cam);
      const scale = cam.distance * 0.0022;
      cam.target.x -= basis.right.x * dx * scale - basis.up.x * dy * scale;
      cam.target.y -= basis.right.y * dx * scale - basis.up.y * dy * scale;
      cam.target.z -= basis.right.z * dx * scale - basis.up.z * dy * scale;
      needsDraw = true;
    } else if (dragKind === 'zoom') {
      cam.distance = Math.max(3, Math.min(400, cam.distance * Math.exp(dy * 0.01)));
      needsDraw = true;
    } else if (dragKind === 'gizmo' && activeGizmoHit && dragStartInst) {
      const h = activeGizmoHit;
      const basis = makeOrbitBasis(cam);
      const worldDelta = (dx * dot3(h.dir, basis.right) - dy * dot3(h.dir, basis.up)) * Math.max(0.03, cam.distance * 0.004);
      dragAccum += worldDelta;
      const nextCf = { ...dragStartInst.cf };
      const nextSize = { ...dragStartInst.size };
      const nextRot = dragStartInst.rotation ? { ...dragStartInst.rotation } : { x: 0, y: 0, z: 0 };

      if (h.tool === 1) {
        nextCf[h.axis] = Number((dragStartInst.cf[h.axis] + dragAccum * h.sign).toFixed(3));
      } else if (h.tool === 2) {
        const delta = dragAccum * 2;
        nextSize[h.axis] = Number(Math.max(0.2, dragStartInst.size[h.axis] + delta).toFixed(3));
        nextCf[h.axis] = Number((dragStartInst.cf[h.axis] + delta * 0.5 * h.sign).toFixed(3));
      } else if (h.tool === 3) {
        nextRot[h.axis] = Number((nextRot[h.axis] + (dx - dy) * 0.015).toFixed(4));
      }

      pendingTransform = {
        id: dragStartInst.id,
        payload: {
          ...nextCf,
          size: nextSize,
          rotation: nextRot,
        },
      };
      needsDraw = true;
    }
  }

  function onPointerUp(ev: PointerEvent): void {
    const rect = getCanvasRect(false);
    const lx = ev.clientX - rect.left;
    const ly = ev.clientY - rect.top;
    const wasClick = !dragMoved && dragButton === 0 && dragKind !== 'gizmo';
    flushPendingTransform();
    dragKind = 'none';
    activeGizmoHit = null;
    dragStartInst = null;
    try {
      canvas.releasePointerCapture(ev.pointerId);
    } catch {
      // ignore
    }
    if (wasClick) {
      const hit = hitTestInstance(lx, ly);
      const nextId = hit ? hit.id : -1;
      selectedId = nextId;
      api.onSelect(nextId);
      syncToolbar();
      needsDraw = true;
    } else {
      syncToolbar();
    }
  }

  function onWheel(ev: WheelEvent): void {
    ev.preventDefault();
    const factor = ev.deltaY > 0 ? 1.12 : 0.89;
    cam.distance = Math.max(3, Math.min(400, cam.distance * factor));
    needsDraw = true;
  }

  function onDblClick(ev: MouseEvent): void {
    const rect = getCanvasRect(true);
    const hit = hitTestInstance(ev.clientX - rect.left, ev.clientY - rect.top);
    if (hit) {
      selectedId = hit.id;
      api.onSelect(hit.id);
      focusInstanceById(hit.id);
    }
  }

  function onContextMenu(ev: MouseEvent): void {
    ev.preventDefault();
  }

  function onAxisClick(ev: MouseEvent): void {
    const rect = axisCanvas.getBoundingClientRect();
    const lx = ev.clientX - rect.left;
    const ly = ev.clientY - rect.top;
    const basis = makeOrbitBasis(cam);
    const cx = 46;
    const cy = 46;
    const r = 30;
    const targets: { vec: Vec3; yaw: number; pitch: number }[] = [
      { vec: { x: 1, y: 0, z: 0 }, yaw: Math.PI * 0.5, pitch: 0 },
      { vec: { x: -1, y: 0, z: 0 }, yaw: -Math.PI * 0.5, pitch: 0 },
      { vec: { x: 0, y: 1, z: 0 }, yaw: 0, pitch: 1.44 },
      { vec: { x: 0, y: -1, z: 0 }, yaw: 0, pitch: -1.44 },
      { vec: { x: 0, y: 0, z: 1 }, yaw: 0, pitch: 0 },
      { vec: { x: 0, y: 0, z: -1 }, yaw: Math.PI, pitch: 0 },
    ];
    let best: (typeof targets)[0] | null = null;
    let bestD = 16;
    for (const t of targets) {
      const sx = cx + dot3(t.vec, basis.right) * r;
      const sy = cy - dot3(t.vec, basis.up) * r;
      const d = Math.hypot(lx - sx, ly - sy);
      if (d < bestD) {
        best = t;
        bestD = d;
      }
    }
    if (best) {
      cam.yaw = best.yaw;
      cam.pitch = best.pitch;
      needsDraw = true;
    }
  }

  function onToolbarClick(ev: Event): void {
    const btn = (ev.target as HTMLElement).closest('button') as HTMLButtonElement | null;
    if (!btn) return;
    const mode = btn.dataset.svMode as CameraMode | undefined;
    if (mode) {
      cameraMode = mode;
      syncToolbar();
      return;
    }
    if (btn.dataset.svTool !== undefined) {
      gizmoTool = Number(btn.dataset.svTool) as GizmoTool;
      syncToolbar();
      needsDraw = true;
      return;
    }
    const act = btn.dataset.svAct;
    if (act === 'focus') {
      focusInstanceById(selectedId);
    } else if (act === 'proj') {
      cam.ortho = !cam.ortho;
      syncToolbar();
      needsDraw = true;
    } else if (act === 'grid') {
      showGrid = !showGrid;
      syncToolbar();
      needsDraw = true;
    } else if (act === 'theme') {
      theme = theme === 'dark' ? 'light' : 'dark';
      syncToolbar();
      needsDraw = true;
    }
  }

  function onKeyDown(ev: KeyboardEvent): void {
    const k = ev.key.toLowerCase();
    if (k === 'f') {
      focusInstanceById(selectedId);
    } else if (k === 'g') {
      showGrid = !showGrid;
      syncToolbar();
      needsDraw = true;
    } else if (k === 'p') {
      cam.ortho = !cam.ortho;
      syncToolbar();
      needsDraw = true;
    } else if (k === '1' || k === '2' || k === '3' || k === '4') {
      gizmoTool = (Number(k) - 1) as GizmoTool;
      syncToolbar();
      needsDraw = true;
    } else {
      keysDown.add(k);
    }
  }

  function onKeyUp(ev: KeyboardEvent): void {
    keysDown.delete(ev.key.toLowerCase());
  }

  function onResize(): void {
    invalidateRects();
    needsDraw = true;
  }

  function tick(now: number): void {
    if (destroyed) return;
    const dt = Math.min(0.1, Math.max(0.001, (now - lastTick) / 1000));
    lastTick = now;

    if (pendingHover) {
      processPendingHover();
    }
    if (pendingTransform) {
      flushPendingTransform();
    }

    if (keysDown.size > 0) {
      const basis = makeOrbitBasis(cam);
      const speed = 28 * dt;
      if (keysDown.has('w')) {
        cam.target.x += basis.forward.x * speed;
        cam.target.z += basis.forward.z * speed;
        needsDraw = true;
      }
      if (keysDown.has('s')) {
        cam.target.x -= basis.forward.x * speed;
        cam.target.z -= basis.forward.z * speed;
        needsDraw = true;
      }
      if (keysDown.has('a')) {
        cam.target.x -= basis.right.x * speed;
        cam.target.z -= basis.right.z * speed;
        needsDraw = true;
      }
      if (keysDown.has('d')) {
        cam.target.x += basis.right.x * speed;
        cam.target.z += basis.right.z * speed;
        needsDraw = true;
      }
      if (keysDown.has('e')) {
        cam.target.y += speed;
        needsDraw = true;
      }
      if (keysDown.has('q')) {
        cam.target.y -= speed;
        needsDraw = true;
      }
    }

    if (needsDraw) {
      needsDraw = false;
      drawViewportFrame();
    }
    rafId = window.requestAnimationFrame(tick);
  }

  canvas.addEventListener('pointerdown', onPointerDown);
  canvas.addEventListener('pointermove', onPointerMove);
  canvas.addEventListener('pointerup', onPointerUp);
  canvas.addEventListener('wheel', onWheel, { passive: false });
  canvas.addEventListener('dblclick', onDblClick);
  canvas.addEventListener('contextmenu', onContextMenu);
  canvas.addEventListener('keydown', onKeyDown);
  canvas.addEventListener('keyup', onKeyUp);
  axisCanvas.addEventListener('click', onAxisClick);
  toolbar.addEventListener('click', onToolbarClick);
  window.addEventListener('resize', onResize);

  const resizeObs = typeof ResizeObserver !== 'undefined' ? new ResizeObserver(onResize) : null;
  resizeObs?.observe(root);

  syncToolbar();
  drawViewportFrame();
  rafId = window.requestAnimationFrame(tick);

  return {
    destroy(): void {
      destroyed = true;
      window.cancelAnimationFrame(rafId);
      canvas.removeEventListener('pointerdown', onPointerDown);
      canvas.removeEventListener('pointermove', onPointerMove);
      canvas.removeEventListener('pointerup', onPointerUp);
      canvas.removeEventListener('wheel', onWheel);
      canvas.removeEventListener('dblclick', onDblClick);
      canvas.removeEventListener('contextmenu', onContextMenu);
      canvas.removeEventListener('keydown', onKeyDown);
      canvas.removeEventListener('keyup', onKeyUp);
      axisCanvas.removeEventListener('click', onAxisClick);
      toolbar.removeEventListener('click', onToolbarClick);
      window.removeEventListener('resize', onResize);
      resizeObs?.disconnect();
      root.remove();
    },
    refresh(): void {
      if (typeof api.state?.selectedId === 'number') {
        selectedId = api.state.selectedId;
      }
      if (typeof api.state?.gizmoTool === 'number' && api.state.gizmoTool >= 0 && api.state.gizmoTool <= 3) {
        gizmoTool = api.state.gizmoTool as GizmoTool;
      }
      if (api.state?.theme === 'dark' || api.state?.theme === 'light') {
        theme = api.state.theme;
      }
      syncToolbar();
      needsDraw = true;
    },
    focus(id: number): void {
      focusInstanceById(id);
    },
  };
}
