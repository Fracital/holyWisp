/* Studio panel set: Explorer, Properties, Script Editor, Output/Console.
 * Driven by recovered DataModel, ReflectionMetadata, and rebuild artifacts
 * from /home/dev/src/roblox-studio-recon/.
 */
import './studio-panels.css';
import iconMapRaw from '../../../../docs/studio-0578-icon-map.json';

interface IconMapShape {
  classImages: {
    url: string;
    tileSize: number;
    indices: Record<string, number>;
  };
}

const ICON_MAP = iconMapRaw as IconMapShape;

export type StudioOutputLevel = 'print' | 'info' | 'warn' | 'error';

export type StudioPropertyKind =
  | 'string'
  | 'number'
  | 'boolean'
  | 'enum'
  | 'color3'
  | 'vector3'
  | 'readonly';

export interface StudioColor3 {
  r: number;
  g: number;
  b: number;
}

export interface StudioVector3 {
  x: number;
  y: number;
  z: number;
}

export interface StudioPropertyEntry {
  name: string;
  category: string;
  kind: StudioPropertyKind;
  value: string | number | boolean | StudioColor3 | StudioVector3;
  enumValues?: string[];
  readonly?: boolean;
}

export interface StudioScriptInfo {
  name: string;
  path: string;
  className: string;
  source: string;
  origin: 'upstream' | 'lifted';
  packageName: string;
  artifactPath: string;
  upstreamCommit?: string;
  liftStatus?: string;
  coverage?: number;
}

export interface StudioTreeNode {
  id: string;
  name: string;
  className: string;
  path: string;
  parentPath: string | null;
  children: StudioTreeNode[];
  properties: Record<string, unknown>;
  script?: StudioScriptInfo;
  viewportId?: number;
}

export interface StudioContextMenuDetail {
  path: string;
  node: StudioTreeNode;
  x: number;
  y: number;
  event: MouseEvent;
}

export interface StudioPropertyChangeDetail {
  path: string;
  className: string;
  name: string;
  value: unknown;
}

export interface StudioPanelsOptions {
  tree: unknown[];
  script?: unknown;
  onSelect?: (path: string) => void;
  onRun?: (source: string) => void;
  onContextMenu?: (detail: StudioContextMenuDetail) => void;
  onPropertyChange?: (detail: StudioPropertyChangeDetail) => void;
}

export interface StudioPanelsHandle {
  destroy(): void;
  selectPath(path: string): void;
  openScript(script: unknown): void;
  log(level: StudioOutputLevel, text: string, source?: string): void;
  setTree(tree: unknown[]): void;
}

export interface StudioOutputEntry {
  id: number;
  ts: string;
  level: StudioOutputLevel;
  source: string;
  text: string;
}

interface ReflectionClassMeta {
  name: string;
  category: string;
  summary: string;
  order: string;
}

interface StudioApiPropDef {
  name: string;
  type: string;
  type_category: string;
  category?: string;
  default?: string;
  readonly?: boolean;
  deprecated?: boolean;
}

interface StudioApiBridge {
  getInstance(id: number): unknown;
  getInstanceByPath(path: string): unknown;
  getProperty(instance: unknown, name: string): unknown;
  setProperty(instance: unknown, name: string, value: unknown): boolean;
  getProperties?(className: string): StudioApiPropDef[];
  getClass?(className: string): { name: string; category?: string; summary?: string } | null;
  Enums?: Record<string, Record<string, { name?: string; Name?: string; value?: number; Value?: number }>>;
  getLastError?: () => string | null;
  datatypes?: {
    Vector3?: new (x: number, y: number, z: number) => unknown;
    Color3?: {
      fromRGB?: (r: number, g: number, b: number) => unknown;
    };
  };
}

interface LuauVmWindow extends Window {
  __luauVm?: {
    ok?: boolean;
    steps?: number;
    nodeCount?: number;
    moduleUrl?: string;
    domOps?: Array<{
      op: string;
      id?: number;
      parentId?: number;
      className?: string;
      name?: string;
      key?: string;
      value?: string;
      method?: string;
    }>;
  };
  __studioApi?: StudioApiBridge;
  __studioSelectedPath?: string;
}

/* Recovered summary from rebuild/index.json, rebuild/runtime-set.json, rebuild/upstream/index.json, and Lua/Reflection/api_summary.json */
const RECOVERED_REBUILD_STATS = {
  totalFiles: 263262,
  rbxmPackages: 117,
  runtimePackages: 16,
  runtimeModules: 34126,
  executableUpstream: 17523,
  executableLifted: 12778,
  aggregateCoverage: 99.41,
  upstreamCommit: 'b044d34a6e6a5e39fc524ae7ced86f0786fc6311',
  reflectionClassCount: 983,
  reflectionPropertyCount: 4433,
  reflectionEnumCount: 682,
};

/* Recovered class metadata from Lua/Reflection/api_summary.json */
const REFLECTION_CLASSES: Record<string, ReflectionClassMeta> = {
  DataModel: {
    name: 'DataModel',
    category: 'World',
    summary: 'Root container of the Roblox experience hierarchy.',
    order: '1',
  },
  Workspace: {
    name: 'Workspace',
    category: 'Uncategorized',
    summary: 'Container for 3D scene geometry, camera, terrain, and physics.',
    order: '5',
  },
  Camera: {
    name: 'Camera',
    category: 'Uncategorized',
    summary: 'Defines the 3D viewpoint into Workspace.',
    order: '5',
  },
  Terrain: {
    name: 'Terrain',
    category: 'Uncategorized',
    summary: 'Voxel terrain volume inside Workspace.',
    order: '5',
  },
  Part: {
    name: 'Part',
    category: 'Parts',
    summary: 'Primitive 3D solid block with physical and visual properties.',
    order: '110',
  },
  SpawnLocation: {
    name: 'SpawnLocation',
    category: 'Interaction',
    summary: 'BasePart that serves as a player spawn point.',
    order: '30',
  },
  Model: {
    name: 'Model',
    category: 'Uncategorized',
    summary: 'Groups geometric parts and scripts into a reusable hierarchy.',
    order: '100',
  },
  Folder: {
    name: 'Folder',
    category: 'Uncategorized',
    summary: 'Organizational container for instances.',
    order: '10',
  },
  Players: {
    name: 'Players',
    category: 'Uncategorized',
    summary: 'Service containing Player instances for connected clients.',
    order: '20',
  },
  Lighting: {
    name: 'Lighting',
    category: 'Uncategorized',
    summary: 'Controls global atmosphere, ambient color, brightness, and shadows.',
    order: '30',
  },
  SoundService: {
    name: 'SoundService',
    category: 'Sounds',
    summary: 'Manages audio playback and listener configuration.',
    order: '10',
  },
  Sound: {
    name: 'Sound',
    category: 'Sounds',
    summary: 'Audio emitter object with volume and playback speed.',
    order: '10',
  },
  ReplicatedStorage: {
    name: 'ReplicatedStorage',
    category: 'Uncategorized',
    summary: 'Container replicated between server and clients.',
    order: '30',
  },
  ServerScriptService: {
    name: 'ServerScriptService',
    category: 'Uncategorized',
    summary: 'Container for server-side Script and ModuleScript objects.',
    order: '30',
  },
  StarterGui: {
    name: 'StarterGui',
    category: 'Uncategorized',
    summary: 'Container for ScreenGui templates copied to players.',
    order: '30',
  },
  StarterPlayer: {
    name: 'StarterPlayer',
    category: 'Uncategorized',
    summary: 'Service holding default player character and client scripts.',
    order: '30',
  },
  StarterPlayerScripts: {
    name: 'StarterPlayerScripts',
    category: 'Uncategorized',
    summary: 'Container for client scripts cloned once per player session.',
    order: '30',
  },
  CoreGui: {
    name: 'CoreGui',
    category: 'GUI',
    summary: 'Protected service hosting CoreScripts interface trees.',
    order: '30',
  },
  CorePackages: {
    name: 'CorePackages',
    category: 'Uncategorized',
    summary: 'Shared Luau package repository used by CoreScripts and built-in plugins.',
    order: '30',
  },
  Script: {
    name: 'Script',
    category: 'Scripting',
    summary: 'Server-side Luau script executed by the runtime.',
    order: '30',
  },
  LocalScript: {
    name: 'LocalScript',
    category: 'Scripting',
    summary: 'Client-side Luau script executed on the player device.',
    order: '40',
  },
  ModuleScript: {
    name: 'ModuleScript',
    category: 'Scripting',
    summary: 'Reusable Luau module loaded via require().',
    order: '50',
  },
  Actor: {
    name: 'Actor',
    category: 'Scripting',
    summary: 'A logical grouping of datamodel nodes which can enable scripts to run in parallel.',
    order: '10',
  },
  Plugin: {
    name: 'Plugin',
    category: 'Uncategorized',
    summary: 'Built-in or user Roblox Studio plugin container.',
    order: '30',
  },
  Attachment: {
    name: 'Attachment',
    category: 'Constraints',
    summary: 'Local point and orientation attached to a BasePart.',
    order: '30',
  },
};

const ENUM_OPTIONS: Record<string, string[]> = {
  Material: [
    'Plastic',
    'SmoothPlastic',
    'Wood',
    'Slate',
    'Concrete',
    'CorrodedMetal',
    'DiamondPlate',
    'Foil',
    'Grass',
    'Ice',
    'Marble',
    'Granite',
    'Brick',
    'Pebble',
    'Sand',
    'Fabric',
    'Metal',
    'Neon',
    'Glass',
  ],
  Shape: ['Block', 'Ball', 'Cylinder', 'Wedge', 'CornerWedge'],
  CameraType: ['Fixed', 'Attach', 'Watch', 'Track', 'Follow', 'Custom', 'Scriptable', 'Orbital'],
  FieldOfViewMode: ['Vertical', 'Diagonal', 'MaxAxis'],
  Technology: ['Legacy', 'Voxel', 'Compatibility', 'ShadowMap', 'Future'],
  DefaultListenerLocation: ['Default', 'None', 'Camera', 'Character'],
  RunContext: ['Legacy', 'Server', 'Client', 'Plugin'],
};

