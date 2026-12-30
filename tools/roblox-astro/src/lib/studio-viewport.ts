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
  shape?: string;
  locked?: boolean;
  reflectance?: number;
  castShadow?: boolean;
  material?: string;
  materialVariant?: string;
  anchored?: boolean;
  mass?: number;
  tags?: string[];
  topSurface?: string;
  bottomSurface?: string;
  part0Id?: number;
  part1Id?: number;
  pivotOffset?: Vec3;
}

export interface StudioViewportScene {
  instances: StudioSceneInstance[];
}

export interface StudioViewportApi {
  getScene(): StudioViewportScene;
  onSelect(id: number, selectedIds?: number[]): void;
  onTransform(id: number, cf: unknown): void;
  state: Record<string, unknown>;
}

export interface StudioViewportHandle {
  destroy(): void;
  refresh(): void;
  focus(id: number): void;
}

type CameraMode = 'explorer' | 'orbit' | 'pan' | 'zoom';
type GizmoTool = 0 | 1 | 2 | 3 | 4; // 0=Select, 1=Move, 2=Scale, 3=Rotate, 4=Transform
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
  locked: boolean;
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

/* Complete reflection class map aligned with Roblox Studio 0.751 ReflectionMetadata.xml (429 classes) */
const REFLECTION_CLASSES_BY_CATEGORY: Record<string, readonly string[]> = {
  '3D Interfaces': ['ClickDetector', 'Decal', 'Dialog', 'DialogChoice', 'DragDetector', 'MaterialVariant', 'ProximityPrompt', 'SurfaceAppearance', 'TerrainDetail', 'Texture'],
  'Adornments': ['ArcHandles', 'BoxHandleAdornment', 'ConeHandleAdornment', 'CylinderHandleAdornment', 'Handles', 'ImageHandleAdornment', 'LineHandleAdornment', 'PathfindingLink', 'PathfindingModifier', 'PyramidHandleAdornment', 'SelectionBox', 'SelectionSphere', 'SphereHandleAdornment', 'SurfaceSelection', 'WireframeHandleAdornment'],
  'Ads': ['AdGui', 'AdPlacement', 'AdPortal'],
  'Animations': ['Animation', 'AnimationController', 'AnimationPlayer', 'Animator', 'Bone', 'FaceControls', 'FollowRotationBoneBehavior', 'FollowTwistBoneBehavior', 'HandRigDescription', 'HumanoidRigDescription', 'IKControl', 'Motor6D'],
  'Avatar': ['Accessory', 'AirController', 'AvatarAccessoryRules', 'AvatarAnimationRules', 'AvatarBodyRules', 'AvatarClothingRules', 'AvatarCollisionRules', 'AvatarRules', 'BodyColors', 'BuoyancySensor', 'ClimbController', 'ControllerManager', 'ControllerPartSensor', 'ForceField', 'GroundController', 'Hat', 'Humanoid', 'Pants', 'Shirt', 'ShirtGraphic', 'SwimController'],
  'Constraints': ['AlignOrientation', 'AlignPosition', 'AngularVelocity', 'AnimationConstraint', 'Attachment', 'BallSocketConstraint', 'CylindricalConstraint', 'HingeConstraint', 'LineForce', 'LinearVelocity', 'NoCollisionConstraint', 'Plane', 'PlaneConstraint', 'PrismaticConstraint', 'RigidConstraint', 'RodConstraint', 'RopeConstraint', 'SlidingBallConstraint', 'SpringConstraint', 'Torque', 'TorsionSpringConstraint', 'UniversalConstraint', 'VectorForce', 'WeldConstraint'],
  'Effects': ['Beam', 'Explosion', 'Fire', 'Highlight', 'ParticleEmitter', 'Smoke', 'Sparkles', 'Trail', 'WrapDeformer', 'WrapLayer', 'WrapTarget', 'WrapTextureTransfer'],
  'Environment': ['Atmosphere', 'Clouds', 'Sky'],
  'GUI': ['BillboardGui', 'CanvasGroup', 'Frame', 'GuiButton', 'ImageButton', 'ImageLabel', 'InputActionLabel', 'ParticleEmitter2D', 'Path2D', 'ScreenGui', 'ScrollingFrame', 'SurfaceGui', 'SurfaceGuiBase', 'TextBox', 'TextButton', 'TextLabel', 'UIAspectRatioConstraint', 'UIBlur', 'UICorner', 'UIDragDetector', 'UIFlexItem', 'UIGradient', 'UIGridLayout', 'UIGridStyleLayout', 'UIListLayout', 'UIPadding', 'UIPageLayout', 'UIScale', 'UIShadow', 'UISizeConstraint', 'UIStroke', 'UITableLayout', 'UITextSizeConstraint', 'VideoFrame', 'ViewportFrame'],
  'Input': ['ControlState', 'InputAction', 'InputBinding', 'InputContext'],
  'Interaction': ['Seat', 'SpawnLocation', 'Team', 'Tool', 'VehicleSeat'],
  'Legacy Body Movers': ['BodyAngularVelocity', 'BodyForce', 'BodyGyro', 'BodyPosition', 'BodyThrust', 'BodyVelocity', 'RocketPropulsion'],
  'Lights': ['Light', 'PointLight', 'SpotLight', 'SurfaceLight'],
  'Localization': ['LocalizationTable'],
  'Meshes': ['BevelMesh', 'BlockMesh', 'CharacterMesh', 'CylinderMesh', 'SpecialMesh'],
  'Parts': ['CornerWedgePart', 'MeshPart', 'Part', 'TrussPart', 'WedgePart'],
  'Physics': ['Constraint'],
  'Post Processing Effects': ['BloomEffect', 'BlurEffect', 'ColorCorrectionEffect', 'ColorGradingEffect', 'DepthOfFieldEffect', 'SunRaysEffect'],
  'Scripting': ['Actor', 'AuroraScript', 'BindableEvent', 'BindableFunction', 'LocalScript', 'ModuleScript', 'RemoteEvent', 'RemoteFunction', 'RenderingTest', 'Script', 'TextDocument', 'UnreliableRemoteEvent'],
  'Sensors': ['AtmosphereSensor', 'FluidForceSensor', 'PhysicsActivitySensor'],
  'Sounds': ['AudioAnalyzer', 'AudioChannelMixer', 'AudioChannelSplitter', 'AudioChorus', 'AudioCompressor', 'AudioDeviceInput', 'AudioDeviceOutput', 'AudioDistortion', 'AudioEcho', 'AudioEmitter', 'AudioEqualizer', 'AudioFDNReverb', 'AudioFader', 'AudioFilter', 'AudioFlanger', 'AudioGate', 'AudioLimiter', 'AudioListener', 'AudioPitchShifter', 'AudioPlayer', 'AudioRecorder', 'AudioReverb', 'AudioSpeechToText', 'AudioStreamReader', 'AudioStreamWriter', 'AudioTextToSpeech', 'AudioTremolo', 'AudioWindSynthesizer', 'ChorusSoundEffect', 'CompressorSoundEffect', 'DistortionSoundEffect', 'EchoSoundEffect', 'EqualizerSoundEffect', 'FlangeSoundEffect', 'PitchShiftSoundEffect', 'ReverbSoundEffect', 'Sound', 'SoundGroup', 'TremoloSoundEffect', 'Wire'],
  'Styling': ['StyleBase', 'StyleDerive', 'StyleLink', 'StyleQuery', 'StyleRule', 'StyleSheet'],
  'Text Chat': ['BubbleChatConfiguration', 'ChannelTabsConfiguration', 'ChatInputBarConfiguration', 'ChatWindowConfiguration', 'PlayerRole', 'TextChannel', 'TextChannelWindow', 'TextChatCommand', 'TextChatService', 'TextSource'],
  'Uncategorized': ['AccessoryDescription', 'Accoutrement', 'AnalyticsService', 'AnimationTrack', 'AssetService', 'Backpack', 'BackpackItem', 'BadgeService', 'BasePart', 'BodyPartDescription', 'Camera', 'ChangeHistoryService', 'Chat', 'ChatService', 'Clothing', 'CollectionService', 'Configuration', 'ContextActionService', 'CoreGui', 'CorePackages', 'CustomEvent', 'CustomEventReceiver', 'DataModel', 'DataModelMesh', 'DataStoreService', 'Debris', 'DebugSettings', 'DebuggerBreakpoint', 'DebuggerManager', 'DebuggerWatch', 'EditableMesh', 'FaceInstance', 'Feature', 'FileMesh', 'Flag', 'FlagStand', 'FloorWire', 'Folder', 'FunctionalTest', 'GameSettings', 'GeneratedFolder', 'GlobalDataStore', 'GlobalSettings', 'Glue', 'GuiBase2d', 'GuiMain', 'GuiObject', 'GuiService', 'HapticEffect', 'Hint', 'Hole', 'Hopper', 'HopperBin', 'HttpService', 'HumanoidDescription', 'InputObject', 'InsertService', 'Instance', 'Item', 'JointInstance', 'JointsService', 'Keyframe', 'KeyframeMarker', 'LayerCollector', 'Lighting', 'LocalBackpack', 'LocalBackpackItem', 'LocalizationService', 'LogService', 'LuaSourceContainer', 'MakeupDescription', 'MarketplaceService', 'MaterialService', 'Message', 'Model', 'Motor', 'MotorFeature', 'Mouse', 'NegateOperation', 'NetworkClient', 'NetworkMarker', 'NetworkPeer', 'NetworkReplicator', 'NetworkServer', 'NetworkSettings', 'NumberPose', 'OrderedDataStore', 'PVInstance', 'PackageLink', 'Packages', 'ParallelRampPart', 'PartPairLasso', 'Platform', 'PlatformLibraries', 'Player', 'PlayerGui', 'PlayerScripts', 'Players', 'Plugin', 'PluginCapabilities', 'PluginDebugService', 'PluginGuiService', 'PluginManager', 'PluginManagerInterface', 'PluginMouse', 'PointsService', 'Pose', 'PoseBase', 'Preloaded', 'PrismPart', 'ProceduralModel', 'ProfilingItem', 'ProximityPromptService', 'PyramidPart', 'RenderSettings', 'ReplicatedFirst', 'ReplicatedStorage', 'RightAngleRampPart', 'RobloxPluginGuiService', 'RobloxReplicatedStorage', 'RootInstance', 'RotateP', 'RotateV', 'RunService', 'ScriptContext', 'ScriptDebugger', 'Selection', 'SelectionPartLasso', 'SelectionPointLasso', 'ServerScriptService', 'ServerStorage', 'ServiceProvider', 'SessionStorage', 'SkateboardPlatform', 'Skin', 'Snap', 'SoundService', 'StandalonePluginScripts', 'StarterCharacterScripts', 'StarterGear', 'StarterGui', 'StarterPack', 'StarterPlayer', 'StarterPlayerScripts', 'StatsItem', 'Status', 'StockSound', 'Studio', 'StudioService', 'TaskScheduler', 'Teams', 'TeleportService', 'Terrain', 'TerrainRegion', 'TestService', 'TouchTransmitter', 'TriangleMeshPart', 'Tween', 'TweenBase', 'TweenService', 'UnionOperation', 'UserInputService', 'VRService', 'VelocityMotor', 'VideoDisplay', 'VideoPlayer', 'ViewportCamera', 'VoiceChatInternal', 'VoiceChatService', 'Weld', 'Workspace'],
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
  'Ads': '#d97706',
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
  'Input': '#3b82f6',
  'Localization': '#14b8a6',
  'Physics': '#a16207',
  'Sensors': '#0891b2',
  'Styling': '#ec4899',
  'Environment': '#5e8fd4',
  'Post Processing Effects': '#7f8c8d',
  'Values': '#5a7d9a',
  'Text Chat': '#3c8dc4',
  'World': '#3d8b6f',
  'Uncategorized': '#768390',
};

const BOX_PART_CLASSES = new Set([
  'Part', 'BasePart', 'FormFactorPart', 'PartOperation', 'UnionOperation',
  'NegateOperation', 'IntersectOperation', 'TrussPart',
  'Platform', 'SkateboardPlatform', 'FlagStand',
]);

const WEDGE_CLASSES = new Set([
  'WedgePart', 'CornerWedgePart', 'ParallelRampPart', 'RightAngleRampPart',
]);

const MESH_CLASSES = new Set([
  'MeshPart', 'TriangleMeshPart', 'SpecialMesh', 'BlockMesh', 'CylinderMesh',
  'BevelMesh', 'CharacterMesh', 'FileMesh', 'EditableMesh',
]);

const VOLUME_CLASSES = new Set([
  'Model', 'WorldModel', 'ProceduralModel', 'Folder', 'Configuration', 'Actor',
]);

const DECAL_CLASSES = new Set(['Decal', 'Texture', 'SurfaceAppearance', 'TerrainDetail']);
const TOOL_CLASSES = new Set(['Tool', 'HopperBin', 'Accessory', 'Hat', 'Accoutrement']);
const TERRAIN_CLASSES = new Set(['Terrain', 'TerrainRegion']);
const SEAT_CLASSES = new Set(['Seat', 'VehicleSeat']);
const LIGHT_CLASSES = new Set(['Light', 'PointLight', 'SpotLight', 'SurfaceLight']);
const WELD_CLASSES = new Set(['Weld', 'WeldConstraint', 'Snap', 'ManualWeld', 'ManualGlue', 'Glue', 'Motor', 'Motor6D']);
const SOUND_GLYPH_CLASSES = new Set(['Sound', 'AudioPlayer', 'AudioEmitter', 'AudioListener']);
const EFFECT_GLYPH_CLASSES = new Set(['ParticleEmitter', 'Fire', 'Smoke', 'Sparkles', 'Explosion']);
const CONSTRAINT_CLASSES = new Set([
  'AlignOrientation', 'AlignPosition', 'AngularVelocity', 'AnimationConstraint',
  'BallSocketConstraint', 'CylindricalConstraint', 'HingeConstraint', 'LineForce',
  'LinearVelocity', 'NoCollisionConstraint', 'PlaneConstraint', 'PrismaticConstraint',
  'RigidConstraint', 'RodConstraint', 'RopeConstraint', 'SlidingBallConstraint',
  'SpringConstraint', 'Torque', 'TorsionSpringConstraint', 'UniversalConstraint',
  'VectorForce', 'Constraint',
]);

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

function hasRotation(rot?: Vec3): rot is Vec3 {
  return Boolean(rot && (Math.abs(rot.x) > 1e-6 || Math.abs(rot.y) > 1e-6 || Math.abs(rot.z) > 1e-6));
}

function eulerBasis(rx: number, ry: number, rz: number) {
  const cx = Math.cos(rx), sinx = Math.sin(rx);
  const cy = Math.cos(ry), siny = Math.sin(ry);
  const cz = Math.cos(rz), sinz = Math.sin(rz);
  // Roblox CFrame:ToEulerAnglesYXZ() convention: R = Ry(ry) * Rx(rx) * Rz(rz)
  return {
    r00: cy * cz + siny * sinx * sinz,
    r01: -cy * sinz + siny * sinx * cz,
    r02: siny * cx,
    r10: cx * sinz,
    r11: cx * cz,
    r12: -sinx,
    r20: -siny * cz + cy * sinx * sinz,
    r21: siny * sinz + cy * sinx * cz,
    r22: cy * cx,
  };
}

function rotateVecByEuler(v: Vec3, rot?: Vec3): Vec3 {
  if (!hasRotation(rot)) return v;
  const r = eulerBasis(rot.x, rot.y, rot.z);
  return {
    x: r.r00 * v.x + r.r01 * v.y + r.r02 * v.z,
    y: r.r10 * v.x + r.r11 * v.y + r.r12 * v.z,
    z: r.r20 * v.x + r.r21 * v.y + r.r22 * v.z,
  };
}

function mat3ToEulerYXZ(
  r00: number, r01: number, r02: number,
  r10: number, r11: number, r12: number,
  r20: number, _r21: number, r22: number,
): Vec3 {
  const sinx = Math.max(-1, Math.min(1, -r12));
  const rx = Math.asin(sinx);
  let ry = 0;
  let rz = 0;
  if (Math.abs(sinx) < 0.99999) {
    ry = Math.atan2(r02, r22);
    rz = Math.atan2(r10, r11);
  } else {
    ry = Math.atan2(-r20, r00);
    rz = 0;
  }
  return { x: rx, y: ry, z: rz };
}

