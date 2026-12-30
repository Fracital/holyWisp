/* Studio panel set: Explorer, Properties, Script Editor, Output/Console.
 * Driven by recovered DataModel, ReflectionMetadata, and rebuild artifacts
 * from /home/dev/src/roblox-studio-recon/.
 */
import './studio-panels.css';
import iconMapRaw from '../../../../docs/studio-0578-icon-map.json';
import {
  REFLECTION_EXPLORER_IMAGE_INDEX,
  matchesExplorerFilter,
  parseExplorerFilter,
  sortExplorerChildren,
  type ExplorerFilterTerm,
} from './studio-explorer';
import { formatOutputTimestamp, normalizeOutputMessage } from './studio-runtime';
import {
  analyzeLuau,
  applyLuauAutoClosePair,
  applyLuauSmartBackspace,
  computeDiagnosticJumpOffset,
  computeGoToLineOffset,
  computeLuauEnterIndent,
  deleteLuauLines,
  duplicateLuauLines,
  extractLuauDocumentSymbols,
  findAndReplaceAll,
  findLuauDeclaration,
  findLuauSymbolOccurrences,
  formatLuauDocument,
  formatLuauSelection,
  indentLuauSelection,
  joinLuauLines,
  moveLuauLines,
  offsetToLuauLineCol,
  outdentLuauSelection,
  renameLuauSymbol,
  selectLuauWordAtOffset,
  sortLuauSelectedLines,
  toggleLuauBlockComment,
  toggleLuauCommentSelection,
  type LuauDiagnostic,
  type LuauDocumentSymbol,
} from './studio-script-actions';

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
  mixed?: boolean;
  mixedAxes?: { x?: boolean; y?: boolean; z?: boolean };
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
  selectPaths?(paths: string[]): void;
  getSelectedPaths?(): string[];
  invertSelection?(): void;
  clearSelection?(): void;
  selectChildren?(): void;
  getBreakpoints?(scriptPath?: string): number[];
  setWordWrap?(enabled: boolean): void;
  setOutputFilter?(level: 'all' | StudioOutputLevel): void;
  getDiagnostics?(): LuauDiagnostic[];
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
    category: 'Uncategorized',
    summary: 'Manages audio playback and listener configuration.',
    order: '500',
  },
  Sound: {
    name: 'Sound',
    category: 'Sounds',
    summary: 'Audio emitter object with volume and playback speed.',
    order: '10',
  },
  MaterialService: {
    name: 'MaterialService',
    category: 'Uncategorized',
    summary: 'Manages built-in and custom MaterialVariant overrides.',
    order: '30',
  },
  ReplicatedFirst: {
    name: 'ReplicatedFirst',
    category: 'Uncategorized',
    summary: 'Container replicated to clients before other services.',
    order: '30',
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
  ServerStorage: {
    name: 'ServerStorage',
    category: 'Uncategorized',
    summary: 'Server-only container for assets and templates not replicated to clients.',
    order: '30',
  },
  StarterGui: {
    name: 'StarterGui',
    category: 'Uncategorized',
    summary: 'Container for ScreenGui templates copied to players.',
    order: '30',
  },
  StarterPack: {
    name: 'StarterPack',
    category: 'Uncategorized',
    summary: 'Container for Tool instances copied into each player Backpack on spawn.',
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
    order: '130',
  },
  StarterCharacterScripts: {
    name: 'StarterCharacterScripts',
    category: 'Uncategorized',
    summary: 'Container for scripts cloned into each player character on spawn.',
    order: '130',
  },
  Teams: {
    name: 'Teams',
    category: 'Uncategorized',
    summary: 'Service containing Team objects for grouping players.',
    order: '140',
  },
  TextChatService: {
    name: 'TextChatService',
    category: 'Text Chat',
    summary: 'Manages text chat channels, commands, and chat UI configuration.',
    order: '511',
  },
  VoiceChatService: {
    name: 'VoiceChatService',
    category: 'Uncategorized',
    summary: 'Manages spatial voice chat and audio API settings.',
    order: '520',
  },
  LocalizationService: {
    name: 'LocalizationService',
    category: 'Uncategorized',
    summary: 'Manages translation tables and locale formatting.',
    order: '530',
  },
  TestService: {
    name: 'TestService',
    category: 'Uncategorized',
    summary: 'Provides automated test assertions, diagnostics, and simulation hooks.',
    order: '1000',
  },
  CoreGui: {
    name: 'CoreGui',
    category: 'Uncategorized',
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
  MeshPart: {
    name: 'MeshPart',
    category: 'Parts',
    summary: 'Physically simulated part rendered from an external 3D mesh asset.',
    order: '105',
  },
  WedgePart: {
    name: 'WedgePart',
    category: 'Parts',
    summary: 'Sloped wedge-shaped BasePart primitive.',
    order: '120',
  },
  CornerWedgePart: {
    name: 'CornerWedgePart',
    category: 'Parts',
    summary: 'Corner wedge-shaped BasePart primitive.',
    order: '120',
  },
  TrussPart: {
    name: 'TrussPart',
    category: 'Parts',
    summary: 'Climbable truss-framed BasePart.',
    order: '120',
  },
  UnionOperation: {
    name: 'UnionOperation',
    category: 'Parts',
    summary: 'Solid-modeled CSG union of two or more BaseParts.',
    order: '104',
  },
  NegateOperation: {
    name: 'NegateOperation',
    category: 'Parts',
    summary: 'Negative solid-modeling volume used for CSG subtraction.',
    order: '104',
  },
  PartOperation: {
    name: 'PartOperation',
    category: 'Parts',
    summary: 'Base class for CSG solid-modeled part operations.',
    order: '104',
  },
  ScreenGui: {
    name: 'ScreenGui',
    category: 'GUI',
    summary: 'Top-level 2D interface container rendered onto the player screen.',
    order: '140',
  },
  Frame: {
    name: 'Frame',
    category: 'GUI',
    summary: 'Rectangular 2D GUI container element.',
    order: '150',
  },
  TextButton: {
    name: 'TextButton',
    category: 'GUI',
    summary: 'Clickable 2D text button UI element.',
    order: '160',
  },
  TextLabel: {
    name: 'TextLabel',
    category: 'GUI',
    summary: '2D text display UI element.',
    order: '170',
  },
  RemoteEvent: {
    name: 'RemoteEvent',
    category: 'Scripting',
    summary: 'Facilitates asynchronous one-way client-server communication.',
    order: '50',
  },
  UnreliableRemoteEvent: {
    name: 'UnreliableRemoteEvent',
    category: 'Scripting',
    summary: 'Facilitates low-latency unreliable unordered client-server messaging.',
    order: '50',
  },
  RemoteFunction: {
    name: 'RemoteFunction',
    category: 'Scripting',
    summary: 'Facilitates synchronous two-way client-server RPC calls.',
    order: '40',
  },
  SpecialMesh: {
    name: 'SpecialMesh',
    category: 'Appearance',
    summary: 'Overrides the visual mesh shape of a parent BasePart.',
    order: '30',
  },
  FileMesh: {
    name: 'FileMesh',
    category: 'Appearance',
    summary: 'Mesh asset reference loaded from a Roblox mesh URI.',
    order: '30',
  },
  AudioPlayer: {
    name: 'AudioPlayer',
    category: 'Sounds',
    summary: 'Streams an audio asset into the Roblox Audio API graph.',
    order: '10',
  },
  AudioEmitter: {
    name: 'AudioEmitter',
    category: 'Sounds',
    summary: 'Emits routed audio streams into 3D space.',
    order: '10',
  },
  AudioListener: {
    name: 'AudioListener',
    category: 'Sounds',
    summary: 'Captures 3D spatial audio streams for output routing.',
    order: '10',
  },
  AudioDeviceOutput: {
    name: 'AudioDeviceOutput',
    category: 'Sounds',
    summary: 'Routes Audio API streams to the local audio output device.',
    order: '10',
  },
  Wire: {
    name: 'Wire',
    category: 'Sounds',
    summary: 'Connects a source audio node to a target audio node.',
    order: '10',
  },
  AudioChannelSplitter: {
    name: 'AudioChannelSplitter',
    category: 'Sounds',
    summary: 'Splits multi-channel audio input into separate channel outputs.',
    order: '10',
  },
  AudioChannelMixer: {
    name: 'AudioChannelMixer',
    category: 'Sounds',
    summary: 'Mixes multiple audio channel inputs into a combined output.',
    order: '10',
  },
  AudioWindSynthesizer: {
    name: 'AudioWindSynthesizer',
    category: 'Sounds',
    summary: 'Procedurally synthesizes wind audio in the Audio API graph.',
    order: '10',
  },
  AudioGate: {
    name: 'AudioGate',
    category: 'Sounds',
    summary: 'Attenuates audio signals below a configurable noise-gate threshold.',
    order: '10',
  },
  AudioRecorder: {
    name: 'AudioRecorder',
    category: 'Sounds',
    summary: 'Captures audio streams from connected Audio API nodes.',
    order: '10',
  },
  AudioTextToSpeech: {
    name: 'AudioTextToSpeech',
    category: 'Sounds',
    summary: 'Synthesizes spoken audio from text input in the Audio API graph.',
    order: '10',
  },
  AudioSpeechToText: {
    name: 'AudioSpeechToText',
    category: 'Sounds',
    summary: 'Transcribes spoken audio streams into text.',
    order: '10',
  },
  StyleSheet: {
    name: 'StyleSheet',
    category: 'Styling',
    summary: 'Contains StyleRules and design tokens for UI styling.',
    order: '200',
  },
  StyleRule: {
    name: 'StyleRule',
    category: 'Styling',
    summary: 'Selector-matched property declarations inside a StyleSheet.',
    order: '200',
  },
  StyleLink: {
    name: 'StyleLink',
    category: 'Styling',
    summary: 'Applies a StyleSheet to a parent GUI subtree.',
    order: '200',
  },
};

const SURFACE_TYPE_ENUM = [
  'Smooth',
  'Glue',
  'Weld',
  'Studs',
  'Inlet',
  'Universal',
  'Hinge',
  'Motor',
  'SteppingMotor',
  'SmoothNoOutlines',
];

const ENUM_OPTIONS: Record<string, string[]> = {
  Material: [
    'Plastic',
    'SmoothPlastic',
    'Wood',
    'WoodPlanks',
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
    'ForceField',
    'Asphalt',
    'Basalt',
    'Cardboard',
    'Carpet',
    'CeramicTiles',
    'ClayRoofTiles',
    'Cobblestone',
    'CrackedLava',
    'Glacier',
    'Ground',
    'LeafyGrass',
    'Leather',
    'Limestone',
    'Mud',
    'Pavement',
    'Plaster',
    'Rock',
    'RoofShingles',
    'Rubber',
    'Salt',
    'Sandstone',
    'Snow',
    'Water',
  ],
  Shape: ['Block', 'Ball', 'Cylinder', 'Wedge', 'CornerWedge', 'Capsule'],
  CameraType: ['Fixed', 'Attach', 'Watch', 'Track', 'Follow', 'Custom', 'Scriptable', 'Orbital'],
  FieldOfViewMode: ['Vertical', 'Diagonal', 'MaxAxis'],
  Technology: ['Legacy', 'Voxel', 'Compatibility', 'ShadowMap', 'Future', 'Unified'],
  LightingStyle: ['Realistic', 'Soft'],
  DefaultListenerLocation: ['Default', 'None', 'Camera', 'Character'],
  VolumetricAudio: ['Disabled', 'Automatic', 'Enabled'],
  AmbientReverb: [
    'NoReverb',
    'GenericReverb',
    'PaddedCell',
    'Room',
    'Bathroom',
    'LivingRoom',
    'StoneRoom',
    'Auditorium',
    'ConcertHall',
    'Cave',
    'Arena',
    'Hangar',
    'CarpettedHallway',
    'Hallway',
    'StoneCorridor',
    'Alley',
    'Forest',
    'City',
    'Mountains',
    'Quarry',
    'Plain',
    'ParkingLot',
    'SewerPipe',
    'UnderWater',
  ],
  RunContext: ['Legacy', 'Server', 'Client', 'Plugin'],
  TopSurface: SURFACE_TYPE_ENUM,
  BottomSurface: SURFACE_TYPE_ENUM,
  FrontSurface: SURFACE_TYPE_ENUM,
  BackSurface: SURFACE_TYPE_ENUM,
  LeftSurface: SURFACE_TYPE_ENUM,
  RightSurface: SURFACE_TYPE_ENUM,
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

function isImeComposingKey(ev: KeyboardEvent): boolean {
  return !ev.key || ev.isComposing || ev.keyCode === 229 || ev.key === 'Process';
}

function asElement(target: EventTarget | null): HTMLElement | null {
  if (!target || typeof target !== 'object') return null;
  const node = target as { nodeType?: number; parentElement?: HTMLElement | null };
  if (node.nodeType === 1) return target as HTMLElement;
  if (node.nodeType === 3) return node.parentElement ?? null;
  return null;
}

function classSpriteStyle(className: string): string {
  const idxMap = ICON_MAP.classImages.indices;
  const idx = Object.prototype.hasOwnProperty.call(REFLECTION_EXPLORER_IMAGE_INDEX, className)
    ? REFLECTION_EXPLORER_IMAGE_INDEX[className]
    : Object.prototype.hasOwnProperty.call(idxMap, className)
      ? idxMap[className]
      : idxMap.Folder ?? 77;
  const tile = ICON_MAP.classImages.tileSize || 16;
  return `background-image:url('${ICON_MAP.classImages.url}');background-position:-${idx * tile}px 0px;`;
}

function clampByte(n: number): number {
  if (!Number.isFinite(n)) return 0;
  return Math.max(0, Math.min(255, Math.round(n)));
}

export function color3ToRgb255(c: StudioColor3): StudioColor3 {
  const normalized = c.r <= 1 && c.g <= 1 && c.b <= 1 && (c.r > 0 || c.g > 0 || c.b > 0);
  return {
    r: clampByte(normalized ? c.r * 255 : c.r),
    g: clampByte(normalized ? c.g * 255 : c.g),
    b: clampByte(normalized ? c.b * 255 : c.b),
  };
}

export function color3ToHex(c: StudioColor3): string {
  const { r, g, b } = color3ToRgb255(c);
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
    MaterialVariant: '',
    Shape: 'Block',
    CastShadow: true,
    Transparency: 0,
    Reflectance: 0,
    Position: { x: 0, y: -10, z: 0 },
    Size: { x: 512, y: 20, z: 512 },
    Orientation: { x: 0, y: 0, z: 0 },
    Anchored: true,
    CanCollide: true,
    CanTouch: true,
    CanQuery: true,
    CollisionGroup: 'Default',
    Massless: false,
    TopSurface: 'Studs',
    BottomSurface: 'Inlet',
    Locked: true,
  });

  const spawn = makeNode('part-spawn', 'SpawnLocation', 'SpawnLocation', 'game.Workspace', {
    Color: { r: 163, g: 162, b: 165 },
    Material: 'Plastic',
    MaterialVariant: '',
    CastShadow: true,
    Transparency: 0,
    Reflectance: 0,
    Position: { x: 0, y: 0.5, z: 0 },
    Size: { x: 12, y: 1, z: 12 },
    Orientation: { x: 0, y: 0, z: 0 },
    Anchored: true,
    CanCollide: true,
    CanTouch: true,
    CanQuery: true,
    CollisionGroup: 'Default',
    Massless: false,
    TopSurface: 'Smooth',
    BottomSurface: 'Smooth',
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
    TimeOfDay: '14:30:00',
    GeographicLatitude: 41.73,
    EnvironmentDiffuseScale: 1,
    EnvironmentSpecularScale: 1,
    ExposureCompensation: 0,
    GlobalShadows: true,
    ShadowSoftness: 0.2,
    Technology: 'ShadowMap',
    LightingStyle: 'Realistic',
    PrioritizeLightingQuality: true,
  });

  const soundService = makeNode('svc-sound', 'SoundService', 'SoundService', 'game', {
    DefaultListenerLocation: 'Default',
    VolumetricAudio: 'Automatic',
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
      const scriptInfo = normalizeScriptInput(
        item.script ??
          (typeof item.upstreamSource === 'string' ||
          typeof item.liftedSource === 'string' ||
          typeof item.source === 'string'
            ? item
            : null)
      ) ?? undefined;
      const node: StudioTreeNode = {
        id,
        name,
        className,
        path: name,
        parentPath: null,
        children: [],
        properties: props,
        script: scriptInfo,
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
        if (n.script) {
          n.script.name = n.name;
          n.script.path = n.path;
        }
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
    const plainSrc = typeof o.source === 'string' ? o.source : undefined;
    if (upstreamSrc === undefined && liftedSrc === undefined && plainSrc === undefined) return null;
    const src = upstreamSrc ?? liftedSrc ?? plainSrc ?? '';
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

const ROOT_IMMUTABLE_NAME_CLASSES = new Set<string>([
  'DataModel',
  'Workspace',
  'Players',
  'Lighting',
  'MaterialService',
  'ReplicatedFirst',
  'ReplicatedStorage',
  'ServerScriptService',
  'ServerStorage',
  'StarterGui',
  'StarterPack',
  'StarterPlayer',
  'Teams',
  'SoundService',
  'TextChatService',
  'VoiceChatService',
  'LocalizationService',
  'TestService',
  'CoreGui',
  'CorePackages',
]);

function isNameReadonlyNode(node: StudioTreeNode): boolean {
  if (node.className === 'DataModel') return true;
  return (node.parentPath === null || node.parentPath === 'game') && ROOT_IMMUTABLE_NAME_CLASSES.has(node.className);
}

const NUMERIC_PROP_BOUNDS: Readonly<Record<string, { min: number; max: number; step?: string }>> = {
  Transparency: { min: 0, max: 1, step: '0.05' },
  Reflectance: { min: 0, max: 1, step: '0.05' },
  WaterReflectance: { min: 0, max: 1, step: '0.05' },
  WaterTransparency: { min: 0, max: 1, step: '0.05' },
  WaterWaveSize: { min: 0, max: 1, step: '0.05' },
  EnvironmentDiffuseScale: { min: 0, max: 1, step: '0.05' },
  EnvironmentSpecularScale: { min: 0, max: 1, step: '0.05' },
  ClockTime: { min: 0, max: 24, step: '0.5' },
  GeographicLatitude: { min: -90, max: 90, step: '0.5' },
  ShadowSoftness: { min: 0, max: 1, step: '0.05' },
  FieldOfView: { min: 1, max: 120, step: '1' },
  MaxPlayers: { min: 1, max: 700, step: '1' },
  RespawnTime: { min: 0, max: 600, step: '1' },
  Duration: { min: 0, max: 600, step: '1' },
  ExposureCompensation: { min: -5, max: 5, step: '0.1' },
};

export function clockTimeToTimeOfDay(hours: number): string {
  const clamped = Math.max(0, Math.min(24, Number.isFinite(hours) ? hours : 0));
  const totalSec = Math.round(clamped * 3600) % 86400;
  const hh = Math.floor(totalSec / 3600);
  const mm = Math.floor((totalSec % 3600) / 60);
  const ss = totalSec % 60;
  return `${String(hh).padStart(2, '0')}:${String(mm).padStart(2, '0')}:${String(ss).padStart(2, '0')}`;
}

export function timeOfDayToClockTime(tod: string): number | null {
  const m = /^\s*(\d{1,2}):(\d{1,2})(?::(\d{1,2}))?\s*$/.exec(tod);
  if (!m) return null;
  const hh = Number(m[1]);
  const mm = Number(m[2]);
  const ss = m[3] !== undefined ? Number(m[3]) : 0;
  if (hh > 24 || mm >= 60 || ss >= 60) return null;
  const val = hh + mm / 60 + ss / 3600;
  return Math.max(0, Math.min(24, Math.round(val * 1000) / 1000));
}

export function normalizeOutputLevel(raw: unknown): StudioOutputLevel {
  if (typeof raw !== 'string') return 'print';
  const low = raw.trim().toLowerCase();
  if (low === 'warn' || low === 'warning') return 'warn';
  if (low === 'error' || low === 'err') return 'error';
  if (low === 'info') return 'info';
  return 'print';
}

function classifyPropertyCategory(propName: string): string {
  if (
    propName === 'Name' ||
    propName === 'ClassName' ||
    propName === 'Parent' ||
    propName === 'Archivable' ||
    propName === 'Shape' ||
    propName === 'RunContext' ||
    propName === 'Enabled' ||
    propName === 'Disabled' ||
    propName === 'Origin' ||
    propName === 'PivotOffset' ||
    propName === 'Scale'
  ) {
    return 'Data';
  }
  if (
    propName === 'Color' ||
    propName === 'BrickColor' ||
    propName === 'CastShadow' ||
    propName === 'DoubleSided' ||
    propName === 'MeshId' ||
    propName === 'TextureID' ||
    propName === 'RenderFidelity' ||
    propName === 'Ambient' ||
    propName === 'OutdoorAmbient' ||
    propName === 'WaterColor' ||
    propName === 'WaterReflectance' ||
    propName === 'WaterTransparency' ||
    propName === 'WaterWaveSize' ||
    propName === 'WaterWaveSpeed' ||
    propName === 'Material' ||
    propName === 'MaterialVariant' ||
    propName === 'Transparency' ||
    propName === 'Reflectance' ||
    propName === 'Brightness' ||
    propName === 'ClockTime' ||
    propName === 'TimeOfDay' ||
    propName === 'GeographicLatitude' ||
    propName === 'EnvironmentDiffuseScale' ||
    propName === 'EnvironmentSpecularScale' ||
    propName === 'ExposureCompensation' ||
    propName === 'GlobalShadows' ||
    propName === 'ShadowSoftness' ||
    propName === 'Technology' ||
    propName === 'LightingStyle' ||
    propName === 'PrioritizeLightingQuality' ||
    propName === 'Use2022Materials'
  ) {
    return 'Appearance';
  }
  if (
    propName === 'Position' ||
    propName === 'Size' ||
    propName === 'Orientation' ||
    propName === 'Rotation' ||
    propName === 'CFrame' ||
    propName === 'WorldPivot' ||
    propName === 'FieldOfView' ||
    propName === 'FieldOfViewMode' ||
    propName === 'CameraType'
  ) {
    return 'Transform';
  }
  if (
    propName === 'TopSurface' ||
    propName === 'BottomSurface' ||
    propName === 'FrontSurface' ||
    propName === 'BackSurface' ||
    propName === 'LeftSurface' ||
    propName === 'RightSurface'
  ) {
    return 'Surface';
  }
  if (
    propName === 'CanCollide' ||
    propName === 'CanTouch' ||
    propName === 'CanQuery' ||
    propName === 'CollisionGroup' ||
    propName === 'CollisionFidelity'
  ) {
    return 'Collision';
  }
  if (
    propName === 'Attributes' ||
    propName === 'Tags' ||
    propName.startsWith('Attribute:')
  ) {
    return 'Attributes & Tags';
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

const MATERIAL_DENSITY: Readonly<Record<string, number>> = {
  Plastic: 0.7,
  SmoothPlastic: 0.7,
  Wood: 0.35,
  WoodPlanks: 0.35,
  Slate: 2.2,
  Concrete: 2.2,
  CorrodedMetal: 7.85,
  DiamondPlate: 7.85,
  Foil: 2.7,
  Grass: 0.7,
  Ice: 0.92,
  Marble: 2.5,
  Granite: 2.6,
  Brick: 1.9,
  Pebble: 2.0,
  Sand: 1.6,
  Fabric: 0.5,
  Metal: 7.85,
  Neon: 0.7,
  Glass: 2.4,
  ForceField: 0.7,
  Water: 1.0,
  Snow: 0.3,
  Rock: 2.5,
  Asphalt: 2.3,
  Basalt: 2.8,
  Cardboard: 0.3,
  Carpet: 0.4,
  CeramicTiles: 2.1,
  ClayRoofTiles: 1.8,
  Cobblestone: 2.3,
  CrackedLava: 2.6,
  Glacier: 0.92,
  Ground: 1.4,
  LeafyGrass: 0.7,
  Leather: 0.6,
  Limestone: 2.3,
  Mud: 1.5,
  Pavement: 2.2,
  Plaster: 1.2,
  RoofShingles: 1.5,
  Rubber: 1.1,
  Salt: 2.1,
  Sandstone: 2.1,
};

const BASE_PART_CLASSES: ReadonlySet<string> = new Set([
  'Part',
  'MeshPart',
  'WedgePart',
  'CornerWedgePart',
  'TrussPart',
  'SpawnLocation',
  'UnionOperation',
  'PartOperation',
  'NegateOperation',
]);

function computeBasePartMass(node: StudioTreeNode): number | null {
  const sz = extractVector3(node.properties.Size);
  if (!sz) return null;
  if (Boolean(node.properties.Massless)) return 0;
  const sx = Math.max(0, sz.x);
  const sy = Math.max(0, sz.y);
  const szz = Math.max(0, sz.z);
  const shape = extractEnumName(node.properties.Shape || 'Block');
  let vol = sx * sy * szz;
  if (shape === 'Ball' || shape === 'Sphere') {
    vol *= Math.PI / 6;
  } else if (shape === 'Cylinder') {
    vol *= Math.PI / 4;
  } else if (shape === 'Wedge' || node.className === 'WedgePart') {
    vol *= 0.5;
  } else if (shape === 'CornerWedge' || node.className === 'CornerWedgePart') {
    vol *= 1 / 3;
  } else if (shape === 'Capsule') {
    let longest = sx;
    let d1 = sy;
    let d2 = szz;
    if (sy > longest) {
      longest = sy;
      d1 = sx;
      d2 = szz;
    }
    if (szz > longest) {
      longest = szz;
      d1 = sx;
      d2 = sy;
    }
    const d = Math.min(d1, d2);
    const h = Math.max(0, longest - d);
    vol = (Math.PI / 4) * d * d * h + (Math.PI / 6) * d * d * d;
  }
  const mat = extractEnumName(node.properties.Material || 'Plastic');
  const density = Object.prototype.hasOwnProperty.call(MATERIAL_DENSITY, mat)
    ? MATERIAL_DENSITY[mat]
    : 0.7;
  return Math.round(vol * density * 100) / 100;
}

function formatSpecialPropertyValue(val: unknown): string | null {
  if (!val || typeof val !== 'object') return null;
  const o = val as Record<string, unknown>;
  // UDim2: { X: { Scale, Offset }, Y: { Scale, Offset } }
  if (o.X && typeof o.X === 'object' && o.Y && typeof o.Y === 'object') {
    const x = o.X as Record<string, unknown>;
    const y = o.Y as Record<string, unknown>;
    if (
      typeof x.Scale === 'number' && typeof x.Offset === 'number' &&
      typeof y.Scale === 'number' && typeof y.Offset === 'number'
    ) {
      return `{${x.Scale}, ${x.Offset}}, {${y.Scale}, ${y.Offset}}`;
    }
  }
  // UDim: { Scale, Offset }
  if (typeof o.Scale === 'number' && typeof o.Offset === 'number') {
    return `${o.Scale}, ${o.Offset}`;
  }
  // Vector2: { X, Y } or { x, y }
  if (typeof o.X === 'number' && typeof o.Y === 'number' && o.Z === undefined) {
    return `${o.X}, ${o.Y}`;
  }
  if (typeof o.x === 'number' && typeof o.y === 'number' && o.z === undefined) {
    return `${o.x}, ${o.y}`;
  }
  // NumberRange: { Min, Max }
  if (typeof o.Min === 'number' && typeof o.Max === 'number') {
    return `${o.Min} ${o.Max}`;
  }
  // Font: { Family, Weight, Style }
  if (typeof o.Family === 'string') {
    const w = typeof o.Weight === 'string' || typeof o.Weight === 'number' ? String(o.Weight) : 'Regular';
    const s = typeof o.Style === 'string' || typeof o.Style === 'number' ? String(o.Style) : 'Normal';
    return `${o.Family} (${w}, ${s})`;
  }
  // Content: { Uri } or { uri }
  if (typeof o.Uri === 'string') return o.Uri;
  if (typeof o.uri === 'string') return o.uri;
  // PhysicalProperties: { Density, Friction, Elasticity }
  if (typeof o.Density === 'number' && typeof o.Friction === 'number' && typeof o.Elasticity === 'number') {
    return `${o.Density}, ${o.Friction}, ${o.Elasticity}`;
  }
  // Tags array
  if (Array.isArray(val) && val.every((x) => typeof x === 'string')) {
    return val.join(', ');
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

    const c3 = extractColor3(val);
    const v3 = extractVector3(val);

    if (isReadonly) {
      let roText: string;
      if (val === null || val === undefined) {
        roText = 'nil';
      } else if (c3) {
        const rgb = color3ToRgb255(c3);
        roText = `${rgb.r}, ${rgb.g}, ${rgb.b}`;
      } else if (v3) {
        roText = `${v3.x}, ${v3.y}, ${v3.z}`;
      } else {
        roText = formatSpecialPropertyValue(val) ?? extractEnumName(val);
      }
      entries.push({
        name,
        category,
        kind: 'readonly',
        value: roText,
        readonly: true,
      });
      return;
    }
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
      const special = formatSpecialPropertyValue(val);
      entries.push({
        name,
        category,
        kind: 'string',
        value: val === null || val === undefined ? '' : (special ?? extractEnumName(val)),
      });
    }
  };

  const nameReadonly = isNameReadonlyNode(node);

  if (api && liveInstance) {
    const liveName = api.getProperty(liveInstance, 'Name');
    const liveClass = api.getProperty(liveInstance, 'ClassName');
    const liveParent = api.getProperty(liveInstance, 'Parent');
    pushProp('Name', liveName ?? node.name, nameReadonly, 'Data');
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

    if (!seen.has('Mass') && BASE_PART_CLASSES.has(node.className)) {
      const computedMass = computeBasePartMass(node);
      if (computedMass !== null) {
        pushProp('Mass', computedMass, true, 'Behavior');
      }
    }
    if (!seen.has('Tags') && Array.isArray(node.properties.Tags)) {
      pushProp('Tags', node.properties.Tags, false, 'Attributes & Tags');
    }

    return { entries, source: 'live-api', liveInstance };
  }

  pushProp('Name', node.name, nameReadonly);
  pushProp('ClassName', node.className, true);
  pushProp('Parent', node.parentPath ?? 'nil', true);

  for (const [k, v] of Object.entries(node.properties)) {
    if (k === 'Name' || k === 'ClassName' || k === 'Parent') continue;
    pushProp(k, v, false);
  }

  if (!seen.has('MaterialVariant') && BASE_PART_CLASSES.has(node.className)) {
    pushProp('MaterialVariant', '', false, 'Appearance');
  }

  if (!seen.has('Mass') && BASE_PART_CLASSES.has(node.className)) {
    const computedMass = computeBasePartMass(node);
    if (computedMass !== null) {
      pushProp('Mass', computedMass, true, 'Behavior');
    }
  }

  if (!seen.has('Tags') && Array.isArray(node.properties.Tags)) {
    pushProp('Tags', node.properties.Tags, false, 'Attributes & Tags');
  }

  return { entries, source: 'metadata-fallback', liveInstance: null };
}

function propertyValuesEqual(a: StudioPropertyEntry['value'], b: StudioPropertyEntry['value']): boolean {
  if (isColor3(a) && isColor3(b)) {
    const ca = color3ToRgb255(a);
    const cb = color3ToRgb255(b);
    return ca.r === cb.r && ca.g === cb.g && ca.b === cb.b;
  }
  if (isVector3(a) && isVector3(b)) {
    return a.x === b.x && a.y === b.y && a.z === b.z;
  }
  return a === b;
}

export function buildMultiPropertyEntries(nodes: StudioTreeNode[], api?: StudioApiBridge): {
  entries: StudioPropertyEntry[];
  source: 'live-api' | 'metadata-fallback';
  liveInstance: unknown | null;
} {
  if (nodes.length === 0) {
    return { entries: [], source: 'metadata-fallback', liveInstance: null };
  }
  if (nodes.length === 1) {
    return buildPropertyEntries(nodes[0], api);
  }
  const sets = nodes.map((n) => buildPropertyEntries(n, api));
  const first = sets[0];
  const anyLive = sets.some((s) => s.source === 'live-api');
  const maps = sets.slice(1).map((s) => {
    const m = new Map<string, StudioPropertyEntry>();
    for (const e of s.entries) m.set(e.name, e);
    return m;
  });

  const merged: StudioPropertyEntry[] = [];
  for (const base of first.entries) {
    let presentInAll = true;
    let mixed = false;
    let readonly = Boolean(base.readonly);
    let mixX = false;
    let mixY = false;
    let mixZ = false;
    for (const m of maps) {
      const other = m.get(base.name);
      if (!other) {
        presentInAll = false;
        break;
      }
      if (other.readonly) {
        readonly = true;
      } else if (other.kind !== base.kind && !base.readonly) {
        presentInAll = false;
        break;
      }
      const bothRo = readonly && other.readonly;
      const eq = bothRo && typeof base.value !== typeof other.value
        ? String(base.value) === String(other.value)
        : propertyValuesEqual(base.value, other.value);
      if (!eq) {
        mixed = true;
        if (!readonly && base.kind === 'vector3' && isVector3(base.value) && isVector3(other.value)) {
          if (base.value.x !== other.value.x) mixX = true;
          if (base.value.y !== other.value.y) mixY = true;
          if (base.value.z !== other.value.z) mixZ = true;
        } else if (!readonly && base.kind === 'color3' && isColor3(base.value) && isColor3(other.value)) {
          const ca = color3ToRgb255(base.value);
          const cb = color3ToRgb255(other.value);
          if (ca.r !== cb.r) mixX = true;
          if (ca.g !== cb.g) mixY = true;
          if (ca.b !== cb.b) mixZ = true;
        }
      }
    }
    if (!presentInAll) continue;
    merged.push({
      ...base,
      value: readonly && !base.readonly ? String(base.value) : base.value,
      readonly,
      kind: readonly ? 'readonly' : base.kind,
      mixed,
      ...(mixed && !readonly && (base.kind === 'vector3' || base.kind === 'color3')
        ? { mixedAxes: { x: mixX, y: mixY, z: mixZ } }
        : {}),
    });
  }

  return {
    entries: merged,
    source: anyLive ? 'live-api' : 'metadata-fallback',
    liveInstance: first.liveInstance,
  };
}

export function mountStudioPanels(
  host: HTMLElement,
  opts: StudioPanelsOptions
): StudioPanelsHandle {
  const doc = host.ownerDocument || document;
  const win = (doc.defaultView || window) as LuauVmWindow;
  const CustomEventCtor = (win as unknown as { CustomEvent?: typeof CustomEvent }).CustomEvent || CustomEvent;
  const MouseEventCtor = (win as unknown as { MouseEvent?: typeof MouseEvent }).MouseEvent || MouseEvent;

  const resolveTreeInput = (raw: unknown): StudioTreeNode[] => {
    if (
      raw &&
      !Array.isArray(raw) &&
      typeof raw === 'object' &&
      Array.isArray((raw as RawExplorerTreeManifest).nodes)
    ) {
      const built = buildNodesFromExplorerManifest(raw as RawExplorerTreeManifest, 'game');
      return built.length > 0 ? built : buildRecoveredDataModel();
    }
    return normalizeInputTree(Array.isArray(raw) ? raw : []);
  };

  let treeRoots: StudioTreeNode[] = resolveTreeInput(opts.tree);
  const nodeById = new Map<string, StudioTreeNode>();
  const parentById = new Map<string, StudioTreeNode>();
  const nodeByPath = new Map<string, StudioTreeNode>();
  const expandedIds = new Set<string>();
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

  let selectedId = '';
  let selectedPath = '';
  const selectedIds = new Set<string>();
  let selectionAnchorId = '';
  let explorerFilter = '';
  let propsFilter = '';
  let activeScript: StudioScriptInfo =
    normalizeScriptInput(opts.script) ?? RECOVERED_SCRIPTS.DefaultListenerLocation;
  let scriptDirty = false;
  let scriptWordWrap = false;
  const breakpointsByScript = new Map<string, Set<number>>();
  let currentLine = 1;
  let lastGutterLineCount = -1;
  let lastGutterCurrentLine = -1;
  let outputSeq = 1;
  let outputEntries: StudioOutputEntry[] = [];
  let outputLevelFilter: 'all' | StudioOutputLevel = 'all';
  let outputSearch = '';
  let outputShowTs = true;
  let outputAutoscroll = true;
  let outputAutoPaused = false;
  let destroyed = false;

  const isNodeExpanded = (node: StudioTreeNode): boolean =>
    expandedIds.has(node.id) || expandedPaths.has(node.path);

  const setNodeExpanded = (node: StudioTreeNode, open: boolean): void => {
    if (open) {
      expandedIds.add(node.id);
    } else {
      expandedIds.delete(node.id);
      expandedPaths.delete(node.path);
    }
  };

  const getSelectedNode = (): StudioTreeNode | undefined =>
    (selectedId ? nodeById.get(selectedId) : undefined) ?? nodeByPath.get(selectedPath);

  const getSelectedNodes = (): StudioTreeNode[] => {
    const out: StudioTreeNode[] = [];
    for (const id of selectedIds) {
      const n = nodeById.get(id);
      if (n) out.push(n);
    }
    if (out.length === 0) {
      const single = getSelectedNode();
      if (single) out.push(single);
    }
    return out;
  };

  const indexTree = () => {
    nodeById.clear();
    parentById.clear();
    nodeByPath.clear();
    const walk = (nodes: StudioTreeNode[], parent: StudioTreeNode | null) => {
      for (const n of nodes) {
        nodeById.set(n.id, n);
        if (parent) parentById.set(n.id, parent);
        if (!nodeByPath.has(n.path)) {
          nodeByPath.set(n.path, n);
        }
        walk(n.children, n);
      }
    };
    walk(treeRoots, null);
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
  const initialNode = nodeByPath.get('game.Workspace.Baseplate') ?? treeRoots[0];
  if (initialNode) {
    selectedId = initialNode.id;
    selectedPath = initialNode.path;
    selectedIds.clear();
    selectedIds.add(initialNode.id);
    selectionAnchorId = initialNode.id;
    win.__studioSelectedPath = initialNode.path;
    host.setAttribute('data-selected-path', initialNode.path);
  }

  // Build DOM skeleton
  host.innerHTML = '';
  const root = doc.createElement('div');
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
            <button type="button" class="sp-btn" data-action="ed-symbols" title="Go to Symbol (Ctrl+Shift+O)">Symbols</button>
            <button type="button" class="sp-btn" data-action="ed-find" title="Find in script (Ctrl+F) / Find All (Ctrl+Shift+F)">Find</button>
            <button type="button" class="sp-btn" data-action="ed-save" title="Save and run (Ctrl+S)">Save</button>
            <button type="button" class="sp-btn sp-btn-primary" data-action="ed-run" title="Run script (Ctrl+Enter)">Run</button>
          </div>
        </div>
        <div class="sp-toolbar" data-role="ed-rename-bar" hidden style="gap:4px;">
          <span class="sp-panel-meta" data-role="ed-rename-label">Rename symbol</span>
          <input type="text" class="sp-search-input" data-role="ed-rename-input" placeholder="New identifier..." aria-label="Rename Luau symbol" />
          <button type="button" class="sp-btn sp-btn-primary" data-action="ed-rename-apply">Rename</button>
          <button type="button" class="sp-btn" data-action="ed-rename-cancel">Cancel</button>
        </div>
        <div class="sp-toolbar" data-role="ed-symbol-bar" hidden style="flex-wrap:wrap;gap:4px;">
          <input type="search" class="sp-search-input" data-role="ed-symbol-input" placeholder="Go to symbol (Enter: jump, Esc: close)..." aria-label="Go to symbol in script" />
          <span class="sp-panel-meta" data-role="ed-symbol-count" role="status" aria-live="polite">0 symbols</span>
          <button type="button" class="sp-btn" data-action="ed-symbol-close" aria-label="Close Go to Symbol">x</button>
          <div data-role="ed-symbol-list" role="listbox" aria-label="Document symbols" style="flex:1 0 100%;max-height:130px;overflow:auto;border-top:1px solid var(--sp-border);padding-top:3px;font-family:var(--sp-mono);font-size:11px;"></div>
        </div>
        <div class="sp-toolbar" data-role="ed-find-bar" hidden style="flex-wrap:wrap;gap:4px;">
          <input type="search" class="sp-search-input" data-role="ed-find-input" placeholder="Find in script (Enter: next, Esc: close)..." aria-label="Find in script" />
          <button type="button" class="sp-btn" data-action="ed-find-case" aria-pressed="false" title="Match Case">Aa</button>
          <button type="button" class="sp-btn" data-action="ed-find-scope" aria-pressed="false" title="Toggle Find All in Scripts (Ctrl+Shift+F)">All Scripts</button>
          <button type="button" class="sp-btn" data-action="ed-find-replace-toggle" aria-pressed="false" title="Toggle Replace (Ctrl+H)">Replace</button>
          <button type="button" class="sp-btn" data-action="ed-find-prev" title="Previous Match (Shift+F3)">Prev</button>
          <button type="button" class="sp-btn" data-action="ed-find-next" title="Next Match (F3)">Next</button>
          <span class="sp-panel-meta" data-role="ed-find-count" role="status" aria-live="polite">0 / 0</span>
          <button type="button" class="sp-btn" data-action="ed-find-close" aria-label="Close Find">x</button>
          <div data-role="ed-replace-row" hidden style="flex:1 0 100%;display:flex;gap:4px;align-items:center;">
            <input type="text" class="sp-search-input" data-role="ed-replace-input" placeholder="Replace with... (Enter: replace, Esc: close)" aria-label="Replace in script" />
            <button type="button" class="sp-btn" data-action="ed-replace-one" title="Replace current match">Replace</button>
            <button type="button" class="sp-btn" data-action="ed-replace-all" title="Replace all matches in current script">Replace All</button>
          </div>
          <div data-role="ed-find-results" role="listbox" aria-label="Find All in Scripts results" hidden style="flex:1 0 100%;max-height:110px;overflow:auto;border-top:1px solid var(--sp-border);padding-top:3px;font-family:var(--sp-mono);font-size:11px;"></div>
        </div>
        <div class="sp-ed-workspace">
          <div class="sp-ed-gutter" data-role="ed-gutter" aria-hidden="true" title="Click line number to toggle breakpoint (F9)" style="cursor:pointer;"></div>
          <div class="sp-ed-text-wrap">
            <div class="sp-ed-line-highlight" data-role="ed-line-hi"></div>
            <textarea class="sp-ed-textarea" data-role="ed-textarea" spellcheck="false" autocomplete="off" autocorrect="off" autocapitalize="off" aria-label="Luau script source"></textarea>
          </div>
        </div>
        <footer class="sp-ed-status">
          <span class="sp-ed-provenance" data-role="ed-provenance"></span>
          <button type="button" class="sp-btn" data-role="ed-diag" title="Jump to next Luau diagnostic (F8 / Shift+F8)" style="height:18px;font-size:10.5px;">0 issues</button>
          <span data-role="ed-shortcut">Ctrl+S: Run | Ctrl+F/H: Find | F2: Rename | F8: Issues</span>
        </footer>
      </section>

      <section class="sp-panel sp-panel-output" data-panel="output" aria-label="Output">
        <header class="sp-panel-header">
          <div class="sp-panel-title-wrap">
            <span class="sp-panel-title">Output</span>
            <span class="sp-panel-meta" data-role="out-count">0 messages</span>
          </div>
          <div class="sp-ed-actions">
            <button type="button" class="sp-btn" data-action="out-copy" title="Copy filtered output">Copy</button>
            <button type="button" class="sp-btn" data-action="out-clear">Clear</button>
          </div>
        </header>
        <div class="sp-out-toolbar">
          <input type="search" class="sp-search-input" data-role="out-search" placeholder="Filter output..." aria-label="Filter output" />
          <div class="sp-out-levels" role="group" aria-label="Output levels">
            <button type="button" class="sp-btn is-active" data-out-lvl="all" aria-pressed="true">All</button>
            <button type="button" class="sp-btn" data-out-lvl="print" aria-pressed="false">Print</button>
            <button type="button" class="sp-btn" data-out-lvl="info" aria-pressed="false">Info</button>
            <button type="button" class="sp-btn" data-out-lvl="warn" aria-pressed="false">Warn</button>
            <button type="button" class="sp-btn" data-out-lvl="error" aria-pressed="false">Error</button>
          </div>
          <button type="button" class="sp-btn is-active" data-action="out-ts" aria-pressed="true">Time</button>
          <button type="button" class="sp-btn is-active" data-action="out-scroll" aria-pressed="true">Auto</button>
        </div>
        <div class="sp-out-list" data-role="out-list" role="log" aria-live="polite" tabindex="0"></div>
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
          <input type="search" class="sp-search-input" data-role="exp-search" placeholder="Filter workspace (c:, is:, -term)..." aria-label="Filter Explorer" />
        </div>
        <div class="sp-exp-cols">
          <span>Name</span>
          <span>Class</span>
        </div>
        <div class="sp-exp-tree" data-role="exp-tree" role="tree" aria-multiselectable="true" tabindex="0"></div>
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

  const edPanelEl = q<HTMLElement>('[data-panel="script-editor"]');
  const edCaretEl = q<HTMLElement>('[data-role="ed-caret"]');
  const edIconEl = q<HTMLElement>('[data-role="ed-icon"]');
  const edPathEl = q<HTMLElement>('[data-role="ed-path"]');
  const edBadgeEl = q<HTMLElement>('[data-role="ed-badge"]');
  const edGutterEl = q<HTMLElement>('[data-role="ed-gutter"]');
  const edLineHiEl = q<HTMLElement>('[data-role="ed-line-hi"]');
  const edTextareaEl = q<HTMLTextAreaElement>('[data-role="ed-textarea"]');
  const edProvenanceEl = q<HTMLElement>('[data-role="ed-provenance"]');
  const edDiagBtn = q<HTMLButtonElement>('[data-role="ed-diag"]');
  const edSymbolsBtn = q<HTMLButtonElement>('[data-action="ed-symbols"]');
  const edRenameBarEl = q<HTMLElement>('[data-role="ed-rename-bar"]');
  const edRenameLabelEl = q<HTMLElement>('[data-role="ed-rename-label"]');
  const edRenameInputEl = q<HTMLInputElement>('[data-role="ed-rename-input"]');
  const edRenameApplyBtn = q<HTMLButtonElement>('[data-action="ed-rename-apply"]');
  const edRenameCancelBtn = q<HTMLButtonElement>('[data-action="ed-rename-cancel"]');
  const edSymbolBarEl = q<HTMLElement>('[data-role="ed-symbol-bar"]');
  const edSymbolInputEl = q<HTMLInputElement>('[data-role="ed-symbol-input"]');
  const edSymbolCountEl = q<HTMLElement>('[data-role="ed-symbol-count"]');
  const edSymbolCloseBtn = q<HTMLButtonElement>('[data-action="ed-symbol-close"]');
  const edSymbolListEl = q<HTMLElement>('[data-role="ed-symbol-list"]');
  const edFindBtn = q<HTMLButtonElement>('[data-action="ed-find"]');
  const edFindBarEl = q<HTMLElement>('[data-role="ed-find-bar"]');
  const edFindInputEl = q<HTMLInputElement>('[data-role="ed-find-input"]');
  const edFindCaseBtn = q<HTMLButtonElement>('[data-action="ed-find-case"]');
  const edFindScopeBtn = q<HTMLButtonElement>('[data-action="ed-find-scope"]');
  const edFindReplaceToggleBtn = q<HTMLButtonElement>('[data-action="ed-find-replace-toggle"]');
  const edFindPrevBtn = q<HTMLButtonElement>('[data-action="ed-find-prev"]');
  const edFindNextBtn = q<HTMLButtonElement>('[data-action="ed-find-next"]');
  const edFindCountEl = q<HTMLElement>('[data-role="ed-find-count"]');
  const edFindCloseBtn = q<HTMLButtonElement>('[data-action="ed-find-close"]');
  const edReplaceRowEl = q<HTMLElement>('[data-role="ed-replace-row"]');
  const edReplaceInputEl = q<HTMLInputElement>('[data-role="ed-replace-input"]');
  const edReplaceOneBtn = q<HTMLButtonElement>('[data-action="ed-replace-one"]');
  const edReplaceAllBtn = q<HTMLButtonElement>('[data-action="ed-replace-all"]');
  const edFindResultsEl = q<HTMLElement>('[data-role="ed-find-results"]');
  const edSaveBtn = q<HTMLButtonElement>('[data-action="ed-save"]');
  const edRunBtn = q<HTMLButtonElement>('[data-action="ed-run"]');

  interface ScriptFindMatch {
    script: StudioScriptInfo;
    start: number;
    end: number;
    line: number;
    preview: string;
  }

  let findMatchCase = false;
  let findAllScripts = false;
  let findMatches: ScriptFindMatch[] = [];
  let findActiveIdx = -1;

  function collectSearchableScripts(): StudioScriptInfo[] {
    const seen = new Map<string, StudioScriptInfo>();
    activeScript.source = edTextareaEl.value;
    seen.set(activeScript.path, activeScript);
    for (const n of nodeById.values()) {
      if (n.script && !seen.has(n.script.path)) {
        seen.set(n.script.path, n.script);
      }
    }
    for (const s of Object.values(RECOVERED_SCRIPTS)) {
      if (!seen.has(s.path)) {
        seen.set(s.path, s);
      }
    }
    return Array.from(seen.values());
  }

  function computeFindMatches(): void {
    const rawQ = edFindInputEl.value;
    findMatches = [];
    findActiveIdx = -1;
    if (!rawQ) {
      edFindCountEl.textContent = '0 / 0';
      edFindResultsEl.hidden = true;
      edFindResultsEl.innerHTML = '';
      return;
    }

    const needle = findMatchCase ? rawQ : rawQ.toLowerCase();
    const scripts = findAllScripts
      ? collectSearchableScripts()
      : [{ ...activeScript, source: edTextareaEl.value }];

    const maxMatches = 250;
    for (const scr of scripts) {
      if (findMatches.length >= maxMatches) break;
      const src = scr.path === activeScript.path ? edTextareaEl.value : scr.source;
      const hay = findMatchCase ? src : src.toLowerCase();
      let pos = 0;
      let line = 1;
      let lastNlScan = 0;
      while (findMatches.length < maxMatches) {
        const hit = hay.indexOf(needle, pos);
        if (hit === -1) break;
        for (let i = lastNlScan; i < hit; i++) {
          if (src.charCodeAt(i) === 10) line++;
        }
        lastNlScan = hit;
        const lineStart = src.lastIndexOf('\n', hit - 1) + 1;
        const lineEndRaw = src.indexOf('\n', hit);
        const lineEnd = lineEndRaw === -1 ? src.length : lineEndRaw;
        const preview = src.slice(lineStart, lineEnd).trim().slice(0, 120);
        findMatches.push({
          script: scr,
          start: hit,
          end: hit + rawQ.length,
          line,
          preview,
        });
        pos = hit + Math.max(1, rawQ.length);
      }
    }

    if (findMatches.length > 0) {
      findActiveIdx = 0;
    }
    renderFindState();
  }

  function renderFindState(): void {
    const total = findMatches.length;
    const cur = findActiveIdx >= 0 && total > 0 ? findActiveIdx + 1 : 0;
    edFindCountEl.textContent = `${cur} / ${total}`;

    if (!findAllScripts || !edFindInputEl.value) {
      edFindResultsEl.hidden = true;
      edFindResultsEl.innerHTML = '';
      return;
    }

    edFindResultsEl.hidden = false;
    if (total === 0) {
      edFindResultsEl.innerHTML = `<div class="sp-empty">No matches across scripts.</div>`;
      return;
    }

    edFindResultsEl.innerHTML = findMatches
      .map((m, idx) => {
        const active = idx === findActiveIdx;
        return `<div role="option" tabindex="-1" aria-selected="${active ? 'true' : 'false'}" data-find-idx="${idx}" class="sp-exp-row${active ? ' is-selected' : ''}" style="padding:1px 6px;height:18px;gap:6px;">
          <span class="sp-exp-name" style="flex:0 0 auto;font-weight:600;">${escapeHtml(m.script.name)}:${m.line}</span>
          <span class="sp-exp-class" style="flex:1 1 auto;text-align:left;overflow:hidden;text-overflow:ellipsis;">${escapeHtml(m.preview)}</span>
        </div>`;
      })
      .join('');
  }

  function jumpToFindMatch(idx: number, focusEditor = false): void {
    if (findMatches.length === 0) return;
    const wrapped = ((idx % findMatches.length) + findMatches.length) % findMatches.length;
    findActiveIdx = wrapped;
    const m = findMatches[wrapped];
    if (m.script.path !== activeScript.path) {
      activeScript = m.script;
      renderScriptEditor();
    }
    edTextareaEl.setSelectionRange(m.start, m.end);
    edTextareaEl.scrollTop = Math.max(0, (m.line - 3) * 18);
    updateEditorGutterAndHighlight();
    renderFindState();
    if (focusEditor) {
      edTextareaEl.focus();
    }
  }

  function openFindBar(allScripts: boolean, showReplace = false): void {
    findAllScripts = allScripts;
    edFindScopeBtn.classList.toggle('is-active', findAllScripts);
    edFindScopeBtn.setAttribute('aria-pressed', String(findAllScripts));
    edFindInputEl.placeholder = findAllScripts
      ? 'Find all in scripts (Enter: next, Esc: close)...'
      : 'Find in script (Enter: next, Esc: close)...';
    edRenameBarEl.hidden = true;
    edSymbolBarEl.hidden = true;
    const replaceVisible = showReplace && !findAllScripts;
    edReplaceRowEl.hidden = !replaceVisible;
    edFindReplaceToggleBtn.classList.toggle('is-active', replaceVisible);
    edFindReplaceToggleBtn.setAttribute('aria-pressed', String(replaceVisible));
    edFindBarEl.hidden = false;
    const selStart = edTextareaEl.selectionStart;
    const selEnd = edTextareaEl.selectionEnd;
    if (selEnd > selStart) {
      const selText = edTextareaEl.value.slice(selStart, selEnd);
      if (!selText.includes('\n') && selText.length <= 80) {
        edFindInputEl.value = selText;
      }
    }
    computeFindMatches();
    edFindInputEl.focus();
    edFindInputEl.select();
  }

  function closeFindBar(): void {
    edFindBarEl.hidden = true;
    edReplaceRowEl.hidden = true;
    edFindReplaceToggleBtn.classList.remove('is-active');
    edFindReplaceToggleBtn.setAttribute('aria-pressed', 'false');
    edFindResultsEl.hidden = true;
    edTextareaEl.focus();
  }

  function replaceCurrentMatch(): void {
    if (findMatches.length === 0) return;
    const idx = findActiveIdx >= 0 ? findActiveIdx : 0;
    const m = findMatches[idx];
    if (!m) return;
    if (findAllScripts && m.script.path !== activeScript.path) {
      activeScript = m.script;
      renderScriptEditor();
      computeFindMatches();
    }
    const cur = findAllScripts
      ? findMatches.find((x) => x.script.path === m.script.path && x.start === m.start && x.end === m.end) || m
      : m;
    if (cur.script.path !== activeScript.path) return;
    const rep = edReplaceInputEl.value;
    const src = edTextareaEl.value;
    const nextText = src.slice(0, cur.start) + rep + src.slice(cur.end);
    applyEditorEdit({ text: nextText, selStart: cur.start, selEnd: cur.start + rep.length });
    computeFindMatches();
    if (findMatches.length > 0) {
      jumpToFindMatch(Math.min(idx, findMatches.length - 1), false);
    }
  }

  function replaceAllMatches(): void {
    const query = edFindInputEl.value;
    if (!query) return;
    if (findAllScripts) {
      const scripts = collectSearchableScripts();
      let totalCount = 0;
      let touchedScripts = 0;
      for (const s of scripts) {
        const res = findAndReplaceAll(s.source, query, edReplaceInputEl.value, {
          caseSensitive: findMatchCase,
        });
        if (res.count > 0) {
          totalCount += res.count;
          touchedScripts++;
          s.source = res.text;
          const node = nodeByPath.get(s.path);
          if (node && node.script) {
            node.script.source = res.text;
          }
          if (s.path === activeScript.path) {
            const pos = Math.min(edTextareaEl.selectionStart, res.text.length);
            applyEditorEdit({ text: res.text, selStart: pos, selEnd: pos });
          }
        }
      }
      if (totalCount > 0) {
        appendOutput(
          'info',
          `Replaced ${totalCount} occurrence(s) across ${touchedScripts} script(s)`,
          'ScriptEditor'
        );
        computeFindMatches();
      }
      return;
    }
    const res = findAndReplaceAll(edTextareaEl.value, query, edReplaceInputEl.value, {
      caseSensitive: findMatchCase,
    });
    if (res.count > 0) {
      const pos = Math.min(edTextareaEl.selectionStart, res.text.length);
      applyEditorEdit({ text: res.text, selStart: pos, selEnd: pos });
      appendOutput('info', `Replaced ${res.count} occurrence(s) in ${activeScript.name}`, 'ScriptEditor');
      computeFindMatches();
    }
  }

  let renameCaretOffset = 0;
  function openRenameBar(): void {
    const pos = edTextareaEl.selectionStart || 0;
    const occs = findLuauSymbolOccurrences(edTextareaEl.value, pos, { skipMemberAccess: true });
    if (occs.length === 0) return;
    renameCaretOffset = pos;
    const sym = occs[0].symbol;
    edRenameLabelEl.textContent = `Rename "${sym}" (${occs.length})`;
    edRenameInputEl.value = sym;
    edFindBarEl.hidden = true;
    edSymbolBarEl.hidden = true;
    edRenameBarEl.hidden = false;
    edRenameInputEl.focus();
    edRenameInputEl.select();
  }

  function closeRenameBar(): void {
    edRenameBarEl.hidden = true;
    edTextareaEl.focus();
  }

  function applyRenameBar(): void {
    const nextName = edRenameInputEl.value.trim();
    const res = renameLuauSymbol(edTextareaEl.value, renameCaretOffset, nextName);
    if (res.replacedCount > 0) {
      applyEditorEdit(res);
      appendOutput('info', `Renamed ${res.oldName} -> ${res.newName} (${res.replacedCount} occurrences)`, 'ScriptEditor');
    }
    closeRenameBar();
  }

  let docSymbols: LuauDocumentSymbol[] = [];
  let filteredSymbols: LuauDocumentSymbol[] = [];
  let activeSymbolIdx = 0;

  function renderSymbolList(): void {
    const rawQ = edSymbolInputEl.value.trim();
    if (rawQ.startsWith(':')) {
      const targetLine = Number(rawQ.slice(1).trim());
      const lineCount = Math.max(1, edTextareaEl.value.split('\n').length);
      filteredSymbols = [];
      edSymbolCountEl.textContent = Number.isFinite(targetLine) && targetLine >= 1
        ? `Go to line ${Math.min(lineCount, Math.trunc(targetLine))} / ${lineCount}`
        : `Lines 1..${lineCount}`;
      edSymbolListEl.innerHTML = `<div class="sp-empty">Press Enter to jump to line (1..${lineCount}).</div>`;
      return;
    }
    const qStr = rawQ.toLowerCase();
    filteredSymbols = qStr
      ? docSymbols.filter((s) => s.name.toLowerCase().includes(qStr) || s.kind.toLowerCase().includes(qStr))
      : docSymbols;
    if (activeSymbolIdx >= filteredSymbols.length) activeSymbolIdx = Math.max(0, filteredSymbols.length - 1);
    edSymbolCountEl.textContent = `${filteredSymbols.length} / ${docSymbols.length} symbols`;
    if (filteredSymbols.length === 0) {
      edSymbolListEl.innerHTML = `<div class="sp-empty">No symbols found.</div>`;
      return;
    }
    edSymbolListEl.innerHTML = filteredSymbols
      .map((s, idx) => {
        const active = idx === activeSymbolIdx;
        return `<div role="option" tabindex="-1" aria-selected="${active ? 'true' : 'false'}" data-sym-idx="${idx}" class="sp-exp-row${active ? ' is-selected' : ''}" style="padding:1px 6px;height:18px;gap:6px;">
          <span class="sp-exp-name" style="flex:1 1 auto;font-weight:600;">${escapeHtml(s.name)}</span>
          <span class="sp-exp-class" style="flex:0 0 auto;">${escapeHtml(s.kind)} :${s.line}</span>
        </div>`;
      })
      .join('');
  }

  function jumpToSymbol(idx: number): void {
    const sym = filteredSymbols[idx];
    if (!sym) return;
    edSymbolBarEl.hidden = true;
    edTextareaEl.setSelectionRange(sym.startOffset, sym.endOffset);
    edTextareaEl.scrollTop = Math.max(0, (sym.line - 3) * 18);
    updateEditorGutterAndHighlight();
    edTextareaEl.focus();
  }

  function openSymbolBar(initialValue = ''): void {
    docSymbols = extractLuauDocumentSymbols(edTextareaEl.value);
    activeSymbolIdx = 0;
    edSymbolInputEl.value = initialValue;
    edFindBarEl.hidden = true;
    edRenameBarEl.hidden = true;
    edSymbolBarEl.hidden = false;
    renderSymbolList();
    edSymbolInputEl.focus();
    edSymbolInputEl.setSelectionRange(initialValue.length, initialValue.length);
  }

  function closeSymbolBar(): void {
    edSymbolBarEl.hidden = true;
    edTextareaEl.focus();
  }

  const outCountEl = q<HTMLElement>('[data-role="out-count"]');
  const outSearchEl = q<HTMLInputElement>('[data-role="out-search"]');
  const outListEl = q<HTMLElement>('[data-role="out-list"]');
  const outCopyBtn = q<HTMLButtonElement>('[data-action="out-copy"]');
  const outClearBtn = q<HTMLButtonElement>('[data-action="out-clear"]');
  const outTsBtn = q<HTMLButtonElement>('[data-action="out-ts"]');
  const outScrollBtn = q<HTMLButtonElement>('[data-action="out-scroll"]');
  const outLvlBtns = Array.from(root.querySelectorAll<HTMLButtonElement>('[data-out-lvl]'));

  /* Output logging */
  function appendOutput(level: StudioOutputLevel, text: string, source = 'Studio'): void {
    const cleaned = normalizeOutputMessage(text);
    if (!cleaned) return;
    const normLevel = normalizeOutputLevel(level);
    outputEntries.push({
      id: outputSeq++,
      ts: formatOutputTimestamp(),
      level: normLevel,
      source,
      text: cleaned,
    });
    if (outputEntries.length > 500) {
      outputEntries = outputEntries.slice(outputEntries.length - 500);
    }
    renderOutput();
  }

  function getFilteredOutputEntries(): StudioOutputEntry[] {
    const query = outputSearch.trim().toLowerCase();
    return outputEntries.filter((e) => {
      if (outputLevelFilter !== 'all' && e.level !== outputLevelFilter) return false;
      if (query && !e.text.toLowerCase().includes(query) && !e.source.toLowerCase().includes(query)) {
        return false;
      }
      return true;
    });
  }

  function renderOutput(): void {
    const filtered = getFilteredOutputEntries();

    outCountEl.textContent = `${filtered.length} / ${outputEntries.length} messages`;
    if (filtered.length === 0) {
      const msg = outputEntries.length === 0
        ? 'Output is empty.'
        : 'No output messages matching current filter.';
      outListEl.innerHTML = `<div class="sp-empty">${msg}</div>`;
      return;
    }

    outListEl.innerHTML = filtered
      .map((e) => {
        const tsHtml = outputShowTs ? `<span class="sp-out-ts">${escapeHtml(e.ts)}</span> ` : '';
        return `<div class="sp-out-line is-${e.level}" data-out-level="${e.level}">${tsHtml}<span class="sp-out-lvl">${e.level}</span> <span class="sp-out-src">[${escapeHtml(e.source)}]</span> <span class="sp-out-msg">${escapeHtml(e.text)}</span></div>`;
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
    const { line: curLine, col: curCol } = offsetToLuauLineCol(text, caretPos);
    currentLine = curLine;

    edCaretEl.textContent = `Ln ${curLine}, Col ${curCol}`;

    if (lineCount !== lastGutterLineCount) {
      const bps = breakpointsByScript.get(activeScript.path);
      let gutterHtml = '';
      for (let i = 1; i <= lineCount; i++) {
        const hasBp = Boolean(bps && bps.has(i));
        const bpAttr = hasBp ? ' data-breakpoint="1"' : '';
        const bpMark = hasBp ? '<span style="color:#e75750;margin-right:2px;" aria-hidden="true">●</span>' : '';
        gutterHtml += `<div class="sp-ed-gutter-line${i === curLine ? ' is-current' : ''}" data-line="${i}"${bpAttr}>${bpMark}${i}</div>`;
      }
      edGutterEl.innerHTML = gutterHtml;
      lastGutterLineCount = lineCount;
      lastGutterCurrentLine = curLine;
    } else if (curLine !== lastGutterCurrentLine) {
      const prevEl = lastGutterCurrentLine >= 1 ? edGutterEl.children[lastGutterCurrentLine - 1] : null;
      const nextEl = curLine >= 1 ? edGutterEl.children[curLine - 1] : null;
      if (prevEl) prevEl.classList.remove('is-current');
      if (nextEl) nextEl.classList.add('is-current');
      lastGutterCurrentLine = curLine;
    }
    edGutterEl.scrollTop = edTextareaEl.scrollTop;

    const offsetY = (curLine - 1) * 18 - edTextareaEl.scrollTop;
    edLineHiEl.style.transform = `translateY(${offsetY}px)`;
  }

  function syncScriptHeader(): void {
    edPathEl.textContent = scriptDirty ? `${activeScript.path} *` : activeScript.path;
    edPanelEl.setAttribute('data-dirty', scriptDirty ? '1' : '0');
  }

  let scriptDiagnostics: LuauDiagnostic[] = [];
  let diagIdx = -1;

  function refreshScriptDiagnostics(): void {
    const src = edTextareaEl.value;
    if (src.length > 120000) {
      scriptDiagnostics = [];
      diagIdx = -1;
      edDiagBtn.textContent = '0 issues';
      edDiagBtn.title = 'Diagnostics skipped for large script';
      return;
    }
    scriptDiagnostics = analyzeLuau(src);
    if (diagIdx >= scriptDiagnostics.length) diagIdx = -1;
    const n = scriptDiagnostics.length;
    edDiagBtn.textContent = n === 0 ? '0 issues' : `${n} issue${n === 1 ? '' : 's'}`;
    edDiagBtn.title = n === 0
      ? 'No Luau diagnostics (F8)'
      : `${scriptDiagnostics[0].code}: ${scriptDiagnostics[0].message} (F8: next)`;
  }

  function jumpToNextDiagnostic(step: 1 | -1): void {
    if (scriptDiagnostics.length === 0) refreshScriptDiagnostics();
    if (scriptDiagnostics.length === 0) return;
    diagIdx = diagIdx < 0
      ? (step > 0 ? 0 : scriptDiagnostics.length - 1)
      : ((diagIdx + step) % scriptDiagnostics.length + scriptDiagnostics.length) % scriptDiagnostics.length;
    const d = scriptDiagnostics[diagIdx];
    const jump = computeDiagnosticJumpOffset(edTextareaEl.value, d);
    edTextareaEl.setSelectionRange(jump.startOffset, jump.endOffset);
    edTextareaEl.scrollTop = Math.max(0, (jump.line - 3) * 18);
    updateEditorGutterAndHighlight();
    edDiagBtn.title = `[${diagIdx + 1}/${scriptDiagnostics.length}] ${d.code}: ${d.message} (F8: next)`;
    edTextareaEl.focus();
  }

  function toggleBreakpointAtLine(lineNum: number): void {
    const lineCount = Math.max(1, edTextareaEl.value.split('\n').length);
    const clamped = Math.max(1, Math.min(lineCount, Math.trunc(lineNum)));
    let set = breakpointsByScript.get(activeScript.path);
    if (!set) {
      set = new Set<number>();
      breakpointsByScript.set(activeScript.path, set);
    }
    const active = !set.has(clamped);
    if (active) set.add(clamped);
    else set.delete(clamped);
    lastGutterLineCount = -1;
    updateEditorGutterAndHighlight();
    appendOutput(
      'info',
      `${active ? 'Breakpoint added' : 'Breakpoint removed'} at ${activeScript.name}:${clamped}`,
      'Debugger'
    );
    host.dispatchEvent(
      new CustomEventCtor('studio-panel-breakpoint', {
        bubbles: true,
        detail: {
          path: activeScript.path,
          line: clamped,
          active,
          breakpoints: Array.from(set).sort((a, b) => a - b),
        },
      })
    );
  }

  function applyWordWrap(enabled: boolean): void {
    scriptWordWrap = Boolean(enabled);
    edTextareaEl.style.whiteSpace = scriptWordWrap ? 'pre-wrap' : 'pre';
    edPanelEl.setAttribute('data-word-wrap', scriptWordWrap ? '1' : '0');
  }

  function renderScriptEditor(): void {
    scriptDirty = false;
    lastGutterLineCount = -1;
    edIconEl.setAttribute('style', classSpriteStyle(activeScript.className));
    syncScriptHeader();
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
    refreshScriptDiagnostics();
    if (!edFindBarEl.hidden && edFindInputEl.value) {
      computeFindMatches();
    }
    if (!edSymbolBarEl.hidden) {
      refreshSymbolList();
    }
  }

  function runActiveScript(trigger: 'save' | 'run'): void {
    const src = edTextareaEl.value;
    activeScript.source = src;
    if (trigger === 'save') {
      scriptDirty = false;
      syncScriptHeader();
    }
    const node = nodeByPath.get(activeScript.path);
    if (node && node.script) {
      node.script.source = src;
    }

    appendOutput('info', `${trigger === 'save' ? 'Saved and ran' : 'Ran'} ${activeScript.path} (${src.length} bytes)`, 'ScriptEditor');

    // Surface print/warn/error literals from non-comment lines when no external VM captures them
    if (!opts.onRun) {
      const callRe = /\b(print|warn|error)\s*\(\s*["']([^"']+)["']\s*\)/g;
      for (const line of src.split('\n')) {
        if (/^\s*--/.test(line)) continue;
        let m: RegExpExecArray | null;
        callRe.lastIndex = 0;
        while ((m = callRe.exec(line)) !== null) {
          const lvl = normalizeOutputLevel(m[1]);
          appendOutput(lvl, m[2], activeScript.name);
        }
      }
    }

    if (opts.onRun) {
      try {
        opts.onRun(src);
      } catch (err) {
        appendOutput('error', err instanceof Error ? err.message : String(err), 'Runtime');
      }
    }

    host.dispatchEvent(
      new CustomEventCtor('studio-panel-run', {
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

  const prefixDot = mountParentPath ? `${mountParentPath}.` : '';
  const prefixSlash = mountParentPath ? `${mountParentPath}/` : '';

  for (let i = 0; i < rawNodes.length; i++) {
    const r = rawNodes[i];
    const name = String(r.name || 'Instance');
    const className = String(r.className || 'Instance');
    const instPath = String(r.instancePath || r.path || name);
    let trimmed = instPath.replace(/\//g, '.');
    if (prefixDot && trimmed.startsWith(prefixDot)) {
      trimmed = trimmed.slice(prefixDot.length);
    } else if (prefixSlash && instPath.startsWith(prefixSlash)) {
      trimmed = instPath.slice(prefixSlash.length).replace(/\//g, '.');
    }
    const fullPath = mountParentPath && trimmed !== mountParentPath ? `${mountParentPath}.${trimmed}` : trimmed;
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

  const normalizePaths = (nodes: StudioTreeNode[], parentPath: string | null) => {
    for (const n of nodes) {
      n.parentPath = parentPath;
      n.path = parentPath && n.name !== parentPath ? `${parentPath}.${n.name}` : n.name;
      if (n.children.length > 0) {
        normalizePaths(n.children, n.path);
      }
    }
  };
  normalizePaths(roots, mountParentPath || null);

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

  function nodeMatchesFilter(
    node: StudioTreeNode,
    terms: ExplorerFilterTerm[],
    rawQuery: string,
    cache: Map<string, boolean>
  ): boolean {
    if (terms.length === 0) return true;
    const cached = cache.get(node.id);
    if (cached !== undefined) return cached;
    let matched = matchesExplorerFilter(node.name, node.className, terms);
    if (!matched && terms.every((t) => t.kind === 'any' && !t.negate) && node.path.toLowerCase().includes(rawQuery)) {
      matched = true;
    }
    if (!matched) {
      matched = node.children.some((c) => nodeMatchesFilter(c, terms, rawQuery, cache));
    }
    cache.set(node.id, matched);
    return matched;
  }

  function renderExplorerWindow(): void {
    const total = visibleRows.length;
    expTreeEl.setAttribute('data-total-instances', String(nodeById.size));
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
      const isSel = selectedIds.size > 0
        ? selectedIds.has(node.id)
        : (selectedId ? node.id === selectedId : node.path === selectedPath);
      const padLeft = 6 + depth * 14;
      const toggleChar = hasChildren ? (expanded ? 'v' : '>') : '.';
      const expandedAttr = hasChildren ? ` aria-expanded="${expanded ? 'true' : 'false'}"` : '';
      rowsHtml += `<div
        class="sp-exp-row${isSel ? ' is-selected' : ''}"
        role="treeitem"
        aria-level="${depth + 1}"
        aria-selected="${isSel ? 'true' : 'false'}"${expandedAttr}
        data-id="${escapeHtml(node.id)}"
        data-path="${escapeHtml(node.path)}"
        data-class="${escapeHtml(node.className)}"
        data-studio-ctx-target="explorer-node"
        style="padding-left:${padLeft}px"
      >
        <button type="button" class="sp-exp-toggle${hasChildren ? '' : ' is-leaf'}" data-toggle-id="${escapeHtml(node.id)}" data-toggle-path="${escapeHtml(node.path)}" tabindex="-1" aria-label="Toggle ${escapeHtml(node.name)}">${toggleChar}</button>
        <span class="sp-class-icon" style="${classSpriteStyle(node.className)}" aria-hidden="true"></span>
        <span class="sp-exp-name">${escapeHtml(node.name)}</span>
        <span class="sp-exp-class">${escapeHtml(node.className)}</span>
      </div>`;
    }

    expTreeEl.innerHTML = `<div class="sp-exp-spacer" style="height:${totalHeight}px;padding-top:${topPad}px;box-sizing:border-box;">${rowsHtml}</div>`;
  }

  function renderExplorer(): void {
    const rawQuery = explorerFilter.trim().toLowerCase();
    const filterTerms = parseExplorerFilter(explorerFilter);
    const hasFilter = filterTerms.length > 0;
    const matchCache = new Map<string, boolean>();
    const nextRows: VisibleExplorerRow[] = [];

    const walk = (nodes: StudioTreeNode[], depth: number, isRootServices: boolean) => {
      const ordered = sortExplorerChildren(nodes, isRootServices);
      for (const n of ordered) {
        if (hasFilter && !nodeMatchesFilter(n, filterTerms, rawQuery, matchCache)) continue;
        const hasChildren = n.children.length > 0;
        const expanded = hasFilter ? true : isNodeExpanded(n);
        nextRows.push({ node: n, depth, hasChildren, expanded });
        if (hasChildren && expanded) {
          walk(n.children, depth + 1, n.className === 'DataModel');
        }
      }
    };
    walk(treeRoots, 0, false);
    visibleRows = nextRows;

    expCountEl.textContent = hasFilter
      ? `${visibleRows.length.toLocaleString()} / ${nodeById.size.toLocaleString()} matches`
      : `${nodeById.size.toLocaleString()} instances`;
    renderExplorerWindow();
  }

  /* Properties inspector rendering */
  const propsPanelEl = q<HTMLElement>('[data-panel="properties"]');

  function renderProperties(): void {
    const selectedNodes = getSelectedNodes();
    const node = selectedNodes[0];
    if (!node) {
      propsClassTagEl.textContent = '';
      propsPanelEl.setAttribute('data-props-source', 'none');
      propsPanelEl.setAttribute('data-multi-select', '0');
      propsSummaryEl.innerHTML = `<div class="sp-empty">Select an instance in Explorer.</div>`;
      propsBodyEl.innerHTML = '';
      return;
    }

    const isMulti = selectedNodes.length > 1;
    const resolved = isMulti
      ? buildMultiPropertyEntries(selectedNodes, win.__studioApi)
      : buildPropertyEntries(node, win.__studioApi);
    propsPanelEl.setAttribute('data-props-source', resolved.source);
    propsPanelEl.setAttribute('data-multi-select', String(selectedNodes.length));

    const srcTag = resolved.source === 'live-api' ? 'Live API' : 'Metadata';
    if (isMulti) {
      const uniqueClasses = Array.from(new Set(selectedNodes.map((n) => n.className)));
      const sharedClass = uniqueClasses.length === 1 ? uniqueClasses[0] : 'Mixed';
      propsClassTagEl.textContent = `${selectedNodes.length} items (${sharedClass}) | ${srcTag}`;
      propsSummaryEl.innerHTML = `
        <div class="sp-props-summary-top">
          <span class="sp-class-icon" style="${classSpriteStyle(uniqueClasses.length === 1 ? uniqueClasses[0] : 'Folder')}" aria-hidden="true"></span>
          <span class="sp-props-sel-name">${selectedNodes.length} instances selected</span>
          <span class="sp-props-sel-class">${escapeHtml(sharedClass)}</span>
        </div>
        <div class="sp-props-sel-parent">Shared editable properties (${resolved.entries.length})</div>
      `;
    } else {
      const apiClass = win.__studioApi?.getClass ? win.__studioApi.getClass(node.className) : null;
      const meta = REFLECTION_CLASSES[node.className];
      const catLabel = apiClass?.category || meta?.category || '';
      const summaryText = apiClass?.summary || meta?.summary || '';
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
    }

    const query = propsFilter.trim().toLowerCase();
    const allProps = resolved.entries.filter((p) => {
      if (!query) return true;
      if (p.name.toLowerCase().includes(query) || p.category.toLowerCase().includes(query)) {
        return true;
      }
      if (!p.mixed && (p.kind === 'string' || p.kind === 'enum' || p.kind === 'readonly')) {
        return String(p.value).toLowerCase().includes(query);
      }
      return false;
    });

    if (allProps.length === 0) {
      propsBodyEl.innerHTML = `<div class="sp-empty">No properties match "${escapeHtml(propsFilter)}".</div>`;
      return;
    }

    const groupOrder = ['Data', 'Appearance', 'Transform', 'Collision', 'Surface', 'Behavior', 'Attributes & Tags', 'Recovered Provenance'];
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
      const isCollapsed = !query && collapsedPropGroups.has(cat);
      html += `<div class="sp-prop-group-hdr" role="button" tabindex="0" aria-expanded="${isCollapsed ? 'false' : 'true'}" data-prop-group="${escapeHtml(cat)}">
        <span>${isCollapsed ? '>' : 'v'}</span>
        <span>${escapeHtml(cat)}</span>
      </div>`;
      if (isCollapsed) continue;

      for (const prop of items) {
        const keyAttr = escapeHtml(prop.name);
        let editorHtml = '';

        if (prop.kind === 'readonly') {
          const disp = prop.mixed ? 'Mixed' : String(prop.value);
          editorHtml = `<span class="sp-prop-readonly" title="${escapeHtml(disp)}">${escapeHtml(disp)}</span>`;
        } else if (prop.kind === 'boolean') {
          const checked = !prop.mixed && prop.value ? ' checked' : '';
          const mixedAttr = prop.mixed ? ' data-mixed="1"' : '';
          const labelTxt = prop.mixed ? 'Mixed' : (prop.value ? 'true' : 'false');
          editorHtml = `<label class="sp-prop-bool">
            <input type="checkbox" data-prop-key="${keyAttr}" data-prop-kind="boolean"${checked}${mixedAttr} />
            <span>${labelTxt}</span>
          </label>`;
        } else if (prop.kind === 'enum' && prop.enumValues) {
          const curStr = prop.mixed ? '' : String(prop.value);
          const list = curStr && !prop.enumValues.includes(curStr) ? [curStr, ...prop.enumValues] : prop.enumValues;
          const mixedOpt = prop.mixed ? `<option value="" selected disabled>— Mixed —</option>` : '';
          const options = mixedOpt + list
            .map((v) => `<option value="${escapeHtml(v)}"${!prop.mixed && v === curStr ? ' selected' : ''}>${escapeHtml(v)}</option>`)
            .join('');
          editorHtml = `<select class="sp-prop-select" data-prop-key="${keyAttr}" data-prop-kind="enum"${prop.mixed ? ' data-mixed="1"' : ''}>${options}</select>`;
        } else if (prop.kind === 'number') {
          const bounds = Object.prototype.hasOwnProperty.call(NUMERIC_PROP_BOUNDS, prop.name)
            ? NUMERIC_PROP_BOUNDS[prop.name]
            : undefined;
          const minAttr = bounds ? ` min="${bounds.min}"` : '';
          const maxAttr = bounds ? ` max="${bounds.max}"` : '';
          const stepAttr = bounds?.step ?? 'any';
          const valAttr = prop.mixed ? '' : escapeHtml(String(prop.value));
          const phAttr = prop.mixed ? ' placeholder="Mixed"' : '';
          editorHtml = `<input type="number" step="${stepAttr}"${minAttr}${maxAttr}${phAttr} class="sp-prop-input" data-prop-key="${keyAttr}" data-prop-kind="number" value="${valAttr}" />`;
        } else if (prop.kind === 'color3' && isColor3(prop.value)) {
          const { r, g, b } = color3ToRgb255(prop.value);
          const hex = color3ToHex(prop.value);
          const mixR = Boolean(prop.mixedAxes?.x);
          const mixG = Boolean(prop.mixedAxes?.y);
          const mixB = Boolean(prop.mixedAxes?.z);
          editorHtml = `<div class="sp-prop-color-wrap">
            <input type="color" class="sp-prop-color-swatch" data-prop-key="${keyAttr}" data-prop-kind="color3-hex" value="${hex}" aria-label="${keyAttr} color picker" />
            <div class="sp-prop-vec3">
              <label class="sp-prop-vec-cell"><span class="sp-prop-vec-axis">R</span><input type="number" min="0" max="255" class="sp-prop-vec-input" data-prop-key="${keyAttr}" data-prop-kind="color3-r" value="${mixR ? '' : r}"${mixR ? ' placeholder="Mixed"' : ''} /></label>
              <label class="sp-prop-vec-cell"><span class="sp-prop-vec-axis">G</span><input type="number" min="0" max="255" class="sp-prop-vec-input" data-prop-key="${keyAttr}" data-prop-kind="color3-g" value="${mixG ? '' : g}"${mixG ? ' placeholder="Mixed"' : ''} /></label>
              <label class="sp-prop-vec-cell"><span class="sp-prop-vec-axis">B</span><input type="number" min="0" max="255" class="sp-prop-vec-input" data-prop-key="${keyAttr}" data-prop-kind="color3-b" value="${mixB ? '' : b}"${mixB ? ' placeholder="Mixed"' : ''} /></label>
            </div>
          </div>`;
        } else if (prop.kind === 'vector3' && isVector3(prop.value)) {
          const v = prop.value;
          const mixX = Boolean(prop.mixedAxes?.x);
          const mixY = Boolean(prop.mixedAxes?.y);
          const mixZ = Boolean(prop.mixedAxes?.z);
          editorHtml = `<div class="sp-prop-vec3">
            <label class="sp-prop-vec-cell"><span class="sp-prop-vec-axis is-x">X</span><input type="number" step="any" class="sp-prop-vec-input" data-prop-key="${keyAttr}" data-prop-kind="vec3-x" value="${mixX ? '' : v.x}"${mixX ? ' placeholder="Mixed"' : ''} /></label>
            <label class="sp-prop-vec-cell"><span class="sp-prop-vec-axis is-y">Y</span><input type="number" step="any" class="sp-prop-vec-input" data-prop-key="${keyAttr}" data-prop-kind="vec3-y" value="${mixY ? '' : v.y}"${mixY ? ' placeholder="Mixed"' : ''} /></label>
            <label class="sp-prop-vec-cell"><span class="sp-prop-vec-axis is-z">Z</span><input type="number" step="any" class="sp-prop-vec-input" data-prop-key="${keyAttr}" data-prop-kind="vec3-z" value="${mixZ ? '' : v.z}"${mixZ ? ' placeholder="Mixed"' : ''} /></label>
          </div>`;
        } else {
          const valAttr = prop.mixed ? '' : escapeHtml(String(prop.value));
          const phAttr = prop.mixed ? ' placeholder="Mixed"' : '';
          editorHtml = `<input type="text" class="sp-prop-input" data-prop-key="${keyAttr}" data-prop-kind="string"${phAttr} value="${valAttr}" />`;
        }

        html += `<div class="sp-prop-row${prop.mixed ? ' is-mixed' : ''}" data-prop-name="${keyAttr}">
          <div class="sp-prop-label${prop.readonly ? ' is-readonly' : ''}" title="${keyAttr}">${keyAttr}</div>
          <div class="sp-prop-editor">${editorHtml}</div>
        </div>`;
      }
    }

    propsBodyEl.innerHTML = html;
    propsBodyEl.querySelectorAll<HTMLInputElement>('input[type="checkbox"][data-mixed="1"]').forEach((cb) => {
      cb.indeterminate = true;
    });
  }

  function scrollSelectedRowIntoView(): void {
    const idx = visibleRows.findIndex((r) => (selectedId ? r.node.id === selectedId : r.node.path === selectedPath));
    if (idx === -1) return;
    const rowTop = idx * EXP_ROW_HEIGHT;
    const rowBottom = rowTop + EXP_ROW_HEIGHT;
    const viewHeight = expTreeEl.clientHeight || 420;
    const scrollTop = expTreeEl.scrollTop || 0;
    if (rowTop < scrollTop) {
      expTreeEl.scrollTop = rowTop;
      renderExplorerWindow();
    } else if (rowBottom > scrollTop + viewHeight) {
      expTreeEl.scrollTop = Math.max(0, rowBottom - viewHeight);
      renderExplorerWindow();
    }
  }

  /* Selection and viewport highlight hook */
  function selectNode(node: StudioTreeNode, mode: 'replace' | 'toggle' | 'range' = 'replace'): void {
    if (mode === 'replace') {
      selectedIds.clear();
      selectedIds.add(node.id);
      selectionAnchorId = node.id;
    } else if (mode === 'toggle') {
      if (selectedIds.has(node.id) && selectedIds.size > 1) {
        selectedIds.delete(node.id);
      } else {
        selectedIds.add(node.id);
      }
      selectionAnchorId = node.id;
    } else if (mode === 'range') {
      const anchorIdx = visibleRows.findIndex((r) => r.node.id === (selectionAnchorId || selectedId));
      const targetIdx = visibleRows.findIndex((r) => r.node.id === node.id);
      if (anchorIdx >= 0 && targetIdx >= 0) {
        const lo = Math.min(anchorIdx, targetIdx);
        const hi = Math.max(anchorIdx, targetIdx);
        selectedIds.clear();
        for (let i = lo; i <= hi; i++) {
          selectedIds.add(visibleRows[i].node.id);
        }
      } else {
        selectedIds.clear();
        selectedIds.add(node.id);
        selectionAnchorId = node.id;
      }
    }

    const activeNode = selectedIds.has(node.id) ? node : (getSelectedNodes()[0] ?? node);
    selectedId = activeNode.id;
    selectedPath = activeNode.path;
    win.__studioSelectedPath = activeNode.path;
    host.setAttribute('data-selected-path', activeNode.path);

    // Ensure all ancestors are expanded so the selected row is visible
    let ancestor = parentById.get(activeNode.id);
    while (ancestor) {
      setNodeExpanded(ancestor, true);
      ancestor = parentById.get(ancestor.id);
    }

    // Highlight any viewport element tagged with data-studio-object-path
    const selectedPathSet = new Set(getSelectedNodes().map((n) => n.path));
    doc.querySelectorAll<HTMLElement>('[data-studio-object-path]').forEach((el) => {
      el.classList.toggle('is-viewport-selected', Boolean(el.dataset.studioObjectPath && selectedPathSet.has(el.dataset.studioObjectPath)));
    });

    if (selectedIds.size === 1 && activeNode.script) {
      activeScript = activeNode.script;
      renderScriptEditor();
    }

    renderExplorer();
    scrollSelectedRowIntoView();
    renderProperties();

    if (opts.onSelect) {
      opts.onSelect(activeNode.path);
    }

    host.dispatchEvent(
      new CustomEventCtor('studio-panel-select', {
        bubbles: true,
        detail: { path: activeNode.path, node: activeNode, paths: Array.from(selectedPathSet) },
      })
    );
  }

  function selectPath(path: string): void {
    const node = nodeByPath.get(path);
    if (!node) return;
    selectNode(node);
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
    if (!explorerFilter.trim()) {
      scrollSelectedRowIntoView();
    }
  };
  const onExpSearchKeyDown = (ev: KeyboardEvent) => {
    if (isImeComposingKey(ev)) return;
    if (ev.key === 'Escape') {
      ev.preventDefault();
      if (expSearchEl.value) {
        expSearchEl.value = '';
        onExpSearch();
      } else {
        expTreeEl.focus();
      }
    } else if ((ev.key === 'ArrowDown' || ev.key === 'Enter') && visibleRows.length > 0) {
      ev.preventDefault();
      expTreeEl.focus();
      const firstMatch = explorerFilter.trim()
        ? (visibleRows.find((r) => matchesExplorerFilter(r.node.name, r.node.className, parseExplorerFilter(explorerFilter))) ?? visibleRows[0])
        : visibleRows[0];
      selectNode(firstMatch.node);
    }
  };
  expSearchEl.addEventListener('input', onExpSearch);
  expSearchEl.addEventListener('keydown', onExpSearchKeyDown);

  const resolveRowNode = (row: HTMLElement | null): StudioTreeNode | undefined => {
    if (!row) return undefined;
    if (row.dataset.id) {
      const byId = nodeById.get(row.dataset.id);
      if (byId) return byId;
    }
    return row.dataset.path ? nodeByPath.get(row.dataset.path) : undefined;
  };

  const onExpClick = (ev: MouseEvent) => {
    const target = asElement(ev.target);
    if (!target) return;

    const toggleBtn = target.closest<HTMLElement>('[data-toggle-id], [data-toggle-path]');
    if (toggleBtn && !toggleBtn.classList.contains('is-leaf')) {
      const tid = toggleBtn.dataset.toggleId || '';
      const tp = toggleBtn.dataset.togglePath || '';
      const tnode = (tid ? nodeById.get(tid) : undefined) ?? (tp ? nodeByPath.get(tp) : undefined);
      if (tnode) {
        setNodeExpanded(tnode, !isNodeExpanded(tnode));
      } else if (tp) {
        if (expandedPaths.has(tp)) expandedPaths.delete(tp);
        else expandedPaths.add(tp);
      }
      renderExplorer();
      return;
    }

    const row = target.closest<HTMLElement>('[data-path]');
    const node = resolveRowNode(row);
    if (node) {
      const mode = ev.shiftKey ? 'range' : (ev.ctrlKey || ev.metaKey ? 'toggle' : 'replace');
      selectNode(node, mode);
    }
  };
  expTreeEl.addEventListener('click', onExpClick);

  const onExpDblClick = (ev: MouseEvent) => {
    const row = asElement(ev.target)?.closest<HTMLElement>('[data-path]');
    const node = resolveRowNode(row ?? null);
    if (!node) return;
    if (node.children.length > 0) {
      setNodeExpanded(node, !isNodeExpanded(node));
      renderExplorer();
    } else if (node.script) {
      activeScript = node.script;
      renderScriptEditor();
      edTextareaEl.focus();
    }
  };
  expTreeEl.addEventListener('dblclick', onExpDblClick);

  const onExpContextMenu = (ev: MouseEvent) => {
    const row = asElement(ev.target)?.closest<HTMLElement>('[data-path]');
    const node = resolveRowNode(row ?? null);
    if (!node) return;
    ev.preventDefault();
    selectNode(node);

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
      new CustomEventCtor('studio-panel-contextmenu', {
        bubbles: true,
        detail,
      })
    );
  };
  expTreeEl.addEventListener('contextmenu', onExpContextMenu);

  const onExpKeyDown = (ev: KeyboardEvent) => {
    if (isImeComposingKey(ev)) return;
    if ((ev.ctrlKey || ev.metaKey) && (ev.key === 'f' || ev.key === 'F' || (ev.shiftKey && (ev.key === 'x' || ev.key === 'X')))) {
      ev.preventDefault();
      expSearchEl.focus();
      expSearchEl.select();
      return;
    }
    if (visibleRows.length === 0) return;
    const curIdx = visibleRows.findIndex((r) => (selectedId ? r.node.id === selectedId : r.node.path === selectedPath));
    const curRow = curIdx >= 0 ? visibleRows[curIdx] : visibleRows[0];

    const setSubtreeExpanded = (node: StudioTreeNode, open: boolean) => {
      if (node.children.length > 0) {
        setNodeExpanded(node, open);
        for (const c of node.children) setSubtreeExpanded(c, open);
      }
    };

    if ((ev.ctrlKey || ev.metaKey) && ev.shiftKey && !ev.altKey && (ev.key === 'a' || ev.key === 'A')) {
      ev.preventDefault();
      selectedIds.clear();
      selectedId = '';
      selectedPath = '';
      selectionAnchorId = '';
      win.__studioSelectedPath = '';
      host.removeAttribute('data-selected-path');
      doc.querySelectorAll<HTMLElement>('[data-studio-object-path]').forEach((el) => {
        el.classList.remove('is-viewport-selected');
      });
      renderExplorer();
      renderProperties();
      return;
    }

    if ((ev.ctrlKey || ev.metaKey) && !ev.shiftKey && !ev.altKey && (ev.key === 'a' || ev.key === 'A')) {
      ev.preventDefault();
      selectedIds.clear();
      for (const r of visibleRows) selectedIds.add(r.node.id);
      if (visibleRows.length > 0 && !selectedIds.has(selectedId)) {
        selectedId = visibleRows[0].node.id;
        selectedPath = visibleRows[0].node.path;
      }
      renderExplorer();
      renderProperties();
      return;
    }

    if (ev.key === 'Escape' && selectedIds.size > 1) {
      ev.preventDefault();
      const primary = getSelectedNode();
      if (primary) selectNode(primary, 'replace');
      return;
    }

    if (ev.key === 'ArrowDown') {
      ev.preventDefault();
      const nextIdx = curIdx < 0 ? 0 : Math.min(visibleRows.length - 1, curIdx + 1);
      selectNode(visibleRows[nextIdx].node, ev.shiftKey ? 'range' : 'replace');
    } else if (ev.key === 'ArrowUp') {
      ev.preventDefault();
      const prevIdx = curIdx < 0 ? 0 : Math.max(0, curIdx - 1);
      selectNode(visibleRows[prevIdx].node, ev.shiftKey ? 'range' : 'replace');
    } else if (ev.key === 'PageDown') {
      ev.preventDefault();
      const step = Math.max(1, Math.floor((expTreeEl.clientHeight || 420) / EXP_ROW_HEIGHT));
      const nextIdx = curIdx < 0 ? 0 : Math.min(visibleRows.length - 1, curIdx + step);
      selectNode(visibleRows[nextIdx].node, ev.shiftKey ? 'range' : 'replace');
    } else if (ev.key === 'PageUp') {
      ev.preventDefault();
      const step = Math.max(1, Math.floor((expTreeEl.clientHeight || 420) / EXP_ROW_HEIGHT));
      const prevIdx = curIdx < 0 ? 0 : Math.max(0, curIdx - step);
      selectNode(visibleRows[prevIdx].node, ev.shiftKey ? 'range' : 'replace');
    } else if (ev.key === 'Home') {
      ev.preventDefault();
      selectNode(visibleRows[0].node, ev.shiftKey ? 'range' : 'replace');
    } else if (ev.key === 'End') {
      ev.preventDefault();
      selectNode(visibleRows[visibleRows.length - 1].node, ev.shiftKey ? 'range' : 'replace');
    } else if (ev.key === 'ArrowRight') {
      ev.preventDefault();
      if (ev.altKey && curRow.hasChildren) {
        setSubtreeExpanded(curRow.node, true);
        renderExplorer();
        scrollSelectedRowIntoView();
      } else if (curRow.hasChildren && !curRow.expanded) {
        setNodeExpanded(curRow.node, true);
        renderExplorer();
        scrollSelectedRowIntoView();
      } else if (curRow.hasChildren && curIdx >= 0 && curIdx + 1 < visibleRows.length && visibleRows[curIdx + 1].depth > curRow.depth) {
        selectNode(visibleRows[curIdx + 1].node);
      }
    } else if (ev.key === 'ArrowLeft') {
      ev.preventDefault();
      if (ev.altKey && curRow.hasChildren && !explorerFilter.trim()) {
        setSubtreeExpanded(curRow.node, false);
        renderExplorer();
        scrollSelectedRowIntoView();
      } else if (curRow.hasChildren && curRow.expanded && !explorerFilter.trim()) {
        setNodeExpanded(curRow.node, false);
        renderExplorer();
        scrollSelectedRowIntoView();
      } else {
        const parentNode = parentById.get(curRow.node.id) ?? (curRow.node.parentPath ? nodeByPath.get(curRow.node.parentPath) : undefined);
        if (parentNode) selectNode(parentNode);
      }
    } else if (ev.key === 'Enter') {
      ev.preventDefault();
      if (curRow.node.script) {
        activeScript = curRow.node.script;
        renderScriptEditor();
        edTextareaEl.focus();
      } else if (curRow.hasChildren && !explorerFilter.trim()) {
        setNodeExpanded(curRow.node, !isNodeExpanded(curRow.node));
        renderExplorer();
      }
    } else if (ev.key === '*' && !ev.ctrlKey && !ev.metaKey && !ev.altKey) {
      if (curRow.hasChildren) {
        ev.preventDefault();
        setSubtreeExpanded(curRow.node, true);
        renderExplorer();
        scrollSelectedRowIntoView();
      }
    } else if (ev.key === 'F2') {
      ev.preventDefault();
      const nameInput = propsBodyEl.querySelector<HTMLInputElement>('input[data-prop-key="Name"]');
      if (nameInput) {
        nameInput.focus();
        nameInput.select();
      }
    } else if (ev.key === 'ContextMenu' || (ev.shiftKey && ev.key === 'F10')) {
      ev.preventDefault();
      const activeEl = Array.from(expTreeEl.querySelectorAll<HTMLElement>('[data-id]')).find(
        (el) => el.dataset.id === curRow.node.id
      );
      const rect = (activeEl || expTreeEl).getBoundingClientRect();
      const detail: StudioContextMenuDetail = {
        path: curRow.node.path,
        node: curRow.node,
        x: Math.round(rect.left + 24),
        y: Math.round(rect.top + Math.min(rect.height, EXP_ROW_HEIGHT) / 2),
        event: new MouseEventCtor('contextmenu', {
          bubbles: true,
          cancelable: true,
          clientX: Math.round(rect.left + 24),
          clientY: Math.round(rect.top + Math.min(rect.height, EXP_ROW_HEIGHT) / 2),
        }),
      };
      if (opts.onContextMenu) {
        opts.onContextMenu(detail);
      }
      host.dispatchEvent(
        new CustomEventCtor('studio-panel-contextmenu', {
          bubbles: true,
          detail,
        })
      );
    }
  };
  expTreeEl.addEventListener('keydown', onExpKeyDown);

  const onPropsSearch = () => {
    propsFilter = propsSearchEl.value;
    renderProperties();
  };
  const onPropsSearchKeyDown = (ev: KeyboardEvent) => {
    if (isImeComposingKey(ev)) return;
    if (ev.key === 'Escape' && propsSearchEl.value) {
      ev.preventDefault();
      propsSearchEl.value = '';
      onPropsSearch();
    } else if (ev.key === 'Enter' || ev.key === 'ArrowDown') {
      const firstEditor = propsBodyEl.querySelector<HTMLElement>('input, select');
      if (firstEditor) {
        ev.preventDefault();
        firstEditor.focus();
      }
    }
  };
  propsSearchEl.addEventListener('input', onPropsSearch);
  propsSearchEl.addEventListener('keydown', onPropsSearchKeyDown);

  const onPropsClick = (ev: MouseEvent) => {
    const hdr = asElement(ev.target)?.closest<HTMLElement>('[data-prop-group]');
    if (!hdr || !hdr.dataset.propGroup) return;
    const grp = hdr.dataset.propGroup;
    if (collapsedPropGroups.has(grp)) collapsedPropGroups.delete(grp);
    else collapsedPropGroups.add(grp);
    renderProperties();
  };
  propsBodyEl.addEventListener('click', onPropsClick);

  const onPropsKeyDown = (ev: KeyboardEvent) => {
    if (isImeComposingKey(ev)) return;
    if ((ev.ctrlKey || ev.metaKey) && (ev.key === 'f' || ev.key === 'F')) {
      ev.preventDefault();
      propsSearchEl.focus();
      propsSearchEl.select();
      return;
    }
    if (ev.key !== 'Enter' && ev.key !== ' ') return;
    const hdr = asElement(ev.target)?.closest<HTMLElement>('[data-prop-group]');
    if (!hdr || !hdr.dataset.propGroup) return;
    ev.preventDefault();
    const grp = hdr.dataset.propGroup;
    if (collapsedPropGroups.has(grp)) collapsedPropGroups.delete(grp);
    else collapsedPropGroups.add(grp);
    renderProperties();
    const refreshed = Array.from(propsBodyEl.querySelectorAll<HTMLElement>('[data-prop-group]')).find(
      (el) => el.dataset.propGroup === grp
    );
    refreshed?.focus();
  };
  propsBodyEl.addEventListener('keydown', onPropsKeyDown);

  const onPropsInput = (ev: Event) => {
    const input = ev.target as HTMLInputElement | null;
    if (!input || input.dataset.propKind !== 'color3-hex') return;
    const wrap = input.closest('.sp-prop-color-wrap');
    if (!wrap) return;
    const rgb = hexToColor3(input.value);
    const rIn = wrap.querySelector<HTMLInputElement>('[data-prop-kind="color3-r"]');
    const gIn = wrap.querySelector<HTMLInputElement>('[data-prop-kind="color3-g"]');
    const bIn = wrap.querySelector<HTMLInputElement>('[data-prop-kind="color3-b"]');
    if (rIn) rIn.value = String(rgb.r);
    if (gIn) gIn.value = String(rgb.g);
    if (bIn) bIn.value = String(rgb.b);
  };
  propsBodyEl.addEventListener('input', onPropsInput);

  const onPropsChange = (ev: Event) => {
    const input = ev.target as HTMLInputElement | HTMLSelectElement | null;
    if (!input || !input.dataset.propKey) return;
    const targets = getSelectedNodes();
    if (targets.length === 0) return;

    const key = input.dataset.propKey;
    const kind = input.dataset.propKind || 'string';
    const isMulti = targets.length > 1;
    let numberClamped = false;
    let anyNameChanged = false;
    let anyRejected = false;
    let massAffected = false;

    for (const node of targets) {
      const liveInst = resolveLiveApiInstance(win.__studioApi, node);
      const livePrev = win.__studioApi && liveInst ? win.__studioApi.getProperty(liveInst, key) : undefined;
      const prevVal = node.properties[key];
      let nextVal: unknown = prevVal;

      if (kind === 'boolean') {
        nextVal = (input as HTMLInputElement).checked;
      } else if (kind === 'number') {
        const parsed = Number(input.value);
        let safeNum = Number.isFinite(parsed) ? parsed : 0;
        const bounds = Object.prototype.hasOwnProperty.call(NUMERIC_PROP_BOUNDS, key)
          ? NUMERIC_PROP_BOUNDS[key]
          : undefined;
        if (bounds) {
          const clamped = Math.max(bounds.min, Math.min(bounds.max, safeNum));
          if (clamped !== safeNum) {
            safeNum = clamped;
            numberClamped = true;
          }
        }
        nextVal = safeNum;
      } else if (kind === 'enum' || kind === 'string') {
        if (key === 'Tags') {
          nextVal = input.value
            .split(',')
            .map((t) => t.trim())
            .filter((t, i, arr) => t.length > 0 && arr.indexOf(t) === i);
        } else {
          nextVal = input.value;
        }
      } else if (kind === 'color3-hex') {
        nextVal = hexToColor3(input.value);
      } else if (kind === 'color3-r' || kind === 'color3-g' || kind === 'color3-b') {
        const rawColor = extractColor3(livePrev) ?? (isColor3(prevVal) ? prevVal : null);
        const fallback = rawColor ? color3ToRgb255(rawColor) : { r: 0, g: 0, b: 0 };
        const cur: StudioColor3 = isMulti
          ? { ...fallback }
          : (() => {
              const vecWrap = input.closest('.sp-prop-vec3');
              const rIn = vecWrap?.querySelector<HTMLInputElement>('[data-prop-kind="color3-r"]');
              const gIn = vecWrap?.querySelector<HTMLInputElement>('[data-prop-kind="color3-g"]');
              const bIn = vecWrap?.querySelector<HTMLInputElement>('[data-prop-kind="color3-b"]');
              return {
                r: clampByte(rIn && rIn.value !== '' ? Number(rIn.value) : fallback.r),
                g: clampByte(gIn && gIn.value !== '' ? Number(gIn.value) : fallback.g),
                b: clampByte(bIn && bIn.value !== '' ? Number(bIn.value) : fallback.b),
              };
            })();
        const channel = clampByte(Number(input.value));
        if (kind === 'color3-r') cur.r = channel;
        if (kind === 'color3-g') cur.g = channel;
        if (kind === 'color3-b') cur.b = channel;
        nextVal = cur;
      } else if (kind === 'vec3-x' || kind === 'vec3-y' || kind === 'vec3-z') {
        const fallback = extractVector3(livePrev) ?? (isVector3(prevVal) ? prevVal : { x: 0, y: 0, z: 0 });
        const cur: StudioVector3 = isMulti
          ? { ...fallback }
          : (() => {
              const vecWrap = input.closest('.sp-prop-vec3');
              const xIn = vecWrap?.querySelector<HTMLInputElement>('[data-prop-kind="vec3-x"]');
              const yIn = vecWrap?.querySelector<HTMLInputElement>('[data-prop-kind="vec3-y"]');
              const zIn = vecWrap?.querySelector<HTMLInputElement>('[data-prop-kind="vec3-z"]');
              const parseSafe = (el: HTMLInputElement | null | undefined, fb: number) => {
                if (!el || el.value === '') return fb;
                const n = Number(el.value);
                return Number.isFinite(n) ? n : fb;
              };
              return {
                x: parseSafe(xIn, fallback.x),
                y: parseSafe(yIn, fallback.y),
                z: parseSafe(zIn, fallback.z),
              };
            })();
        const num = Number(input.value);
        const safe = Number.isFinite(num) ? num : 0;
        if (kind === 'vec3-x') cur.x = safe;
        if (kind === 'vec3-y') cur.y = safe;
        if (kind === 'vec3-z') cur.z = safe;
        if (key === 'Size') {
          const cx = Math.max(0.05, Math.min(2048, cur.x));
          const cy = Math.max(0.05, Math.min(2048, cur.y));
          const cz = Math.max(0.05, Math.min(2048, cur.z));
          if (cx !== cur.x || cy !== cur.y || cz !== cur.z) {
            cur.x = cx;
            cur.y = cy;
            cur.z = cz;
            numberClamped = true;
          }
        }
        nextVal = cur;
      }

      if (key === 'Name' && (isNameReadonlyNode(node) || (typeof nextVal === 'string' && !nextVal.trim()))) {
        node.properties.Name = node.name;
        anyRejected = true;
        continue;
      }

      node.properties[key] = nextVal;

      if (
        BASE_PART_CLASSES.has(node.className) &&
        (key === 'Shape' || key === 'Material' || key === 'Size' || key === 'Massless')
      ) {
        massAffected = true;
        if (!(win.__studioApi && liveInst)) {
          const recomputedMass = computeBasePartMass(node);
          if (recomputedMass !== null) {
            node.properties.Mass = recomputedMass;
          }
        }
      }

      if (node.className === 'Lighting') {
        if (key === 'ClockTime' && typeof nextVal === 'number') {
          node.properties.TimeOfDay = clockTimeToTimeOfDay(nextVal);
          numberClamped = true;
        } else if (key === 'TimeOfDay' && typeof nextVal === 'string') {
          const parsedCt = timeOfDayToClockTime(nextVal);
          if (parsedCt !== null) {
            node.properties.ClockTime = parsedCt;
            numberClamped = true;
          }
        }
      }

      // Mirror property writes into win.__studioApi when a live instance is bound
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
          if (prevVal === undefined) {
            delete node.properties[key];
          } else {
            node.properties[key] = prevVal;
          }
          anyRejected = true;
          continue;
        }
      }

      if (key === 'Name' && typeof nextVal === 'string' && nextVal.trim()) {
        const oldPath = node.path;
        const newName = nextVal.trim();
        node.name = newName;
        node.properties.Name = newName;
        const rebuildPaths = (n: StudioTreeNode, pPath: string | null) => {
          const prev = n.path;
          n.parentPath = pPath;
          n.path = pPath ? `${pPath}.${n.name}` : n.name;
          if (n.script) {
            n.script.name = n.name;
            n.script.path = n.path;
          }
          if (activeScript.path === prev) {
            activeScript.name = n.name;
            activeScript.path = n.path;
            syncScriptHeader();
          }
          const existingBps = breakpointsByScript.get(prev);
          if (existingBps) {
            breakpointsByScript.delete(prev);
            breakpointsByScript.set(n.path, existingBps);
          }
          for (const c of n.children) rebuildPaths(c, n.path);
        };
        rebuildPaths(node, node.parentPath);

        const oldPrefix = `${oldPath}.`;
        const migratedExpanded: string[] = [];
        for (const p of Array.from(expandedPaths)) {
          if (p === oldPath) {
            expandedPaths.delete(p);
            migratedExpanded.push(node.path);
          } else if (p.startsWith(oldPrefix)) {
            expandedPaths.delete(p);
            migratedExpanded.push(`${node.path}.${p.slice(oldPrefix.length)}`);
          }
        }
        for (const p of migratedExpanded) expandedPaths.add(p);

        indexTree();
        if (selectedId === node.id || selectedPath === oldPath) {
          selectedPath = node.path;
          win.__studioSelectedPath = node.path;
          host.setAttribute('data-selected-path', node.path);
        }
        anyNameChanged = true;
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
        new CustomEventCtor('studio-panel-property-change', {
          bubbles: true,
          detail,
        })
      );
    }

    if (anyNameChanged) {
      renderExplorer();
    }
    if (
      anyNameChanged ||
      anyRejected ||
      isMulti ||
      kind.startsWith('color3-') ||
      kind === 'boolean' ||
      numberClamped ||
      massAffected
    ) {
      renderProperties();
    }
  };
  propsBodyEl.addEventListener('change', onPropsChange);

  const onEdInput = () => {
    activeScript.source = edTextareaEl.value;
    if (!scriptDirty) {
      scriptDirty = true;
      syncScriptHeader();
    }
    updateEditorGutterAndHighlight();
    refreshScriptDiagnostics();
    if (!edFindBarEl.hidden && edFindInputEl.value) {
      computeFindMatches();
    }
  };
  const onEdScroll = () => {
    edGutterEl.scrollTop = edTextareaEl.scrollTop;
    const offsetY = (currentLine - 1) * 18 - edTextareaEl.scrollTop;
    edLineHiEl.style.transform = `translateY(${offsetY}px)`;
  };
  const applyEditorEdit = (next: { text: string; selStart: number; selEnd: number }) => {
    edTextareaEl.value = next.text;
    edTextareaEl.setSelectionRange(next.selStart, next.selEnd);
    onEdInput();
  };

  const onEdKeyDown = (ev: KeyboardEvent) => {
    if (isImeComposingKey(ev)) return;
    const mod = ev.ctrlKey || ev.metaKey;
    if (ev.key === 'Escape' && (!edFindBarEl.hidden || !edRenameBarEl.hidden || !edSymbolBarEl.hidden)) {
      ev.preventDefault();
      if (!edFindBarEl.hidden) closeFindBar();
      if (!edRenameBarEl.hidden) closeRenameBar();
      if (!edSymbolBarEl.hidden) closeSymbolBar();
      return;
    }
    if (mod && (ev.key === 's' || ev.key === 'S')) {
      ev.preventDefault();
      runActiveScript('save');
      return;
    }
    if (mod && ev.key === 'Enter') {
      ev.preventDefault();
      runActiveScript('run');
      return;
    }
    if (mod && ev.shiftKey && !ev.altKey && (ev.key === 'o' || ev.key === 'O')) {
      ev.preventDefault();
      openSymbolBar('');
      return;
    }
    if (mod && !ev.shiftKey && !ev.altKey && (ev.key === 'g' || ev.key === 'G')) {
      ev.preventDefault();
      openSymbolBar(':');
      return;
    }
    if (ev.key === 'F9' && !mod && !ev.altKey && !ev.shiftKey) {
      ev.preventDefault();
      toggleBreakpointAtLine(currentLine);
      return;
    }
    if (ev.altKey && !mod && !ev.shiftKey && (ev.key === 'z' || ev.key === 'Z')) {
      ev.preventDefault();
      applyWordWrap(!scriptWordWrap);
      return;
    }
    if (ev.key === 'F8' && !mod && !ev.altKey) {
      ev.preventDefault();
      jumpToNextDiagnostic(ev.shiftKey ? -1 : 1);
      return;
    }
    if (ev.key === 'F12' && !mod && !ev.altKey && !ev.shiftKey) {
      const pos = edTextareaEl.selectionStart || 0;
      const word = selectLuauWordAtOffset(edTextareaEl.value, pos);
      if (word) {
        const decl = findLuauDeclaration(edTextareaEl.value, word.text, currentLine);
        if (decl) {
          ev.preventDefault();
          edTextareaEl.setSelectionRange(decl.startOffset, decl.endOffset);
          edTextareaEl.scrollTop = Math.max(0, (decl.line - 3) * 18);
          updateEditorGutterAndHighlight();
        }
      }
      return;
    }
    if (ev.key === 'F2' && !mod && !ev.altKey && !ev.shiftKey) {
      ev.preventDefault();
      openRenameBar();
      return;
    }
    if (mod && !ev.altKey && (ev.key === 'f' || ev.key === 'F')) {
      ev.preventDefault();
      openFindBar(ev.shiftKey, false);
      return;
    }
    if (mod && !ev.shiftKey && !ev.altKey && (ev.key === 'h' || ev.key === 'H')) {
      ev.preventDefault();
      openFindBar(false, true);
      return;
    }
    if (ev.key === 'F3' && !mod && !ev.altKey) {
      if (!edFindBarEl.hidden && findMatches.length > 0) {
        ev.preventDefault();
        jumpToFindMatch(findActiveIdx + (ev.shiftKey ? -1 : 1), true);
        return;
      }
    }
    if (mod && !ev.shiftKey && !ev.altKey && (ev.key === 'j' || ev.key === 'J')) {
      ev.preventDefault();
      applyEditorEdit(
        joinLuauLines(
          edTextareaEl.value,
          edTextareaEl.selectionStart,
          edTextareaEl.selectionEnd
        )
      );
      return;
    }
    if (mod && ev.shiftKey && !ev.altKey && (ev.key === 'k' || ev.key === 'K')) {
      ev.preventDefault();
      applyEditorEdit(
        deleteLuauLines(
          edTextareaEl.value,
          edTextareaEl.selectionStart,
          edTextareaEl.selectionEnd
        )
      );
      return;
    }
    if (mod && !ev.altKey && !ev.shiftKey && ev.key === '/') {
      ev.preventDefault();
      applyEditorEdit(
        toggleLuauCommentSelection(
          edTextareaEl.value,
          edTextareaEl.selectionStart,
          edTextareaEl.selectionEnd
        )
      );
      return;
    }
    if (ev.altKey && ev.shiftKey && !mod && (ev.key === 's' || ev.key === 'S')) {
      ev.preventDefault();
      applyEditorEdit(
        sortLuauSelectedLines(
          edTextareaEl.value,
          edTextareaEl.selectionStart,
          edTextareaEl.selectionEnd
        )
      );
      return;
    }
    if (ev.altKey && ev.shiftKey && !mod && (ev.key === 'a' || ev.key === 'A')) {
      ev.preventDefault();
      applyEditorEdit(
        toggleLuauBlockComment(
          edTextareaEl.value,
          edTextareaEl.selectionStart,
          edTextareaEl.selectionEnd
        )
      );
      return;
    }
    if (ev.altKey && ev.shiftKey && !mod && (ev.key === 'f' || ev.key === 'F')) {
      ev.preventDefault();
      if (edTextareaEl.selectionStart !== edTextareaEl.selectionEnd) {
        applyEditorEdit(
          formatLuauSelection(
            edTextareaEl.value,
            edTextareaEl.selectionStart,
            edTextareaEl.selectionEnd
          )
        );
      } else {
        const formatted = formatLuauDocument(edTextareaEl.value);
        const pos = Math.min(edTextareaEl.selectionStart, formatted.length);
        applyEditorEdit({ text: formatted, selStart: pos, selEnd: pos });
      }
      return;
    }
    if (ev.altKey && !mod && (ev.key === 'ArrowUp' || ev.key === 'ArrowDown')) {
      ev.preventDefault();
      const dir = ev.key === 'ArrowUp' ? 'up' : 'down';
      const fn = ev.shiftKey ? duplicateLuauLines : moveLuauLines;
      applyEditorEdit(
        fn(edTextareaEl.value, edTextareaEl.selectionStart, edTextareaEl.selectionEnd, dir)
      );
      return;
    }
    if (ev.key === 'Tab' && !mod && !ev.altKey) {
      ev.preventDefault();
      const fn = ev.shiftKey ? outdentLuauSelection : indentLuauSelection;
      applyEditorEdit(
        fn(edTextareaEl.value, edTextareaEl.selectionStart, edTextareaEl.selectionEnd)
      );
      return;
    }
    if (ev.key === 'Enter' && !mod && !ev.altKey && !ev.shiftKey) {
      ev.preventDefault();
      applyEditorEdit(
        computeLuauEnterIndent(
          edTextareaEl.value,
          edTextareaEl.selectionStart,
          edTextareaEl.selectionEnd
        )
      );
      return;
    }
    if (ev.key === 'Backspace' && !mod && !ev.altKey && !ev.shiftKey) {
      const smartBs = applyLuauSmartBackspace(
        edTextareaEl.value,
        edTextareaEl.selectionStart,
        edTextareaEl.selectionEnd
      );
      if (smartBs) {
        ev.preventDefault();
        applyEditorEdit(smartBs);
      }
      return;
    }
    if (!mod && !ev.altKey && ev.key.length === 1) {
      const paired = applyLuauAutoClosePair(
        edTextareaEl.value,
        edTextareaEl.selectionStart,
        edTextareaEl.selectionEnd,
        ev.key
      );
      if (paired) {
        ev.preventDefault();
        applyEditorEdit(paired);
      }
    }
  };
  edTextareaEl.addEventListener('input', onEdInput);
  edTextareaEl.addEventListener('click', updateEditorGutterAndHighlight);
  edTextareaEl.addEventListener('keyup', updateEditorGutterAndHighlight);
  edTextareaEl.addEventListener('select', updateEditorGutterAndHighlight);
  edTextareaEl.addEventListener('scroll', onEdScroll);
  edTextareaEl.addEventListener('keydown', onEdKeyDown);

  const onEdSymbolsClick = () => openSymbolBar();
  const onEdRenameApplyClick = () => applyRenameBar();
  const onEdRenameCancelClick = () => closeRenameBar();
  const onEdRenameKeyDown = (ev: KeyboardEvent) => {
    if (isImeComposingKey(ev)) return;
    if (ev.key === 'Enter') {
      ev.preventDefault();
      applyRenameBar();
    } else if (ev.key === 'Escape') {
      ev.preventDefault();
      closeRenameBar();
    }
  };
  const onEdSymbolInput = () => {
    activeSymbolIdx = 0;
    renderSymbolList();
  };
  const onEdSymbolKeyDown = (ev: KeyboardEvent) => {
    if (isImeComposingKey(ev)) return;
    if (ev.key === 'Escape') {
      ev.preventDefault();
      closeSymbolBar();
    } else if (ev.key === 'ArrowDown' && filteredSymbols.length > 0) {
      ev.preventDefault();
      activeSymbolIdx = (activeSymbolIdx + 1) % filteredSymbols.length;
      renderSymbolList();
    } else if (ev.key === 'ArrowUp' && filteredSymbols.length > 0) {
      ev.preventDefault();
      activeSymbolIdx = (activeSymbolIdx - 1 + filteredSymbols.length) % filteredSymbols.length;
      renderSymbolList();
    } else if (ev.key === 'Home' && filteredSymbols.length > 0) {
      ev.preventDefault();
      activeSymbolIdx = 0;
      renderSymbolList();
    } else if (ev.key === 'End' && filteredSymbols.length > 0) {
      ev.preventDefault();
      activeSymbolIdx = filteredSymbols.length - 1;
      renderSymbolList();
    } else if (ev.key === 'Enter') {
      const rawQ = edSymbolInputEl.value.trim();
      if (rawQ.startsWith(':')) {
        const lineNum = Number(rawQ.slice(1).trim());
        if (Number.isFinite(lineNum) && lineNum >= 1) {
          ev.preventDefault();
          const res = computeGoToLineOffset(edTextareaEl.value, lineNum);
          edSymbolBarEl.hidden = true;
          edTextareaEl.setSelectionRange(res.startOffset, res.startOffset);
          edTextareaEl.scrollTop = Math.max(0, (res.line - 3) * 18);
          updateEditorGutterAndHighlight();
          edTextareaEl.focus();
        }
      } else if (filteredSymbols.length > 0) {
        ev.preventDefault();
        jumpToSymbol(activeSymbolIdx);
      }
    }
  };
  const onEdSymbolCloseClick = () => closeSymbolBar();
  const onEdSymbolListClick = (ev: MouseEvent) => {
    const opt = asElement(ev.target)?.closest<HTMLElement>('[data-sym-idx]');
    if (!opt || opt.dataset.symIdx === undefined) return;
    const idx = Number(opt.dataset.symIdx);
    if (Number.isFinite(idx)) jumpToSymbol(idx);
  };

  edSymbolsBtn.addEventListener('click', onEdSymbolsClick);
  edRenameApplyBtn.addEventListener('click', onEdRenameApplyClick);
  edRenameCancelBtn.addEventListener('click', onEdRenameCancelClick);
  edRenameInputEl.addEventListener('keydown', onEdRenameKeyDown);
  edSymbolInputEl.addEventListener('input', onEdSymbolInput);
  edSymbolInputEl.addEventListener('keydown', onEdSymbolKeyDown);
  edSymbolCloseBtn.addEventListener('click', onEdSymbolCloseClick);
  edSymbolListEl.addEventListener('click', onEdSymbolListClick);

  const onEdFindClick = () => openFindBar(false);
  const onEdFindInput = () => {
    computeFindMatches();
    if (findMatches.length > 0 && !findAllScripts) {
      jumpToFindMatch(0, false);
    }
  };
  const onEdFindKeyDown = (ev: KeyboardEvent) => {
    if (isImeComposingKey(ev)) return;
    if (ev.key === 'Escape') {
      ev.preventDefault();
      closeFindBar();
    } else if (ev.key === 'Enter' || ev.key === 'F3') {
      ev.preventDefault();
      if (findMatches.length === 0) computeFindMatches();
      if (findMatches.length > 0) {
        jumpToFindMatch(findActiveIdx + (ev.shiftKey ? -1 : 1), ev.key === 'Enter' && findAllScripts);
      }
    } else if (ev.key === 'ArrowDown' && findAllScripts && findMatches.length > 0) {
      ev.preventDefault();
      jumpToFindMatch(findActiveIdx + 1, false);
    } else if (ev.key === 'ArrowUp' && findAllScripts && findMatches.length > 0) {
      ev.preventDefault();
      jumpToFindMatch(findActiveIdx - 1, false);
    }
  };
  const onEdFindCaseClick = () => {
    findMatchCase = !findMatchCase;
    edFindCaseBtn.classList.toggle('is-active', findMatchCase);
    edFindCaseBtn.setAttribute('aria-pressed', String(findMatchCase));
    computeFindMatches();
  };
  const onEdFindScopeClick = () => {
    findAllScripts = !findAllScripts;
    edFindScopeBtn.classList.toggle('is-active', findAllScripts);
    edFindScopeBtn.setAttribute('aria-pressed', String(findAllScripts));
    edFindInputEl.placeholder = findAllScripts
      ? 'Find all in scripts (Enter: next, Esc: close)...'
      : 'Find in script (Enter: next, Esc: close)...';
    computeFindMatches();
  };
  const onEdFindReplaceToggleClick = () => {
    const show = edReplaceRowEl.hidden;
    edReplaceRowEl.hidden = !show;
    edFindReplaceToggleBtn.classList.toggle('is-active', show);
    edFindReplaceToggleBtn.setAttribute('aria-pressed', String(show));
    if (show) edReplaceInputEl.focus();
  };
  const onEdFindPrevClick = () => jumpToFindMatch(findActiveIdx - 1, false);
  const onEdFindNextClick = () => jumpToFindMatch(findActiveIdx + 1, false);
  const onEdFindCloseClick = () => closeFindBar();
  const onEdReplaceOneClick = () => replaceCurrentMatch();
  const onEdReplaceAllClick = () => replaceAllMatches();
  const onEdReplaceKeyDown = (ev: KeyboardEvent) => {
    if (isImeComposingKey(ev)) return;
    if (ev.key === 'Escape') {
      ev.preventDefault();
      closeFindBar();
    } else if (ev.key === 'Enter') {
      ev.preventDefault();
      if ((ev.ctrlKey || ev.metaKey) && ev.altKey) {
        replaceAllMatches();
      } else {
        replaceCurrentMatch();
      }
    }
  };
  const onEdFindResultsClick = (ev: MouseEvent) => {
    const opt = asElement(ev.target)?.closest<HTMLElement>('[data-find-idx]');
    if (!opt || opt.dataset.findIdx === undefined) return;
    const idx = Number(opt.dataset.findIdx);
    if (Number.isFinite(idx)) {
      jumpToFindMatch(idx, true);
    }
  };
  const onRootKeyDown = (ev: KeyboardEvent) => {
    if (isImeComposingKey(ev)) return;
    if ((ev.ctrlKey || ev.metaKey) && ev.shiftKey && !ev.altKey && (ev.key === 'f' || ev.key === 'F')) {
      ev.preventDefault();
      openFindBar(true);
    }
  };

  edFindBtn.addEventListener('click', onEdFindClick);
  edFindInputEl.addEventListener('input', onEdFindInput);
  edFindInputEl.addEventListener('keydown', onEdFindKeyDown);
  edFindCaseBtn.addEventListener('click', onEdFindCaseClick);
  edFindScopeBtn.addEventListener('click', onEdFindScopeClick);
  edFindReplaceToggleBtn.addEventListener('click', onEdFindReplaceToggleClick);
  edFindPrevBtn.addEventListener('click', onEdFindPrevClick);
  edFindNextBtn.addEventListener('click', onEdFindNextClick);
  edFindCloseBtn.addEventListener('click', onEdFindCloseClick);
  edReplaceOneBtn.addEventListener('click', onEdReplaceOneClick);
  edReplaceAllBtn.addEventListener('click', onEdReplaceAllClick);
  edReplaceInputEl.addEventListener('keydown', onEdReplaceKeyDown);
  edFindResultsEl.addEventListener('click', onEdFindResultsClick);
  root.addEventListener('keydown', onRootKeyDown);

  const onEdGutterClick = (ev: MouseEvent) => {
    const lineEl = asElement(ev.target)?.closest<HTMLElement>('[data-line]');
    if (!lineEl || !lineEl.dataset.line) return;
    const ln = Number(lineEl.dataset.line);
    if (Number.isFinite(ln) && ln >= 1) {
      toggleBreakpointAtLine(ln);
    }
  };
  edGutterEl.addEventListener('click', onEdGutterClick);

  const onEdDiagClick = () => jumpToNextDiagnostic(1);
  const onEdSaveClick = () => runActiveScript('save');
  const onEdRunClick = () => runActiveScript('run');
  edDiagBtn.addEventListener('click', onEdDiagClick);
  edSaveBtn.addEventListener('click', onEdSaveClick);
  edRunBtn.addEventListener('click', onEdRunClick);

  const onOutSearch = () => {
    outputSearch = outSearchEl.value;
    renderOutput();
  };
  const onOutSearchKeyDown = (ev: KeyboardEvent) => {
    if (isImeComposingKey(ev)) return;
    if (ev.key === 'Escape' && outSearchEl.value) {
      ev.preventDefault();
      outSearchEl.value = '';
      onOutSearch();
    }
  };
  outSearchEl.addEventListener('input', onOutSearch);
  outSearchEl.addEventListener('keydown', onOutSearchKeyDown);

  let outCopyResetTimer: number | null = null;
  const onOutCopy = () => {
    const lines = getFilteredOutputEntries().map((e) =>
      outputShowTs ? `${e.ts} ${e.level} [${e.source}] ${e.text}` : `${e.level} [${e.source}] ${e.text}`
    );
    const payload = lines.join('\n');
    if (!payload) return;
    const markCopied = () => {
      outCopyBtn.textContent = 'Copied';
      if (outCopyResetTimer !== null) win.clearTimeout(outCopyResetTimer);
      outCopyResetTimer = win.setTimeout(() => {
        if (!destroyed) outCopyBtn.textContent = 'Copy';
        outCopyResetTimer = null;
      }, 1200);
    };
    if (win.navigator?.clipboard && typeof win.navigator.clipboard.writeText === 'function') {
      win.navigator.clipboard.writeText(payload).then(markCopied).catch(() => {});
    } else {
      const ta = doc.createElement('textarea');
      ta.value = payload;
      ta.style.position = 'fixed';
      ta.style.opacity = '0';
      doc.body.appendChild(ta);
      ta.select();
      try {
        if (doc.execCommand('copy')) markCopied();
      } catch {
        // ignore clipboard fallback failure
      }
      ta.remove();
    }
  };
  outCopyBtn.addEventListener('click', onOutCopy);

  const onOutClear = () => {
    outputEntries = [];
    if (outputAutoPaused) {
      outputAutoscroll = true;
      outputAutoPaused = false;
      outScrollBtn.classList.add('is-active');
      outScrollBtn.setAttribute('aria-pressed', 'true');
    }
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
    outputAutoPaused = false;
    outScrollBtn.classList.toggle('is-active', outputAutoscroll);
    outScrollBtn.setAttribute('aria-pressed', String(outputAutoscroll));
    if (outputAutoscroll) {
      outListEl.scrollTop = outListEl.scrollHeight;
    }
  };
  outScrollBtn.addEventListener('click', onOutScrollToggle);

  const onOutListScroll = () => {
    const distFromBottom = outListEl.scrollHeight - outListEl.scrollTop - outListEl.clientHeight;
    if (outputAutoscroll && distFromBottom > 24) {
      outputAutoscroll = false;
      outputAutoPaused = true;
      outScrollBtn.classList.remove('is-active');
      outScrollBtn.setAttribute('aria-pressed', 'false');
    } else if (!outputAutoscroll && outputAutoPaused && distFromBottom <= 8) {
      outputAutoscroll = true;
      outputAutoPaused = false;
      outScrollBtn.classList.add('is-active');
      outScrollBtn.setAttribute('aria-pressed', 'true');
    }
  };
  const onOutListKeyDown = (ev: KeyboardEvent) => {
    if (isImeComposingKey(ev)) return;
    if ((ev.ctrlKey || ev.metaKey) && (ev.key === 'f' || ev.key === 'F')) {
      ev.preventDefault();
      outSearchEl.focus();
      outSearchEl.select();
    } else if ((ev.ctrlKey || ev.metaKey) && ev.shiftKey && (ev.key === 'c' || ev.key === 'C')) {
      ev.preventDefault();
      onOutCopy();
    } else if ((ev.ctrlKey || ev.metaKey) && (ev.key === 'l' || ev.key === 'L')) {
      ev.preventDefault();
      onOutClear();
    } else if (ev.key === 'Home') {
      ev.preventDefault();
      outListEl.scrollTop = 0;
    } else if (ev.key === 'End') {
      ev.preventDefault();
      outListEl.scrollTop = outListEl.scrollHeight;
    }
  };
  const onOutListDblClick = (ev: MouseEvent) => {
    const lineEl = asElement(ev.target)?.closest<HTMLElement>('.sp-out-line');
    if (!lineEl) return;
    const text = lineEl.textContent || '';
    const m = /([A-Za-z_][A-Za-z0-9_.]*):(\d+)/.exec(text);
    if (!m) return;
    const ref = m[1];
    const lineNum = Number(m[2]);
    if (!Number.isFinite(lineNum) || lineNum < 1) return;
    const scripts = collectSearchableScripts();
    const hit = scripts.find((s) => s.path === ref || s.name === ref || s.path.endsWith(`.${ref}`));
    if (!hit) return;
    if (hit.path !== activeScript.path) {
      activeScript = hit;
      renderScriptEditor();
    }
    const loc = computeGoToLineOffset(edTextareaEl.value, lineNum);
    edTextareaEl.setSelectionRange(loc.startOffset, loc.endOffset);
    edTextareaEl.scrollTop = Math.max(0, (loc.line - 3) * 18);
    updateEditorGutterAndHighlight();
    edTextareaEl.focus();
  };
  outListEl.addEventListener('scroll', onOutListScroll);
  outListEl.addEventListener('keydown', onOutListKeyDown);
  outListEl.addEventListener('dblclick', onOutListDblClick);

  const onOutLvlClick = (ev: MouseEvent) => {
    const btn = ev.currentTarget as HTMLButtonElement;
    const lvl = (btn.dataset.outLvl || 'all') as 'all' | StudioOutputLevel;
    outputLevelFilter = lvl;
    for (const b of outLvlBtns) {
      const active = b === btn;
      b.classList.toggle('is-active', active);
      b.setAttribute('aria-pressed', String(active));
    }
    renderOutput();
  };
  for (const b of outLvlBtns) {
    b.addEventListener('click', onOutLvlClick);
  }

  const onExternalOutput = (ev: Event) => {
    const ce = ev as CustomEvent<{ level?: StudioOutputLevel | string; text?: string; source?: string }>;
    if (!ce.detail || typeof ce.detail.text !== 'string') return;
    appendOutput(normalizeOutputLevel(ce.detail.level), ce.detail.text, ce.detail.source ?? 'Runtime');
  };
  win.addEventListener('studio-panel-output', onExternalOutput);

  const onStudioApiReady = () => {
    if (!destroyed) renderProperties();
  };
  win.addEventListener('studio-api-ready', onStudioApiReady);

  // Poll briefly if win.__studioApi mounts asynchronously after panels
  let apiPollAttempts = 0;
  const apiPollTimer = win.setInterval(() => {
    apiPollAttempts++;
    if (destroyed || apiPollAttempts > 25) {
      win.clearInterval(apiPollTimer);
      return;
    }
    if (win.__studioApi && propsPanelEl.getAttribute('data-props-source') !== 'live-api') {
      renderProperties();
      win.clearInterval(apiPollTimer);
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
      win.clearInterval(apiPollTimer);
      if (outCopyResetTimer !== null) {
        win.clearTimeout(outCopyResetTimer);
        outCopyResetTimer = null;
      }
      expTreeEl.removeEventListener('scroll', onExpScroll);
      expSearchEl.removeEventListener('input', onExpSearch);
      expSearchEl.removeEventListener('keydown', onExpSearchKeyDown);
      expTreeEl.removeEventListener('click', onExpClick);
      expTreeEl.removeEventListener('dblclick', onExpDblClick);
      expTreeEl.removeEventListener('contextmenu', onExpContextMenu);
      expTreeEl.removeEventListener('keydown', onExpKeyDown);
      propsSearchEl.removeEventListener('input', onPropsSearch);
      propsSearchEl.removeEventListener('keydown', onPropsSearchKeyDown);
      propsBodyEl.removeEventListener('click', onPropsClick);
      propsBodyEl.removeEventListener('keydown', onPropsKeyDown);
      propsBodyEl.removeEventListener('input', onPropsInput);
      propsBodyEl.removeEventListener('change', onPropsChange);
      edTextareaEl.removeEventListener('input', onEdInput);
      edTextareaEl.removeEventListener('click', updateEditorGutterAndHighlight);
      edTextareaEl.removeEventListener('keyup', updateEditorGutterAndHighlight);
      edTextareaEl.removeEventListener('select', updateEditorGutterAndHighlight);
      edTextareaEl.removeEventListener('scroll', onEdScroll);
      edTextareaEl.removeEventListener('keydown', onEdKeyDown);
      edSymbolsBtn.removeEventListener('click', onEdSymbolsClick);
      edRenameApplyBtn.removeEventListener('click', onEdRenameApplyClick);
      edRenameCancelBtn.removeEventListener('click', onEdRenameCancelClick);
      edRenameInputEl.removeEventListener('keydown', onEdRenameKeyDown);
      edSymbolInputEl.removeEventListener('input', onEdSymbolInput);
      edSymbolInputEl.removeEventListener('keydown', onEdSymbolKeyDown);
      edSymbolCloseBtn.removeEventListener('click', onEdSymbolCloseClick);
      edSymbolListEl.removeEventListener('click', onEdSymbolListClick);
      edFindBtn.removeEventListener('click', onEdFindClick);
      edFindInputEl.removeEventListener('input', onEdFindInput);
      edFindInputEl.removeEventListener('keydown', onEdFindKeyDown);
      edFindCaseBtn.removeEventListener('click', onEdFindCaseClick);
      edFindScopeBtn.removeEventListener('click', onEdFindScopeClick);
      edFindReplaceToggleBtn.removeEventListener('click', onEdFindReplaceToggleClick);
      edFindPrevBtn.removeEventListener('click', onEdFindPrevClick);
      edFindNextBtn.removeEventListener('click', onEdFindNextClick);
      edFindCloseBtn.removeEventListener('click', onEdFindCloseClick);
      edReplaceOneBtn.removeEventListener('click', onEdReplaceOneClick);
      edReplaceAllBtn.removeEventListener('click', onEdReplaceAllClick);
      edReplaceInputEl.removeEventListener('keydown', onEdReplaceKeyDown);
      edFindResultsEl.removeEventListener('click', onEdFindResultsClick);
      root.removeEventListener('keydown', onRootKeyDown);
      edGutterEl.removeEventListener('click', onEdGutterClick);
      edDiagBtn.removeEventListener('click', onEdDiagClick);
      edSaveBtn.removeEventListener('click', onEdSaveClick);
      edRunBtn.removeEventListener('click', onEdRunClick);
      outSearchEl.removeEventListener('input', onOutSearch);
      outSearchEl.removeEventListener('keydown', onOutSearchKeyDown);
      outCopyBtn.removeEventListener('click', onOutCopy);
      outClearBtn.removeEventListener('click', onOutClear);
      outTsBtn.removeEventListener('click', onOutTsToggle);
      outScrollBtn.removeEventListener('click', onOutScrollToggle);
      outListEl.removeEventListener('scroll', onOutListScroll);
      outListEl.removeEventListener('keydown', onOutListKeyDown);
      outListEl.removeEventListener('dblclick', onOutListDblClick);
      for (const b of outLvlBtns) {
        b.removeEventListener('click', onOutLvlClick);
      }
      win.removeEventListener('studio-panel-output', onExternalOutput);
      win.removeEventListener('studio-api-ready', onStudioApiReady);
      host.removeAttribute('data-selected-path');
      host.innerHTML = '';
    },

    selectPath(path: string): void {
      if (!destroyed) selectPath(path);
    },

    selectPaths(paths: string[]): void {
      if (destroyed || !Array.isArray(paths) || paths.length === 0) return;
      const found: StudioTreeNode[] = [];
      for (const p of paths) {
        const n = nodeByPath.get(p);
        if (n) found.push(n);
      }
      if (found.length === 0) return;
      selectedIds.clear();
      for (const n of found) {
        selectedIds.add(n.id);
        let anc = parentById.get(n.id);
        while (anc) {
          setNodeExpanded(anc, true);
          anc = parentById.get(anc.id);
        }
      }
      selectionAnchorId = found[0].id;
      const primary = found[0];
      selectedId = primary.id;
      selectedPath = primary.path;
      win.__studioSelectedPath = primary.path;
      host.setAttribute('data-selected-path', primary.path);
      const selectedPathSet = new Set(found.map((n) => n.path));
      doc.querySelectorAll<HTMLElement>('[data-studio-object-path]').forEach((el) => {
        el.classList.toggle('is-viewport-selected', Boolean(el.dataset.studioObjectPath && selectedPathSet.has(el.dataset.studioObjectPath)));
      });
      renderExplorer();
      scrollSelectedRowIntoView();
      renderProperties();
    },

    getSelectedPaths(): string[] {
      if (destroyed) return [];
      return getSelectedNodes().map((n) => n.path);
    },

    invertSelection(): void {
      if (destroyed || visibleRows.length === 0) return;
      const nonService = visibleRows.filter((r) => !isNameReadonlyNode(r.node));
      const pool = nonService.length > 0 ? nonService : visibleRows;
      const next = pool.filter((r) => !selectedIds.has(r.node.id)).map((r) => r.node);
      selectedIds.clear();
      for (const n of next) selectedIds.add(n.id);
      const primary = next[0];
      if (primary) {
        selectedId = primary.id;
        selectedPath = primary.path;
        selectionAnchorId = primary.id;
        win.__studioSelectedPath = primary.path;
        host.setAttribute('data-selected-path', primary.path);
      } else {
        selectedId = '';
        selectedPath = '';
        selectionAnchorId = '';
        win.__studioSelectedPath = '';
        host.removeAttribute('data-selected-path');
      }
      renderExplorer();
      renderProperties();
    },

    clearSelection(): void {
      if (destroyed) return;
      selectedIds.clear();
      selectedId = '';
      selectedPath = '';
      selectionAnchorId = '';
      win.__studioSelectedPath = '';
      host.removeAttribute('data-selected-path');
      doc.querySelectorAll<HTMLElement>('[data-studio-object-path]').forEach((el) => {
        el.classList.remove('is-viewport-selected');
      });
      renderExplorer();
      renderProperties();
    },

    selectChildren(): void {
      if (destroyed) return;
      const parents = getSelectedNodes();
      const kids: StudioTreeNode[] = [];
      const seenKids = new Set<string>();
      for (const p of parents) {
        if (p.children.length > 0) setNodeExpanded(p, true);
        for (const c of p.children) {
          if (!seenKids.has(c.id)) {
            seenKids.add(c.id);
            kids.push(c);
          }
        }
      }
      if (kids.length === 0) return;
      selectedIds.clear();
      for (const k of kids) selectedIds.add(k.id);
      const primary = kids[0];
      selectedId = primary.id;
      selectedPath = primary.path;
      selectionAnchorId = primary.id;
      win.__studioSelectedPath = primary.path;
      host.setAttribute('data-selected-path', primary.path);
      renderExplorer();
      scrollSelectedRowIntoView();
      renderProperties();
    },

    getBreakpoints(scriptPath?: string): number[] {
      if (destroyed) return [];
      const key = scriptPath || activeScript.path;
      const set = breakpointsByScript.get(key);
      return set ? Array.from(set).sort((a, b) => a - b) : [];
    },

    setWordWrap(enabled: boolean): void {
      if (!destroyed) applyWordWrap(enabled);
    },

    setOutputFilter(level: 'all' | StudioOutputLevel): void {
      if (destroyed) return;
      outputLevelFilter = level === 'all' ? 'all' : normalizeOutputLevel(level);
      for (const b of outLvlBtns) {
        const isActive = (b.dataset.outLvl || 'all') === outputLevelFilter;
        b.classList.toggle('is-active', isActive);
        b.setAttribute('aria-pressed', isActive ? 'true' : 'false');
      }
      renderOutput();
    },

    getDiagnostics(): LuauDiagnostic[] {
      if (destroyed) return [];
      refreshScriptDiagnostics();
      return scriptDiagnostics.map((d) => ({ ...d }));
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
      treeRoots = resolveTreeInput(tree);
      indexTree();
      const resolvedSel = getSelectedNode() ?? treeRoots[0];
      selectedIds.clear();
      if (resolvedSel) {
        selectedId = resolvedSel.id;
        selectedPath = resolvedSel.path;
        selectedIds.add(resolvedSel.id);
        selectionAnchorId = resolvedSel.id;
        win.__studioSelectedPath = resolvedSel.path;
        host.setAttribute('data-selected-path', resolvedSel.path);
      } else {
        selectedId = '';
        selectedPath = '';
        selectionAnchorId = '';
        win.__studioSelectedPath = '';
        host.removeAttribute('data-selected-path');
      }
      expTreeEl.scrollTop = 0;
      renderExplorer();
      renderProperties();
    },
  };
}