/* Recovered Luau sources from rebuild/upstream/ (preferred) and rebuild/lifted/ (bytecode) */
const RECOVERED_SCRIPTS: Record<string, StudioScriptInfo> = {
  DefaultListenerLocation: {
    name: 'DefaultListenerLocation',
    path: 'game.CoreGui.CoreScripts.DefaultListenerLocation',
    className: 'ModuleScript',
    origin: 'upstream',
    packageName: 'CoreScripts',
    artifactPath: 'rebuild/upstream/ExtraContent/scripts/CoreScripts/CoreScripts/DefaultListenerLocation.lua',
    upstreamCommit: 'b044d34a6e6a5e39fc524ae7ced86f0786fc6311',
    liftStatus: 'lifted-full',
    coverage: 100.0,
    source: `-- Upstream repo: https://github.com/MaximumADHD/Roblox-Client-Tracker
-- Upstream path: scripts/CoreScripts/CoreScripts/DefaultListenerLocation.lua
-- Upstream commit: b044d34a6e6a5e39fc524ae7ced86f0786fc6311
-- Match method: exact-path | Confidence: exact
-- Lifted counterpart: source/ExtraContent/scripts/CoreScripts/CoreScripts/DefaultListenerLocation.lua

local SoundService = game:GetService("SoundService") :: any
local VoiceChatService: VoiceChatService = game:GetService("VoiceChatService")
local Players: Players = game:GetService("Players")
local RunService: RunService = game:GetService("RunService")
local LocalPlayer = Players.LocalPlayer :: Player

local function ShouldUseDefaultVoice() : boolean
\treturn SoundService.DefaultListenerLocation == (Enum :: any).ListenerLocation.Default
\t\tand VoiceChatService.UseAudioApi == Enum.AudioApiRollout.Enabled
\t\tand VoiceChatService.EnableDefaultVoice
end

local function ShouldUseCamera(): boolean
\treturn SoundService.DefaultListenerLocation == (Enum :: any).ListenerLocation.Camera
end

local function ShouldUseCharacter(): boolean
\treturn SoundService.DefaultListenerLocation == (Enum :: any).ListenerLocation.Character
end

local function ShouldSpawnListener(): boolean
\tif SoundService.DefaultListenerLocation == (Enum :: any).ListenerLocation.None then
\t\treturn false
\tend
\treturn ShouldUseCamera() or ShouldUseCharacter() or ShouldUseDefaultVoice()
end

local function WireUp(src: Instance, dst: Instance): Wire
\tlocal wire = Instance.new("Wire")
\twire.SourceInstance = src
\twire.TargetInstance = dst
\twire.Parent = src
\treturn wire
end

local function GetMainOut(): AudioDeviceOutput
\tlocal output = SoundService:FindFirstChildWhichIsA("AudioDeviceOutput", true)
\tif not output then
\t\tlocal newOutput = Instance.new("AudioDeviceOutput")
\t\tnewOutput.Parent = SoundService
\t\toutput = newOutput
\tend
\treturn output
end

local initialized : boolean = false
local function Initialize()
\tif not ShouldSpawnListener() then
\t\treturn
\tend
\tif initialized then
\t\treturn
\tend
\tif ShouldUseCamera() then
\t\tlocal out = GetMainOut()
\t\tlocal listener = Instance.new("AudioListener")
\t\tlistener.Parent = workspace.CurrentCamera
\t\tWireUp(listener, out)
\tend
\tinitialized = true
end

Initialize()
return {}
`,
  },
  BaseOcclusion: {
    name: 'BaseOcclusion',
    path: 'game.StarterPlayer.StarterPlayerScripts.PlayerModule.CameraModule.BaseOcclusion',
    className: 'ModuleScript',
    origin: 'upstream',
    packageName: 'PlayerScripts',
    artifactPath: 'rebuild/upstream/ExtraContent/scripts/PlayerScripts/StarterPlayer/PlayerModule/CameraModule/BaseOcclusion.lua',
    upstreamCommit: 'b044d34a6e6a5e39fc524ae7ced86f0786fc6311',
    liftStatus: 'lifted-full',
    coverage: 100.0,
    source: `-- Upstream repo: https://github.com/MaximumADHD/Roblox-Client-Tracker
-- Upstream path: scripts/PlayerScripts/StarterPlayer/PlayerModule/CameraModule/BaseOcclusion.lua
-- Upstream commit: b044d34a6e6a5e39fc524ae7ced86f0786fc6311
-- Match method: exact-path | Confidence: exact

--[[
\tBaseOcclusion - Abstract base class for character occlusion control modules
\t2018 Camera Update - AllYourBlox
--]]

local BaseOcclusion: any = {}
BaseOcclusion.__index = BaseOcclusion
setmetatable(BaseOcclusion, {
\t__call = function(_, ...)
\t\treturn BaseOcclusion.new(...)
\tend,
})

function BaseOcclusion.new()
\tlocal self = setmetatable({}, BaseOcclusion)
\treturn self
end

function BaseOcclusion:CharacterAdded(_char: Model, _player: Player) end
function BaseOcclusion:CharacterRemoving(_char: Model, _player: Player) end
function BaseOcclusion:OnCameraSubjectChanged(_newSubject) end

function BaseOcclusion:GetOcclusionMode(): Enum.DevCameraOcclusionMode?
\twarn("BaseOcclusion GetOcclusionMode must be overridden by derived classes")
\treturn nil
end

function BaseOcclusion:Enable(_enabled: boolean)
\twarn("BaseOcclusion Enable must be overridden by derived classes")
end

function BaseOcclusion:Update(_dt: number, desiredCameraCFrame: CFrame, desiredCameraFocus: CFrame)
\twarn("BaseOcclusion Update must be overridden by derived classes")
\treturn desiredCameraCFrame, desiredCameraFocus
end

return BaseOcclusion
`,
  },
  AvatarChatConstants: {
    name: 'AvatarChatConstants',
    path: 'game.ServerScriptService.ServerCoreScripts.AvatarChatConstants',
    className: 'ModuleScript',
    origin: 'upstream',
    packageName: 'ServerCoreScripts',
    artifactPath: 'rebuild/upstream/ServerCoreScripts/Modules/Common/AvatarChatConstants.luau',
    upstreamCommit: 'b044d34a6e6a5e39fc524ae7ced86f0786fc6311',
    liftStatus: 'lifted-full',
    coverage: 100.0,
    source: `-- Upstream repo: https://github.com/MaximumADHD/Roblox-Client-Tracker
-- Upstream path: scripts/CoreScripts/Modules/Common/AvatarChatConstants.lua
-- Upstream commit: b044d34a6e6a5e39fc524ae7ced86f0786fc6311
-- Match method: suffix-3 | Confidence: exact
-- Lifted counterpart: lifted/ServerCoreScripts/Modules/Common/AvatarChatConstants.luau

--!nonstrict

local AvatarChatConstants = {
\tThrottleUpdateEventName = "AvatarChatThrottleUpdateEvent", -- shared between Server and Client
}

return AvatarChatConstants
`,
  },
  PropertiesPluginType: {
    name: 'pluginType',
    path: 'game.CorePackages.PropertiesPlugin.Bin.Common.pluginType',
    className: 'ModuleScript',
    origin: 'lifted',
    packageName: 'PropertiesPlugin',
    artifactPath: 'rebuild/lifted/PropertiesPlugin/PropertiesPlugin/Bin/Common/pluginType.luau',
    liftStatus: 'lifted-full',
    coverage: 100.0,
    source: `-- Lifted from PropertiesPlugin.rbxm :: PropertiesPlugin/Bin/Common/pluginType (ModuleScript)
-- Luau bytecode v7/t3 | opcode_mode=standard | protos=2 | bytes=131/131 | status=lifted-full | coverage=100.0% (7/7)

local v0 = {Asset = "Asset", Standalone = "Standalone", get = nil}
local v1 = function()
\tlocal v0 = "Standalone"
\treturn v0
end
v0.get = v1
return v0
`,
  },
  UIEditorAnalytics: {
    name: 'Analytics',
    path: 'game.CorePackages.UIEditor.Plugin.Analytics',
    className: 'ModuleScript',
    origin: 'lifted',
    packageName: 'UIEditor',
    artifactPath: 'rebuild/lifted/UIEditor/UIEditor/Plugin/Analytics.luau',
    liftStatus: 'lifted-full',
    coverage: 100.0,
    source: `-- Lifted from UIEditor.rbxm :: UIEditor/Plugin/Analytics (ModuleScript)
-- Luau bytecode v7/t3 | opcode_mode=standard | protos=3 | bytes=344/344 | status=lifted-full | coverage=100.0% (27/27)

local v0 = pcall
local v1 = function()
\tlocal v0 = game
\tlocal v2 = "RbxAnalyticsService"
\tlocal v0 = v0:GetService(v2)
\treturn v0
end
local v0, v1 = v0(v1)
local v2 = {}
local v3 = function(arg0, arg1)
\tlocal v2 = upval_0
\tif v2 then
\t\tlocal v2 = upval_1
\t\tif not v2 then
\t\t\treturn
\t\tend
\tend
\treturn
\tlocal v2 = upval_1
\tlocal v4 = "Studio"
\tlocal v5 = "UIEditorAction"
\tlocal v6 = arg1
\tv2:TrackEvent(v4, v5, v6)
\treturn
end
v2.reportEvent = v3
return v2
`,
  },
  HotModuleReplacementFlags: {
    name: 'defineLuaFlags',
    path: 'game.CorePackages.HotModuleReplacement.Bin.Common.defineLuaFlags',
    className: 'ModuleScript',
    origin: 'lifted',
    packageName: 'HotModuleReplacement',
    artifactPath: 'rebuild/lifted/HotModuleReplacement/HotModuleReplacement/Bin/Common/defineLuaFlags.luau',
    liftStatus: 'lifted-full',
    coverage: 100.0,
    source: `-- Lifted from HotModuleReplacement.rbxm :: HotModuleReplacement/Bin/Common/defineLuaFlags (ModuleScript)
-- Luau bytecode v7/t3 | opcode_mode=standard | protos=2 | bytes=266/266 | status=lifted-full | coverage=100.0% (15/15)

local v0 = game
local v2 = "EnableHotModuleReplacement"
local v3 = false
v0:DefineFastFlag(v2, v3)
local v0 = {getFFlagEnableHotModuleReplacement = nil}
local v1 = function()
\tlocal v0 = game
\tlocal v2 = "EnableHotModuleReplacement"
\tlocal v0 = v0:GetFastFlag(v2)
\treturn v0
end
v0.getFFlagEnableHotModuleReplacement = v1
return v0
`,
  },
};