function composeAxisRotationYXZ(base: Vec3, axis: 'x' | 'y' | 'z', angle: number, local: boolean): Vec3 {
  const b = eulerBasis(base.x, base.y, base.z);
  const c = Math.cos(angle);
  const s = Math.sin(angle);
  let d00 = 1, d01 = 0, d02 = 0;
  let d10 = 0, d11 = 1, d12 = 0;
  let d20 = 0, d21 = 0, d22 = 1;
  if (axis === 'x') {
    d11 = c; d12 = -s; d21 = s; d22 = c;
  } else if (axis === 'y') {
    d00 = c; d02 = s; d20 = -s; d22 = c;
  } else {
    d00 = c; d01 = -s; d10 = s; d11 = c;
  }
  // Local: R_base * R_delta; World: R_delta * R_base
  const a00 = local ? b.r00 : d00, a01 = local ? b.r01 : d01, a02 = local ? b.r02 : d02;
  const a10 = local ? b.r10 : d10, a11 = local ? b.r11 : d11, a12 = local ? b.r12 : d12;
  const a20 = local ? b.r20 : d20, a21 = local ? b.r21 : d21, a22 = local ? b.r22 : d22;
  const e00 = local ? d00 : b.r00, e01 = local ? d01 : b.r01, e02 = local ? d02 : b.r02;
  const e10 = local ? d10 : b.r10, e11 = local ? d11 : b.r11, e12 = local ? d12 : b.r12;
  const e20 = local ? d20 : b.r20, e21 = local ? d21 : b.r21, e22 = local ? d22 : b.r22;
  return mat3ToEulerYXZ(
    a00 * e00 + a01 * e10 + a02 * e20, a00 * e01 + a01 * e11 + a02 * e21, a00 * e02 + a01 * e12 + a02 * e22,
    a10 * e00 + a11 * e10 + a12 * e20, a10 * e01 + a11 * e11 + a12 * e21, a10 * e02 + a11 * e12 + a12 * e22,
    a20 * e00 + a21 * e10 + a22 * e20, a20 * e01 + a21 * e11 + a22 * e21, a20 * e02 + a21 * e12 + a22 * e22,
  );
}

function parseGizmoTool(raw: unknown, fallback: GizmoTool): GizmoTool {
  if (typeof raw === 'number' && raw >= 0 && raw <= 4) {
    return Math.trunc(raw) as GizmoTool;
  }
  if (typeof raw === 'string') {
    const s = raw.toLowerCase();
    if (s === 'select') return 0;
    if (s === 'move' || s === 'translate') return 1;
    if (s === 'scale' || s === 'resize') return 2;
    if (s === 'rotate') return 3;
    if (s === 'transform' || s === 'pivot') return 4;
  }
  return fallback;
}