function escapeHtml(text: string): string {
  return text
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;')
    .replace(/'/g, '&#39;');
}

function classSpriteStyle(className: string): string {
  const idxMap = ICON_MAP.classImages.indices;
  const idx = Object.prototype.hasOwnProperty.call(idxMap, className)
    ? idxMap[className]
    : idxMap.Folder ?? 77;
  const tile = ICON_MAP.classImages.tileSize || 16;
  return `background-image:url('${ICON_MAP.classImages.url}');background-position:-${idx * tile}px 0px;`;
}

function formatTimestamp(d = new Date()): string {
  const pad2 = (n: number) => String(n).padStart(2, '0');
  const pad3 = (n: number) => String(n).padStart(3, '0');
  return `${pad2(d.getHours())}:${pad2(d.getMinutes())}:${pad2(d.getSeconds())}.${pad3(d.getMilliseconds())}`;
}

function clampByte(n: number): number {
  if (!Number.isFinite(n)) return 0;
  return Math.max(0, Math.min(255, Math.round(n)));
}

function color3ToHex(c: StudioColor3): string {
  const r = clampByte(c.r <= 1 && c.g <= 1 && c.b <= 1 ? c.r * 255 : c.r);
  const g = clampByte(c.r <= 1 && c.g <= 1 && c.b <= 1 ? c.g * 255 : c.g);
  const b = clampByte(c.r <= 1 && c.g <= 1 && c.b <= 1 ? c.b * 255 : c.b);
  return (
    '#' +
    [r, g, b]
      .map((v) => v.toString(16).padStart(2, '0'))
      .join('')
  );
}

function hexToColor3(hex: string): StudioColor3 {
  const clean = hex.replace(/^#/, '');
  const r = parseInt(clean.slice(0, 2), 16) || 0;
  const g = parseInt(clean.slice(2, 4), 16) || 0;
  const b = parseInt(clean.slice(4, 6), 16) || 0;
  return { r, g, b };
}

function isColor3(val: unknown): val is StudioColor3 {
  if (!val || typeof val !== 'object') return false;
  const o = val as Record<string, unknown>;
  return typeof o.r === 'number' && typeof o.g === 'number' && typeof o.b === 'number';
}

function isVector3(val: unknown): val is StudioVector3 {
  if (!val || typeof val !== 'object') return false;
  const o = val as Record<string, unknown>;
  return typeof o.x === 'number' && typeof o.y === 'number' && typeof o.z === 'number';
}

function makeNode(
  id: string,
  name: string,
  className: string,
  parentPath: string | null,
  properties: Record<string, unknown>,
  children: StudioTreeNode[] = [],
  script?: StudioScriptInfo
): StudioTreeNode {
  const path = parentPath ? `${parentPath}.${name}` : name;
  return {
    id,
    name,
    className,
    path,
    parentPath,
    children,
    properties: {
      Name: name,
      ClassName: className,
      Archivable: true,
      ...properties,
    },
    script,
  };
}

/* Build recovered DataModel tree grounded in ReflectionMetadata and rebuild/runtime-set.json */
function buildRecoveredDataModel(): StudioTreeNode[] {
  const baseplate = makeNode('part-baseplate', 'Baseplate', 'Part', 'game.Workspace', {
    Color: { r: 99, g: 95, b: 98 },
    Material: 'Plastic',
    Shape: 'Block',
    Transparency: 0,
    Reflectance: 0,
    Position: { x: 0, y: -10, z: 0 },
    Size: { x: 512, y: 20, z: 512 },
    Orientation: { x: 0, y: 0, z: 0 },
    Anchored: true,
    CanCollide: true,
    Locked: true,
  });

  const spawn = makeNode('part-spawn', 'SpawnLocation', 'SpawnLocation', 'game.Workspace', {
    Color: { r: 163, g: 162, b: 165 },
    Material: 'Plastic',
    Transparency: 0,
    Position: { x: 0, y: 0.5, z: 0 },
    Size: { x: 12, y: 1, z: 12 },
    Orientation: { x: 0, y: 0, z: 0 },
    Anchored: true,
    CanCollide: true,
    Neutral: true,
    Duration: 10,
  });

  const camera = makeNode('ws-camera', 'Camera', 'Camera', 'game.Workspace', {
    CameraType: 'Fixed',
    FieldOfView: 70,
    FieldOfViewMode: 'Vertical',
    Position: { x: 0, y: 18, z: 28 },
  });

  const terrain = makeNode('ws-terrain', 'Terrain', 'Terrain', 'game.Workspace', {
    WaterColor: { r: 12, g: 84, b: 92 },
    WaterReflectance: 1,
    WaterTransparency: 0.3,
    WaterWaveSize: 0.15,
    WaterWaveSpeed: 10,
  });

  const workspace = makeNode(
    'svc-workspace',
    'Workspace',
    'Workspace',
    'game',
    {
      Gravity: 196.2,
      FallenPartsDestroyHeight: -500,
      PGSPhysicsSolverEnabled: true,
      StreamingEnabled: false,
    },
    [camera, terrain, baseplate, spawn]
  );

  const players = makeNode('svc-players', 'Players', 'Players', 'game', {
    MaxPlayers: 30,
    RespawnTime: 5,
    CharacterAutoLoads: true,
  });

  const lighting = makeNode('svc-lighting', 'Lighting', 'Lighting', 'game', {
    Ambient: { r: 138, g: 138, b: 138 },
    OutdoorAmbient: { r: 128, g: 128, b: 128 },
    Brightness: 2,
    ClockTime: 14.5,
    EnvironmentDiffuseScale: 1,
    EnvironmentSpecularScale: 1,
    ExposureCompensation: 0,
    GlobalShadows: true,
    Technology: 'ShadowMap',
  });

  const soundService = makeNode('svc-sound', 'SoundService', 'SoundService', 'game', {
    DefaultListenerLocation: 'Default',
    AmbientReverb: 'NoReverb',
    DistanceFactor: 3.33,
    DopplerScale: 1,
    RolloffScale: 1,
  });

  const defaultListenerNode = makeNode(
    'scr-default-listener',
    'DefaultListenerLocation',
    'ModuleScript',
    'game.CoreGui.CoreScripts',
    {
      Package: 'CoreScripts',
      SourceOrigin: 'upstream',
      ArtifactPath: RECOVERED_SCRIPTS.DefaultListenerLocation.artifactPath,
      UpstreamCommit: RECOVERED_SCRIPTS.DefaultListenerLocation.upstreamCommit,
      LiftStatus: 'lifted-full',
      CoveragePct: 100,
    },
    [],
    RECOVERED_SCRIPTS.DefaultListenerLocation
  );

  const coreScriptsFolder = makeNode(
    'fld-corescripts',
    'CoreScripts',
    'Folder',
    'game.CoreGui',
    {
      RecoveredFiles: 1949,
      UpstreamMatched: 1890,
      LiftedOnly: 59,
    },
    [defaultListenerNode]
  );

  const coreGui = makeNode(
    'svc-coregui',
    'CoreGui',
    'CoreGui',
    'game',
    {
      SelectionImageObject: '',
    },
    [coreScriptsFolder]
  );

  const baseOcclusionNode = makeNode(
    'scr-base-occlusion',
    'BaseOcclusion',
    'ModuleScript',
    'game.StarterPlayer.StarterPlayerScripts.PlayerModule.CameraModule',
    {
      Package: 'PlayerScripts',
      SourceOrigin: 'upstream',
      ArtifactPath: RECOVERED_SCRIPTS.BaseOcclusion.artifactPath,
      UpstreamCommit: RECOVERED_SCRIPTS.BaseOcclusion.upstreamCommit,
      LiftStatus: 'lifted-full',
      CoveragePct: 100,
    },
    [],
    RECOVERED_SCRIPTS.BaseOcclusion
  );

  const cameraModule = makeNode(
    'fld-cameramodule',
    'CameraModule',
    'ModuleScript',
    'game.StarterPlayer.StarterPlayerScripts.PlayerModule',
    {
      Package: 'PlayerScripts',
      RecoveredFiles: 124,
    },
    [baseOcclusionNode]
  );

  const playerModule = makeNode(
    'fld-playermodule',
    'PlayerModule',
    'ModuleScript',
    'game.StarterPlayer.StarterPlayerScripts',
    {
      Package: 'PlayerScripts',
    },
    [cameraModule]
  );

  const starterPlayerScripts = makeNode(
    'svc-sps',
    'StarterPlayerScripts',
    'StarterPlayerScripts',
    'game.StarterPlayer',
    {},
    [playerModule]
  );

  const starterPlayer = makeNode(
    'svc-starterplayer',
    'StarterPlayer',
    'StarterPlayer',
    'game',
    {
      CharacterWalkSpeed: 16,
      CharacterJumpPower: 50,
      CameraMaxZoomDistance: 400,
      CameraMinZoomDistance: 0.5,
    },
    [starterPlayerScripts]
  );

  const avatarChatNode = makeNode(
    'scr-avatar-chat',
    'AvatarChatConstants',
    'ModuleScript',
    'game.ServerScriptService.ServerCoreScripts',
    {
      Package: 'ServerCoreScripts',
      SourceOrigin: 'upstream',
      ArtifactPath: RECOVERED_SCRIPTS.AvatarChatConstants.artifactPath,
      UpstreamCommit: RECOVERED_SCRIPTS.AvatarChatConstants.upstreamCommit,
      LiftStatus: 'lifted-full',
      CoveragePct: 100,
    },
    [],
    RECOVERED_SCRIPTS.AvatarChatConstants
  );

  const serverCoreFolder = makeNode(
    'fld-servercorescripts',
    'ServerCoreScripts',
    'Folder',
    'game.ServerScriptService',
    {
      RecoveredFiles: 96,
      UpstreamMatched: 93,
      LiftedOnly: 3,
    },
    [avatarChatNode]
  );

  const serverScriptService = makeNode(
    'svc-sss',
    'ServerScriptService',
    'ServerScriptService',
    'game',
    {
      LoadStringEnabled: false,
    },
    [serverCoreFolder]
  );

  const pluginTypeNode = makeNode(
    'scr-props-plugintype',
    'pluginType',
    'ModuleScript',
    'game.CorePackages.PropertiesPlugin.Bin.Common',
    {
      Package: 'PropertiesPlugin',
      SourceOrigin: 'lifted',
      ArtifactPath: RECOVERED_SCRIPTS.PropertiesPluginType.artifactPath,
      BytecodeFormat: 'Luau v7/t3',
      LiftStatus: 'lifted-full',
      CoveragePct: 100,
    },
    [],
    RECOVERED_SCRIPTS.PropertiesPluginType
  );

  const propsPluginFolder = makeNode(
    'pkg-propsplugin',
    'PropertiesPlugin',
    'Plugin',
    'game.CorePackages',
    {
      RecoveredFiles: 3408,
      UpstreamMatched: 1711,
      LiftedOnly: 1341,
    },
    [
      makeNode(
        'pkg-propsplugin-bin',
        'Bin',
        'Folder',
        'game.CorePackages.PropertiesPlugin',
        {},
        [
          makeNode(
            'pkg-propsplugin-common',
            'Common',
            'Folder',
            'game.CorePackages.PropertiesPlugin.Bin',
            {},
            [pluginTypeNode]
          ),
        ]
      ),
    ]
  );

  const uiEditorAnalyticsNode = makeNode(
    'scr-uieditor-analytics',
    'Analytics',
    'ModuleScript',
    'game.CorePackages.UIEditor.Plugin',
    {
      Package: 'UIEditor',
      SourceOrigin: 'lifted',
      ArtifactPath: RECOVERED_SCRIPTS.UIEditorAnalytics.artifactPath,
      BytecodeFormat: 'Luau v7/t3',
      LiftStatus: 'lifted-full',
      CoveragePct: 100,
    },
    [],
    RECOVERED_SCRIPTS.UIEditorAnalytics
  );

  const uiEditorFolder = makeNode(
    'pkg-uieditor',
    'UIEditor',
    'Plugin',
    'game.CorePackages',
    {
      RecoveredFiles: 38,
      UpstreamMatched: 0,
      LiftedOnly: 20,
    },
    [
      makeNode(
        'pkg-uieditor-plugin',
        'Plugin',
        'Folder',
        'game.CorePackages.UIEditor',
        {},
        [uiEditorAnalyticsNode]
      ),
    ]
  );

  const hmrFlagsNode = makeNode(
    'scr-hmr-flags',
    'defineLuaFlags',
    'ModuleScript',
    'game.CorePackages.HotModuleReplacement.Bin.Common',
    {
      Package: 'HotModuleReplacement',
      SourceOrigin: 'lifted',
      ArtifactPath: RECOVERED_SCRIPTS.HotModuleReplacementFlags.artifactPath,
      BytecodeFormat: 'Luau v7/t3',
      LiftStatus: 'lifted-full',
      CoveragePct: 100,
    },
    [],
    RECOVERED_SCRIPTS.HotModuleReplacementFlags
  );

  const hmrFolder = makeNode(
    'pkg-hmr',
    'HotModuleReplacement',
    'Plugin',
    'game.CorePackages',
    {
      RecoveredFiles: 3,
      UpstreamMatched: 0,
      LiftedOnly: 1,
    },
    [
      makeNode(
        'pkg-hmr-bin',
        'Bin',
        'Folder',
        'game.CorePackages.HotModuleReplacement',
        {},
        [
          makeNode(
            'pkg-hmr-common',
            'Common',
            'Folder',
            'game.CorePackages.HotModuleReplacement.Bin',
            {},
            [hmrFlagsNode]
          ),
        ]
      ),
    ]
  );

  const corePackages = makeNode(
    'svc-corepackages',
    'CorePackages',
    'CorePackages',
    'game',
    {
      RuntimePackages: RECOVERED_REBUILD_STATS.runtimePackages,
      RuntimeModules: RECOVERED_REBUILD_STATS.runtimeModules,
      UpstreamMatched: RECOVERED_REBUILD_STATS.executableUpstream,
      LiftedOnly: RECOVERED_REBUILD_STATS.executableLifted,
    },
    [propsPluginFolder, uiEditorFolder, hmrFolder]
  );

  const dataModel = makeNode(
    'root-datamodel',
    'game',
    'DataModel',
    null,
    {
      PlaceId: 0,
      GameId: 0,
      RecoveredFiles: RECOVERED_REBUILD_STATS.totalFiles,
      ReflectionClasses: RECOVERED_REBUILD_STATS.reflectionClassCount,
    },
    [workspace, players, lighting, soundService, coreGui, starterPlayer, serverScriptService, corePackages]
  );

  return [dataModel];
}

/* Normalize caller-supplied tree (nested or flat StudioExplorerNode[]) */
function normalizeInputTree(raw: unknown[]): StudioTreeNode[] {
  if (!Array.isArray(raw) || raw.length === 0) {
    return buildRecoveredDataModel();
  }

  const first = raw[0] as Record<string, unknown> | null;
  if (first && typeof first === 'object' && 'parentId' in first && !('children' in first)) {
    // Flat parentId array (matches StudioExplorerNode from studio-wasm-ui.ts)
    const byId = new Map<string, StudioTreeNode>();
    const pending: Array<{ node: StudioTreeNode; parentId: string }> = [];

    for (let i = 0; i < raw.length; i++) {
      const item = raw[i] as Record<string, unknown>;
      const id = String(item.id ?? i);
      const name = String(item.name ?? 'Instance');
      const className = String(item.className ?? 'Instance');
      const props: Record<string, unknown> = {
        Name: name,
        ClassName: className,
        Archivable: true,
        ...(typeof item.properties === 'object' && item.properties ? (item.properties as Record<string, unknown>) : {}),
      };
      const node: StudioTreeNode = {
        id,
        name,
        className,
        path: name,
        parentPath: null,
        children: [],
        properties: props,
        viewportId: typeof item.id === 'number' ? item.id : undefined,
      };
      byId.set(id, node);
      const pid = item.parentId !== undefined && item.parentId !== null ? String(item.parentId) : '';
      pending.push({ node, parentId: pid });
    }

    const roots: StudioTreeNode[] = [];
    for (const { node, parentId } of pending) {
      const parent = parentId ? byId.get(parentId) : undefined;
      if (parent && parent !== node) {
        parent.children.push(node);
      } else {
        roots.push(node);
      }
    }

    const assignPaths = (nodes: StudioTreeNode[], parentPath: string | null) => {
      for (const n of nodes) {
        n.parentPath = parentPath;
        n.path = parentPath ? `${parentPath}.${n.name}` : n.name;
        assignPaths(n.children, n.path);
      }
    };
    assignPaths(roots, null);
    return roots.length > 0 ? roots : buildRecoveredDataModel();
  }

  const convertNested = (item: unknown, parentPath: string | null, idx: number): StudioTreeNode | null => {
    if (!item || typeof item !== 'object') return null;
    const o = item as Record<string, unknown>;
    const name = String(o.name ?? o.Name ?? `Instance_${idx}`);
    const className = String(o.className ?? o.ClassName ?? 'Instance');
    const path = typeof o.path === 'string' && o.path.trim()
      ? o.path.trim()
      : parentPath
        ? `${parentPath}.${name}`
        : name;
    const id = String(o.id ?? path);
    const props: Record<string, unknown> = {
      Name: name,
      ClassName: className,
      Archivable: true,
      ...(typeof o.properties === 'object' && o.properties ? (o.properties as Record<string, unknown>) : {}),
    };

    let scriptInfo: StudioScriptInfo | undefined;
    const upstreamSrc = typeof o.upstreamSource === 'string' ? o.upstreamSource : undefined;
    const liftedSrc = typeof o.liftedSource === 'string' ? o.liftedSource : undefined;
    const plainSrc = typeof o.source === 'string' ? o.source : undefined;
    if (upstreamSrc || liftedSrc || plainSrc) {
      const chosen = upstreamSrc ?? liftedSrc ?? plainSrc ?? '';
      const isBinary =
        !upstreamSrc &&
        (o.sourceOrigin === 'lifted' ||
          o.sourceOrigin === 'bytecode' ||
          o.origin === 'lifted' ||
          chosen.startsWith('-- Lifted from '));
      scriptInfo = {
        name,
        path,
        className,
        source: chosen,
        origin: isBinary ? 'lifted' : 'upstream',
        packageName: String(o.packageName ?? o.package ?? 'RecoveredRuntime'),
        artifactPath: String(o.artifactPath ?? o.upstream_path ?? o.lifted_path ?? path),
        upstreamCommit: typeof o.upstreamCommit === 'string' ? o.upstreamCommit : undefined,
        liftStatus: typeof o.liftStatus === 'string' ? o.liftStatus : undefined,
        coverage: typeof o.coverage === 'number' ? o.coverage : undefined,
      };
    }

    const rawChildren = Array.isArray(o.children) ? o.children : [];
    const children: StudioTreeNode[] = [];
    for (let i = 0; i < rawChildren.length; i++) {
      const child = convertNested(rawChildren[i], path, i);
      if (child) children.push(child);
    }

    return {
      id,
      name,
      className,
      path,
      parentPath,
      children,
      properties: props,
      script: scriptInfo,
      viewportId: typeof o.viewportId === 'number' ? o.viewportId : undefined,
    };
  };

  const out: StudioTreeNode[] = [];
  for (let i = 0; i < raw.length; i++) {
    const n = convertNested(raw[i], null, i);
    if (n) out.push(n);
  }
  return out.length > 0 ? out : buildRecoveredDataModel();
}

function normalizeScriptInput(raw: unknown): StudioScriptInfo | null {
  if (!raw) return null;
  if (typeof raw === 'string') {
    const isBinary = raw.startsWith('-- Lifted from ');
    return {
      name: 'Script',
      path: 'game.ServerScriptService.Script',
      className: 'Script',
      source: raw,
      origin: isBinary ? 'lifted' : 'upstream',
      packageName: 'RecoveredRuntime',
      artifactPath: isBinary ? 'rebuild/lifted/' : 'rebuild/upstream/',
    };
  }
  if (typeof raw === 'object') {
    const o = raw as Record<string, unknown>;
    const upstreamSrc = typeof o.upstreamSource === 'string' ? o.upstreamSource : undefined;
    const liftedSrc = typeof o.liftedSource === 'string' ? o.liftedSource : undefined;
    const src = upstreamSrc ?? liftedSrc ?? (typeof o.source === 'string' ? o.source : '');
    if (!src) return null;
    const isBinary =
      !upstreamSrc &&
      (o.origin === 'lifted' ||
        o.sourceOrigin === 'lifted' ||
        o.sourceOrigin === 'bytecode' ||
        src.startsWith('-- Lifted from '));
    return {
      name: String(o.name ?? 'Script'),
      path: String(o.path ?? o.instance_path ?? 'game.Script'),
      className: String(o.className ?? 'ModuleScript'),
      source: src,
      origin: isBinary ? 'lifted' : 'upstream',
      packageName: String(o.packageName ?? o.package ?? 'RecoveredRuntime'),
      artifactPath: String(o.artifactPath ?? o.upstream_path ?? o.lifted_path ?? 'rebuild/'),
      upstreamCommit: typeof o.upstreamCommit === 'string' ? o.upstreamCommit : undefined,
      liftStatus: typeof o.liftStatus === 'string' ? o.liftStatus : undefined,
      coverage: typeof o.coverage === 'number' ? o.coverage : undefined,
    };
  }
  return null;
}

function classifyPropertyCategory(propName: string): string {
  if (propName === 'Name' || propName === 'ClassName' || propName === 'Parent' || propName === 'Archivable') {
    return 'Data';
  }
  if (
    propName === 'Color' ||
    propName === 'Ambient' ||
    propName === 'OutdoorAmbient' ||
    propName === 'WaterColor' ||
    propName === 'Material' ||
    propName === 'Transparency' ||
    propName === 'Reflectance' ||
    propName === 'Brightness' ||
    propName === 'GlobalShadows' ||
    propName === 'Technology'
  ) {
    return 'Appearance';
  }
  if (propName === 'Position' || propName === 'Size' || propName === 'Orientation' || propName === 'FieldOfView') {
    return 'Transform';
  }
  if (
    propName === 'Package' ||
    propName === 'SourceOrigin' ||
    propName === 'ArtifactPath' ||
    propName === 'UpstreamCommit' ||
    propName === 'BytecodeFormat' ||
    propName === 'LiftStatus' ||
    propName === 'CoveragePct' ||
    propName === 'RecoveredFiles' ||
    propName === 'UpstreamMatched' ||
    propName === 'LiftedOnly'
  ) {
    return 'Recovered Provenance';
  }
  return 'Behavior';
}

function extractColor3(val: unknown): StudioColor3 | null {
  if (!val || typeof val !== 'object') return null;
  const o = val as Record<string, unknown>;
  if (typeof o.r === 'number' && typeof o.g === 'number' && typeof o.b === 'number') {
    return { r: o.r, g: o.g, b: o.b };
  }
  if (typeof o.R === 'number' && typeof o.G === 'number' && typeof o.B === 'number') {
    return { r: o.R, g: o.G, b: o.B };
  }
  return null;
}

function extractVector3(val: unknown): StudioVector3 | null {
  if (!val || typeof val !== 'object') return null;
  const o = val as Record<string, unknown>;
  if (typeof o.x === 'number' && typeof o.y === 'number' && typeof o.z === 'number') {
    return { x: o.x, y: o.y, z: o.z };
  }
  if (typeof o.X === 'number' && typeof o.Y === 'number' && typeof o.Z === 'number') {
    return { x: o.X, y: o.Y, z: o.Z };
  }
  return null;
}

function extractEnumName(val: unknown): string {
  if (typeof val === 'string') return val;
  if (val && typeof val === 'object') {
    const o = val as Record<string, unknown>;
    if (typeof o.Name === 'string') return o.Name;
    if (typeof o.name === 'string') return o.name;
  }
  return val === null || val === undefined ? '' : String(val);
}

function resolveLiveApiInstance(api: StudioApiBridge | undefined, node: StudioTreeNode): unknown | null {
  if (!api) return null;
  try {
    if (typeof node.viewportId === 'number') {
      const byId = api.getInstance(node.viewportId);
      if (byId) return byId;
    }
    const candidates = [
      node.path,
      node.path.replace(/^game\./, ''),
      node.path.replace(/\//g, '.'),
      node.path.replace(/^game\./, '').replace(/\//g, '.'),
    ];
    for (const c of candidates) {
      if (!c) continue;
      const hit = api.getInstanceByPath(c);
      if (hit) return hit;
    }
  } catch {
    return null;
  }
  return null;
}

interface ResolvedPropertySet {
  entries: StudioPropertyEntry[];
  source: 'live-api' | 'metadata-fallback';
  liveInstance: unknown | null;
}

function buildPropertyEntries(node: StudioTreeNode, api?: StudioApiBridge): ResolvedPropertySet {
  const entries: StudioPropertyEntry[] = [];
  const seen = new Set<string>();
  const liveInstance = resolveLiveApiInstance(api, node);

  const pushProp = (
    name: string,
    val: unknown,
    forceReadonly = false,
    explicitCategory?: string,
    explicitEnumValues?: string[]
  ) => {
    if (seen.has(name)) return;
    seen.add(name);
    const category = explicitCategory || classifyPropertyCategory(name);
    const isReadonly =
      forceReadonly ||
      name === 'ClassName' ||
      name === 'Parent' ||
      category === 'Recovered Provenance';

    if (isReadonly) {
      entries.push({
        name,
        category,
        kind: 'readonly',
        value: val === null || val === undefined ? 'nil' : extractEnumName(val),
        readonly: true,
      });
      return;
    }

    const c3 = extractColor3(val);
    const v3 = extractVector3(val);
    const enumOpts =
      explicitEnumValues && explicitEnumValues.length > 0
        ? explicitEnumValues
        : Object.prototype.hasOwnProperty.call(ENUM_OPTIONS, name)
          ? ENUM_OPTIONS[name]
          : undefined;

    if (c3) {
      entries.push({ name, category, kind: 'color3', value: c3 });
    } else if (v3) {
      entries.push({ name, category, kind: 'vector3', value: v3 });
    } else if (typeof val === 'boolean') {
      entries.push({ name, category, kind: 'boolean', value: val });
    } else if (typeof val === 'number') {
      entries.push({ name, category, kind: 'number', value: val });
    } else if (enumOpts) {
      entries.push({
        name,
        category,
        kind: 'enum',
        value: extractEnumName(val),
        enumValues: enumOpts,
      });
    } else {
      entries.push({
        name,
        category,
        kind: 'string',
        value: val === null || val === undefined ? '' : extractEnumName(val),
      });
    }
  };

  if (api && liveInstance) {
    const liveName = api.getProperty(liveInstance, 'Name');
    const liveClass = api.getProperty(liveInstance, 'ClassName');
    const liveParent = api.getProperty(liveInstance, 'Parent');
    pushProp('Name', liveName ?? node.name, false, 'Data');
    pushProp('ClassName', liveClass ?? node.className, true, 'Data');
    pushProp('Parent', liveParent ? extractEnumName(liveParent) : (node.parentPath ?? 'nil'), true, 'Data');

    const metaProps = api.getProperties ? api.getProperties(node.className) : [];
    const maxProps = 128;
    let added = 0;
    for (const def of metaProps) {
      if (added >= maxProps) break;
      if (def.deprecated || seen.has(def.name)) continue;
      if (def.type_category === 'Class') continue;
      const liveVal = api.getProperty(liveInstance, def.name);
      if (liveVal === undefined) continue;
      let enumValues: string[] | undefined;
      if (def.type_category === 'Enum' && api.Enums && api.Enums[def.type]) {
        enumValues = Object.keys(api.Enums[def.type]);
      }
      pushProp(def.name, liveVal, Boolean(def.readonly), def.category || undefined, enumValues);
      added++;
    }

    for (const [k, v] of Object.entries(node.properties)) {
      if (classifyPropertyCategory(k) === 'Recovered Provenance') {
        pushProp(k, v, true, 'Recovered Provenance');
      }
    }

    return { entries, source: 'live-api', liveInstance };
  }

  pushProp('Name', node.name, false);
  pushProp('ClassName', node.className, true);
  pushProp('Parent', node.parentPath ?? 'nil', true);

  for (const [k, v] of Object.entries(node.properties)) {
    if (k === 'Name' || k === 'ClassName' || k === 'Parent') continue;
    pushProp(k, v, false);
  }

  return { entries, source: 'metadata-fallback', liveInstance: null };
}

export function mountStudioPanels(
  host: HTMLElement,
  opts: StudioPanelsOptions
): StudioPanelsHandle {
  const win = window as LuauVmWindow;

  let treeRoots: StudioTreeNode[] = normalizeInputTree(opts.tree);
  const nodeByPath = new Map<string, StudioTreeNode>();
  const expandedPaths = new Set<string>([
    'game',
    'game.Workspace',
    'game.CoreGui',
    'game.CoreGui.CoreScripts',
    'game.CorePackages',
    'game.CorePackages.PropertiesPlugin',
    'game.CorePackages.PropertiesPlugin.Bin',
    'game.CorePackages.PropertiesPlugin.Bin.Common',
  ]);
  const collapsedPropGroups = new Set<string>();

  let selectedPath = '';
  let explorerFilter = '';
  let propsFilter = '';
  let activeScript: StudioScriptInfo =
    normalizeScriptInput(opts.script) ?? RECOVERED_SCRIPTS.DefaultListenerLocation;
  let currentLine = 1;
  let outputSeq = 1;
  let outputEntries: StudioOutputEntry[] = [];
  let outputLevelFilter: 'all' | StudioOutputLevel = 'all';
  let outputSearch = '';
  let outputShowTs = true;
  let outputAutoscroll = true;
  let destroyed = false;

  const indexTree = () => {
    nodeByPath.clear();
    const walk = (nodes: StudioTreeNode[]) => {
      for (const n of nodes) {
        nodeByPath.set(n.path, n);
        walk(n.children);
      }
    };
    walk(treeRoots);
  };
  indexTree();

  // Merge live Luau VM runtime ops if present
  if (win.__luauVm && Array.isArray(win.__luauVm.domOps) && win.__luauVm.domOps.length > 0) {
    const vmOps = win.__luauVm.domOps;
    const vmChildren: StudioTreeNode[] = [];
    for (const op of vmOps) {
      if (op.op === 'createInstance' && op.id !== undefined) {
        const cls = op.className || 'Instance';
        const nm = op.name || `${cls}_${op.id}`;
        vmChildren.push(
          makeNode(`luau-vm-${op.id}`, nm, cls, 'game.LuauVmRuntime', {
            RuntimeId: op.id,
            SourceOrigin: 'luau_lift.wasm',
          })
        );
      }
    }
    if (vmChildren.length > 0 && treeRoots[0]) {
      const vmFolder = makeNode(
        'fld-luau-vm',
        'LuauVmRuntime',
        'Folder',
        treeRoots[0].path,
        {
          StepsExecuted: win.__luauVm.steps ?? 0,
          ModuleUrl: win.__luauVm.moduleUrl ?? '/studio-wasm/studio_boot_module.luau',
        },
        vmChildren
      );
      treeRoots[0].children.push(vmFolder);
      indexTree();
    }
  }

  // Pick initial selection
  if (nodeByPath.has('game.Workspace.Baseplate')) {
    selectedPath = 'game.Workspace.Baseplate';
  } else if (treeRoots[0]) {
    selectedPath = treeRoots[0].path;
  }

  // Build DOM skeleton
  host.innerHTML = '';
  const root = document.createElement('div');
  root.className = 'sp-root';
  root.setAttribute('data-studio-panels', '1');
  root.innerHTML = `
    <div class="sp-col-main">
      <section class="sp-panel sp-panel-editor" data-panel="script-editor" aria-label="Script Editor">
        <header class="sp-panel-header">
          <div class="sp-panel-title-wrap">
            <span class="sp-panel-title">Script Editor</span>
            <span class="sp-panel-meta" data-role="ed-lang">Luau</span>
          </div>
          <span class="sp-panel-meta" data-role="ed-caret">Ln 1, Col 1</span>
        </header>
        <div class="sp-ed-toolbar">
          <div class="sp-ed-file">
            <span class="sp-class-icon" data-role="ed-icon" aria-hidden="true"></span>
            <span class="sp-ed-path" data-role="ed-path"></span>
            <span class="sp-badge" data-role="ed-badge"></span>
          </div>
          <div class="sp-ed-actions">
            <button type="button" class="sp-btn" data-action="ed-save" title="Save and run (Ctrl+S)">Save</button>
            <button type="button" class="sp-btn sp-btn-primary" data-action="ed-run" title="Run script (Ctrl+Enter)">Run</button>
          </div>
        </div>
        <div class="sp-ed-workspace">
          <div class="sp-ed-gutter" data-role="ed-gutter" aria-hidden="true"></div>
          <div class="sp-ed-text-wrap">
            <div class="sp-ed-line-highlight" data-role="ed-line-hi"></div>
            <textarea class="sp-ed-textarea" data-role="ed-textarea" spellcheck="false" autocomplete="off" autocorrect="off" autocapitalize="off" aria-label="Luau script source"></textarea>
          </div>
        </div>
        <footer class="sp-ed-status">
          <span class="sp-ed-provenance" data-role="ed-provenance"></span>
          <span data-role="ed-shortcut">Ctrl+S / Ctrl+Enter: Run</span>
        </footer>
      </section>

      <section class="sp-panel sp-panel-output" data-panel="output" aria-label="Output">
        <header class="sp-panel-header">
          <div class="sp-panel-title-wrap">
            <span class="sp-panel-title">Output</span>
            <span class="sp-panel-meta" data-role="out-count">0 messages</span>
          </div>
          <button type="button" class="sp-btn" data-action="out-clear">Clear</button>
        </header>
        <div class="sp-out-toolbar">
          <input type="search" class="sp-search-input" data-role="out-search" placeholder="Filter output..." aria-label="Filter output" />
          <div class="sp-out-levels" role="group" aria-label="Output levels">
            <button type="button" class="sp-btn is-active" data-out-lvl="all">All</button>
            <button type="button" class="sp-btn" data-out-lvl="print">Print</button>
            <button type="button" class="sp-btn" data-out-lvl="warn">Warn</button>
            <button type="button" class="sp-btn" data-out-lvl="error">Error</button>
          </div>
          <button type="button" class="sp-btn is-active" data-action="out-ts" aria-pressed="true">Time</button>
          <button type="button" class="sp-btn is-active" data-action="out-scroll" aria-pressed="true">Auto</button>
        </div>
        <div class="sp-out-list" data-role="out-list" role="log" aria-live="polite"></div>
      </section>
    </div>

    <div class="sp-col-side">
      <section class="sp-panel sp-panel-explorer" data-panel="explorer" aria-label="Explorer">
        <header class="sp-panel-header">
          <div class="sp-panel-title-wrap">
            <span class="sp-panel-title">Explorer</span>
            <span class="sp-panel-meta" data-role="exp-count"></span>
          </div>
        </header>
        <div class="sp-toolbar">
          <input type="search" class="sp-search-input" data-role="exp-search" placeholder="Filter workspace..." aria-label="Filter Explorer" />
        </div>
        <div class="sp-exp-cols">
          <span>Name</span>
          <span>Class</span>
        </div>
        <div class="sp-exp-tree" data-role="exp-tree" role="tree" tabindex="0"></div>
      </section>

      <section class="sp-panel sp-panel-properties" data-panel="properties" aria-label="Properties">
        <header class="sp-panel-header">
          <div class="sp-panel-title-wrap">
            <span class="sp-panel-title">Properties</span>
            <span class="sp-panel-meta" data-role="props-class-tag"></span>
          </div>
        </header>
        <div class="sp-props-summary" data-role="props-summary"></div>
        <div class="sp-toolbar">
          <input type="search" class="sp-search-input" data-role="props-search" placeholder="Filter Properties..." aria-label="Filter Properties" />
        </div>
        <div class="sp-props-body" data-role="props-body"></div>
      </section>
    </div>
  `;
  host.appendChild(root);

  const q = <T extends HTMLElement>(sel: string): T => root.querySelector(sel) as T;

  const expCountEl = q<HTMLElement>('[data-role="exp-count"]');
  const expSearchEl = q<HTMLInputElement>('[data-role="exp-search"]');
  const expTreeEl = q<HTMLElement>('[data-role="exp-tree"]');

  const propsClassTagEl = q<HTMLElement>('[data-role="props-class-tag"]');
  const propsSummaryEl = q<HTMLElement>('[data-role="props-summary"]');
  const propsSearchEl = q<HTMLInputElement>('[data-role="props-search"]');
  const propsBodyEl = q<HTMLElement>('[data-role="props-body"]');

  const edCaretEl = q<HTMLElement>('[data-role="ed-caret"]');
  const edIconEl = q<HTMLElement>('[data-role="ed-icon"]');
  const edPathEl = q<HTMLElement>('[data-role="ed-path"]');
  const edBadgeEl = q<HTMLElement>('[data-role="ed-badge"]');
  const edGutterEl = q<HTMLElement>('[data-role="ed-gutter"]');
  const edLineHiEl = q<HTMLElement>('[data-role="ed-line-hi"]');
  const edTextareaEl = q<HTMLTextAreaElement>('[data-role="ed-textarea"]');
  const edProvenanceEl = q<HTMLElement>('[data-role="ed-provenance"]');
  const edSaveBtn = q<HTMLButtonElement>('[data-action="ed-save"]');
  const edRunBtn = q<HTMLButtonElement>('[data-action="ed-run"]');

  const outCountEl = q<HTMLElement>('[data-role="out-count"]');
  const outSearchEl = q<HTMLInputElement>('[data-role="out-search"]');
  const outListEl = q<HTMLElement>('[data-role="out-list"]');
  const outClearBtn = q<HTMLButtonElement>('[data-action="out-clear"]');
  const outTsBtn = q<HTMLButtonElement>('[data-action="out-ts"]');
  const outScrollBtn = q<HTMLButtonElement>('[data-action="out-scroll"]');
  const outLvlBtns = Array.from(root.querySelectorAll<HTMLButtonElement>('[data-out-lvl]'));

  /* Output logging */
  function appendOutput(level: StudioOutputLevel, text: string, source = 'Studio'): void {
    outputEntries.push({
      id: outputSeq++,
      ts: formatTimestamp(),
      level,
      source,
      text,
    });
    if (outputEntries.length > 500) {
      outputEntries = outputEntries.slice(outputEntries.length - 500);
    }
    renderOutput();
  }

  function renderOutput(): void {
    const query = outputSearch.trim().toLowerCase();
    const filtered = outputEntries.filter((e) => {
      if (outputLevelFilter !== 'all' && e.level !== outputLevelFilter) return false;
      if (query && !e.text.toLowerCase().includes(query) && !e.source.toLowerCase().includes(query)) {
        return false;
      }
      return true;
    });

    outCountEl.textContent = `${filtered.length} / ${outputEntries.length} messages`;
    if (filtered.length === 0) {
      outListEl.innerHTML = `<div class="sp-empty">No output messages matching current filter.</div>`;
      return;
    }

    outListEl.innerHTML = filtered
      .map((e) => {
        const tsHtml = outputShowTs ? `<span class="sp-out-ts">${escapeHtml(e.ts)}</span>` : '';
        return `<div class="sp-out-line is-${e.level}" data-out-level="${e.level}">
          ${tsHtml}
          <span class="sp-out-lvl">${e.level}</span>
          <span class="sp-out-src">[${escapeHtml(e.source)}]</span>
          <span class="sp-out-msg">${escapeHtml(e.text)}</span>
        </div>`;
      })
      .join('');

    if (outputAutoscroll) {
      outListEl.scrollTop = outListEl.scrollHeight;
    }
  }

  /* Script Editor rendering and caret sync */
  function updateEditorGutterAndHighlight(): void {
    const text = edTextareaEl.value;
    const lines = text.split('\n');
    const lineCount = Math.max(1, lines.length);

    const caretPos = edTextareaEl.selectionStart || 0;
    const before = text.slice(0, caretPos);
    const curLine = before.split('\n').length;
    const lastNl = before.lastIndexOf('\n');
    const curCol = caretPos - lastNl;
    currentLine = curLine;

    edCaretEl.textContent = `Ln ${curLine}, Col ${curCol}`;

    let gutterHtml = '';
    for (let i = 1; i <= lineCount; i++) {
      gutterHtml += `<div class="sp-ed-gutter-line${i === curLine ? ' is-current' : ''}">${i}</div>`;
    }
    edGutterEl.innerHTML = gutterHtml;
    edGutterEl.scrollTop = edTextareaEl.scrollTop;

    const offsetY = (curLine - 1) * 18 - edTextareaEl.scrollTop;
    edLineHiEl.style.transform = `translateY(${offsetY}px)`;
  }

  function renderScriptEditor(): void {
    edIconEl.setAttribute('style', classSpriteStyle(activeScript.className));
    edPathEl.textContent = activeScript.path;
    edPathEl.title = activeScript.artifactPath;

    if (activeScript.origin === 'lifted') {
      const cov = activeScript.coverage !== undefined ? ` (${activeScript.coverage.toFixed(1)}%)` : '';
      edBadgeEl.textContent = `Lifted Bytecode${cov}`;
      edBadgeEl.className = 'sp-badge is-binary';
      edBadgeEl.setAttribute('data-source-origin', 'lifted');
      edProvenanceEl.textContent = `${activeScript.packageName} | ${activeScript.artifactPath}`;
    } else {
      edBadgeEl.textContent = 'Upstream Source';
      edBadgeEl.className = 'sp-badge is-upstream';
      edBadgeEl.setAttribute('data-source-origin', 'upstream');
      const shortCommit = activeScript.upstreamCommit ? activeScript.upstreamCommit.slice(0, 10) : 'upstream';
      edProvenanceEl.textContent = `${activeScript.packageName} @ ${shortCommit} | ${activeScript.artifactPath}`;
    }

    edTextareaEl.value = activeScript.source;
    edTextareaEl.scrollTop = 0;
    edTextareaEl.setSelectionRange(0, 0);
    updateEditorGutterAndHighlight();
  }

  function runActiveScript(trigger: 'save' | 'run'): void {
    const src = edTextareaEl.value;
    activeScript.source = src;
    const node = nodeByPath.get(activeScript.path);
    if (node && node.script) {
      node.script.source = src;
    }

    appendOutput('info', `${trigger === 'save' ? 'Saved and ran' : 'Ran'} ${activeScript.path} (${src.length} bytes)`, 'ScriptEditor');

    // Surface print/warn/error literals from script source when no external VM captures them
    const callRe = /\b(print|warn|error)\s*\(\s*["']([^"']+)["']\s*\)/g;
    let m: RegExpExecArray | null;
    while ((m = callRe.exec(src)) !== null) {
      const lvl = m[1] as StudioOutputLevel;
      appendOutput(lvl, m[2], activeScript.name);
    }

    if (opts.onRun) {
      try {
        opts.onRun(src);
      } catch (err) {
        appendOutput('error', err instanceof Error ? err.message : String(err), 'Runtime');
      }
    }

    host.dispatchEvent(
      new CustomEvent('studio-panel-run', {
        bubbles: true,
        detail: { path: activeScript.path, source: src, trigger },
      })
    );
  }

interface RawExplorerTreeManifest {
  source?: string;
  package_count?: number;
  node_count?: number;
  packages?: Record<string, number>;
  nodes?: Array<{
    id: number;
    parentId: number | null;
    name: string;
    className: string;
    path?: string;
    instancePath?: string;
    container?: string;
  }>;
}

/* Convert rebuild/explorer-tree.json (16,089 RBXM nodes) into StudioTreeNode roots in O(N) */
function buildNodesFromExplorerManifest(
  manifest: RawExplorerTreeManifest,
  mountParentPath = 'game.CorePackages'
): StudioTreeNode[] {
  const rawNodes = Array.isArray(manifest.nodes) ? manifest.nodes : [];
  if (rawNodes.length === 0) return [];

  const byId = new Map<number, StudioTreeNode>();
  const roots: StudioTreeNode[] = [];

  for (let i = 0; i < rawNodes.length; i++) {
    const r = rawNodes[i];
    const name = String(r.name || 'Instance');
    const className = String(r.className || 'Instance');
    const instPath = String(r.instancePath || r.path || name);
    const fullPath = `${mountParentPath}.${instPath.replace(/\//g, '.')}`;
    let matchedScript: StudioScriptInfo | undefined;
    if (instPath.endsWith('PropertiesPlugin/Bin/Common/pluginType') || instPath.endsWith('Bin/Common/pluginType')) {
      matchedScript = RECOVERED_SCRIPTS.PropertiesPluginType;
    } else if (instPath.endsWith('UIEditor/Plugin/Analytics') || instPath.endsWith('Plugin/Analytics')) {
      matchedScript = RECOVERED_SCRIPTS.UIEditorAnalytics;
    } else if (instPath.endsWith('HotModuleReplacement/Bin/Common/defineLuaFlags')) {
      matchedScript = RECOVERED_SCRIPTS.HotModuleReplacementFlags;
    } else if (instPath.endsWith('Modules/Common/AvatarChatConstants')) {
      matchedScript = RECOVERED_SCRIPTS.AvatarChatConstants;
    }

    const node: StudioTreeNode = {
      id: `rbxm-${r.id}`,
      name,
      className,
      path: fullPath,
      parentPath: mountParentPath,
      children: [],
      properties: {
        Name: name,
        ClassName: className,
        Archivable: true,
        InstancePath: instPath,
        ...(r.container ? { ArtifactPath: r.container } : {}),
      },
      script: matchedScript,
      viewportId: typeof r.id === 'number' ? r.id : undefined,
    };
    byId.set(r.id, node);
  }

  for (let i = 0; i < rawNodes.length; i++) {
    const r = rawNodes[i];
    const node = byId.get(r.id);
    if (!node) continue;
    if (r.parentId !== null && r.parentId !== undefined) {
      const parent = byId.get(r.parentId);
      if (parent && parent !== node) {
        node.parentPath = parent.path;
        parent.children.push(node);
        continue;
      }
    }
    node.parentPath = mountParentPath;
    roots.push(node);
  }

  return roots;
}

/* Explorer tree rendering (virtualized viewport window; never renders 16k rows eagerly) */
  interface VisibleExplorerRow {
    node: StudioTreeNode;
    depth: number;
    hasChildren: boolean;
    expanded: boolean;
  }

  const EXP_ROW_HEIGHT = 20;
  const EXP_OVERSCAN = 14;
  let visibleRows: VisibleExplorerRow[] = [];

  function nodeMatchesFilter(node: StudioTreeNode, query: string): boolean {
    if (!query) return true;
    if (
      node.name.toLowerCase().includes(query) ||
      node.className.toLowerCase().includes(query) ||
      node.path.toLowerCase().includes(query)
    ) {
      return true;
    }
    return node.children.some((c) => nodeMatchesFilter(c, query));
  }

  function renderExplorerWindow(): void {
    const total = visibleRows.length;
    expTreeEl.setAttribute('data-total-instances', String(nodeByPath.size));
    expTreeEl.setAttribute('data-visible-rows', String(total));

    if (total === 0) {
      expTreeEl.setAttribute('data-rendered-rows', '0');
      expTreeEl.innerHTML = `<div class="sp-empty">No instances match "${escapeHtml(explorerFilter)}".</div>`;
      return;
    }

    const viewHeight = expTreeEl.clientHeight || 420;
    const scrollTop = expTreeEl.scrollTop || 0;
    const startIdx = Math.max(0, Math.floor(scrollTop / EXP_ROW_HEIGHT) - EXP_OVERSCAN);
    const endIdx = Math.min(total, Math.ceil((scrollTop + viewHeight) / EXP_ROW_HEIGHT) + EXP_OVERSCAN);
    const topPad = startIdx * EXP_ROW_HEIGHT;
    const totalHeight = total * EXP_ROW_HEIGHT;

    expTreeEl.setAttribute('data-rendered-rows', String(endIdx - startIdx));

    let rowsHtml = '';
    for (let i = startIdx; i < endIdx; i++) {
      const { node, depth, hasChildren, expanded } = visibleRows[i];
      const isSel = node.path === selectedPath;
      const padLeft = 6 + depth * 14;
      const toggleChar = hasChildren ? (expanded ? 'v' : '>') : '.';
      rowsHtml += `<div
        class="sp-exp-row${isSel ? ' is-selected' : ''}"
        role="treeitem"
        aria-selected="${isSel ? 'true' : 'false'}"
        aria-expanded="${hasChildren ? (expanded ? 'true' : 'false') : 'false'}"
        data-path="${escapeHtml(node.path)}"
        data-class="${escapeHtml(node.className)}"
        data-studio-ctx-target="explorer-node"
        style="padding-left:${padLeft}px"
      >
        <button type="button" class="sp-exp-toggle${hasChildren ? '' : ' is-leaf'}" data-toggle-path="${escapeHtml(node.path)}" tabindex="-1" aria-label="Toggle ${escapeHtml(node.name)}">${toggleChar}</button>
        <span class="sp-class-icon" style="${classSpriteStyle(node.className)}" aria-hidden="true"></span>
        <span class="sp-exp-name">${escapeHtml(node.name)}</span>
        <span class="sp-exp-class">${escapeHtml(node.className)}</span>
      </div>`;
    }

    expTreeEl.innerHTML = `<div class="sp-exp-spacer" style="height:${totalHeight}px;padding-top:${topPad}px;box-sizing:border-box;">${rowsHtml}</div>`;
  }

  function renderExplorer(): void {
    const query = explorerFilter.trim().toLowerCase();
    const nextRows: VisibleExplorerRow[] = [];

    const walk = (nodes: StudioTreeNode[], depth: number) => {
      for (const n of nodes) {
        if (query && !nodeMatchesFilter(n, query)) continue;
        const hasChildren = n.children.length > 0;
        const expanded = query ? true : expandedPaths.has(n.path);
        nextRows.push({ node: n, depth, hasChildren, expanded });
        if (hasChildren && expanded) {
          walk(n.children, depth + 1);
        }
      }
    };
    walk(treeRoots, 0);
    visibleRows = nextRows;

    expCountEl.textContent = `${nodeByPath.size.toLocaleString()} instances`;
    renderExplorerWindow();
  }

  /* Properties inspector rendering */
  const propsPanelEl = q<HTMLElement>('[data-panel="properties"]');

  function renderProperties(): void {
    const node = nodeByPath.get(selectedPath);
    if (!node) {
      propsClassTagEl.textContent = '';
      propsPanelEl.setAttribute('data-props-source', 'none');
      propsSummaryEl.innerHTML = `<div class="sp-empty">Select an instance in Explorer.</div>`;
      propsBodyEl.innerHTML = '';
      return;
    }

    const resolved = buildPropertyEntries(node, win.__studioApi);
    propsPanelEl.setAttribute('data-props-source', resolved.source);

    const apiClass = win.__studioApi?.getClass ? win.__studioApi.getClass(node.className) : null;
    const meta = REFLECTION_CLASSES[node.className];
    const catLabel = apiClass?.category || meta?.category || '';
    const summaryText = apiClass?.summary || meta?.summary || '';
    const srcTag = resolved.source === 'live-api' ? 'Live API' : 'Metadata';
    propsClassTagEl.textContent = catLabel
      ? `${node.className} (${catLabel}) | ${srcTag}`
      : `${node.className} | ${srcTag}`;

    propsSummaryEl.innerHTML = `
      <div class="sp-props-summary-top">
        <span class="sp-class-icon" style="${classSpriteStyle(node.className)}" aria-hidden="true"></span>
        <span class="sp-props-sel-name">${escapeHtml(node.name)}</span>
        <span class="sp-props-sel-class">${escapeHtml(node.className)}</span>
      </div>
      <div class="sp-props-sel-parent">Parent: ${escapeHtml(node.parentPath ?? 'nil')}</div>
      ${summaryText ? `<div class="sp-props-sel-desc">${escapeHtml(summaryText)}</div>` : ''}
    `;

    const query = propsFilter.trim().toLowerCase();
    const allProps = resolved.entries.filter((p) => {
      if (!query) return true;
      return p.name.toLowerCase().includes(query) || p.category.toLowerCase().includes(query);
    });

    if (allProps.length === 0) {
      propsBodyEl.innerHTML = `<div class="sp-empty">No properties match "${escapeHtml(propsFilter)}".</div>`;
      return;
    }

    const groupOrder = ['Data', 'Appearance', 'Transform', 'Behavior', 'Recovered Provenance'];
    const grouped = new Map<string, StudioPropertyEntry[]>();
    for (const p of allProps) {
      const list = grouped.get(p.category) ?? [];
      list.push(p);
      grouped.set(p.category, list);
    }

    const categories = Array.from(grouped.keys()).sort((a, b) => {
      const ia = groupOrder.indexOf(a);
      const ib = groupOrder.indexOf(b);
      return (ia === -1 ? 99 : ia) - (ib === -1 ? 99 : ib);
    });

    let html = '';
    for (const cat of categories) {
      const items = grouped.get(cat) ?? [];
      const isCollapsed = collapsedPropGroups.has(cat);
      html += `<div class="sp-prop-group-hdr" data-prop-group="${escapeHtml(cat)}">
        <span>${isCollapsed ? '>' : 'v'}</span>
        <span>${escapeHtml(cat)}</span>
      </div>`;
      if (isCollapsed) continue;

      for (const prop of items) {
        const keyAttr = escapeHtml(prop.name);
        let editorHtml = '';

        if (prop.kind === 'readonly') {
          editorHtml = `<span class="sp-prop-readonly" title="${escapeHtml(String(prop.value))}">${escapeHtml(String(prop.value))}</span>`;
        } else if (prop.kind === 'boolean') {
          const checked = prop.value ? ' checked' : '';
          editorHtml = `<label class="sp-prop-bool">
            <input type="checkbox" data-prop-key="${keyAttr}" data-prop-kind="boolean"${checked} />
            <span>${prop.value ? 'true' : 'false'}</span>
          </label>`;
        } else if (prop.kind === 'enum' && prop.enumValues) {
          const options = prop.enumValues
            .map((v) => `<option value="${escapeHtml(v)}"${v === String(prop.value) ? ' selected' : ''}>${escapeHtml(v)}</option>`)
            .join('');
          editorHtml = `<select class="sp-prop-select" data-prop-key="${keyAttr}" data-prop-kind="enum">${options}</select>`;
        } else if (prop.kind === 'number') {
          editorHtml = `<input type="number" step="any" class="sp-prop-input" data-prop-key="${keyAttr}" data-prop-kind="number" value="${escapeHtml(String(prop.value))}" />`;
        } else if (prop.kind === 'color3' && isColor3(prop.value)) {
          const c = prop.value;
          const hex = color3ToHex(c);
          const r = clampByte(c.r <= 1 && c.g <= 1 && c.b <= 1 ? c.r * 255 : c.r);
          const g = clampByte(c.r <= 1 && c.g <= 1 && c.b <= 1 ? c.g * 255 : c.g);
          const b = clampByte(c.r <= 1 && c.g <= 1 && c.b <= 1 ? c.b * 255 : c.b);
          editorHtml = `<div class="sp-prop-color-wrap">
            <input type="color" class="sp-prop-color-swatch" data-prop-key="${keyAttr}" data-prop-kind="color3-hex" value="${hex}" aria-label="${keyAttr} color picker" />
            <div class="sp-prop-vec3">
              <label class="sp-prop-vec-cell"><span class="sp-prop-vec-axis">R</span><input type="number" min="0" max="255" class="sp-prop-vec-input" data-prop-key="${keyAttr}" data-prop-kind="color3-r" value="${r}" /></label>
              <label class="sp-prop-vec-cell"><span class="sp-prop-vec-axis">G</span><input type="number" min="0" max="255" class="sp-prop-vec-input" data-prop-key="${keyAttr}" data-prop-kind="color3-g" value="${g}" /></label>
              <label class="sp-prop-vec-cell"><span class="sp-prop-vec-axis">B</span><input type="number" min="0" max="255" class="sp-prop-vec-input" data-prop-key="${keyAttr}" data-prop-kind="color3-b" value="${b}" /></label>
            </div>
          </div>`;
        } else if (prop.kind === 'vector3' && isVector3(prop.value)) {
          const v = prop.value;
          editorHtml = `<div class="sp-prop-vec3">
            <label class="sp-prop-vec-cell"><span class="sp-prop-vec-axis">X</span><input type="number" step="any" class="sp-prop-vec-input" data-prop-key="${keyAttr}" data-prop-kind="vec3-x" value="${v.x}" /></label>
            <label class="sp-prop-vec-cell"><span class="sp-prop-vec-axis">Y</span><input type="number" step="any" class="sp-prop-vec-input" data-prop-key="${keyAttr}" data-prop-kind="vec3-y" value="${v.y}" /></label>
            <label class="sp-prop-vec-cell"><span class="sp-prop-vec-axis">Z</span><input type="number" step="any" class="sp-prop-vec-input" data-prop-key="${keyAttr}" data-prop-kind="vec3-z" value="${v.z}" /></label>
          </div>`;
        } else {
          editorHtml = `<input type="text" class="sp-prop-input" data-prop-key="${keyAttr}" data-prop-kind="string" value="${escapeHtml(String(prop.value))}" />`;
        }

        html += `<div class="sp-prop-row" data-prop-name="${keyAttr}">
          <div class="sp-prop-label${prop.readonly ? ' is-readonly' : ''}" title="${keyAttr}">${keyAttr}</div>
          <div class="sp-prop-editor">${editorHtml}</div>
        </div>`;
      }
    }

    propsBodyEl.innerHTML = html;
  }

  /* Selection and viewport highlight hook */
  function selectPath(path: string): void {
    const node = nodeByPath.get(path);
    if (!node) return;

    selectedPath = path;
    win.__studioSelectedPath = path;
    host.setAttribute('data-selected-path', path);

    // Ensure all ancestors are expanded so the selected row is visible
    let cursor = node.parentPath;
    while (cursor) {
      expandedPaths.add(cursor);
      cursor = nodeByPath.get(cursor)?.parentPath ?? null;
    }

    // Highlight any viewport element tagged with data-studio-object-path
    document.querySelectorAll<HTMLElement>('[data-studio-object-path]').forEach((el) => {
      el.classList.toggle('is-viewport-selected', el.dataset.studioObjectPath === path);
    });

    if (node.script) {
      activeScript = node.script;
      renderScriptEditor();
    }

    renderExplorer();
    renderProperties();

    if (opts.onSelect) {
      opts.onSelect(path);
    }

    host.dispatchEvent(
      new CustomEvent('studio-panel-select', {
        bubbles: true,
        detail: { path, node },
      })
    );
  }

  /* Event listeners */
  const onExpScroll = () => {
    renderExplorerWindow();
  };
  expTreeEl.addEventListener('scroll', onExpScroll);

  const onExpSearch = () => {
    explorerFilter = expSearchEl.value;
    expTreeEl.scrollTop = 0;
    renderExplorer();
  };
  expSearchEl.addEventListener('input', onExpSearch);

  const onExpClick = (ev: MouseEvent) => {
    const target = ev.target as HTMLElement | null;
    if (!target) return;

    const toggleBtn = target.closest<HTMLElement>('[data-toggle-path]');
    if (toggleBtn && !toggleBtn.classList.contains('is-leaf')) {
      const p = toggleBtn.dataset.togglePath || '';
      if (expandedPaths.has(p)) expandedPaths.delete(p);
      else expandedPaths.add(p);
      renderExplorer();
      return;
    }

    const row = target.closest<HTMLElement>('[data-path]');
    if (row && row.dataset.path) {
      selectPath(row.dataset.path);
    }
  };
  expTreeEl.addEventListener('click', onExpClick);

  const onExpDblClick = (ev: MouseEvent) => {
    const row = (ev.target as HTMLElement | null)?.closest<HTMLElement>('[data-path]');
    if (!row || !row.dataset.path) return;
    const node = nodeByPath.get(row.dataset.path);
    if (!node) return;
    if (node.children.length > 0) {
      if (expandedPaths.has(node.path)) expandedPaths.delete(node.path);
      else expandedPaths.add(node.path);
      renderExplorer();
    } else if (node.script) {
      activeScript = node.script;
      renderScriptEditor();
      edTextareaEl.focus();
    }
  };
  expTreeEl.addEventListener('dblclick', onExpDblClick);

  const onExpContextMenu = (ev: MouseEvent) => {
    const row = (ev.target as HTMLElement | null)?.closest<HTMLElement>('[data-path]');
    if (!row || !row.dataset.path) return;
    const node = nodeByPath.get(row.dataset.path);
    if (!node) return;
    ev.preventDefault();
    selectPath(node.path);

    const detail: StudioContextMenuDetail = {
      path: node.path,
      node,
      x: ev.clientX,
      y: ev.clientY,
      event: ev,
    };
    if (opts.onContextMenu) {
      opts.onContextMenu(detail);
    }
    host.dispatchEvent(
      new CustomEvent('studio-panel-contextmenu', {
        bubbles: true,
        detail,
      })
    );
  };
  expTreeEl.addEventListener('contextmenu', onExpContextMenu);

  const onPropsSearch = () => {
    propsFilter = propsSearchEl.value;
    renderProperties();
  };
  propsSearchEl.addEventListener('input', onPropsSearch);

  const onPropsClick = (ev: MouseEvent) => {
    const hdr = (ev.target as HTMLElement | null)?.closest<HTMLElement>('[data-prop-group]');
    if (!hdr || !hdr.dataset.propGroup) return;
    const grp = hdr.dataset.propGroup;
    if (collapsedPropGroups.has(grp)) collapsedPropGroups.delete(grp);
    else collapsedPropGroups.add(grp);
    renderProperties();
  };
  propsBodyEl.addEventListener('click', onPropsClick);

  const onPropsChange = (ev: Event) => {
    const input = ev.target as HTMLInputElement | HTMLSelectElement | null;
    if (!input || !input.dataset.propKey) return;
    const node = nodeByPath.get(selectedPath);
    if (!node) return;

    const key = input.dataset.propKey;
    const kind = input.dataset.propKind || 'string';
    let nextVal: unknown = node.properties[key];

    if (kind === 'boolean') {
      nextVal = (input as HTMLInputElement).checked;
    } else if (kind === 'number') {
      const parsed = Number(input.value);
      nextVal = Number.isFinite(parsed) ? parsed : 0;
    } else if (kind === 'enum' || kind === 'string') {
      nextVal = input.value;
    } else if (kind === 'color3-hex') {
      nextVal = hexToColor3(input.value);
    } else if (kind === 'color3-r' || kind === 'color3-g' || kind === 'color3-b') {
      const cur = isColor3(node.properties[key]) ? { ...(node.properties[key] as StudioColor3) } : { r: 0, g: 0, b: 0 };
      const channel = clampByte(Number(input.value));
      if (kind === 'color3-r') cur.r = channel;
      if (kind === 'color3-g') cur.g = channel;
      if (kind === 'color3-b') cur.b = channel;
      nextVal = cur;
    } else if (kind === 'vec3-x' || kind === 'vec3-y' || kind === 'vec3-z') {
      const cur = isVector3(node.properties[key]) ? { ...(node.properties[key] as StudioVector3) } : { x: 0, y: 0, z: 0 };
      const num = Number(input.value);
      const safe = Number.isFinite(num) ? num : 0;
      if (kind === 'vec3-x') cur.x = safe;
      if (kind === 'vec3-y') cur.y = safe;
      if (kind === 'vec3-z') cur.z = safe;
      nextVal = cur;
    }

    node.properties[key] = nextVal;

    // Mirror property writes into window.__studioApi when a live instance is bound
    const liveInst = resolveLiveApiInstance(win.__studioApi, node);
    if (win.__studioApi && liveInst) {
      let apiVal: unknown = nextVal;
      if (isColor3(nextVal) && win.__studioApi.datatypes?.Color3?.fromRGB) {
        apiVal = win.__studioApi.datatypes.Color3.fromRGB(nextVal.r, nextVal.g, nextVal.b);
      } else if (isVector3(nextVal) && win.__studioApi.datatypes?.Vector3) {
        apiVal = new win.__studioApi.datatypes.Vector3(nextVal.x, nextVal.y, nextVal.z);
      }
      const ok = win.__studioApi.setProperty(liveInst, key, apiVal);
      if (!ok) {
        const errMsg = win.__studioApi.getLastError ? win.__studioApi.getLastError() : 'setProperty rejected value';
        appendOutput('warn', `API setProperty(${node.name}.${key}) failed: ${errMsg || 'rejected'}`, 'Properties');
      }
    }

    if (key === 'Name' && typeof nextVal === 'string' && nextVal.trim()) {
      const oldPath = node.path;
      node.name = nextVal.trim();
      const rebuildPaths = (n: StudioTreeNode, pPath: string | null) => {
        n.parentPath = pPath;
        n.path = pPath ? `${pPath}.${n.name}` : n.name;
        for (const c of n.children) rebuildPaths(c, n.path);
      };
      rebuildPaths(node, node.parentPath);
      indexTree();
      if (selectedPath === oldPath) selectedPath = node.path;
      renderExplorer();
    }

    if (kind.startsWith('color3-') || kind === 'boolean') {
      renderProperties();
    }

    const detail: StudioPropertyChangeDetail = {
      path: node.path,
      className: node.className,
      name: key,
      value: nextVal,
    };
    if (opts.onPropertyChange) {
      opts.onPropertyChange(detail);
    }
    host.dispatchEvent(
      new CustomEvent('studio-panel-property-change', {
        bubbles: true,
        detail,
      })
    );
  };
  propsBodyEl.addEventListener('change', onPropsChange);

  const onEdInput = () => {
    activeScript.source = edTextareaEl.value;
    updateEditorGutterAndHighlight();
  };
  const onEdScroll = () => {
    edGutterEl.scrollTop = edTextareaEl.scrollTop;
    const offsetY = (currentLine - 1) * 18 - edTextareaEl.scrollTop;
    edLineHiEl.style.transform = `translateY(${offsetY}px)`;
  };
  const onEdKeyDown = (ev: KeyboardEvent) => {
    if ((ev.ctrlKey || ev.metaKey) && (ev.key === 's' || ev.key === 'S')) {
      ev.preventDefault();
      runActiveScript('save');
      return;
    }
    if ((ev.ctrlKey || ev.metaKey) && ev.key === 'Enter') {
      ev.preventDefault();
      runActiveScript('run');
      return;
    }
    if (ev.key === 'Tab') {
      ev.preventDefault();
      const start = edTextareaEl.selectionStart;
      const end = edTextareaEl.selectionEnd;
      edTextareaEl.value = edTextareaEl.value.slice(0, start) + '\t' + edTextareaEl.value.slice(end);
      edTextareaEl.selectionStart = edTextareaEl.selectionEnd = start + 1;
      onEdInput();
    }
  };
  edTextareaEl.addEventListener('input', onEdInput);
  edTextareaEl.addEventListener('click', updateEditorGutterAndHighlight);
  edTextareaEl.addEventListener('keyup', updateEditorGutterAndHighlight);
  edTextareaEl.addEventListener('scroll', onEdScroll);
  edTextareaEl.addEventListener('keydown', onEdKeyDown);

  const onEdSaveClick = () => runActiveScript('save');
  const onEdRunClick = () => runActiveScript('run');
  edSaveBtn.addEventListener('click', onEdSaveClick);
  edRunBtn.addEventListener('click', onEdRunClick);

  const onOutSearch = () => {
    outputSearch = outSearchEl.value;
    renderOutput();
  };
  outSearchEl.addEventListener('input', onOutSearch);

  const onOutClear = () => {
    outputEntries = [];
    renderOutput();
  };
  outClearBtn.addEventListener('click', onOutClear);

  const onOutTsToggle = () => {
    outputShowTs = !outputShowTs;
    outTsBtn.classList.toggle('is-active', outputShowTs);
    outTsBtn.setAttribute('aria-pressed', String(outputShowTs));
    renderOutput();
  };
  outTsBtn.addEventListener('click', onOutTsToggle);

  const onOutScrollToggle = () => {
    outputAutoscroll = !outputAutoscroll;
    outScrollBtn.classList.toggle('is-active', outputAutoscroll);
    outScrollBtn.setAttribute('aria-pressed', String(outputAutoscroll));
  };
  outScrollBtn.addEventListener('click', onOutScrollToggle);

  const onOutLvlClick = (ev: MouseEvent) => {
    const btn = ev.currentTarget as HTMLButtonElement;
    const lvl = (btn.dataset.outLvl || 'all') as 'all' | StudioOutputLevel;
    outputLevelFilter = lvl;
    for (const b of outLvlBtns) {
      b.classList.toggle('is-active', b === btn);
    }
    renderOutput();
  };
  for (const b of outLvlBtns) {
    b.addEventListener('click', onOutLvlClick);
  }

  const onExternalOutput = (ev: Event) => {
    const ce = ev as CustomEvent<{ level?: StudioOutputLevel; text?: string; source?: string }>;
    if (!ce.detail || typeof ce.detail.text !== 'string') return;
    appendOutput(ce.detail.level ?? 'print', ce.detail.text, ce.detail.source ?? 'Runtime');
  };
  window.addEventListener('studio-panel-output', onExternalOutput);

  const onStudioApiReady = () => {
    if (!destroyed) renderProperties();
  };
  window.addEventListener('studio-api-ready', onStudioApiReady);

  // Merge recovered 16,089-node RBXM Explorer tree when served at /studio-data/explorer-tree.json
  function mergeExplorerManifest(manifest: RawExplorerTreeManifest): void {
    const corePkgNode = nodeByPath.get('game.CorePackages') ?? treeRoots[0];
    if (!corePkgNode) return;
    const pkgRoots = buildNodesFromExplorerManifest(manifest, corePkgNode.path);
    if (pkgRoots.length === 0) return;
    corePkgNode.children = pkgRoots;
    indexTree();
    renderExplorer();
    renderProperties();
    appendOutput(
      'info',
      `Loaded recovered RBXM Explorer tree: ${manifest.node_count ?? pkgRoots.length} instances across ${manifest.package_count ?? pkgRoots.length} packages.`,
      'Explorer'
    );
  }

  void (async () => {
    try {
      const resp = await fetch('/studio-data/explorer-tree.json');
      if (!resp.ok || destroyed) return;
      const manifest = (await resp.json()) as RawExplorerTreeManifest;
      if (!destroyed && manifest && Array.isArray(manifest.nodes) && manifest.nodes.length > 0) {
        mergeExplorerManifest(manifest);
      }
    } catch {
      // Static explorer-tree.json not staged yet; retain embedded DataModel tree
    }
  })();

  // Poll briefly if window.__studioApi mounts asynchronously after panels
  let apiPollAttempts = 0;
  const apiPollTimer = window.setInterval(() => {
    apiPollAttempts++;
    if (destroyed || apiPollAttempts > 25) {
      window.clearInterval(apiPollTimer);
      return;
    }
    if (win.__studioApi && propsPanelEl.getAttribute('data-props-source') !== 'live-api') {
      renderProperties();
      window.clearInterval(apiPollTimer);
    }
  }, 250);

  // Initial render and startup log from recovered manifest
  renderExplorer();
  renderProperties();
  renderScriptEditor();

  appendOutput(
    'info',
    `Loaded recovered runtime manifest: ${RECOVERED_REBUILD_STATS.runtimePackages} packages, ${RECOVERED_REBUILD_STATS.runtimeModules} modules (${RECOVERED_REBUILD_STATS.executableUpstream} upstream, ${RECOVERED_REBUILD_STATS.executableLifted} lifted bytecode, ${RECOVERED_REBUILD_STATS.aggregateCoverage}% coverage).`,
    'RebuildIndex'
  );
  appendOutput(
    'print',
    `Reflection metadata active: ${RECOVERED_REBUILD_STATS.reflectionClassCount} classes, ${RECOVERED_REBUILD_STATS.reflectionPropertyCount} properties, ${RECOVERED_REBUILD_STATS.reflectionEnumCount} enums indexed from api_summary.json.`,
    'Reflection'
  );
  if (win.__luauVm) {
    appendOutput(
      win.__luauVm.ok ? 'print' : 'warn',
      `Luau VM bridge: ok=${Boolean(win.__luauVm.ok)} steps=${win.__luauVm.steps ?? 0} nodes=${win.__luauVm.nodeCount ?? 0}`,
      'LuauVM'
    );
  }

  return {
    destroy(): void {
      if (destroyed) return;
      destroyed = true;
      window.clearInterval(apiPollTimer);
      expTreeEl.removeEventListener('scroll', onExpScroll);
      expSearchEl.removeEventListener('input', onExpSearch);
      expTreeEl.removeEventListener('click', onExpClick);
      expTreeEl.removeEventListener('dblclick', onExpDblClick);
      expTreeEl.removeEventListener('contextmenu', onExpContextMenu);
      propsSearchEl.removeEventListener('input', onPropsSearch);
      propsBodyEl.removeEventListener('click', onPropsClick);
      propsBodyEl.removeEventListener('change', onPropsChange);
      edTextareaEl.removeEventListener('input', onEdInput);
      edTextareaEl.removeEventListener('click', updateEditorGutterAndHighlight);
      edTextareaEl.removeEventListener('keyup', updateEditorGutterAndHighlight);
      edTextareaEl.removeEventListener('scroll', onEdScroll);
      edTextareaEl.removeEventListener('keydown', onEdKeyDown);
      edSaveBtn.removeEventListener('click', onEdSaveClick);
      edRunBtn.removeEventListener('click', onEdRunClick);
      outSearchEl.removeEventListener('input', onOutSearch);
      outClearBtn.removeEventListener('click', onOutClear);
      outTsBtn.removeEventListener('click', onOutTsToggle);
      outScrollBtn.removeEventListener('click', onOutScrollToggle);
      for (const b of outLvlBtns) {
        b.removeEventListener('click', onOutLvlClick);
      }
      window.removeEventListener('studio-panel-output', onExternalOutput);
      window.removeEventListener('studio-api-ready', onStudioApiReady);
      host.innerHTML = '';
    },

    selectPath(path: string): void {
      if (!destroyed) selectPath(path);
    },

    openScript(script: unknown): void {
      if (destroyed) return;
      const norm = normalizeScriptInput(script);
      if (norm) {
        activeScript = norm;
        renderScriptEditor();
      }
    },

    log(level: StudioOutputLevel, text: string, source = 'Runtime'): void {
      if (!destroyed) appendOutput(level, text, source);
    },

    setTree(tree: unknown[]): void {
      if (destroyed) return;
      treeRoots = normalizeInputTree(tree);
      indexTree();
      if (!nodeByPath.has(selectedPath) && treeRoots[0]) {
        selectedPath = treeRoots[0].path;
      }
      renderExplorer();
      renderProperties();
    },
  };
}