function resolvePartShape(
  inst: StudioSceneInstance,
): 'Block' | 'Ball' | 'Cylinder' | 'Wedge' | 'CornerWedge' | 'Capsule' | null {
  const s = typeof inst.shape === 'string' ? inst.shape.toLowerCase() : '';
  if (s === 'ball' || s === 'sphere') return 'Ball';
  if (s === 'cylinder') return 'Cylinder';
  if (s === 'capsule') return 'Capsule';
  if (s === 'wedge') return 'Wedge';
  if (s === 'cornerwedge') return 'CornerWedge';
  if (s === 'block') return 'Block';
  if (inst.className === 'Sphere' || inst.className === 'Ball') return 'Ball';
  if (inst.className === 'Cylinder') return 'Cylinder';
  if (inst.className === 'CornerWedgePart') return 'CornerWedge';
  if (WEDGE_CLASSES.has(inst.className)) return 'Wedge';
  return null;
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

function makeBoxVerts(p: Vec3, hx: number, hy: number, hz: number, rot?: Vec3): Vec3[] {
  const local: Vec3[] = [
    { x: -hx, y: -hy, z: -hz },
    { x: +hx, y: -hy, z: -hz },
    { x: +hx, y: +hy, z: -hz },
    { x: -hx, y: +hy, z: -hz },
    { x: -hx, y: -hy, z: +hz },
    { x: +hx, y: -hy, z: +hz },
    { x: +hx, y: +hy, z: +hz },
    { x: -hx, y: +hy, z: +hz },
  ];
  if (!hasRotation(rot)) {
    return local.map((v) => ({ x: p.x + v.x, y: p.y + v.y, z: p.z + v.z }));
  }
  const r = eulerBasis(rot.x, rot.y, rot.z);
  return local.map((v) => ({
    x: p.x + r.r00 * v.x + r.r01 * v.y + r.r02 * v.z,
    y: p.y + r.r10 * v.x + r.r11 * v.y + r.r12 * v.z,
    z: p.z + r.r20 * v.x + r.r21 * v.y + r.r22 * v.z,
  }));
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
  { idx: [1, 5, 6], n: { x: 1, y: 0, z: 0 } },
  { idx: [0, 1, 6, 7], n: norm3({ x: 0, y: 1, z: -1 }) },
];

// CornerWedgePart: bottom quad [0,1,5,4], apex at vertex 6 (+x,+y,+z)
const CORNER_WEDGE_FACES: { idx: number[]; n: Vec3 }[] = [
  { idx: [0, 1, 5, 4], n: { x: 0, y: -1, z: 0 } },
  { idx: [4, 5, 6], n: { x: 0, y: 0, z: 1 } },
  { idx: [1, 5, 6], n: { x: 1, y: 0, z: 0 } },
  { idx: [0, 1, 6], n: norm3({ x: 0, y: 1, z: -1 }) },
  { idx: [0, 4, 6], n: norm3({ x: -1, y: 1, z: 0 }) },
];

function readLuauVmMetaCount(): number {
  const g = typeof window !== 'undefined' ? window : globalThis;
  const vm = (g as unknown as { __luauVm?: LuauVmHandleLike }).__luauVm;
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
  const doc = host.ownerDocument || document;
  const win = doc.defaultView || window;
  const initialTheme: ViewportTheme =
    api.state?.theme === 'dark' || doc.documentElement?.dataset?.studioTheme === 'dark'
      ? 'dark'
      : 'light';

  let theme: ViewportTheme = initialTheme;
  let cameraMode: CameraMode =
    api.state?.cameraMode === 'orbit' || api.state?.cameraMode === 'pan' || api.state?.cameraMode === 'zoom'
      ? (api.state.cameraMode as CameraMode)
      : 'explorer';
  let gizmoTool: GizmoTool = parseGizmoTool(api.state?.gizmoTool, 1);
  let showGrid =
    typeof api.state?.gridVisible === 'boolean'
      ? api.state.gridVisible
      : typeof api.state?.showGrid === 'boolean'
        ? api.state.showGrid
        : true;
  let gridStep =
    typeof api.state?.gridSize === 'number' && api.state.gridSize >= 1 && api.state.gridSize <= 64
      ? api.state.gridSize
      : 8;
  let showWelds = Boolean(api.state?.showWelds);
  let showConstraintDetails = Boolean(api.state?.showConstraintDetails);
  let showBoundingBoxes = Boolean(api.state?.showBoundingBoxes);
  let showPivotIndicator = Boolean(api.state?.showPivotIndicator);
  let showViewSelector = api.state?.showViewSelector !== false;
  let editPivot = Boolean(api.state?.editPivot);
  let showGlobalWind = Boolean(api.state?.showGlobalWind);
  let constraintGizmoScale =
    typeof api.state?.constraintGizmoScale === 'number' && api.state.constraintGizmoScale > 0
      ? Math.max(0.25, Math.min(4, api.state.constraintGizmoScale))
      : 1;
  let showHover = api.state?.showHover !== false;
  let wireframeRendering = Boolean(api.state?.wireframeRendering);
  let gridMaterial = Boolean(api.state?.gridMaterial);
  let uiVisibility = api.state?.uiVisibility !== false;
  let lastCameraPreset = typeof api.state?.cameraPreset === 'string' ? api.state.cameraPreset : '';
  let playState: 'stopped' | 'playing' | 'paused' =
    api.state?.playState === 'playing' || api.state?.playState === 'paused' ? api.state.playState : 'stopped';
  let flySpeed =
    typeof api.state?.cameraSpeed === 'number' && api.state.cameraSpeed > 0
      ? Math.max(4, Math.min(160, api.state.cameraSpeed * 18))
      : 28;
  let localSpace = Boolean(api.state?.localSpace ?? api.state?.useLocalSpace);
  let lastHudText = '';
  let selectedId: number = typeof api.state?.selectedId === 'number' ? api.state.selectedId : -1;
  let selectedIds = new Set<number>();
  if (Array.isArray(api.state?.selectedIds)) {
    for (const id of api.state.selectedIds) {
      if (typeof id === 'number' && id >= 0) selectedIds.add(id);
    }
  }
  if (selectedId >= 0) selectedIds.add(selectedId);
  let hoveredId = -1;
  let hoveredGizmoKey = '';
  let hoveredAxisLabel = '';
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

  const initialFovDeg =
    typeof api.state?.fieldOfView === 'number' && Number.isFinite(api.state.fieldOfView)
      ? Math.max(10, Math.min(120, api.state.fieldOfView))
      : 70;
  const cam: CameraState = {
    target: { x: 0, y: 2, z: 0 },
    yaw: 0.65,
    pitch: 0.42,
    distance: 42,
    fovY: (initialFovDeg * Math.PI) / 180,
    ortho: api.state?.projection === 'orthographic',
  };

  // Drag state
  let dragKind: 'none' | 'orbit' | 'pan' | 'zoom' | 'gizmo' = 'none';
  let activePointerId: number | null = null;
  const activeTouches = new Map<number, { x: number; y: number }>();
  let lastPinchDist = 0;
  let lastPinchMidX = 0;
  let lastPinchMidY = 0;
  let dragButton = -1;
  let dragStartX = 0;
  let dragStartY = 0;
  let dragLastX = 0;
  let dragLastY = 0;
  let dragMoved = false;
  let activeGizmoHit: GizmoHandleHit | null = null;
  let dragStartInst: StudioSceneInstance | null = null;
  let dragAccum = 0;
  let dragMoveDelta = 0;
  let dragRotAccum = 0;
  let dragRotApplied = 0;
  let dragScaleDelta = 0;
  let dragCenterX = 0;
  let dragCenterY = 0;
  let dragLastAngle = 0;
  let dragRotSign = 1;

  // Build DOM
  const root = doc.createElement('div');
  root.className = 'sv-root';
  root.dataset.svTheme = theme;

  const canvas = doc.createElement('canvas');
  canvas.className = 'sv-canvas';
  canvas.tabIndex = 0;
  canvas.setAttribute('aria-label', 'Studio 3D Viewport');

  const axisCanvas = doc.createElement('canvas');
  axisCanvas.className = 'sv-axis-canvas';
  axisCanvas.width = 184;
  axisCanvas.height = 184;
  axisCanvas.title = 'Click an axis to snap camera view';

  const toolbar = doc.createElement('div');
  toolbar.className = 'sv-toolbar';
  toolbar.setAttribute('role', 'toolbar');
  toolbar.setAttribute('aria-label', 'Viewport Controls');
  toolbar.innerHTML = `
    <div class="sv-tool-group" data-group="cam">
      <button type="button" class="sv-btn" data-sv-mode="explorer" title="Select / Explorer mode">Explorer</button>
      <button type="button" class="sv-btn" data-sv-mode="orbit" title="Orbit camera">Orbit</button>
      <button type="button" class="sv-btn" data-sv-mode="pan" title="Pan camera">Pan</button>
      <button type="button" class="sv-btn" data-sv-mode="zoom" title="Zoom camera">Zoom</button>
      <button type="button" class="sv-btn" data-sv-act="focus" title="Focus selected object (F)">Focus</button>
    </div>
    <div class="sv-tool-group" data-group="gizmo">
      <button type="button" class="sv-btn" data-sv-tool="0" title="Select tool (Ctrl+1)">Select</button>
      <button type="button" class="sv-btn" data-sv-tool="1" title="Move gizmo (Ctrl+2)">Move</button>
      <button type="button" class="sv-btn" data-sv-tool="2" title="Scale gizmo (Ctrl+3)">Scale</button>
      <button type="button" class="sv-btn" data-sv-tool="3" title="Rotate gizmo (Ctrl+4)">Rotate</button>
      <button type="button" class="sv-btn" data-sv-tool="4" title="Transform gizmo (Ctrl+5)">Transform</button>
    </div>
    <div class="sv-tool-group" data-group="view">
      <button type="button" class="sv-btn" data-sv-act="space" title="Toggle World / Local Space (Ctrl+L)">World</button>
      <button type="button" class="sv-btn" data-sv-act="proj" title="Toggle Perspective / Orthographic (P)">Persp</button>
      <button type="button" class="sv-btn is-active" data-sv-act="grid" title="Toggle 3D Grid (G)">Grid</button>
      <button type="button" class="sv-btn" data-sv-act="theme" title="Toggle Lighting / Theme">Light</button>
    </div>
    <div class="sv-status">
      <span class="sv-status-badge" data-sv-mode-label>Explorer</span>
      <span class="sv-status-sel" data-sv-sel-label>Sel: None</span>
    </div>
  `;

  const hud = doc.createElement('div');
  hud.className = 'sv-hud';

  const hoverTip = doc.createElement('div');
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
  const spaceBtn = toolbar.querySelector('[data-sv-act="space"]') as HTMLButtonElement;
  const projBtn = toolbar.querySelector('[data-sv-act="proj"]') as HTMLButtonElement;
  const gridBtn = toolbar.querySelector('[data-sv-act="grid"]') as HTMLButtonElement;
  const themeBtn = toolbar.querySelector('[data-sv-act="theme"]') as HTMLButtonElement;

  function syncToolbar(): void {
    root.dataset.svTheme = theme;
    root.dataset.svPlayState = playState;
    axisCanvas.hidden = !showViewSelector;
    toolbar.querySelectorAll('[data-sv-mode]').forEach((el) => {
      const m = (el as HTMLElement).dataset.svMode;
      const active = m === cameraMode;
      el.classList.toggle('is-active', active);
      el.setAttribute('aria-pressed', active ? 'true' : 'false');
    });
    toolbar.querySelectorAll('[data-sv-tool]').forEach((el) => {
      const t = Number((el as HTMLElement).dataset.svTool);
      const active = t === gizmoTool;
      el.classList.toggle('is-active', active);
      el.setAttribute('aria-pressed', active ? 'true' : 'false');
    });
    spaceBtn.textContent = localSpace ? 'Local' : 'World';
    spaceBtn.classList.toggle('is-active', localSpace);
    spaceBtn.setAttribute('aria-pressed', localSpace ? 'true' : 'false');
    projBtn.textContent = cam.ortho ? 'Ortho' : 'Persp';
    projBtn.classList.toggle('is-active', cam.ortho);
    projBtn.setAttribute('aria-pressed', cam.ortho ? 'true' : 'false');
    gridBtn.classList.toggle('is-active', showGrid);
    gridBtn.setAttribute('aria-pressed', showGrid ? 'true' : 'false');
    themeBtn.textContent = theme === 'dark' ? 'Dark' : 'Light';
    themeBtn.classList.toggle('is-active', theme === 'dark');
    themeBtn.setAttribute('aria-pressed', theme === 'dark' ? 'true' : 'false');

    const modeName = cameraMode.charAt(0).toUpperCase() + cameraMode.slice(1);
    const toolNames = ['Select', 'Move', 'Scale', 'Rotate', 'Transform'];
    const nextModeLabel = `${modeName} | ${toolNames[gizmoTool] || 'Move'}`;
    if (modeLabelEl.textContent !== nextModeLabel) {
      modeLabelEl.textContent = nextModeLabel;
    }

    let nextSelLabel = 'Sel: None';
    if (selectedIds.size > 1) {
      nextSelLabel = `Sel: ${selectedIds.size} objects`;
    } else if (selectedId >= 0) {
      const scene = safeGetScene();
      const sel = scene.instances.find((i) => i.id === selectedId);
      if (sel) nextSelLabel = `Sel: ${sel.name} (${sel.className})`;
    }
    if (selLabelEl.textContent !== nextSelLabel) {
      selLabelEl.textContent = nextSelLabel;
    }
    canvas.dataset.svCursor = dragKind === 'orbit' ? 'orbiting' : cameraMode === 'explorer' ? 'default' : cameraMode;
  }

  function finiteNum(v: unknown, fallback: number): number {
    return typeof v === 'number' && Number.isFinite(v) ? v : fallback;
  }

  function safeGetScene(): StudioViewportScene {
    try {
      const s = api.getScene();
      if (s && Array.isArray(s.instances)) {
        const clean: StudioSceneInstance[] = [];
        for (const raw of s.instances) {
          if (!raw || typeof raw !== 'object') continue;
          const cfRaw = raw.cf;
          const szRaw = raw.size;
          const cf: Vec3 = {
            x: finiteNum(cfRaw?.x, 0),
            y: finiteNum(cfRaw?.y, 0),
            z: finiteNum(cfRaw?.z, 0),
          };
          const size: Vec3 = {
            x: Math.max(0.05, finiteNum(szRaw?.x, 1)),
            y: Math.max(0.05, finiteNum(szRaw?.y, 1)),
            z: Math.max(0.05, finiteNum(szRaw?.z, 1)),
          };
          const rot = raw.rotation
            ? {
                x: finiteNum(raw.rotation.x, 0),
                y: finiteNum(raw.rotation.y, 0),
                z: finiteNum(raw.rotation.z, 0),
              }
            : undefined;
          const pivotOffset = raw.pivotOffset
            ? {
                x: finiteNum(raw.pivotOffset.x, 0),
                y: finiteNum(raw.pivotOffset.y, 0),
                z: finiteNum(raw.pivotOffset.z, 0),
              }
            : undefined;
          const color =
            raw.color &&
            typeof raw.color.r === 'number' &&
            typeof raw.color.g === 'number' &&
            typeof raw.color.b === 'number'
              ? {
                  r: Math.max(0, Math.min(255, finiteNum(raw.color.r, 163))),
                  g: Math.max(0, Math.min(255, finiteNum(raw.color.g, 162))),
                  b: Math.max(0, Math.min(255, finiteNum(raw.color.b, 165))),
                }
              : undefined;
          clean.push({ ...raw, cf, size, rotation: rot, pivotOffset, color });
        }
        return { instances: clean };
      }
    } catch {
      // fall through
    }
    return { instances: [] };
  }

  function applyCameraPreset(preset: string): boolean {
    const p = preset.toLowerCase();
    if (p === 'front' || p === '+z') {
      cam.yaw = 0; cam.pitch = 0; return true;
    }
    if (p === 'back' || p === '-z') {
      cam.yaw = Math.PI; cam.pitch = 0; return true;
    }
    if (p === 'right' || p === '+x') {
      cam.yaw = Math.PI * 0.5; cam.pitch = 0; return true;
    }
    if (p === 'left' || p === '-x') {
      cam.yaw = -Math.PI * 0.5; cam.pitch = 0; return true;
    }
    if (p === 'top' || p === '+y') {
      cam.yaw = 0; cam.pitch = 1.44; return true;
    }
    if (p === 'bottom' || p === '-y') {
      cam.yaw = 0; cam.pitch = -1.44; return true;
    }
    if (p === 'iso' || p === 'isometric' || p === 'reset' || p === 'default') {
      cam.yaw = 0.65; cam.pitch = 0.42; return true;
    }
    return false;
  }

  if (lastCameraPreset) {
    applyCameraPreset(lastCameraPreset);
  }

  function focusInstanceById(id: number): void {
    const scene = safeGetScene();
    // If multiple instances are selected and focusing the current selection, frame all selected instances
    if (selectedIds.size > 1 && (id === selectedId || id < 0)) {
      const multi = scene.instances.filter((i) => selectedIds.has(i.id));
      if (multi.length > 0) {
        let minX = Infinity, minY = Infinity, minZ = Infinity;
        let maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity;
        for (const it of multi) {
          const verts = makeBoxVerts(it.cf, (it.size.x || 1) * 0.5, (it.size.y || 1) * 0.5, (it.size.z || 1) * 0.5, it.rotation);
          for (const v of verts) {
            if (v.x < minX) minX = v.x;
            if (v.y < minY) minY = v.y;
            if (v.z < minZ) minZ = v.z;
            if (v.x > maxX) maxX = v.x;
            if (v.y > maxY) maxY = v.y;
            if (v.z > maxZ) maxZ = v.z;
          }
        }
        cam.target = {
          x: (minX + maxX) * 0.5,
          y: (minY + maxY) * 0.5,
          z: (minZ + maxZ) * 0.5,
        };
        const radius = Math.max(2, Math.hypot(maxX - minX, maxY - minY, maxZ - minZ) * 0.5);
        cam.distance = Math.max(6, Math.min(260, radius * 2.4));
        syncToolbar();
        needsDraw = true;
        return;
      }
    }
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
    selectedIds = new Set([inst.id]);
    hoveredGizmoKey = '';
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
    const dpr = Math.min(2, win.devicePixelRatio || 1);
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

      if (hoveredAxisLabel === it.label) {
        axisCtx.globalAlpha = 1;
        axisCtx.strokeStyle = theme === 'dark' ? '#ffffff' : '#0f172a';
        axisCtx.lineWidth = 1.8;
        axisCtx.beginPath();
        axisCtx.arc(it.sx, it.sy, (it.pos ? 8.5 : 5) + 2.5, 0, Math.PI * 2);
        axisCtx.stroke();
      }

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
    if (typeof c2d.roundRect === 'function') {
      c2d.roundRect(bx, by, bw, bh, 3);
    } else {
      c2d.rect(bx, by, bw, bh);
    }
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
      const gridRad = Math.min(160, Math.max(48, step * 24));
      const startX = Math.floor(Math.max(minX, cam.target.x - gridRad) / step) * step;
      const endX = Math.ceil(Math.min(maxX, cam.target.x + gridRad) / step) * step;
      const startZ = Math.floor(Math.max(minZ, cam.target.z - gridRad) / step) * step;
      const endZ = Math.ceil(Math.min(maxZ, cam.target.z + gridRad) / step) * step;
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
      const hx = inst.size.x * 0.5;
      const hy = inst.size.y * 0.5;
      const hz = inst.size.z * 0.5;
      const rotated = !isBase && hasRotation(inst.rotation);
      const topNormal = rotated ? rotateVecByEuler({ x: 0, y: 1, z: 0 }, inst.rotation) : { x: 0, y: 1, z: 0 };
      const topCenterOff = rotated ? rotateVecByEuler({ x: 0, y: hy, z: 0 }, inst.rotation) : { x: 0, y: hy, z: 0 };
      const topCenter: Vec3 = {
        x: inst.cf.x + topCenterOff.x,
        y: inst.cf.y + topCenterOff.y,
        z: inst.cf.z + topCenterOff.z,
      };
      const toCamTop: Vec3 = cam.ortho
        ? basis.back
        : {
            x: basis.pos.x - topCenter.x,
            y: basis.pos.y - topCenter.y,
            z: basis.pos.z - topCenter.z,
          };
      if (dot3(topNormal, toCamTop) <= 0.05) return;
      const topY = inst.cf.y + hy;
      const segs = 8;
      const rad = 0.27;
      const elev = 0.08;
      const studFill = shadeRgb(col.r, col.g, col.b, Math.min(1.25, light * 1.12));
      const studRim = 'rgba(0,0,0,0.22)';
      const prevAlpha = ctx.globalAlpha;

      const drawSingleStudLocal = (lx: number, lzPos: number, alpha: number) => {
        const cOff = rotated
          ? rotateVecByEuler({ x: lx, y: hy + elev, z: lzPos }, inst.rotation)
          : { x: lx, y: hy + elev, z: lzPos };
        const cc = toCam({ x: inst.cf.x + cOff.x, y: inst.cf.y + cOff.y, z: inst.cf.z + cOff.z });
        if (!cam.ortho && (cc.z <= 0.35 || cc.z > 65)) return;
        ctx.globalAlpha = alpha;
        ctx.beginPath();
        let started = false;
        for (let i = 0; i < segs; i++) {
          const ang = (i / segs) * Math.PI * 2;
          const vLocal: Vec3 = {
            x: lx + Math.cos(ang) * rad,
            y: hy + elev,
            z: lzPos + Math.sin(ang) * rad,
          };
          const vOff = rotated ? rotateVecByEuler(vLocal, inst.rotation) : vLocal;
          const c = toCam({ x: inst.cf.x + vOff.x, y: inst.cf.y + vOff.y, z: inst.cf.z + vOff.z });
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
        const dist = Math.hypot(topCenter.x - basis.pos.x, topCenter.y - basis.pos.y, topCenter.z - basis.pos.z);
        if (dist >= 65) return;
        const nx = Math.max(1, Math.round(inst.size.x));
        const nz = Math.max(1, Math.round(inst.size.z));
        if (nx * nz > 256) return;
        const stepX = inst.size.x / nx;
        const stepZ = inst.size.z / nz;
        for (let ix = 0; ix < nx; ix++) {
          const lx = -hx + (ix + 0.5) * stepX;
          for (let iz = 0; iz < nz; iz++) {
            const lz = -hz + (iz + 0.5) * stepZ;
            drawSingleStudLocal(lx, lz, prevAlpha);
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
            drawSingleStudLocal(wx - inst.cf.x, wz - inst.cf.z, prevAlpha * fade * 0.65);
          }
        }
      }
      ctx.globalAlpha = prevAlpha;
    };

    const sun = norm3({ x: 0.45, y: 0.8, z: 0.4 });
    const skyTint = theme === 'dark' ? { r: 72, g: 108, b: 154 } : { r: 184, g: 220, b: 255 };
    const shadeSurface = (col: StudioColorRgb, light: number, refl: number, n: Vec3): string => {
      const r0 = Math.max(0, Math.min(255, col.r * light));
      const g0 = Math.max(0, Math.min(255, col.g * light));
      const b0 = Math.max(0, Math.min(255, col.b * light));
      if (refl <= 0.001) {
        return `rgb(${Math.round(r0)},${Math.round(g0)},${Math.round(b0)})`;
      }
      const k = Math.max(0, Math.min(0.85, refl * (0.55 + Math.max(0, n.y) * 0.45)));
      const r = Math.round(r0 * (1 - k) + skyTint.r * k);
      const g = Math.round(g0 * (1 - k) + skyTint.g * k);
      const b = Math.round(b0 * (1 - k) + skyTint.b * k);
      return `rgb(${r},${g},${b})`;
    };
    const scene = safeGetScene();
    const baseplateInst = scene.instances.find((i) => isBaseplate(i));
    const shadowPlaneY = baseplateInst ? baseplateInst.cf.y + (baseplateInst.size.y || 1) * 0.5 + 0.03 : 0.03;
    const drawProjectedShadow = (inst: StudioSceneInstance, hx: number, hy: number, hz: number, alpha: number) => {
      if (inst.castShadow === false || isBaseplate(inst)) return;
      const minY = inst.cf.y - hy;
      if (minY < shadowPlaneY - 2 || minY > shadowPlaneY + 60) return;
      const verts = makeBoxVerts(inst.cf, hx, hy, hz, inst.rotation);
      const projPts: ScreenPt[] = [];
      for (const v of verts) {
        const dy = v.y - shadowPlaneY;
        if (dy < 0) continue;
        const t = dy / Math.max(0.2, sun.y);
        const sp = project({ x: v.x - sun.x * t, y: shadowPlaneY, z: v.z - sun.z * t });
        if (sp) projPts.push(sp);
      }
      if (projPts.length < 3) return;
      // 2D convex hull (monotone chain) of projected shadow points
      projPts.sort((a, b) => (a.x === b.x ? a.y - b.y : a.x - b.x));
      const cross2 = (o: ScreenPt, a: ScreenPt, b: ScreenPt) =>
        (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
      const lower: ScreenPt[] = [];
      for (const p of projPts) {
        while (lower.length >= 2 && cross2(lower[lower.length - 2], lower[lower.length - 1], p) <= 0) lower.pop();
        lower.push(p);
      }
      const upper: ScreenPt[] = [];
      for (let i = projPts.length - 1; i >= 0; i--) {
        const p = projPts[i];
        while (upper.length >= 2 && cross2(upper[upper.length - 2], upper[upper.length - 1], p) <= 0) upper.pop();
        upper.push(p);
      }
      upper.pop();
      lower.pop();
      const hull = lower.concat(upper);
      if (hull.length < 3) return;
      const prevA = ctx.globalAlpha;
      ctx.globalAlpha = Math.min(0.22, alpha * 0.2);
      ctx.fillStyle = theme === 'dark' ? '#05080f' : '#1e293b';
      ctx.beginPath();
      ctx.moveTo(hull[0].x, hull[0].y);
      for (let i = 1; i < hull.length; i++) ctx.lineTo(hull[i].x, hull[i].y);
      ctx.closePath();
      ctx.fill();
      ctx.globalAlpha = prevA;
    };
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
    const selectedInsts: StudioSceneInstance[] = [];
    let drewBaseGrid = false;
    const classesRendered = new Set<string>();

    const isFaceFrontFacing = (worldNormal: Vec3, worldCenter: Vec3): boolean => {
      if (cam.ortho) return dot3(worldNormal, basis.back) > -0.02;
      const toCamVec: Vec3 = {
        x: basis.pos.x - worldCenter.x,
        y: basis.pos.y - worldCenter.y,
        z: basis.pos.z - worldCenter.z,
      };
      return dot3(worldNormal, toCamVec) > -0.02;
    };

    for (const inst of sorted) {
      const cls = inst.className || 'Instance';
      classesRendered.add(cls);
      const col = defaultColorForInstance(inst);
      const matLower = typeof inst.material === 'string' ? inst.material.toLowerCase() : '';
      const isNeon = matLower === 'neon';
      const isForceField = matLower === 'forcefield';
      const baseAlpha = 1 - Math.max(0, Math.min(1, inst.transparency || 0));
      const alpha = isForceField ? Math.min(baseAlpha, 0.42) : baseAlpha;
      const isSel = inst.id === selectedId || selectedIds.has(inst.id);
      if (inst.id === selectedId) selectedInst = inst;
      if (isSel) selectedInsts.push(inst);
      // Even fully transparent (Transparency = 1) selected parts keep their wireframe & gizmo
      if (alpha <= 0.01) continue;
      const isOpaque = alpha >= 0.99;
      const isHov = showHover && inst.id === hoveredId && !isSel;
      const isBase = isBaseplate(inst);
      const hx = Math.max(0.1, (inst.size.x || 1) * 0.5);
      const hy = Math.max(0.1, (inst.size.y || 1) * 0.5);
      const hz = Math.max(0.1, (inst.size.z || 1) * 0.5);
      const matReflBoost =
        matLower === 'glass' || matLower === 'ice'
          ? 0.28
          : matLower === 'metal' || matLower === 'foil' || matLower === 'diamondplate'
            ? 0.22
            : 0;
      const refl = Math.max(0, Math.min(1, Math.max(inst.reflectance || 0, matReflBoost)));
      const cat = CLASS_TO_CATEGORY.get(cls) || 'Uncategorized';
      if (!uiVisibility && cat === 'GUI') continue;
      const catColor = CATEGORY_COLORS[cat] || '#768390';

      ctx.globalAlpha = alpha;
      const partShape = resolvePartShape(inst);

      // Sphere / Ball (or Part with Shape = Ball)
      if (partShape === 'Ball') {
        if (!wireframeRendering) drawProjectedShadow(inst, hx, hy, hz, alpha);
        const c = project(inst.cf);
        if (!c) continue;
        const rad = cam.ortho
          ? Math.max(4, Math.max(hx, hy, hz) * orthoScale)
          : Math.max(4, (Math.max(hx, hy, hz) * focal) / Math.max(0.25, c.depth));
        ctx.beginPath();
        ctx.arc(c.x, c.y, rad, 0, Math.PI * 2);
        if (!wireframeRendering) {
          if (isNeon) {
            ctx.fillStyle = shadeRgb(col.r, col.g, col.b, 1.18);
          } else {
            const grad = ctx.createRadialGradient(c.x - rad * 0.3, c.y - rad * 0.3, rad * 0.1, c.x, c.y, rad);
            grad.addColorStop(0, shadeSurface(col, 1.3, refl, { x: 0, y: 1, z: 0 }));
            grad.addColorStop(0.7, shadeSurface(col, 0.95, refl, { x: 0, y: 0.4, z: 0 }));
            grad.addColorStop(1, shadeSurface(col, 0.52, refl, { x: 0, y: -0.5, z: 0 }));
            ctx.fillStyle = grad;
          }
          ctx.fill();
        }
        if (wireframeRendering || isSel || isHov || isForceField || isNeon) {
          ctx.strokeStyle = isSel
            ? '#008bea'
            : isHov
              ? '#38bdf8'
              : shadeRgb(col.r, col.g, col.b, wireframeRendering ? 1.1 : 1.28);
          ctx.lineWidth = isSel ? 2 : isHov ? 1.5 : 1.1;
          ctx.stroke();
        }
        picked.push({ id: inst.id, minX: c.x - rad, minY: c.y - rad, maxX: c.x + rad, maxY: c.y + rad, depth: c.depth, isBase: false, locked: Boolean(inst.locked) });
        continue;
      }

      // True 3D Capsule (Enum.PartType.Capsule, Roblox Studio 0.751)
      if (partShape === 'Capsule') {
        if (!wireframeRendering) drawProjectedShadow(inst, hx, hy, hz, alpha);
        const segs = 12;
        const capR = Math.min(hx, hz, hy);
        const cylHalf = Math.max(0, hy - capR);
        const latLevels = [
          { y: -cylHalf - capR, r: 0, ny: -1, nr: 0 },
          { y: -cylHalf - capR * 0.707, r: 0.707, ny: -0.707, nr: 0.707 },
          { y: -cylHalf, r: 1, ny: 0, nr: 1 },
          { y: +cylHalf, r: 1, ny: 0, nr: 1 },
          { y: +cylHalf + capR * 0.707, r: 0.707, ny: 0.707, nr: 0.707 },
          { y: +cylHalf + capR, r: 0, ny: 1, nr: 0 },
        ];
        const ringsWorld: Vec3[][] = [];
        const ringsCam: Vec3[][] = [];
        for (const lv of latLevels) {
          const rw: Vec3[] = [];
          const rc: Vec3[] = [];
          for (let i = 0; i < segs; i++) {
            const ang = (i / segs) * Math.PI * 2;
            const off = rotateVecByEuler(
              { x: Math.cos(ang) * hx * lv.r, y: lv.y, z: Math.sin(ang) * hz * lv.r },
              inst.rotation,
            );
            const wp: Vec3 = { x: inst.cf.x + off.x, y: inst.cf.y + off.y, z: inst.cf.z + off.z };
            rw.push(wp);
            rc.push(toCam(wp));
          }
          ringsWorld.push(rw);
          ringsCam.push(rc);
        }
        const capFaces: { n: Vec3; clipped: Vec3[]; d: number }[] = [];
        for (let l = 0; l < latLevels.length - 1; l++) {
          const a = latLevels[l];
          const b = latLevels[l + 1];
          if (Math.abs(a.y - b.y) < 1e-4 && Math.abs(a.r - b.r) < 1e-4) continue;
          const midNy = (a.ny + b.ny) * 0.5;
          const midNr = (a.nr + b.nr) * 0.5;
          for (let i = 0; i < segs; i++) {
            const ni = (i + 1) % segs;
            const midAng = ((i + 0.5) / segs) * Math.PI * 2;
            const wn = rotateVecByEuler(
              norm3({ x: Math.cos(midAng) * midNr, y: midNy, z: Math.sin(midAng) * midNr }),
              inst.rotation,
            );
            const fc: Vec3 = {
              x: (ringsWorld[l][i].x + ringsWorld[l][ni].x + ringsWorld[l + 1][i].x + ringsWorld[l + 1][ni].x) * 0.25,
              y: (ringsWorld[l][i].y + ringsWorld[l][ni].y + ringsWorld[l + 1][i].y + ringsWorld[l + 1][ni].y) * 0.25,
              z: (ringsWorld[l][i].z + ringsWorld[l][ni].z + ringsWorld[l + 1][i].z + ringsWorld[l + 1][ni].z) * 0.25,
            };
            if (isOpaque && !wireframeRendering && !isFaceFrontFacing(wn, fc)) continue;
            const poly =
              a.r === 0
                ? [ringsCam[l][0], ringsCam[l + 1][ni], ringsCam[l + 1][i]]
                : b.r === 0
                  ? [ringsCam[l][i], ringsCam[l][ni], ringsCam[l + 1][0]]
                  : [ringsCam[l][i], ringsCam[l][ni], ringsCam[l + 1][ni], ringsCam[l + 1][i]];
            const clipped = cam.ortho ? poly : clipPolyNear(poly);
            if (clipped.length < 3) continue;
            capFaces.push({ n: wn, clipped, d: clipped.reduce((s, v) => s + v.z, 0) / clipped.length });
          }
        }
        capFaces.sort((x, y) => y.d - x.d);
        let minX = Infinity, minY = Infinity, maxX = -Infinity, maxY = -Infinity;
        for (const f of capFaces) {
          const light = isNeon ? 1.18 : 0.52 + Math.max(0, dot3(f.n, sun)) * 0.56;
          ctx.beginPath();
          const pts = f.clipped.map(projectCam);
          ctx.moveTo(pts[0].x, pts[0].y);
          for (let i = 1; i < pts.length; i++) ctx.lineTo(pts[i].x, pts[i].y);
          ctx.closePath();
          if (!wireframeRendering) {
            ctx.fillStyle = shadeSurface(col, light, isNeon ? 0 : refl, f.n);
            ctx.fill();
          }
          if (wireframeRendering || isSel || isHov || isForceField) {
            ctx.strokeStyle = isSel ? '#008bea' : isHov ? '#38bdf8' : shadeRgb(col.r, col.g, col.b, wireframeRendering ? 1.05 : 1.3);
            ctx.lineWidth = wireframeRendering ? 0.9 : 1.2;
            ctx.stroke();
          }
          for (const s of pts) {
            if (s.x < minX) minX = s.x;
            if (s.y < minY) minY = s.y;
            if (s.x > maxX) maxX = s.x;
            if (s.y > maxY) maxY = s.y;
          }
        }
        if (minX < maxX && minY < maxY) {
          picked.push({ id: inst.id, minX, minY, maxX, maxY, depth: toCam(inst.cf).z, isBase: false, locked: Boolean(inst.locked) });
        }
        continue;
      }

      // True 12-sided 3D Cylinder (or Part with Shape = Cylinder)
      if (partShape === 'Cylinder') {
        if (!wireframeRendering) drawProjectedShadow(inst, hx, hy, hz, alpha);
        const segs = 12;
        const botRing: Vec3[] = [];
        const topRing: Vec3[] = [];
        for (let i = 0; i < segs; i++) {
          const ang = (i / segs) * Math.PI * 2;
          const lx = Math.cos(ang) * hx;
          const lz = Math.sin(ang) * hz;
          const bOff = rotateVecByEuler({ x: lx, y: -hy, z: lz }, inst.rotation);
          const tOff = rotateVecByEuler({ x: lx, y: +hy, z: lz }, inst.rotation);
          botRing.push({ x: inst.cf.x + bOff.x, y: inst.cf.y + bOff.y, z: inst.cf.z + bOff.z });
          topRing.push({ x: inst.cf.x + tOff.x, y: inst.cf.y + tOff.y, z: inst.cf.z + tOff.z });
        }
        const botCam = botRing.map(toCam);
        const topCam = topRing.map(toCam);
        const cylFaces: { n: Vec3; clipped: Vec3[]; d: number; isCap: boolean }[] = [];

        // Side quads
        for (let i = 0; i < segs; i++) {
          const ni = (i + 1) % segs;
          const midAng = ((i + 0.5) / segs) * Math.PI * 2;
          const wn = rotateVecByEuler({ x: Math.cos(midAng), y: 0, z: Math.sin(midAng) }, inst.rotation);
          const fc: Vec3 = {
            x: (botRing[i].x + botRing[ni].x + topRing[i].x + topRing[ni].x) * 0.25,
            y: (botRing[i].y + botRing[ni].y + topRing[i].y + topRing[ni].y) * 0.25,
            z: (botRing[i].z + botRing[ni].z + topRing[i].z + topRing[ni].z) * 0.25,
          };
          if (isOpaque && !wireframeRendering && !isFaceFrontFacing(wn, fc)) continue;
          const poly = [botCam[i], botCam[ni], topCam[ni], topCam[i]];
          const clipped = cam.ortho ? poly : clipPolyNear(poly);
          if (clipped.length < 3) continue;
          cylFaces.push({ n: wn, clipped, d: clipped.reduce((s, v) => s + v.z, 0) / clipped.length, isCap: false });
        }
        // Top & bottom caps
        const topN = rotateVecByEuler({ x: 0, y: 1, z: 0 }, inst.rotation);
        const topOff = rotateVecByEuler({ x: 0, y: hy, z: 0 }, inst.rotation);
        const topCenter: Vec3 = { x: inst.cf.x + topOff.x, y: inst.cf.y + topOff.y, z: inst.cf.z + topOff.z };
        if (!isOpaque || wireframeRendering || isFaceFrontFacing(topN, topCenter)) {
          const clipped = cam.ortho ? topCam : clipPolyNear(topCam);
          if (clipped.length >= 3) {
            cylFaces.push({ n: topN, clipped, d: clipped.reduce((s, v) => s + v.z, 0) / clipped.length, isCap: true });
          }
        }
        const botN = rotateVecByEuler({ x: 0, y: -1, z: 0 }, inst.rotation);
        const botCenter: Vec3 = { x: inst.cf.x - topOff.x, y: inst.cf.y - topOff.y, z: inst.cf.z - topOff.z };
        if (!isOpaque || wireframeRendering || isFaceFrontFacing(botN, botCenter)) {
          const clipped = cam.ortho ? botCam : clipPolyNear(botCam);
          if (clipped.length >= 3) {
            cylFaces.push({ n: botN, clipped, d: clipped.reduce((s, v) => s + v.z, 0) / clipped.length, isCap: true });
          }
        }
        cylFaces.sort((a, b) => b.d - a.d);

        let minX = Infinity, minY = Infinity, maxX = -Infinity, maxY = -Infinity;
        for (const f of cylFaces) {
          const light = isNeon ? 1.18 : 0.52 + Math.max(0, dot3(f.n, sun)) * 0.56;
          ctx.beginPath();
          const pts = f.clipped.map(projectCam);
          ctx.moveTo(pts[0].x, pts[0].y);
          for (let i = 1; i < pts.length; i++) ctx.lineTo(pts[i].x, pts[i].y);
          ctx.closePath();
          if (!wireframeRendering) {
            ctx.fillStyle = shadeSurface(col, light, isNeon ? 0 : refl, f.n);
            ctx.fill();
          }
          if (wireframeRendering || f.isCap || isSel || isHov || isForceField) {
            ctx.strokeStyle = isSel
              ? '#008bea'
              : isHov
                ? '#38bdf8'
                : wireframeRendering || isForceField
                  ? shadeRgb(col.r, col.g, col.b, wireframeRendering ? 1.05 : 1.3)
                  : 'rgba(0,0,0,0.18)';
            ctx.lineWidth = isSel ? 1.5 : wireframeRendering ? 0.9 : isForceField ? 1.1 : 0.75;
            ctx.stroke();
          }
          for (const s of pts) {
            if (s.x < minX) minX = s.x;
            if (s.y < minY) minY = s.y;
            if (s.x > maxX) maxX = s.x;
            if (s.y > maxY) maxY = s.y;
          }
        }
        if (minX < maxX && minY < maxY) {
          picked.push({ id: inst.id, minX, minY, maxX, maxY, depth: toCam(inst.cf).z, isBase: false, locked: Boolean(inst.locked) });
        }
        continue;
      }

      // Box / Wedge / CornerWedge / SpawnLocation / Seat / VehicleSeat / MeshPart / Terrain
      if (
        BOX_PART_CLASSES.has(cls) ||
        WEDGE_CLASSES.has(cls) ||
        MESH_CLASSES.has(cls) ||
        TERRAIN_CLASSES.has(cls) ||
        cls === 'SpawnLocation' ||
        SEAT_CLASSES.has(cls)
      ) {
        if (!wireframeRendering) drawProjectedShadow(inst, hx, hy, hz, alpha);
        const verts = makeBoxVerts(inst.cf, hx, hy, hz, inst.rotation);
        const camVerts = verts.map(toCam);
        const faceList =
          partShape === 'CornerWedge'
            ? CORNER_WEDGE_FACES
            : partShape === 'Wedge'
              ? WEDGE_FACES
              : BOX_FACES;
        const sortedFaces = faceList
          .map((f) => {
            const wn = rotateVecByEuler(f.n, inst.rotation);
            if (isOpaque && !wireframeRendering) {
              let cx = 0, cy = 0, cz = 0;
              for (const i of f.idx) {
                cx += verts[i].x;
                cy += verts[i].y;
                cz += verts[i].z;
              }
              const invLen = 1 / f.idx.length;
              if (!isFaceFrontFacing(wn, { x: cx * invLen, y: cy * invLen, z: cz * invLen })) {
                return null;
              }
            }
            const clipped = cam.ortho ? f.idx.map((i) => camVerts[i]) : clipPolyNear(f.idx.map((i) => camVerts[i]));
            if (clipped.length < 3) return null;
            return { n: wn, clipped, d: clipped.reduce((s, v) => s + v.z, 0) / clipped.length };
          })
          .filter((x): x is { n: Vec3; clipped: Vec3[]; d: number } => x !== null)
          .sort((a, b) => b.d - a.d);

        let minX = Infinity, minY = Infinity, maxX = -Infinity, maxY = -Infinity;
        for (const f of sortedFaces) {
          const light = isNeon
            ? 1.18
            : isBase
              ? 0.62 + Math.max(0, dot3(f.n, sun)) * 0.42
              : 0.52 + Math.max(0, dot3(f.n, sun)) * 0.56;
          ctx.beginPath();
          const pts = f.clipped.map(projectCam);
          ctx.moveTo(pts[0].x, pts[0].y);
          for (let i = 1; i < pts.length; i++) ctx.lineTo(pts[i].x, pts[i].y);
          ctx.closePath();
          if (!wireframeRendering) {
            ctx.fillStyle = shadeSurface(col, light, isBase || isNeon ? 0 : refl, f.n);
            ctx.fill();
          }
          ctx.strokeStyle = isSel
            ? '#008bea'
            : isHov
              ? '#38bdf8'
              : wireframeRendering
                ? shadeRgb(col.r, col.g, col.b, 1.05)
                : isForceField
                  ? shadeRgb(col.r, col.g, col.b, 1.3)
                  : isNeon
                    ? shadeRgb(col.r, col.g, col.b, 1.25)
                    : isBase
                      ? 'rgba(0,0,0,0.08)'
                      : 'rgba(0,0,0,0.18)';
          ctx.lineWidth = isSel ? 1.7 : isHov ? 1.4 : wireframeRendering ? 1 : isForceField ? 1.2 : 0.7;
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
          drawGridOnPlane(inst.cf.y + hy + 0.02, inst.cf.x - hx, inst.cf.x + hx, inst.cf.z - hz, inst.cf.z + hz, gridStep);
        }

        // Studs on Part (Block shape only) / SpawnLocation / Seat / VehicleSeat
        const topNormal = rotateVecByEuler({ x: 0, y: 1, z: 0 }, inst.rotation);
        const topLight = isNeon
          ? 1.18
          : isBase
            ? 0.62 + Math.max(0, dot3(topNormal, sun)) * 0.42
            : 0.52 + Math.max(0, dot3(topNormal, sun)) * 0.56;
        const topSurfLower = typeof inst.topSurface === 'string' ? inst.topSurface.toLowerCase() : '';
        const allowStudsMat =
          gridMaterial
            ? true
            : topSurfLower === 'studs' || topSurfLower === 'universal'
              ? true
              : topSurfLower
                ? false
                : isBase || !matLower || matLower === 'plastic';
        if (
          !wireframeRendering &&
          allowStudsMat &&
          ((cls === 'Part' && (!partShape || partShape === 'Block')) ||
            cls === 'SpawnLocation' ||
            SEAT_CLASSES.has(cls))
        ) {
          drawPartStuds(inst, col, isBase, topLight);
        }

        // Class-specific overlays
        if (cls === 'SpawnLocation') {
          const topOff = rotateVecByEuler({ x: 0, y: hy + 0.05, z: 0 }, inst.rotation);
          const sc = project({ x: inst.cf.x + topOff.x, y: inst.cf.y + topOff.y, z: inst.cf.z + topOff.z });
          if (sc) {
            const rr = cam.ortho ? Math.max(4, Math.min(hx, hz) * orthoScale * 0.55) : Math.max(5, 18 / (sc.depth * 0.08 + 0.6));
            ctx.strokeStyle = 'rgba(255,255,255,0.88)';
            ctx.lineWidth = 2;
            ctx.beginPath();
            ctx.arc(sc.x, sc.y, rr, 0, Math.PI * 2);
            ctx.stroke();
          }
        } else if (SEAT_CLASSES.has(cls)) {
          const topOff = rotateVecByEuler({ x: 0, y: hy + 0.4, z: 0 }, inst.rotation);
          const sc = project({ x: inst.cf.x + topOff.x, y: inst.cf.y + topOff.y, z: inst.cf.z + topOff.z });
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
          picked.push({ id: inst.id, minX, minY, maxX, maxY, depth: toCam(inst.cf).z, isBase, locked: Boolean(inst.locked) });
        }
        continue;
      }

      // Model / Folder / WorldModel dashed volume outline + label
      if (VOLUME_CLASSES.has(cls)) {
        const verts = makeBoxVerts(inst.cf, hx, hy, hz, inst.rotation);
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
        const volTopOff = rotateVecByEuler({ x: 0, y: hy + 0.6, z: 0 }, inst.rotation);
        const lc = project({ x: inst.cf.x + volTopOff.x, y: inst.cf.y + volTopOff.y, z: inst.cf.z + volTopOff.z });
        if (lc) {
          const b = drawLabelBadge(ctx, lc.x, lc.y, `${cls}: ${inst.name}`, catColor, isSel, isHov);
          picked.push({ id: inst.id, minX: b.minX, minY: b.minY, maxX: b.maxX, maxY: b.maxY, depth: lc.depth, isBase: false, locked: Boolean(inst.locked) });
        }
        continue;
      }

      // Decal / Texture / SurfaceAppearance quad plane (near-plane clipped)
      if (DECAL_CLASSES.has(cls)) {
        const verts = makeBoxVerts(inst.cf, hx, 0.05, hz, inst.rotation);
        const quadCam = [toCam(verts[3]), toCam(verts[2]), toCam(verts[6]), toCam(verts[7])];
        const clipped = cam.ortho ? quadCam : clipPolyNear(quadCam);
        if (clipped.length >= 3) {
          const pts = clipped.map(projectCam);
          ctx.fillStyle = 'rgba(199, 137, 58, 0.32)';
          ctx.strokeStyle = isSel ? '#008bea' : isHov ? '#38bdf8' : '#c7893a';
          ctx.lineWidth = isSel ? 2 : 1.3;
          ctx.beginPath();
          ctx.moveTo(pts[0].x, pts[0].y);
          for (let i = 1; i < pts.length; i++) ctx.lineTo(pts[i].x, pts[i].y);
          ctx.closePath();
          ctx.fill();
          ctx.stroke();
        }
        const decTopOff = rotateVecByEuler({ x: 0, y: 0.35, z: 0 }, inst.rotation);
        const lc = project({ x: inst.cf.x + decTopOff.x, y: inst.cf.y + decTopOff.y, z: inst.cf.z + decTopOff.z });
        if (lc) {
          const b = drawLabelBadge(ctx, lc.x, lc.y, `${cls}: ${inst.name}`, '#c7893a', isSel, isHov);
          picked.push({ id: inst.id, minX: b.minX, minY: b.minY, maxX: b.maxX, maxY: b.maxY, depth: lc.depth, isBase: false, locked: Boolean(inst.locked) });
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
          picked.push({ id: inst.id, minX: b.minX, minY: b.minY - 14, maxX: b.maxX, maxY: b.maxY, depth: lc.depth, isBase: false, locked: Boolean(inst.locked) });
        }
        continue;
      }

      // Lights halo (honors custom Light.Color when provided)
      if (LIGHT_CLASSES.has(cls)) {
        const lc = project(inst.cf);
        if (lc) {
          const lr = inst.color ? Math.max(0, Math.min(255, Math.round(inst.color.r))) : 255;
          const lg = inst.color ? Math.max(0, Math.min(255, Math.round(inst.color.g))) : 224;
          const lb = inst.color ? Math.max(0, Math.min(255, Math.round(inst.color.b))) : 102;
          const glow = ctx.createRadialGradient(lc.x, lc.y, 2, lc.x, lc.y, 22);
          glow.addColorStop(0, `rgba(${lr}, ${lg}, ${lb}, 0.92)`);
          glow.addColorStop(1, `rgba(${lr}, ${lg}, ${lb}, 0)`);
          ctx.fillStyle = glow;
          ctx.beginPath();
          ctx.arc(lc.x, lc.y, 22, 0, Math.PI * 2);
          ctx.fill();
          const b = drawLabelBadge(ctx, lc.x, lc.y + 14, `${cls}: ${inst.name}`, `rgb(${lr},${lg},${lb})`, isSel, isHov);
          picked.push({ id: inst.id, minX: b.minX, minY: Math.min(b.minY, lc.y - 14), maxX: b.maxX, maxY: b.maxY, depth: lc.depth, isBase: false, locked: Boolean(inst.locked) });
        }
        continue;
      }

      // Sound / AudioPlayer / AudioEmitter speaker-wave glyph
      if (SOUND_GLYPH_CLASSES.has(cls)) {
        const lc = project(inst.cf);
        if (lc) {
          ctx.strokeStyle = isSel ? '#008bea' : '#2aa198';
          ctx.lineWidth = isSel ? 2 : 1.5;
          ctx.beginPath();
          ctx.arc(lc.x, lc.y, 4.5, 0, Math.PI * 2);
          ctx.stroke();
          ctx.beginPath();
          ctx.arc(lc.x, lc.y, 9, -Math.PI * 0.35, Math.PI * 0.35);
          ctx.stroke();
          ctx.beginPath();
          ctx.arc(lc.x, lc.y, 13, -Math.PI * 0.35, Math.PI * 0.35);
          ctx.stroke();
          const b = drawLabelBadge(ctx, lc.x, lc.y + 15, `${cls}: ${inst.name}`, '#2aa198', isSel, isHov);
          picked.push({ id: inst.id, minX: b.minX, minY: Math.min(b.minY, lc.y - 10), maxX: b.maxX, maxY: b.maxY, depth: lc.depth, isBase: false, locked: Boolean(inst.locked) });
        }
        continue;
      }

      // ParticleEmitter / Fire / Smoke / Sparkles / Explosion burst glyph
      if (EFFECT_GLYPH_CLASSES.has(cls)) {
        const lc = project(inst.cf);
        if (lc) {
          const efCol = inst.color
            ? `rgb(${Math.round(inst.color.r)},${Math.round(inst.color.g)},${Math.round(inst.color.b)})`
            : '#e06c4d';
          ctx.strokeStyle = isSel ? '#008bea' : efCol;
          ctx.lineWidth = isSel ? 2 : 1.4;
          ctx.beginPath();
          for (let i = 0; i < 6; i++) {
            const a = (i / 6) * Math.PI * 2;
            ctx.moveTo(lc.x + Math.cos(a) * 3, lc.y + Math.sin(a) * 3);
            ctx.lineTo(lc.x + Math.cos(a) * 9, lc.y + Math.sin(a) * 9);
          }
          ctx.stroke();
          const b = drawLabelBadge(ctx, lc.x, lc.y + 15, `${cls}: ${inst.name}`, efCol, isSel, isHov);
          picked.push({ id: inst.id, minX: b.minX, minY: Math.min(b.minY, lc.y - 10), maxX: b.maxX, maxY: b.maxY, depth: lc.depth, isBase: false, locked: Boolean(inst.locked) });
        }
        continue;
      }

      // Attachment green sphere + crosshair glyph (matches Roblox Studio Attachment adornee)
      if (cls === 'Attachment') {
        const lc = project(inst.cf);
        if (lc) {
          const aRad = 6 * constraintGizmoScale;
          const aArm = 10 * constraintGizmoScale;
          ctx.strokeStyle = isSel ? '#008bea' : '#22c55e';
          ctx.lineWidth = isSel ? 2 : 1.5;
          ctx.beginPath();
          ctx.arc(lc.x, lc.y, aRad, 0, Math.PI * 2);
          ctx.moveTo(lc.x - aArm, lc.y);
          ctx.lineTo(lc.x + aArm, lc.y);
          ctx.moveTo(lc.x, lc.y - aArm);
          ctx.lineTo(lc.x, lc.y + aArm);
          ctx.stroke();
          const b = drawLabelBadge(ctx, lc.x, lc.y + 14, `Attachment: ${inst.name}`, '#22c55e', isSel, isHov);
          picked.push({ id: inst.id, minX: b.minX, minY: Math.min(b.minY, lc.y - aArm), maxX: b.maxX, maxY: b.maxY, depth: lc.depth, isBase: false, locked: Boolean(inst.locked) });
        }
        continue;
      }

      // SelectionBox / Highlight 3D adornee wireframe
      if (cls === 'SelectionBox' || cls === 'Highlight') {
        const verts = makeBoxVerts(inst.cf, hx, hy, hz, inst.rotation);
        const adCol = inst.color
          ? `rgb(${Math.round(inst.color.r)},${Math.round(inst.color.g)},${Math.round(inst.color.b)})`
          : cls === 'Highlight'
            ? '#ff5577'
            : '#00a2ff';
        ctx.strokeStyle = isSel ? '#008bea' : adCol;
        ctx.lineWidth = cls === 'Highlight' ? 2.2 : 1.8;
        ctx.beginPath();
        for (const [ia, ib] of BOX_EDGES) {
          const s = segToScreen(verts[ia], verts[ib]);
          if (s) {
            ctx.moveTo(s[0].x, s[0].y);
            ctx.lineTo(s[1].x, s[1].y);
          }
        }
        ctx.stroke();
        const adTopOff = rotateVecByEuler({ x: 0, y: hy + 0.5, z: 0 }, inst.rotation);
        const lc = project({ x: inst.cf.x + adTopOff.x, y: inst.cf.y + adTopOff.y, z: inst.cf.z + adTopOff.z });
        if (lc) {
          const b = drawLabelBadge(ctx, lc.x, lc.y, `${cls}: ${inst.name}`, adCol, isSel, isHov);
          picked.push({ id: inst.id, minX: b.minX, minY: b.minY, maxX: b.maxX, maxY: b.maxY, depth: lc.depth, isBase: false, locked: Boolean(inst.locked) });
        }
        continue;
      }

      // SelectionSphere 3D adornee circle
      if (cls === 'SelectionSphere') {
        const c = project(inst.cf);
        if (c) {
          const rad = cam.ortho
            ? Math.max(6, Math.max(hx, hy, hz) * orthoScale)
            : Math.max(6, (Math.max(hx, hy, hz) * focal) / Math.max(0.25, c.depth));
          const adCol = inst.color
            ? `rgb(${Math.round(inst.color.r)},${Math.round(inst.color.g)},${Math.round(inst.color.b)})`
            : '#00a2ff';
          ctx.strokeStyle = isSel ? '#008bea' : adCol;
          ctx.lineWidth = 1.8;
          ctx.beginPath();
          ctx.arc(c.x, c.y, rad, 0, Math.PI * 2);
          ctx.stroke();
          const b = drawLabelBadge(ctx, c.x, c.y + rad + 10, `SelectionSphere: ${inst.name}`, adCol, isSel, isHov);
          picked.push({ id: inst.id, minX: Math.min(b.minX, c.x - rad), minY: c.y - rad, maxX: Math.max(b.maxX, c.x + rad), maxY: b.maxY, depth: c.depth, isBase: false, locked: Boolean(inst.locked) });
        }
        continue;
      }

      // Camera frustum wireframe (honors inst.rotation)
      if (cls === 'Camera') {
        const p0 = inst.cf;
        const localTips: Vec3[] = [
          { x: -1.2, y: 0.8, z: -2.4 },
          { x: 1.2, y: 0.8, z: -2.4 },
          { x: 1.2, y: -0.8, z: -2.4 },
          { x: -1.2, y: -0.8, z: -2.4 },
        ];
        const tip = localTips.map((v) => {
          const r = rotateVecByEuler(v, inst.rotation);
          return { x: p0.x + r.x, y: p0.y + r.y, z: p0.z + r.z };
        });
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
          picked.push({ id: inst.id, minX: b.minX, minY: b.minY, maxX: b.maxX, maxY: b.maxY, depth: lc.depth, isBase: false, locked: Boolean(inst.locked) });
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
        picked.push({ id: inst.id, minX: b.minX, minY: lc.y - 12, maxX: b.maxX, maxY: b.maxY, depth: lc.depth, isBase: false, locked: Boolean(inst.locked) });
      }
    }

    if (!drewBaseGrid) {
      drawGridOnPlane(0.02, -128, 128, -128, 128, gridStep);
    }

    // Optional Show Bounding Boxes overlay (matches Studio View > Show Bounding Boxes)
    if (showBoundingBoxes) {
      ctx.save();
      ctx.strokeStyle = theme === 'dark' ? 'rgba(56, 189, 248, 0.55)' : 'rgba(2, 132, 199, 0.5)';
      ctx.lineWidth = 1;
      ctx.setLineDash([3, 3]);
      ctx.beginPath();
      for (const it of sorted) {
        if (isBaseplate(it)) continue;
        const bVerts = makeBoxVerts(it.cf, (it.size.x || 1) * 0.5, (it.size.y || 1) * 0.5, (it.size.z || 1) * 0.5, it.rotation);
        for (const [ia, ib] of BOX_EDGES) {
          const s = segToScreen(bVerts[ia], bVerts[ib]);
          if (s) {
            ctx.moveTo(s[0].x, s[0].y);
            ctx.lineTo(s[1].x, s[1].y);
          }
        }
      }
      ctx.stroke();
      ctx.restore();
    }

    // Optional Weld & Constraint visual link overlays (matches Studio View > Show Welds / Show Constraint Details)
    if (showWelds || showConstraintDetails) {
      const byId = new Map<number, StudioSceneInstance>();
      for (const it of scene.instances) byId.set(it.id, it);
      ctx.save();
      for (const it of scene.instances) {
        const isWeld = WELD_CLASSES.has(it.className);
        const isConstr = CONSTRAINT_CLASSES.has(it.className);
        if ((isWeld && !showWelds) || (isConstr && !showConstraintDetails) || (!isWeld && !isConstr)) continue;
        if (typeof it.part0Id !== 'number' || typeof it.part1Id !== 'number') continue;
        const p0 = byId.get(it.part0Id);
        const p1 = byId.get(it.part1Id);
        if (!p0 || !p1) continue;
        const seg = segToScreen(p0.cf, p1.cf);
        if (!seg) continue;
        ctx.strokeStyle = isWeld ? '#f97316' : '#eab308';
        ctx.lineWidth = 2;
        ctx.setLineDash(isWeld ? [] : [5, 3]);
        ctx.beginPath();
        ctx.moveTo(seg[0].x, seg[0].y);
        ctx.lineTo(seg[1].x, seg[1].y);
        ctx.stroke();
      }
      ctx.restore();
    }

    // Optional Global Wind direction indicator overlay (matches Studio View > Global Wind)
    if (showGlobalWind) {
      const wRaw = api.state?.globalWind as Partial<Vec3> | undefined;
      const wx = typeof wRaw?.x === 'number' && Number.isFinite(wRaw.x) ? wRaw.x : 8;
      const wy = typeof wRaw?.y === 'number' && Number.isFinite(wRaw.y) ? wRaw.y : 0;
      const wz = typeof wRaw?.z === 'number' && Number.isFinite(wRaw.z) ? wRaw.z : 2;
      const wLen = Math.hypot(wx, wy, wz);
      if (wLen > 0.01) {
        const sLen = Math.max(3, Math.min(18, wLen));
        const origin: Vec3 = { x: cam.target.x, y: cam.target.y + 6, z: cam.target.z };
        const windEnd: Vec3 = {
          x: origin.x + (wx / wLen) * sLen,
          y: origin.y + (wy / wLen) * sLen,
          z: origin.z + (wz / wLen) * sLen,
        };
        const seg = segToScreen(origin, windEnd);
        if (seg) {
          ctx.save();
          ctx.strokeStyle = '#38bdf8';
          ctx.lineWidth = 2.4;
          ctx.setLineDash([6, 3]);
          ctx.beginPath();
          ctx.moveTo(seg[0].x, seg[0].y);
          ctx.lineTo(seg[1].x, seg[1].y);
          ctx.stroke();
          ctx.setLineDash([]);
          ctx.fillStyle = '#38bdf8';
          ctx.beginPath();
          ctx.arc(seg[1].x, seg[1].y, 3.5, 0, Math.PI * 2);
          ctx.fill();
          ctx.restore();
        }
      }
    }

    ctx.globalAlpha = 1;
    lastPicked = picked;

    // Selection wireframes (all selected instances) + 3D transform gizmo (primary selected)
    const gizmoHits: GizmoHandleHit[] = [];
    for (const sp of selectedInsts) {
      const shx = Math.max(0.2, (sp.size.x || 1) * 0.5);
      const shy = Math.max(0.2, (sp.size.y || 1) * 0.5);
      const shz = Math.max(0.2, (sp.size.z || 1) * 0.5);
      const boxVerts = makeBoxVerts(sp.cf, shx, shy, shz, sp.rotation);
      ctx.strokeStyle = sp.id === selectedId ? '#00a2ff' : 'rgba(0, 162, 255, 0.72)';
      ctx.lineWidth = sp.id === selectedId ? 1.6 : 1.2;
      ctx.beginPath();
      for (const [ia, ib] of BOX_EDGES) {
        const s = segToScreen(boxVerts[ia], boxVerts[ib]);
        if (s) {
          ctx.moveTo(s[0].x, s[0].y);
          ctx.lineTo(s[1].x, s[1].y);
        }
      }
      ctx.stroke();
    }
    if (!selectedInst && selectedInsts.length > 0) {
      selectedInst = selectedInsts[0];
    }
    if (selectedInst) {
      const sp = selectedInst;
      const shx = Math.max(0.2, (sp.size.x || 1) * 0.5);
      const shy = Math.max(0.2, (sp.size.y || 1) * 0.5);
      const shz = Math.max(0.2, (sp.size.z || 1) * 0.5);
      const pivotOffWorld = sp.pivotOffset ? rotateVecByEuler(sp.pivotOffset, sp.rotation) : { x: 0, y: 0, z: 0 };
      const pivotWorld: Vec3 = {
        x: sp.cf.x + pivotOffWorld.x,
        y: sp.cf.y + pivotOffWorld.y,
        z: sp.cf.z + pivotOffWorld.z,
      };
      if (showPivotIndicator || editPivot || sp.pivotOffset) {
        const pp = project(pivotWorld);
        if (pp) {
          const rad = editPivot ? 8 : 6;
          ctx.save();
          ctx.fillStyle = editPivot ? '#ff9500' : 'rgba(255, 149, 0, 0.85)';
          ctx.strokeStyle = '#ffffff';
          ctx.lineWidth = editPivot ? 2 : 1.4;
          ctx.beginPath();
          ctx.moveTo(pp.x, pp.y - rad);
          ctx.lineTo(pp.x + rad, pp.y);
          ctx.lineTo(pp.x, pp.y + rad);
          ctx.lineTo(pp.x - rad, pp.y);
          ctx.closePath();
          ctx.fill();
          ctx.stroke();
          ctx.restore();
        }
      }

      // Do not render interactive transform gizmos on locked instances (matches Roblox Studio Lock tool)
      if (gizmoTool > 0 && !sp.locked) {
        const centerWorld = pivotWorld;
        const dist = Math.max(2, Math.hypot(sp.cf.x - basis.pos.x, sp.cf.y - basis.pos.y, sp.cf.z - basis.pos.z));
        const arm = Math.max(2.6, dist * 0.16);
        // Scale always uses the part's local axes; Move/Rotate use local axes when localSpace is enabled
        const useLocal = gizmoTool === 2 || localSpace;
        const rotForGizmo = useLocal ? sp.rotation : undefined;
        const xAxis = rotateVecByEuler({ x: 1, y: 0, z: 0 }, rotForGizmo);
        const yAxis = rotateVecByEuler({ x: 0, y: 1, z: 0 }, rotForGizmo);
        const zAxis = rotateVecByEuler({ x: 0, y: 0, z: 1 }, rotForGizmo);
        const neg = (v: Vec3): Vec3 => ({ x: -v.x, y: -v.y, z: -v.z });
        const axes3d: { axis: 'x' | 'y' | 'z'; sign: 1 | -1; dir: Vec3; up: Vec3; right: Vec3; ext: number; color: string }[] = [
          { axis: 'x', sign: 1, dir: xAxis, up: yAxis, right: zAxis, ext: shx, color: '#e03c31' },
          { axis: 'x', sign: -1, dir: neg(xAxis), up: yAxis, right: neg(zAxis), ext: shx, color: '#e03c31' },
          { axis: 'y', sign: 1, dir: yAxis, up: zAxis, right: xAxis, ext: shy, color: '#3cb34a' },
          { axis: 'y', sign: -1, dir: neg(yAxis), up: neg(zAxis), right: xAxis, ext: shy, color: '#3cb34a' },
          { axis: 'z', sign: 1, dir: zAxis, up: yAxis, right: neg(xAxis), ext: shz, color: '#2b7de9' },
          { axis: 'z', sign: -1, dir: neg(zAxis), up: yAxis, right: xAxis, ext: shz, color: '#2b7de9' },
        ];

        if (gizmoTool === 1 || gizmoTool === 4) {
          // Move tool (or Transform combined): 6 world/local-space 3D shafts with shaded 8-sided 3D cones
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
            const hKey = `1:${a.axis}:${a.sign}`;
            const isActiveH =
              (activeGizmoHit && activeGizmoHit.tool === 1 && activeGizmoHit.axis === a.axis && activeGizmoHit.sign === a.sign) ||
              hoveredGizmoKey === hKey;
            const handleColor = isActiveH ? '#ffd43b' : a.color;
            const seg = segToScreen(baseStart, baseEnd);
            if (seg) {
              ctx.strokeStyle = handleColor;
              ctx.lineWidth = isActiveH ? 4 : 3;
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
            const [cr, cg, cb] = hexToRgb(handleColor);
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
        }
        if (gizmoTool === 2) {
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
            const hKey = `2:${a.axis}:${a.sign}`;
            const isActiveH =
              (activeGizmoHit && activeGizmoHit.tool === 2 && activeGizmoHit.axis === a.axis && activeGizmoHit.sign === a.sign) ||
              hoveredGizmoKey === hKey;
            const handleColor = isActiveH ? '#ffd43b' : a.color;
            const seg = segToScreen(start, ball);
            if (seg) {
              ctx.strokeStyle = handleColor;
              ctx.lineWidth = isActiveH ? 3 : 2;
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
            const [cr, cg, cb] = hexToRgb(handleColor);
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
        }
        if (gizmoTool === 3 || gizmoTool === 4) {
          // Rotate tool (or Transform combined): 3 true 3D circles (YZ red, XZ green, XY blue)
          const ringRad = Math.max(shx, shy, shz) + arm * 0.55;
          const centerDepth = toCam(centerWorld).z;
          const rings: { axis: 'x' | 'y' | 'z'; axisDir: Vec3; u: Vec3; v: Vec3; color: string }[] = [
            { axis: 'x', axisDir: xAxis, u: yAxis, v: zAxis, color: '#e03c31' },
            { axis: 'y', axisDir: yAxis, u: xAxis, v: zAxis, color: '#3cb34a' },
            { axis: 'z', axisDir: zAxis, u: xAxis, v: yAxis, color: '#2b7de9' },
          ];
          const segCount = 48;
          for (const r of rings) {
            const hKey = `3:${r.axis}:1`;
            const isActiveR =
              (activeGizmoHit && activeGizmoHit.tool === 3 && activeGizmoHit.axis === r.axis) ||
              hoveredGizmoKey === hKey;
            const ringColor = isActiveR ? '#ffd43b' : r.color;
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
              ctx.strokeStyle = ringColor;
              ctx.lineWidth = isActiveR ? (isFront ? 3.4 : 2.2) : isFront ? 2.6 : 1.6;
              ctx.beginPath();
              ctx.moveTo(seg[0].x, seg[0].y);
              ctx.lineTo(seg[1].x, seg[1].y);
              ctx.stroke();
              if (i % 6 === 0 && isFront) {
                gizmoHits.push({ tool: 3, axis: r.axis, sign: 1, px: seg[0].x, py: seg[0].y, rad: 12, dir: r.axisDir });
              }
            }
          }
          ctx.globalAlpha = 1;
        }
      }
    }
    lastGizmoHits = gizmoHits;

    if (showViewSelector) {
      drawAxisGizmo(basis);
    }

    if (dragKind === 'gizmo' && dragStartInst && !scene.instances.some((i) => i.id === dragStartInst!.id)) {
      pendingTransform = null;
      dragKind = 'none';
      activePointerId = null;
      activeGizmoHit = null;
      dragStartInst = null;
    }

    const vmOps = readLuauVmMetaCount();
    let dragHud = '';
    if (dragKind === 'gizmo' && activeGizmoHit && dragStartInst) {
      const ax = activeGizmoHit.axis.toUpperCase();
      if (activeGizmoHit.tool === 1) {
        dragHud = ` | Move ${ax} ${dragMoveDelta >= 0 ? '+' : ''}${dragMoveDelta.toFixed(2)}`;
      } else if (activeGizmoHit.tool === 2) {
        dragHud = ` | Scale ${ax} ${dragScaleDelta >= 0 ? '+' : ''}${dragScaleDelta.toFixed(2)}`;
      } else if (activeGizmoHit.tool === 3) {
        const deg = (dragRotApplied * 180) / Math.PI;
        dragHud = ` | Rot ${ax} ${deg >= 0 ? '+' : ''}${deg.toFixed(1)}°`;
      }
    }
    const snapBadge = api.state?.snapToGrid
      ? ` | SNAP ${typeof api.state?.moveSnap === 'number' && api.state.moveSnap > 0 ? api.state.moveSnap : 1}`
      : '';
    const wireBadge = wireframeRendering ? ' | WIRE' : '';
    const playBadge = playState === 'playing' ? ' | PLAY' : playState === 'paused' ? ' | PAUSED' : '';
    const nextHudText = `${cam.ortho ? 'ORTHO' : 'PERSP'} | ${localSpace ? 'LOCAL' : 'WORLD'}${snapBadge}${wireBadge}${playBadge} | dist ${cam.distance.toFixed(1)} | spd ${flySpeed.toFixed(0)} | ${scene.instances.length} inst (${classesRendered.size}/${REFLECTION_CLASS_COUNT} cls)${vmOps > 0 ? ` | vm:${vmOps}` : ''}${dragHud}`;
    if (nextHudText !== lastHudText) {
      hud.textContent = nextHudText;
      lastHudText = nextHudText;
    }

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
    // Check unlocked non-base instances first: nearest depth wins (smaller area breaks near ties)
    let best: PickedBound | null = null;
    let bestDepth = Infinity;
    let bestArea = Infinity;
    for (const b of lastPicked) {
      if (b.isBase || b.locked) continue;
      if (lx >= b.minX - 3 && lx <= b.maxX + 3 && ly >= b.minY - 3 && ly <= b.maxY + 3) {
        const area = Math.max(1, (b.maxX - b.minX) * (b.maxY - b.minY));
        const depthDiff = b.depth - bestDepth;
        if (depthDiff < -0.5 || (Math.abs(depthDiff) <= 0.5 && area < bestArea)) {
          best = b;
          bestDepth = b.depth;
          bestArea = area;
        }
      }
    }
    if (best) return best;
    for (const b of lastPicked) {
      if (b.isBase && !b.locked && lx >= b.minX && lx <= b.maxX && ly >= b.minY && ly <= b.maxY) {
        return b;
      }
    }
    return null;
  }

  function escapeHtml(raw: string): string {
    return raw.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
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
      const flags: string[] = [];
      if (inst.material) {
        flags.push(inst.materialVariant ? `${inst.material} (${inst.materialVariant})` : inst.material);
      } else if (inst.materialVariant) {
        flags.push(inst.materialVariant);
      }
      if (inst.anchored) flags.push('Anchored');
      if (inst.locked) flags.push('Locked');
      if (typeof inst.mass === 'number' && Number.isFinite(inst.mass) && inst.mass > 0) {
        flags.push(`${inst.mass.toFixed(1)}kg`);
      }
      if (Array.isArray(inst.tags) && inst.tags.length > 0) {
        flags.push(`#${inst.tags.slice(0, 2).join(', #')}${inst.tags.length > 2 ? '…' : ''}`);
      }
      const flagSuffix = flags.length > 0 ? ` | ${flags.join(', ')}` : '';
      hoverTip.innerHTML = `<div><strong>${escapeHtml(inst.name)}</strong><span class="sv-hover-cls">${escapeHtml(inst.className)}</span></div><div class="sv-hover-meta">${escapeHtml(cat)} | ${inst.size.x.toFixed(1)}x${inst.size.y.toFixed(1)}x${inst.size.z.toFixed(1)}${escapeHtml(flagSuffix)}</div>`;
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
    const nextGKey = gHit ? `${gHit.tool}:${gHit.axis}:${gHit.sign}` : '';
    if (nextGKey !== hoveredGizmoKey) {
      hoveredGizmoKey = nextGKey;
      needsDraw = true;
    }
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
    if (showHover) {
      updateHoverTip(lx, ly, newHov);
    } else if (lastHoverTipId !== -1) {
      hoverTip.hidden = true;
      lastHoverTipId = -1;
    }
    canvas.dataset.svCursor = cameraMode === 'explorer' ? 'default' : cameraMode;
  }

  function onPointerDown(ev: PointerEvent): void {
    const rect = getCanvasRect(true);
    const lx = ev.clientX - rect.left;
    const ly = ev.clientY - rect.top;
    if (ev.pointerType === 'touch') {
      activeTouches.set(ev.pointerId, { x: lx, y: ly });
      if (activeTouches.size === 2) {
        if (dragKind !== 'none') cancelActiveDrag(false);
        const pts = Array.from(activeTouches.values());
        lastPinchDist = Math.max(1, Math.hypot(pts[1].x - pts[0].x, pts[1].y - pts[0].y));
        lastPinchMidX = (pts[0].x + pts[1].x) * 0.5;
        lastPinchMidY = (pts[0].y + pts[1].y) * 0.5;
        return;
      }
      if (activeTouches.size > 2) return;
    }
    if (dragKind !== 'none' && activePointerId !== null && ev.pointerId !== activePointerId) {
      return;
    }
    activePointerId = ev.pointerId;
    dragStartX = lx;
    dragStartY = ly;
    dragLastX = lx;
    dragLastY = ly;
    dragMoved = false;
    dragButton = ev.button;
    dragAccum = 0;
    dragMoveDelta = 0;
    dragRotAccum = 0;
    dragRotApplied = 0;
    dragScaleDelta = 0;
    canvas.focus();

    if (ev.button === 1) {
      dragKind = 'pan';
    } else if (ev.button === 2) {
      dragKind = 'orbit';
    } else if (ev.button === 0) {
      if (ev.altKey || cameraMode === 'orbit') {
        dragKind = 'orbit';
      } else if (cameraMode === 'pan') {
        dragKind = 'pan';
      } else if (cameraMode === 'zoom') {
        dragKind = 'zoom';
      } else {
        const gHit = hitTestGizmo(lx, ly);
        const sel = safeGetScene().instances.find((i) => i.id === selectedId);
        if (gHit && sel && !sel.locked) {
          dragKind = 'gizmo';
          activeGizmoHit = gHit;
          dragStartInst = {
            ...sel,
            cf: { ...sel.cf },
            size: { ...sel.size },
            rotation: sel.rotation ? { ...sel.rotation } : { x: 0, y: 0, z: 0 },
          };
          if (gHit.tool === 3) {
            const basis = makeOrbitBasis(cam);
            const sz = syncCanvasSize();
            const pivOff = sel.pivotOffset ? rotateVecByEuler(sel.pivotOffset, sel.rotation) : { x: 0, y: 0, z: 0 };
            const rel = {
              x: sel.cf.x + pivOff.x - basis.pos.x,
              y: sel.cf.y + pivOff.y - basis.pos.y,
              z: sel.cf.z + pivOff.z - basis.pos.z,
            };
            const cxCam = dot3(rel, basis.right);
            const cyCam = dot3(rel, basis.up);
            const czCam = Math.max(NEAR_Z, dot3(rel, basis.forward));
            const focal = (sz.h * 0.5) / Math.max(0.12, Math.tan(cam.fovY * 0.5));
            const orthoScale = sz.h / Math.max(4, cam.distance * 1.15);
            dragCenterX = cam.ortho ? sz.w * 0.5 + cxCam * orthoScale : sz.w * 0.5 + (cxCam * focal) / czCam;
            dragCenterY = cam.ortho ? sz.h * 0.5 - cyCam * orthoScale : sz.h * 0.5 - (cyCam * focal) / czCam;
            dragLastAngle = Math.atan2(ly - dragCenterY, lx - dragCenterX);
            dragRotSign = dot3(gHit.dir, basis.forward) >= 0 ? -1 : 1;
          }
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
    if (ev.pointerType === 'touch' && activeTouches.has(ev.pointerId)) {
      activeTouches.set(ev.pointerId, { x: lx, y: ly });
      if (activeTouches.size === 2) {
        const pts = Array.from(activeTouches.values());
        const dist = Math.max(1, Math.hypot(pts[1].x - pts[0].x, pts[1].y - pts[0].y));
        const midX = (pts[0].x + pts[1].x) * 0.5;
        const midY = (pts[0].y + pts[1].y) * 0.5;
        if (lastPinchDist > 0) {
          cam.distance = Math.max(3, Math.min(400, cam.distance * (lastPinchDist / dist)));
          const mdx = midX - lastPinchMidX;
          const mdy = midY - lastPinchMidY;
          const basis = makeOrbitBasis(cam);
          const sz = syncCanvasSize();
          const orthoScale = sz.h / Math.max(4, cam.distance * 1.15);
          const scale = cam.ortho ? 1 / Math.max(1e-3, orthoScale) : cam.distance * 0.0022;
          cam.target.x -= basis.right.x * mdx * scale - basis.up.x * mdy * scale;
          cam.target.y -= basis.right.y * mdx * scale - basis.up.y * mdy * scale;
          cam.target.z -= basis.right.z * mdx * scale - basis.up.z * mdy * scale;
          needsDraw = true;
        }
        lastPinchDist = dist;
        lastPinchMidX = midX;
        lastPinchMidY = midY;
        return;
      }
    }
    if (dragKind !== 'none' && activePointerId !== null && ev.pointerId !== activePointerId) {
      return;
    }
    const dx = lx - dragLastX;
    const dy = ly - dragLastY;
    dragLastX = lx;
    dragLastY = ly;

    if (dragKind === 'none') {
      pendingHover = { lx, ly };
      return;
    }

    // Guard against stale drag state when mouse button was released outside the viewport
    if (ev.pointerType === 'mouse' && ev.buttons === 0) {
      cancelActiveDrag(false);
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
      const sz = syncCanvasSize();
      const orthoScale = sz.h / Math.max(4, cam.distance * 1.15);
      const baseScale = cam.ortho ? 1 / Math.max(1e-3, orthoScale) : cam.distance * 0.0022;
      const scale = ev.shiftKey ? baseScale * 0.25 : baseScale;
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
      const sz = syncCanvasSize();
      const orthoScale = sz.h / Math.max(4, cam.distance * 1.15);
      const snapEnabled = Boolean(api.state?.snapToGrid) && !ev.altKey;
      const moveSnap =
        typeof api.state?.moveSnap === 'number' && api.state.moveSnap > 0
          ? api.state.moveSnap
          : typeof api.state?.gridSnap === 'number' && api.state.gridSnap > 0
            ? api.state.gridSnap
            : 1;
      const rotSnapDeg =
        typeof api.state?.rotateSnap === 'number' && api.state.rotateSnap > 0
          ? api.state.rotateSnap
          : 15;
      const rotSnapRad = (rotSnapDeg * Math.PI) / 180;
      const dragScale = cam.ortho ? 1 / Math.max(1e-3, orthoScale) : Math.max(0.03, cam.distance * 0.004);
      const worldDelta = (dx * dot3(h.dir, basis.right) - dy * dot3(h.dir, basis.up)) * dragScale;
      dragAccum += worldDelta;
      const nextCf = { ...dragStartInst.cf };
      const nextSize = { ...dragStartInst.size };
      const nextRot = dragStartInst.rotation ? { ...dragStartInst.rotation } : { x: 0, y: 0, z: 0 };

      if (h.tool === 1) {
        let step = dragAccum;
        if (snapEnabled) step = Math.round(step / moveSnap) * moveSnap;
        dragMoveDelta = step;
        nextCf.x = Number((dragStartInst.cf.x + h.dir.x * step).toFixed(3));
        nextCf.y = Number((dragStartInst.cf.y + h.dir.y * step).toFixed(3));
        nextCf.z = Number((dragStartInst.cf.z + h.dir.z * step).toFixed(3));
      } else if (h.tool === 2) {
        // Roblox Studio Scale modifiers: Ctrl = symmetric from center, Shift = uniform 3-axis proportional
        const symmetric = ev.ctrlKey || ev.metaKey;
        const uniform = ev.shiftKey;
        let delta = dragAccum * (symmetric ? 2 : 1);
        if (snapEnabled) delta = Math.round(delta / moveSnap) * moveSnap;
        const baseAxisSize = Math.max(0.2, dragStartInst.size[h.axis]);
        const clampedSize = Math.max(0.2, baseAxisSize + delta);
        const actualDelta = clampedSize - baseAxisSize;
        dragScaleDelta = actualDelta;
        if (uniform) {
          const ratio = clampedSize / baseAxisSize;
          nextSize.x = Number(Math.max(0.2, dragStartInst.size.x * ratio).toFixed(3));
          nextSize.y = Number(Math.max(0.2, dragStartInst.size.y * ratio).toFixed(3));
          nextSize.z = Number(Math.max(0.2, dragStartInst.size.z * ratio).toFixed(3));
        } else {
          nextSize[h.axis] = Number(clampedSize.toFixed(3));
        }
        if (!symmetric) {
          nextCf.x = Number((dragStartInst.cf.x + h.dir.x * actualDelta * 0.5).toFixed(3));
          nextCf.y = Number((dragStartInst.cf.y + h.dir.y * actualDelta * 0.5).toFixed(3));
          nextCf.z = Number((dragStartInst.cf.z + h.dir.z * actualDelta * 0.5).toFixed(3));
        }
      } else if (h.tool === 3) {
        const curAngle = Math.atan2(ly - dragCenterY, lx - dragCenterX);
        let dAng = curAngle - dragLastAngle;
        if (dAng > Math.PI) dAng -= Math.PI * 2;
        if (dAng < -Math.PI) dAng += Math.PI * 2;
        dragLastAngle = curAngle;
        dragRotAccum += dAng * dragRotSign;
        const rotSnapEnabled =
          (typeof api.state?.snapRotate === 'boolean' ? api.state.snapRotate : Boolean(api.state?.snapToGrid)) &&
          !ev.altKey;
        let rotDelta = dragRotAccum;
        if (rotSnapEnabled) rotDelta = Math.round(rotDelta / rotSnapRad) * rotSnapRad;
        dragRotApplied = rotDelta;
        const composed = composeAxisRotationYXZ(nextRot, h.axis, rotDelta, localSpace);
        nextRot.x = Number(composed.x.toFixed(4));
        nextRot.y = Number(composed.y.toFixed(4));
        nextRot.z = Number(composed.z.toFixed(4));
        if (dragStartInst.pivotOffset) {
          const oldOff = rotateVecByEuler(dragStartInst.pivotOffset, dragStartInst.rotation);
          const newOff = rotateVecByEuler(dragStartInst.pivotOffset, nextRot);
          nextCf.x = Number((dragStartInst.cf.x + oldOff.x - newOff.x).toFixed(3));
          nextCf.y = Number((dragStartInst.cf.y + oldOff.y - newOff.y).toFixed(3));
          nextCf.z = Number((dragStartInst.cf.z + oldOff.z - newOff.z).toFixed(3));
        }
      }

      pendingTransform = {
        id: dragStartInst.id,
        payload: {
          ...nextCf,
          sx: nextSize.x,
          sy: nextSize.y,
          sz: nextSize.z,
          rx: nextRot.x,
          ry: nextRot.y,
          rz: nextRot.z,
          size: nextSize,
          rotation: nextRot,
        },
      };
      needsDraw = true;
    }
  }

  function onPointerUp(ev: PointerEvent): void {
    if (ev.pointerType === 'touch') {
      activeTouches.delete(ev.pointerId);
      if (activeTouches.size < 2) lastPinchDist = 0;
    }
    if (dragKind === 'none' && activePointerId === null) {
      return;
    }
    if (activePointerId !== null && ev.pointerId !== activePointerId) {
      return;
    }
    const rect = getCanvasRect(false);
    const lx = ev.clientX - rect.left;
    const ly = ev.clientY - rect.top;
    const wasClick = !dragMoved && dragButton === 0 && dragKind !== 'gizmo' && cameraMode === 'explorer';
    flushPendingTransform();
    dragKind = 'none';
    activePointerId = null;
    activeGizmoHit = null;
    dragStartInst = null;
    try {
      canvas.releasePointerCapture(ev.pointerId);
    } catch {
      // ignore
    }
    if (wasClick) {
      const hit = hitTestInstance(lx, ly);
      const hitId = hit ? hit.id : -1;
      const additive = ev.ctrlKey || ev.metaKey || ev.shiftKey;
      if (additive && hitId >= 0) {
        if (selectedIds.has(hitId)) {
          selectedIds.delete(hitId);
          if (selectedId === hitId) {
            const rem = Array.from(selectedIds);
            selectedId = rem.length > 0 ? rem[rem.length - 1] : -1;
          }
        } else {
          selectedIds.add(hitId);
          selectedId = hitId;
        }
        api.onSelect(selectedId, Array.from(selectedIds));
      } else {
        selectedId = hitId;
        selectedIds = hitId >= 0 ? new Set([hitId]) : new Set();
        api.onSelect(hitId, Array.from(selectedIds));
      }
      syncToolbar();
      needsDraw = true;
    } else {
      syncToolbar();
    }
  }

  function onWheel(ev: WheelEvent): void {
    ev.preventDefault();
    if (ev.deltaY === 0) return;
    // Roblox Studio: RMB + scroll wheel adjusts fly camera speed (4..160 studs/s)
    if (dragKind === 'orbit' && dragButton === 2) {
      const mul = ev.deltaY < 0 ? 1.15 : 0.87;
      flySpeed = Math.max(4, Math.min(160, flySpeed * mul));
      needsDraw = true;
      return;
    }
    // Shift + scroll wheel performs 0.25x precision zoom
    const step = ev.shiftKey ? 0.03 : 0.12;
    const factor = ev.deltaY > 0 ? 1 + step : 1 / (1 + step);
    cam.distance = Math.max(3, Math.min(400, cam.distance * factor));
    needsDraw = true;
  }

  function onDblClick(ev: MouseEvent): void {
    const rect = getCanvasRect(true);
    const hit = hitTestInstance(ev.clientX - rect.left, ev.clientY - rect.top);
    if (hit) {
      selectedId = hit.id;
      selectedIds = new Set([hit.id]);
      api.onSelect(hit.id);
      focusInstanceById(hit.id);
    }
  }

  function onContextMenu(ev: MouseEvent): void {
    ev.preventDefault();
  }

  function cancelActiveDrag(restoreGizmo: boolean): void {
    if (restoreGizmo && dragKind === 'gizmo' && dragStartInst) {
      pendingTransform = null;
      const rot = dragStartInst.rotation || { x: 0, y: 0, z: 0 };
      api.onTransform(dragStartInst.id, {
        ...dragStartInst.cf,
        sx: dragStartInst.size.x,
        sy: dragStartInst.size.y,
        sz: dragStartInst.size.z,
        rx: rot.x,
        ry: rot.y,
        rz: rot.z,
        size: { ...dragStartInst.size },
        rotation: { ...rot },
      });
    } else {
      flushPendingTransform();
    }
    dragKind = 'none';
    activePointerId = null;
    activeGizmoHit = null;
    dragStartInst = null;
    syncToolbar();
    needsDraw = true;
  }

  function onPointerCancel(ev: PointerEvent): void {
    if (ev.pointerType === 'touch') {
      activeTouches.delete(ev.pointerId);
      if (activeTouches.size < 2) lastPinchDist = 0;
    }
    cancelActiveDrag(false);
    try {
      canvas.releasePointerCapture(ev.pointerId);
    } catch {
      // ignore
    }
  }

  function onLostPointerCapture(ev: PointerEvent): void {
    if (destroyed) return;
    if (dragKind !== 'none' && (activePointerId === null || ev.pointerId === activePointerId)) {
      cancelActiveDrag(false);
    }
  }

  function onPointerLeave(): void {
    if (hoveredId !== -1 || hoveredGizmoKey !== '') {
      hoveredId = -1;
      hoveredGizmoKey = '';
      needsDraw = true;
    }
    if (lastHoverTipId !== -1) {
      hoverTip.hidden = true;
      lastHoverTipId = -1;
    }
  }

  function hitTestAxisKnob(ev: MouseEvent): { label: string; yaw: number; pitch: number } | null {
    const rect = axisCanvas.getBoundingClientRect();
    const scaleX = rect.width > 0 ? 92 / rect.width : 1;
    const scaleY = rect.height > 0 ? 92 / rect.height : 1;
    const lx = (ev.clientX - rect.left) * scaleX;
    const ly = (ev.clientY - rect.top) * scaleY;
    const basis = makeOrbitBasis(cam);
    const cx = 46;
    const cy = 46;
    const r = 30;
    const targets: { label: string; vec: Vec3; yaw: number; pitch: number }[] = [
      { label: 'X', vec: { x: 1, y: 0, z: 0 }, yaw: Math.PI * 0.5, pitch: 0 },
      { label: '-X', vec: { x: -1, y: 0, z: 0 }, yaw: -Math.PI * 0.5, pitch: 0 },
      { label: 'Y', vec: { x: 0, y: 1, z: 0 }, yaw: 0, pitch: 1.44 },
      { label: '-Y', vec: { x: 0, y: -1, z: 0 }, yaw: 0, pitch: -1.44 },
      { label: 'Z', vec: { x: 0, y: 0, z: 1 }, yaw: 0, pitch: 0 },
      { label: '-Z', vec: { x: 0, y: 0, z: -1 }, yaw: Math.PI, pitch: 0 },
    ];
    // Sort front-to-back (most negative forward dot = closest to camera) so frontmost handle wins
    const ranked = targets
      .map((t) => ({
        t,
        sx: cx + dot3(t.vec, basis.right) * r,
        sy: cy - dot3(t.vec, basis.up) * r,
        depth: dot3(t.vec, basis.forward),
      }))
      .sort((a, b) => a.depth - b.depth);
    for (const item of ranked) {
      if (Math.hypot(lx - item.sx, ly - item.sy) < 16) {
        return item.t;
      }
    }
    return null;
  }

  function onAxisClick(ev: MouseEvent): void {
    const best = hitTestAxisKnob(ev);
    if (best) {
      cam.yaw = best.yaw;
      cam.pitch = best.pitch;
      needsDraw = true;
    }
  }

  function onAxisPointerMove(ev: PointerEvent): void {
    const hit = hitTestAxisKnob(ev);
    const next = hit ? hit.label : '';
    if (next !== hoveredAxisLabel) {
      hoveredAxisLabel = next;
      needsDraw = true;
    }
  }

  function onAxisPointerLeave(): void {
    if (hoveredAxisLabel !== '') {
      hoveredAxisLabel = '';
      needsDraw = true;
    }
  }

  function onToolbarClick(ev: Event): void {
    const rawTarget = ev.target as Node | null;
    const elTarget =
      rawTarget && rawTarget.nodeType === 1
        ? (rawTarget as Element)
        : rawTarget?.parentElement || null;
    const btn = elTarget?.closest ? (elTarget.closest('button') as HTMLButtonElement | null) : null;
    if (!btn) return;
    const mode = btn.dataset.svMode as CameraMode | undefined;
    if (mode) {
      cameraMode = mode;
      syncToolbar();
      return;
    }
    if (btn.dataset.svTool !== undefined) {
      gizmoTool = Number(btn.dataset.svTool) as GizmoTool;
      hoveredGizmoKey = '';
      syncToolbar();
      needsDraw = true;
      return;
    }
    const act = btn.dataset.svAct;
    if (act === 'focus') {
      focusInstanceById(selectedId);
    } else if (act === 'space') {
      localSpace = !localSpace;
      syncToolbar();
      needsDraw = true;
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
    if (ev.isComposing || ev.keyCode === 229 || ev.key === 'Process' || ev.key === 'Dead') {
      return;
    }
    const k = typeof ev.key === 'string' ? ev.key.toLowerCase() : '';
    const hasMod = ev.ctrlKey || ev.metaKey || ev.altKey;
    if (k === 'escape') {
      if (dragKind === 'gizmo') {
        cancelActiveDrag(true);
        ev.preventDefault();
      } else if (selectedId >= 0 || selectedIds.size > 0) {
        selectedId = -1;
        selectedIds.clear();
        api.onSelect(-1, []);
        syncToolbar();
        needsDraw = true;
      }
      return;
    }
    // Studio Ctrl+R (90° Y rotate, Shift reverses -90°) and Ctrl+T (90° X tilt, Shift reverses -90°)
    if ((k === 'r' || k === 't') && (ev.ctrlKey || ev.metaKey) && !ev.altKey) {
      if ((selectedId >= 0 || selectedIds.size > 0) && dragKind === 'none') {
        const scene = safeGetScene();
        const targets = selectedIds.size > 1
          ? scene.instances.filter((i) => selectedIds.has(i.id) && !i.locked)
          : scene.instances.filter((i) => i.id === selectedId && !i.locked);
        if (targets.length > 0) {
          ev.preventDefault();
          const stepAngle = ev.shiftKey ? -Math.PI * 0.5 : Math.PI * 0.5;
          const axis = k === 'r' ? 'y' : 'x';
          for (const sel of targets) {
            const baseRot = sel.rotation ? { ...sel.rotation } : { x: 0, y: 0, z: 0 };
            const composed = composeAxisRotationYXZ(baseRot, axis, stepAngle, localSpace);
            const nextRot = {
              x: Number(composed.x.toFixed(4)),
              y: Number(composed.y.toFixed(4)),
              z: Number(composed.z.toFixed(4)),
            };
            let nextCf = { ...sel.cf };
            if (sel.pivotOffset) {
              const oldOff = rotateVecByEuler(sel.pivotOffset, baseRot);
              const newOff = rotateVecByEuler(sel.pivotOffset, nextRot);
              nextCf = {
                x: Number((sel.cf.x + oldOff.x - newOff.x).toFixed(3)),
                y: Number((sel.cf.y + oldOff.y - newOff.y).toFixed(3)),
                z: Number((sel.cf.z + oldOff.z - newOff.z).toFixed(3)),
              };
            }
            api.onTransform(sel.id, {
              ...nextCf,
              sx: sel.size.x,
              sy: sel.size.y,
              sz: sel.size.z,
              rx: nextRot.x,
              ry: nextRot.y,
              rz: nextRot.z,
              size: { ...sel.size },
              rotation: nextRot,
            });
          }
          needsDraw = true;
          return;
        }
      }
    }
    // Roblox Studio Ctrl+L toggles Local vs World gizmo space
    if (k === 'l' && (ev.ctrlKey || ev.metaKey) && !ev.altKey && !ev.shiftKey) {
      localSpace = !localSpace;
      ev.preventDefault();
      syncToolbar();
      needsDraw = true;
      return;
    }
    // Guard: Ctrl+1..5 (and bare 1..5 when focused without Alt/Shift), supporting non-US Digit1..Digit5 codes
    const digitFromCode =
      ev.code === 'Digit1'
        ? 1
        : ev.code === 'Digit2'
          ? 2
          : ev.code === 'Digit3'
            ? 3
            : ev.code === 'Digit4'
              ? 4
              : ev.code === 'Digit5'
                ? 5
                : 0;
    const digitNum =
      k === '1' || k === '2' || k === '3' || k === '4' || k === '5' ? Number(k) : digitFromCode;
    if (digitNum >= 1 && digitNum <= 5 && !ev.altKey && !ev.shiftKey) {
      gizmoTool = (digitNum - 1) as GizmoTool;
      hoveredGizmoKey = '';
      syncToolbar();
      needsDraw = true;
      if (ev.ctrlKey || ev.metaKey) ev.preventDefault();
      return;
    }
    if (hasMod || !k) return;
    if (k === 'f') {
      // Shift+F frames the entire scene; bare F frames current selection (or scene if none)
      focusInstanceById(ev.shiftKey ? -1 : selectedId);
    } else if (k === 'home') {
      cam.yaw = 0.65;
      cam.pitch = 0.42;
      needsDraw = true;
    } else if (k === 'g') {
      showGrid = !showGrid;
      syncToolbar();
      needsDraw = true;
    } else if (k === 'p') {
      cam.ortho = !cam.ortho;
      syncToolbar();
      needsDraw = true;
    } else {
      if (k === 'arrowup' || k === 'arrowdown' || k === 'arrowleft' || k === 'arrowright') {
        ev.preventDefault();
      }
      keysDown.add(k);
    }
  }

  function onKeyUp(ev: KeyboardEvent): void {
    if (typeof ev.key === 'string') {
      keysDown.delete(ev.key.toLowerCase());
    }
    if (typeof ev.code === 'string' && ev.code.startsWith('Key') && ev.code.length === 4) {
      keysDown.delete(ev.code.slice(3).toLowerCase());
    }
  }

  function onBlur(): void {
    if (destroyed) return;
    keysDown.clear();
  }

  function onVisibilityChange(): void {
    if (destroyed) return;
    if (doc.hidden) {
      keysDown.clear();
      if (dragKind !== 'none') cancelActiveDrag(false);
    }
  }

  function onResize(): void {
    if (destroyed) return;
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
      const speedMul = keysDown.has('shift') ? 0.25 : 1;
      const speed = flySpeed * speedMul * dt;
      if (keysDown.has('w') || keysDown.has('arrowup')) {
        cam.target.x += basis.forward.x * speed;
        cam.target.y += basis.forward.y * speed;
        cam.target.z += basis.forward.z * speed;
        needsDraw = true;
      }
      if (keysDown.has('s') || keysDown.has('arrowdown')) {
        cam.target.x -= basis.forward.x * speed;
        cam.target.y -= basis.forward.y * speed;
        cam.target.z -= basis.forward.z * speed;
        needsDraw = true;
      }
      if (keysDown.has('arrowleft')) {
        cam.yaw += 1.6 * speedMul * dt;
        needsDraw = true;
      }
      if (keysDown.has('arrowright')) {
        cam.yaw -= 1.6 * speedMul * dt;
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
    rafId = win.requestAnimationFrame(tick);
  }

  canvas.addEventListener('pointerdown', onPointerDown);
  canvas.addEventListener('pointermove', onPointerMove);
  canvas.addEventListener('pointerup', onPointerUp);
  canvas.addEventListener('pointercancel', onPointerCancel);
  canvas.addEventListener('lostpointercapture', onLostPointerCapture);
  canvas.addEventListener('pointerleave', onPointerLeave);
  canvas.addEventListener('wheel', onWheel, { passive: false });
  canvas.addEventListener('dblclick', onDblClick);
  canvas.addEventListener('contextmenu', onContextMenu);
  canvas.addEventListener('keydown', onKeyDown);
  canvas.addEventListener('keyup', onKeyUp);
  canvas.addEventListener('blur', onBlur);
  axisCanvas.addEventListener('click', onAxisClick);
  axisCanvas.addEventListener('pointermove', onAxisPointerMove);
  axisCanvas.addEventListener('pointerleave', onAxisPointerLeave);
  toolbar.addEventListener('click', onToolbarClick);
  win.addEventListener('resize', onResize);
  win.addEventListener('blur', onBlur);
  doc.addEventListener('visibilitychange', onVisibilityChange);

  const ResizeObsCtor =
    typeof (win as unknown as { ResizeObserver?: typeof ResizeObserver }).ResizeObserver === 'function'
      ? (win as unknown as { ResizeObserver: typeof ResizeObserver }).ResizeObserver
      : typeof ResizeObserver !== 'undefined'
        ? ResizeObserver
        : null;
  const resizeObs = ResizeObsCtor ? new ResizeObsCtor(onResize) : null;
  resizeObs?.observe(root);

  syncToolbar();
  drawViewportFrame();
  rafId = win.requestAnimationFrame(tick);

  return {
    destroy(): void {
      if (destroyed) return;
      destroyed = true;
      win.cancelAnimationFrame(rafId);
      keysDown.clear();
      activeTouches.clear();
      lastPinchDist = 0;
      pendingTransform = null;
      pendingHover = null;
      lastPicked = [];
      lastGizmoHits = [];
      activeGizmoHit = null;
      dragStartInst = null;
      canvas.removeEventListener('pointerdown', onPointerDown);
      canvas.removeEventListener('pointermove', onPointerMove);
      canvas.removeEventListener('pointerup', onPointerUp);
      canvas.removeEventListener('pointercancel', onPointerCancel);
      canvas.removeEventListener('lostpointercapture', onLostPointerCapture);
      canvas.removeEventListener('pointerleave', onPointerLeave);
      canvas.removeEventListener('wheel', onWheel);
      canvas.removeEventListener('dblclick', onDblClick);
      canvas.removeEventListener('contextmenu', onContextMenu);
      canvas.removeEventListener('keydown', onKeyDown);
      canvas.removeEventListener('keyup', onKeyUp);
      canvas.removeEventListener('blur', onBlur);
      axisCanvas.removeEventListener('click', onAxisClick);
      axisCanvas.removeEventListener('pointermove', onAxisPointerMove);
      axisCanvas.removeEventListener('pointerleave', onAxisPointerLeave);
      toolbar.removeEventListener('click', onToolbarClick);
      win.removeEventListener('resize', onResize);
      win.removeEventListener('blur', onBlur);
      doc.removeEventListener('visibilitychange', onVisibilityChange);
      resizeObs?.disconnect();
      root.remove();
    },
    refresh(): void {
      if (destroyed) return;
      if (typeof api.state?.selectedId === 'number') {
        selectedId = api.state.selectedId;
      }
      const nextIds = new Set<number>();
      if (Array.isArray(api.state?.selectedIds)) {
        for (const id of api.state.selectedIds) {
          if (typeof id === 'number' && id >= 0) nextIds.add(id);
        }
      }
      if (selectedId >= 0) nextIds.add(selectedId);
      selectedIds = nextIds;
      if (api.state?.gizmoTool !== undefined) {
        const nextTool = parseGizmoTool(api.state.gizmoTool, gizmoTool);
        if (nextTool !== gizmoTool) {
          gizmoTool = nextTool;
          hoveredGizmoKey = '';
        }
      }
      if (typeof api.state?.localSpace === 'boolean') {
        localSpace = api.state.localSpace;
      } else if (typeof api.state?.useLocalSpace === 'boolean') {
        localSpace = api.state.useLocalSpace;
      }
      if (typeof api.state?.gridVisible === 'boolean') {
        showGrid = api.state.gridVisible;
      } else if (typeof api.state?.showGrid === 'boolean') {
        showGrid = api.state.showGrid;
      }
      if (typeof api.state?.gridSize === 'number' && api.state.gridSize >= 1 && api.state.gridSize <= 64) {
        gridStep = api.state.gridSize;
      }
      if (typeof api.state?.showWelds === 'boolean') {
        showWelds = api.state.showWelds;
      }
      if (typeof api.state?.showConstraintDetails === 'boolean') {
        showConstraintDetails = api.state.showConstraintDetails;
      }
      if (typeof api.state?.showBoundingBoxes === 'boolean') {
        showBoundingBoxes = api.state.showBoundingBoxes;
      }
      if (typeof api.state?.showPivotIndicator === 'boolean') {
        showPivotIndicator = api.state.showPivotIndicator;
      }
      if (typeof api.state?.showViewSelector === 'boolean') {
        showViewSelector = api.state.showViewSelector;
      }
      if (typeof api.state?.editPivot === 'boolean') {
        editPivot = api.state.editPivot;
      }
      if (typeof api.state?.showGlobalWind === 'boolean') {
        showGlobalWind = api.state.showGlobalWind;
      }
      if (typeof api.state?.constraintGizmoScale === 'number' && api.state.constraintGizmoScale > 0) {
        constraintGizmoScale = Math.max(0.25, Math.min(4, api.state.constraintGizmoScale));
      }
      if (typeof api.state?.showHover === 'boolean') {
        showHover = api.state.showHover;
        if (!showHover && lastHoverTipId !== -1) {
          hoverTip.hidden = true;
          lastHoverTipId = -1;
        }
      }
      if (typeof api.state?.wireframeRendering === 'boolean') {
        wireframeRendering = api.state.wireframeRendering;
      }
      if (typeof api.state?.gridMaterial === 'boolean') {
        gridMaterial = api.state.gridMaterial;
      }
      if (typeof api.state?.uiVisibility === 'boolean') {
        uiVisibility = api.state.uiVisibility;
      }
      if (api.state?.playState === 'playing' || api.state?.playState === 'paused' || api.state?.playState === 'stopped') {
        playState = api.state.playState;
      }
      if (typeof api.state?.cameraSpeed === 'number' && api.state.cameraSpeed > 0) {
        flySpeed = Math.max(4, Math.min(160, api.state.cameraSpeed * 18));
      }
      if (typeof api.state?.fieldOfView === 'number' && Number.isFinite(api.state.fieldOfView)) {
        const clampedDeg = Math.max(10, Math.min(120, api.state.fieldOfView));
        cam.fovY = (clampedDeg * Math.PI) / 180;
      }
      if (typeof api.state?.cameraPreset === 'string' && api.state.cameraPreset !== lastCameraPreset) {
        lastCameraPreset = api.state.cameraPreset;
        applyCameraPreset(lastCameraPreset);
      }
      if (api.state?.cameraMode === 'focus') {
        focusInstanceById(selectedId);
      } else if (
        api.state?.cameraMode === 'explorer' ||
        api.state?.cameraMode === 'orbit' ||
        api.state?.cameraMode === 'pan' ||
        api.state?.cameraMode === 'zoom'
      ) {
        cameraMode = api.state.cameraMode;
      }
      if (api.state?.projection === 'orthographic') {
        cam.ortho = true;
      } else if (api.state?.projection === 'perspective') {
        cam.ortho = false;
      }
      if (api.state?.theme === 'dark' || api.state?.theme === 'light') {
        theme = api.state.theme;
      }
      syncToolbar();
      needsDraw = true;
    },
    focus(id: number): void {
      if (destroyed) return;
      focusInstanceById(id);
    },
  };
}
