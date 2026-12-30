// Incremental Explorer controller, selection synchronization, and keyboard
// navigation for Roblox Studio 0.751 (tools/roblox-astro).
//
// Operates directly against the real Explorer DOM rendered by studio-wasm-ui.ts:
//   Container:  #st-explorer-tree
//   Rows:       .st-exp-row[data-exp-id][data-explorer-id]
//   Selection:  .is-selected
//   Twisty:     .st-exp-twisty[data-twisty-id] > img.st-exp-twisty-img
//   Icon:       .st-exp-icon
//   Label:      .st-exp-name
//   Add button: button.st-exp-add-btn[data-exp-add]
//   Properties: #st-properties-body

import { getNextGenClassIcon } from './studio-nextgen-icons.ts';

// Official Roblox Studio 0.751 ExplorerImageIndex values from ReflectionMetadata.xml (308 classes).
export const REFLECTION_EXPLORER_IMAGE_INDEX: Readonly<Record<string, number>> = {
  Accessory: 32, AccessoryDescription: 104, Accoutrement: 32, Actor: 113, AdGui: 145,
  AdPlacement: 0, AdPortal: 146, AlignOrientation: 100, AlignPosition: 99, AngularVelocity: 103,
  Animation: 60, AnimationController: 60, AnimationPlayer: 60, AnimationTrack: 60, Animator: 60,
  ArcHandles: 56, Atmosphere: 28, Attachment: 81, AudioAnalyzer: 11, AudioChannelMixer: 11,
  AudioChannelSplitter: 11, AudioChorus: 11, AudioCompressor: 11, AudioDeviceInput: 11,
  AudioDeviceOutput: 11, AudioDistortion: 11, AudioEcho: 11, AudioEmitter: 11, AudioEqualizer: 11,
  AudioFader: 11, AudioFDNReverb: 11, AudioFilter: 11, AudioFlanger: 11, AudioGate: 11,
  AudioLimiter: 11, AudioListener: 11, AudioPitchShifter: 11, AudioPlayer: 11, AudioRecorder: 11,
  AudioReverb: 11, AudioSpeechToText: 11, AudioStreamReader: 11, AudioStreamWriter: 11,
  AudioTextToSpeech: 11, AudioTremolo: 11, AudioWindSynthesizer: 11, AuroraScript: 76,
  Backpack: 20, BallSocketConstraint: 86, Beam: 96, BillboardGui: 64, BindableEvent: 67,
  BindableFunction: 66, BlockMesh: 8, BloomEffect: 83, BlurEffect: 83, BodyAngularVelocity: 14,
  BodyForce: 14, BodyGyro: 14, BodyPartDescription: 104, BodyPosition: 14, BodyThrust: 14,
  BodyVelocity: 14, Bone: 114, BoolValue: 4, BoxHandleAdornment: 111, BrickColorValue: 4,
  Camera: 5, CanvasGroup: 48, CFrameValue: 4, ChannelTabsConfiguration: 141, CharacterMesh: 60,
  Chat: 33, ChatInputBarConfiguration: 142, ChatService: 33, ChatWindowConfiguration: 141,
  ChorusSoundEffect: 84, ClickDetector: 41, Clouds: 28, Color3Value: 4, ColorCorrectionEffect: 83,
  ColorGradingEffect: 83, CompressorSoundEffect: 84, ConeHandleAdornment: 110, Configuration: 58,
  Constraint: 86, CoreGui: 46, CorePackages: 20, CornerWedgePart: 1, CustomEvent: 4,
  CustomEventReceiver: 4, CylinderHandleAdornment: 109, CylinderMesh: 8, CylindricalConstraint: 95,
  Debris: 30, Decal: 7, DepthOfFieldEffect: 83, Dialog: 62, DialogChoice: 63,
  DistortionSoundEffect: 84, DoubleConstrainedValue: 4, DragDetector: 41, EchoSoundEffect: 84,
  EqualizerSoundEffect: 84, Explosion: 36, FaceControls: 129, Fire: 61, Flag: 38, FlagStand: 39,
  FlangeSoundEffect: 84, FloorWire: 4, Folder: 77, FollowRotationBoneBehavior: 53,
  FollowTwistBoneBehavior: 53, ForceField: 37, Frame: 48, GeneratedFolder: 77, GuiButton: 52,
  GuiMain: 47, Handles: 53, HandRigDescription: 53, Hat: 45, Highlight: 133, HingeConstraint: 87,
  Hint: 33, HopperBin: 22, Humanoid: 9, HumanoidDescription: 104, HumanoidRigDescription: 53,
  IKControl: 53, ImageButton: 52, ImageHandleAdornment: 108, ImageLabel: 49,
  IntConstrainedValue: 4, IntValue: 4, JointInstance: 34, Keyframe: 60, KeyframeMarker: 60,
  Light: 13, Lighting: 13, LinearVelocity: 132, LineForce: 101, LineHandleAdornment: 107,
  LocalizationService: 92, LocalizationTable: 97, LocalScript: 18, MakeupDescription: 104,
  MarketplaceService: 46, MaterialService: 131, MaterialVariant: 130, MeshPart: 73, Message: 33,
  Model: 2, ModuleScript: 76, Motor6D: 106, NegateOperation: 72, NetworkClient: 16,
  NetworkReplicator: 29, NetworkServer: 15, NoCollisionConstraint: 105, NumberPose: 60,
  NumberValue: 4, ObjectValue: 4, PackageLink: 98, Pants: 44, ParallelRampPart: 1, Part: 1,
  ParticleEmitter: 80, ParticleEmitter2D: 80, PartPairLasso: 57, PathfindingLink: 137,
  PathfindingModifier: 128, PitchShiftSoundEffect: 84, Plane: 134, PlaneConstraint: 134,
  Platform: 35, PlatformLibraries: 46, Player: 12, PlayerGui: 46, Players: 21, PlayerScripts: 78,
  Plugin: 86, PluginDebugService: 46, PluginGuiService: 46, PointLight: 13, Pose: 60, PoseBase: 60,
  Preloaded: 70, PrismaticConstraint: 88, PrismPart: 1, ProximityPrompt: 124,
  PyramidHandleAdornment: 0, PyramidPart: 1, RayValue: 4, RemoteEvent: 75, RemoteFunction: 74,
  RenderingTest: 5, ReplicatedFirst: 70, ReplicatedStorage: 70, ReverbSoundEffect: 84,
  RightAngleRampPart: 1, RigidConstraint: 135, RobloxPluginGuiService: 46, RocketPropulsion: 14,
  RodConstraint: 90, RopeConstraint: 89, ScreenGui: 47, Script: 6, ScrollingFrame: 48, Seat: 35,
  SelectionBox: 54, SelectionPartLasso: 57, SelectionPointLasso: 57, SelectionSphere: 54,
  ServerScriptService: 71, ServerStorage: 69, SessionStorage: 77, Shirt: 43, ShirtGraphic: 40,
  SkateboardPlatform: 35, Sky: 28, SlidingBallConstraint: 88, Smoke: 59, Snap: 34, Sound: 11,
  SoundGroup: 85, SoundService: 31, Sparkles: 42, SpawnLocation: 25, SpecialMesh: 8,
  SphereHandleAdornment: 112, SpotLight: 13, SpringConstraint: 91, StandalonePluginScripts: 78,
  StarterCharacterScripts: 78, StarterGear: 20, StarterGui: 46, StarterPack: 20, StarterPlayer: 79,
  StarterPlayerScripts: 78, Status: 2, StringValue: 4, SunRaysEffect: 83, SurfaceAppearance: 10,
  SurfaceGui: 64, SurfaceGuiBase: 64, SurfaceLight: 13, SurfaceSelection: 55, Team: 24, Teams: 23,
  Terrain: 65, TerrainDetail: 144, TerrainRegion: 65, TestService: 68, TextBox: 51, TextButton: 51,
  TextChannel: 140, TextChatCommand: 138, TextChatService: 143, TextDocument: 6, TextLabel: 50,
  TextSource: 139, Texture: 10, Tool: 17, Torque: 103, TorsionSpringConstraint: 125,
  TouchTransmitter: 37, Trail: 93, TremoloSoundEffect: 84, TrussPart: 1,
  UIAspectRatioConstraint: 26, UIBlur: 26, UICorner: 26, UIDragDetector: 41, UIFlexItem: 26,
  UIGradient: 26, UIGridLayout: 26, UIListLayout: 26, UIPadding: 26, UIPageLayout: 26, UIScale: 26,
  UIShadow: 26, UISizeConstraint: 26, UIStroke: 26, UITableLayout: 26, UITextSizeConstraint: 26,
  UnionOperation: 73, UniversalConstraint: 123, UnreliableRemoteEvent: 75, ValueBase: 4,
  Vector3Value: 4, VectorForce: 102, VehicleSeat: 35, VideoDisplay: 11, VideoFrame: 120,
  VideoPlayer: 11, ViewportFrame: 52, VoiceChatService: 136, WedgePart: 1, Weld: 34,
  WeldConstraint: 94, Wire: 11, WireframeHandleAdornment: 113, Workspace: 19, WorldModel: 19,
  WrapDeformer: 127, WrapLayer: 126, WrapTarget: 127,
};

// Official Roblox Studio 0.751 ExplorerOrder values from ReflectionMetadata.xml (363 classes).
export const REFLECTION_EXPLORER_ORDER: Readonly<Record<string, number>> = {
  Accessory: 30, AccessoryDescription: 22, Accoutrement: 20, Actor: 10, AdGui: 200,
  AdPlacement: 200, AdPortal: 200, AirController: 20, AlignOrientation: 30, AlignPosition: 30,
  AngularVelocity: 30, Animation: 220, AnimationConstraint: 30, AnimationController: 220,
  AnimationPlayer: 220, AnimationTrack: 220, Animator: 220, ArcHandles: 200, Atmosphere: 5,
  AtmosphereSensor: 20, Attachment: 30, AudioAnalyzer: 10, AudioChannelMixer: 10,
  AudioChannelSplitter: 10, AudioChorus: 10, AudioCompressor: 10, AudioDeviceInput: 10,
  AudioDeviceOutput: 10, AudioDistortion: 10, AudioEcho: 10, AudioEmitter: 10, AudioEqualizer: 10,
  AudioFader: 10, AudioFDNReverb: 10, AudioFilter: 10, AudioFlanger: 10, AudioGate: 10,
  AudioLimiter: 10, AudioListener: 10, AudioPitchShifter: 10, AudioPlayer: 10, AudioRecorder: 10,
  AudioReverb: 10, AudioSpeechToText: 10, AudioStreamReader: 10, AudioStreamWriter: 10,
  AudioTextToSpeech: 10, AudioTremolo: 10, AudioWindSynthesizer: 10, AuroraScript: 50,
  AvatarAccessoryRules: 20, AvatarAnimationRules: 20, AvatarBodyRules: 20, AvatarClothingRules: 20,
  AvatarCollisionRules: 20, AvatarRules: 20, Backpack: 30, BackpackItem: 20,
  BallSocketConstraint: 30, BasePart: 3, Beam: 30, BillboardGui: 140, BindableEvent: 50,
  BindableFunction: 40, BlockMesh: 30, BloomEffect: 20, BlurEffect: 20, BodyAngularVelocity: 140,
  BodyColors: 20, BodyForce: 140, BodyGyro: 140, BodyPartDescription: 22, BodyPosition: 140,
  BodyThrust: 140, BodyVelocity: 140, Bone: 30, BoolValue: 30, BoxHandleAdornment: 205,
  BrickColorValue: 30, BubbleChatConfiguration: 13, BuoyancySensor: 20, Camera: 5,
  CanvasGroup: 200, CFrameValue: 30, ChannelTabsConfiguration: 12, CharacterMesh: 220, Chat: 510,
  ChatInputBarConfiguration: 11, ChatService: 510, ChatWindowConfiguration: 10,
  ChorusSoundEffect: 20, ClickDetector: 30, ClimbController: 20, Clothing: 20, Clouds: 5,
  Color3Value: 30, ColorCorrectionEffect: 20, ColorGradingEffect: 20, CompressorSoundEffect: 20,
  ConeHandleAdornment: 205, Configuration: 220, Constraint: 30, ControllerManager: 20,
  ControllerPartSensor: 20, ControlState: 31, CoreGui: 30, CorePackages: 30, CornerWedgePart: 120,
  CustomEvent: 30, CustomEventReceiver: 30, CylinderHandleAdornment: 205, CylinderMesh: 30,
  CylindricalConstraint: 30, DebugSettings: 20, Decal: 40, DepthOfFieldEffect: 20, Dialog: 220,
  DialogChoice: 220, DistortionSoundEffect: 20, DoubleConstrainedValue: 30, DragDetector: 30,
  EchoSoundEffect: 20, EqualizerSoundEffect: 20, Explosion: 30, FaceControls: 105, Feature: 20,
  Fire: 30, Flag: 30, FlagStand: 30, FlangeSoundEffect: 20, FloorWire: 30, FluidForceSensor: 20,
  Folder: 10, FollowRotationBoneBehavior: 220, FollowTwistBoneBehavior: 220, ForceField: 30,
  Frame: 150, FunctionalTest: 10, GameSettings: 20, GeneratedFolder: 10, GlobalDataStore: -1,
  GlobalSettings: 20, GroundController: 20, GuiButton: 160, GuiMain: 140, Handles: 190,
  HandRigDescription: 222, HapticEffect: 100, Hat: 30, Highlight: 20, HingeConstraint: 30,
  Hint: 110, Hole: 20, Hopper: 20, HopperBin: 240, Humanoid: 30, HumanoidDescription: 22,
  HumanoidRigDescription: 220, IKControl: 220, ImageButton: 160, ImageHandleAdornment: 205,
  ImageLabel: 180, InputAction: 31, InputActionLabel: 185, InputBinding: 31, InputContext: 31,
  IntConstrainedValue: 30, IntValue: 30, Item: 20, JointInstance: 200, Keyframe: 220,
  KeyframeMarker: 220, Light: 30, Lighting: 30, LinearVelocity: 30, LineForce: 30,
  LineHandleAdornment: 205, LocalizationService: 530, LocalizationTable: 30, LocalScript: 40,
  MakeupDescription: 22, MaterialService: 30, MaterialVariant: 41, MeshPart: 105, Message: 110,
  Model: 100, ModuleScript: 50, Motor: 20, Motor6D: 200, NegateOperation: 104, NetworkClient: 30,
  NetworkReplicator: 30, NetworkServer: 30, NetworkSettings: 20, NoCollisionConstraint: 30,
  NumberPose: 220, NumberValue: 30, ObjectValue: 30, OrderedDataStore: -1, PackageLink: 1,
  Pants: 20, ParallelRampPart: 120, Part: 110, ParticleEmitter: 30, ParticleEmitter2D: 30,
  PartPairLasso: 220, Path2D: 31, PathfindingLink: 210, PathfindingModifier: 210,
  PhysicsActivitySensor: 20, PitchShiftSoundEffect: 20, Plane: 30, PlaneConstraint: 30,
  Platform: 30, PlatformLibraries: 30, Player: 10, PlayerGui: 130, PlayerRole: 17, Players: 20,
  PlayerScripts: 130, Plugin: 30, PluginCapabilities: 30, PluginDebugService: 30,
  PluginGuiService: 30, PointLight: 30, Pose: 220, PoseBase: 220, Preloaded: 30,
  PrismaticConstraint: 30, PrismPart: 120, ProceduralModel: 100, ProximityPrompt: 30,
  PyramidHandleAdornment: 205, PyramidPart: 120, RayValue: 30, RemoteEvent: 50, RemoteFunction: 40,
  RenderingTest: 40, RenderSettings: 20, ReplicatedFirst: 30, ReplicatedStorage: 30,
  ReverbSoundEffect: 20, RightAngleRampPart: 120, RigidConstraint: 30, RobloxPluginGuiService: 30,
  RocketPropulsion: 140, RodConstraint: 30, RopeConstraint: 30, ScreenGui: 140, Script: 30,
  ScrollingFrame: 150, Seat: 30, SelectionBox: 210, SelectionPartLasso: 220,
  SelectionPointLasso: 220, SelectionSphere: 210, ServerScriptService: 30, ServerStorage: 30,
  SessionStorage: 1000, Shirt: 20, ShirtGraphic: 20, SkateboardPlatform: 30, Skin: 20, Sky: 5,
  SlidingBallConstraint: 30, Smoke: 30, Snap: 200, Sound: 10, SoundGroup: 20, SoundService: 500,
  Sparkles: 30, SpawnLocation: 30, SpecialMesh: 30, SphereHandleAdornment: 205, SpotLight: 30,
  SpringConstraint: 30, StandalonePluginScripts: 130, StarterCharacterScripts: 130,
  StarterGear: 30, StarterGui: 30, StarterPack: 30, StarterPlayer: 30, StarterPlayerScripts: 130,
  Status: 100, StockSound: -1, StringValue: 30, StyleBase: 200, StyleDerive: 200, StyleLink: 200,
  StyleQuery: 200, StyleRule: 200, StyleSheet: 200, SunRaysEffect: 20, SurfaceAppearance: 40,
  SurfaceGui: 140, SurfaceGuiBase: 140, SurfaceLight: 30, SurfaceSelection: 210,
  SwimController: 20, Team: 10, Teams: 140, Terrain: 5, TerrainDetail: 42, TerrainRegion: 20,
  TestService: 1000, TextBox: 170, TextButton: 170, TextChannel: 14, TextChannelWindow: 16,
  TextChatCommand: 15, TextChatService: 511, TextDocument: 55, TextLabel: 190, TextSource: 10,
  Texture: 40, Tool: 30, Torque: 30, TorsionSpringConstraint: 30, TouchTransmitter: 30, Trail: 30,
  TremoloSoundEffect: 20, TrussPart: 120, UIAspectRatioConstraint: 30, UIBlur: 30, UICorner: 30,
  UIDragDetector: 30, UIFlexItem: 130, UIGradient: 30, UIGridLayout: 30, UIListLayout: 30,
  UIPadding: 30, UIPageLayout: 30, UIScale: 30, UIShadow: 30, UISizeConstraint: 30, UIStroke: 30,
  UITableLayout: 30, UITextSizeConstraint: 30, UnionOperation: 105, UniversalConstraint: 30,
  UnreliableRemoteEvent: 51, ValueBase: 30, Vector3Value: 30, VectorForce: 30, VehicleSeat: 30,
  VideoDisplay: 10, VideoFrame: 18, VideoPlayer: 10, ViewportCamera: 5, ViewportFrame: 30,
  VoiceChatService: 520, VRService: 1000, WedgePart: 120, Weld: 200, WeldConstraint: 30, Wire: 10,
  WireframeHandleAdornment: 205, Workspace: 5, WorldModel: 22, WrapDeformer: 32, WrapLayer: 32,
  WrapTarget: 32, WrapTextureTransfer: 33,
};

// Canonical top-level Explorer service order sorted by (ExplorerOrder, Name).
export const EXPLORER_SERVICE_ORDER: readonly string[] = [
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
  'Chat',
  'TextChatService',
  'VoiceChatService',
  'LocalizationService',
  'TestService',
  'VRService',
];

// Official Roblox Studio 0.751 ServiceVisibility values from ReflectionMetadata.xml:
//   0 (omitted) = default visible service
//   1 = conditional service (hidden unless enabled/non-empty, e.g. Packages)
//   2 = optional service (inserted via Model -> Service / Show Services)
export const REFLECTION_SERVICE_VISIBILITY: Readonly<Record<string, number>> = {
  Chat: 2,
  LocalizationService: 2,
  Packages: 1,
  PlatformLibraries: 2,
  Preloaded: 2,
  TestService: 2,
  VRService: 2,
  VoiceChatService: 2,
};

// Official Roblox Studio 0.751 classes marked Browsable="false" in ReflectionMetadata.xml (35 classes).
export const REFLECTION_NON_BROWSABLE_CLASSES: ReadonlySet<string> = new Set([
  'BasePart', 'BevelMesh', 'DataModelMesh', 'DebugSettings', 'FaceInstance', 'GameSettings',
  'GlobalSettings', 'GuiBase2d', 'GuiButton', 'GuiObject', 'Instance', 'Item', 'LayerCollector',
  'LuaSourceContainer', 'NetworkMarker', 'NetworkPeer', 'NetworkSettings', 'PVInstance',
  'PackageLink', 'ParallelRampPart', 'PrismPart', 'ProfilingItem', 'ProximityPromptService',
  'PyramidPart', 'RenderSettings', 'RightAngleRampPart', 'RobloxReplicatedStorage',
  'RootInstance', 'ServiceProvider', 'StockSound', 'TouchTransmitter', 'TriangleMeshPart',
  'TweenBase', 'UIGridStyleLayout', 'VoiceChatInternal',
]);

export function getServiceVisibility(className: string): number {
  const v = REFLECTION_SERVICE_VISIBILITY[className];
  return v !== undefined ? v : 0;
}

export function isClassBrowsable(className: string): boolean {
  return !REFLECTION_NON_BROWSABLE_CLASSES.has(className);
}

// Official Roblox Studio 0.751 classes marked Insertable="false" in ReflectionMetadata.xml (19 classes).
export const REFLECTION_NON_INSERTABLE_CLASSES: ReadonlySet<string> = new Set([
  'Accoutrement', 'Backpack', 'Keyframe', 'KeyframeMarker', 'Motor', 'NegateOperation',
  'NetworkClient', 'NetworkServer', 'NumberPose', 'Player', 'Pose', 'StarterCharacterScripts',
  'StarterGear', 'StarterPlayerScripts', 'TaskScheduler', 'Terrain', 'TerrainRegion',
  'UnionOperation', 'VoiceChatInternal',
]);

export function isClassInsertable(className: string): boolean {
  return !REFLECTION_NON_INSERTABLE_CLASSES.has(className);
}

// Official Roblox Studio 0.751 classes marked Deprecated="true" in ReflectionMetadata.xml (30 classes).
export const REFLECTION_DEPRECATED_CLASSES: ReadonlySet<string> = new Set([
  'BevelMesh', 'CustomEvent', 'CustomEventReceiver', 'CylinderMesh', 'DoubleConstrainedValue',
  'Flag', 'FlagStand', 'FloorWire', 'FunctionalTest', 'Glue', 'GuiMain', 'Hat', 'Hint', 'Hole',
  'Hopper', 'HopperBin', 'IntConstrainedValue', 'JointsService', 'Message', 'MotorFeature',
  'ParallelRampPart', 'PointsService', 'PrismPart', 'PyramidPart', 'RightAngleRampPart',
  'SelectionPartLasso', 'SelectionPointLasso', 'SkateboardPlatform', 'Skin', 'Status',
]);

export function isClassDeprecated(className: string): boolean {
  return REFLECTION_DEPRECATED_CLASSES.has(className);
}

// Built-in singleton/child service classes that Roblox Studio protects from dragging, reparenting, or renaming.
export const EXPLORER_PROTECTED_SINGLETON_CLASSES: ReadonlySet<string> = new Set([
  'Terrain',
  'StarterCharacterScripts',
  'StarterPlayerScripts',
]);

/**
 * Returns true if `node` is a protected built-in service or singleton container
 * (`id < 100`, root service `parentId === 0`, or protected singleton class like `Terrain`,
 * `StarterCharacterScripts`, `StarterPlayerScripts`).
 */
export function isExplorerNodeProtected(
  node: Pick<ExplorerNodeData, 'id' | 'parentId'> & { className?: string },
): boolean {
  if (!node || !Number.isFinite(node.id) || node.id < 100 || node.parentId === 0) return true;
  if (node.className && EXPLORER_PROTECTED_SINGLETON_CLASSES.has(node.className)) return true;
  return false;
}

// Official Roblox Studio 0.751 ClassCategory values from ReflectionMetadata.xml (258 classes).
export const REFLECTION_CLASS_CATEGORY: Readonly<Record<string, string>> = {
  Accessory: 'Avatar', Actor: 'Scripting', AdGui: 'Ads', AdPlacement: 'Ads', AdPortal: 'Ads',
  AirController: 'Avatar', AlignOrientation: 'Constraints', AlignPosition: 'Constraints',
  AngularVelocity: 'Constraints', Animation: 'Animations', AnimationConstraint: 'Constraints',
  AnimationController: 'Animations', AnimationPlayer: 'Animations', Animator: 'Animations',
  ArcHandles: 'Adornments', Atmosphere: 'Environment', AtmosphereSensor: 'Sensors',
  Attachment: 'Constraints', AudioAnalyzer: 'Sounds', AudioChannelMixer: 'Sounds',
  AudioChannelSplitter: 'Sounds', AudioChorus: 'Sounds', AudioCompressor: 'Sounds',
  AudioDeviceInput: 'Sounds', AudioDeviceOutput: 'Sounds', AudioDistortion: 'Sounds',
  AudioEcho: 'Sounds', AudioEmitter: 'Sounds', AudioEqualizer: 'Sounds', AudioFader: 'Sounds',
  AudioFDNReverb: 'Sounds', AudioFilter: 'Sounds', AudioFlanger: 'Sounds', AudioGate: 'Sounds',
  AudioLimiter: 'Sounds', AudioListener: 'Sounds', AudioPitchShifter: 'Sounds',
  AudioPlayer: 'Sounds', AudioRecorder: 'Sounds', AudioReverb: 'Sounds',
  AudioSpeechToText: 'Sounds', AudioStreamReader: 'Sounds', AudioStreamWriter: 'Sounds',
  AudioTextToSpeech: 'Sounds', AudioTremolo: 'Sounds', AudioWindSynthesizer: 'Sounds',
  AuroraScript: 'Scripting', AvatarAccessoryRules: 'Avatar', AvatarAnimationRules: 'Avatar',
  AvatarBodyRules: 'Avatar', AvatarClothingRules: 'Avatar', AvatarCollisionRules: 'Avatar',
  AvatarRules: 'Avatar', BallSocketConstraint: 'Constraints', Beam: 'Effects', BevelMesh: 'Meshes',
  BillboardGui: 'GUI', BindableEvent: 'Scripting', BindableFunction: 'Scripting',
  BlockMesh: 'Meshes', BloomEffect: 'Post Processing Effects',
  BlurEffect: 'Post Processing Effects', BodyAngularVelocity: 'Legacy Body Movers',
  BodyColors: 'Avatar', BodyForce: 'Legacy Body Movers', BodyGyro: 'Legacy Body Movers',
  BodyPosition: 'Legacy Body Movers', BodyThrust: 'Legacy Body Movers',
  BodyVelocity: 'Legacy Body Movers', Bone: 'Animations', BoolValue: 'Values',
  BoxHandleAdornment: 'Adornments', BrickColorValue: 'Values',
  BubbleChatConfiguration: 'Text Chat', BuoyancySensor: 'Avatar', CanvasGroup: 'GUI',
  CFrameValue: 'Values', ChannelTabsConfiguration: 'Text Chat', CharacterMesh: 'Meshes',
  ChatInputBarConfiguration: 'Text Chat', ChatWindowConfiguration: 'Text Chat',
  ChorusSoundEffect: 'Sounds', ClickDetector: '3D Interfaces', ClimbController: 'Avatar',
  Clouds: 'Environment', Color3Value: 'Values', ColorCorrectionEffect: 'Post Processing Effects',
  ColorGradingEffect: 'Post Processing Effects', CompressorSoundEffect: 'Sounds',
  ConeHandleAdornment: 'Adornments', Constraint: 'Physics', ControllerManager: 'Avatar',
  ControllerPartSensor: 'Avatar', ControlState: 'Input', CornerWedgePart: 'Parts',
  CylinderHandleAdornment: 'Adornments', CylinderMesh: 'Meshes',
  CylindricalConstraint: 'Constraints', Decal: '3D Interfaces',
  DepthOfFieldEffect: 'Post Processing Effects', Dialog: '3D Interfaces',
  DialogChoice: '3D Interfaces', DistortionSoundEffect: 'Sounds', DoubleConstrainedValue: 'Values',
  DragDetector: '3D Interfaces', EchoSoundEffect: 'Sounds', EqualizerSoundEffect: 'Sounds',
  Explosion: 'Effects', FaceControls: 'Animations', Fire: 'Effects', FlangeSoundEffect: 'Sounds',
  FluidForceSensor: 'Sensors', FollowRotationBoneBehavior: 'Animations',
  FollowTwistBoneBehavior: 'Animations', ForceField: 'Avatar', Frame: 'GUI',
  GroundController: 'Avatar', GuiButton: 'GUI', Handles: 'Adornments',
  HandRigDescription: 'Animations', Hat: 'Avatar', Highlight: 'Effects',
  HingeConstraint: 'Constraints', Humanoid: 'Avatar', HumanoidRigDescription: 'Animations',
  IKControl: 'Animations', ImageButton: 'GUI', ImageHandleAdornment: 'Adornments',
  ImageLabel: 'GUI', InputAction: 'Input', InputActionLabel: 'GUI', InputBinding: 'Input',
  InputContext: 'Input', IntConstrainedValue: 'Values', IntValue: 'Values', Light: 'Lights',
  LinearVelocity: 'Constraints', LineForce: 'Constraints', LineHandleAdornment: 'Adornments',
  LocalizationTable: 'Localization', LocalScript: 'Scripting', MaterialVariant: '3D Interfaces',
  MeshPart: 'Parts', ModuleScript: 'Scripting', Motor6D: 'Animations',
  NoCollisionConstraint: 'Constraints', NumberValue: 'Values', ObjectValue: 'Values',
  Pants: 'Avatar', Part: 'Parts', ParticleEmitter: 'Effects', ParticleEmitter2D: 'GUI',
  Path2D: 'GUI', PathfindingLink: 'Adornments', PathfindingModifier: 'Adornments',
  PhysicsActivitySensor: 'Sensors', PitchShiftSoundEffect: 'Sounds', Plane: 'Constraints',
  PlaneConstraint: 'Constraints', PlayerRole: 'Text Chat', PointLight: 'Lights',
  PrismaticConstraint: 'Constraints', ProximityPrompt: '3D Interfaces',
  PyramidHandleAdornment: 'Adornments', RayValue: 'Values', RemoteEvent: 'Scripting',
  RemoteFunction: 'Scripting', RenderingTest: 'Scripting', ReverbSoundEffect: 'Sounds',
  RigidConstraint: 'Constraints', RocketPropulsion: 'Legacy Body Movers',
  RodConstraint: 'Constraints', RopeConstraint: 'Constraints', ScreenGui: 'GUI',
  Script: 'Scripting', ScrollingFrame: 'GUI', Seat: 'Interaction', SelectionBox: 'Adornments',
  SelectionSphere: 'Adornments', Shirt: 'Avatar', ShirtGraphic: 'Avatar', Sky: 'Environment',
  SlidingBallConstraint: 'Constraints', Smoke: 'Effects', Sound: 'Sounds', SoundGroup: 'Sounds',
  Sparkles: 'Effects', SpawnLocation: 'Interaction', SpecialMesh: 'Meshes',
  SphereHandleAdornment: 'Adornments', SpotLight: 'Lights', SpringConstraint: 'Constraints',
  StringValue: 'Values', StyleBase: 'Styling', StyleDerive: 'Styling', StyleLink: 'Styling',
  StyleQuery: 'Styling', StyleRule: 'Styling', StyleSheet: 'Styling',
  SunRaysEffect: 'Post Processing Effects', SurfaceAppearance: '3D Interfaces', SurfaceGui: 'GUI',
  SurfaceGuiBase: 'GUI', SurfaceLight: 'Lights', SurfaceSelection: 'Adornments',
  SwimController: 'Avatar', Team: 'Interaction', TerrainDetail: '3D Interfaces', TextBox: 'GUI',
  TextButton: 'GUI', TextChannel: 'Text Chat', TextChannelWindow: 'Text Chat',
  TextChatCommand: 'Text Chat', TextChatService: 'Text Chat', TextDocument: 'Scripting',
  TextLabel: 'GUI', TextSource: 'Text Chat', Texture: '3D Interfaces', Tool: 'Interaction',
  Torque: 'Constraints', TorsionSpringConstraint: 'Constraints', Trail: 'Effects',
  TremoloSoundEffect: 'Sounds', TrussPart: 'Parts', UIAspectRatioConstraint: 'GUI', UIBlur: 'GUI',
  UICorner: 'GUI', UIDragDetector: 'GUI', UIFlexItem: 'GUI', UIGradient: 'GUI',
  UIGridLayout: 'GUI', UIGridStyleLayout: 'GUI', UIListLayout: 'GUI', UIPadding: 'GUI',
  UIPageLayout: 'GUI', UIScale: 'GUI', UIShadow: 'GUI', UISizeConstraint: 'GUI', UIStroke: 'GUI',
  UITableLayout: 'GUI', UITextSizeConstraint: 'GUI', UniversalConstraint: 'Constraints',
  UnreliableRemoteEvent: 'Scripting', ValueBase: 'Values', Vector3Value: 'Values',
  VectorForce: 'Constraints', VehicleSeat: 'Interaction', VideoFrame: 'GUI', ViewportFrame: 'GUI',
  WedgePart: 'Parts', WeldConstraint: 'Constraints', Wire: 'Sounds',
  WireframeHandleAdornment: 'Adornments', WorldModel: 'World', WrapDeformer: 'Effects',
  WrapLayer: 'Effects', WrapTarget: 'Effects', WrapTextureTransfer: 'Effects',
};

export function getExplorerClassCategory(className: string): string | null {
  return REFLECTION_CLASS_CATEGORY[className] ?? null;
}

// Official Roblox Studio 0.751 FFlag-gated class metadata from ReflectionMetadata.xml (30 classes).
export const REFLECTION_CLASS_FFLAGS: Readonly<Record<string, string>> = {
  AdPlacement: 'EnableAdPlacementInstance',
  AnimationConstraint: 'SimAnimationConstraint',
  AudioChannelMixer: 'EnableAudioChannelSplittingMixing',
  AudioChannelSplitter: 'EnableAudioChannelSplittingMixing',
  AudioFDNReverb: 'EnableAudioFDNReverb',
  AudioGate: 'EnableAudioGate',
  AudioRecorder: 'EnableAudioRecorder',
  AudioSpeechToText: 'EnableAudioSpeechToText',
  AudioStreamReader: 'EnableRealtimeScriptableAudio',
  AudioStreamWriter: 'EnableRealtimeScriptableAudio',
  AudioTextToSpeech: 'EnableAudioTextToSpeech2',
  AudioWindSynthesizer: 'EnableAudioWindSynthesizer',
  CanvasGroup: 'RenderCanvasGroupToTexture',
  ControlState: 'PlayerControlStateEnabled',
  FluidForceSensor: 'SimAeroEnableFluidForceSensor',
  FollowRotationBoneBehavior: 'AnimationProceduralBones',
  FollowTwistBoneBehavior: 'AnimationProceduralBones',
  HandRigDescription: 'HandRigDescriptionEnabled',
  ParticleEmitter2D: 'UIParticles',
  PhysicsActivitySensor: 'SimEnablePhysicsActivitySensor',
  PlayerRole: 'TextChatPlayerRoleEnabled',
  StyleQuery: 'StyleQuery',
  TextChannelWindow: 'TextChatServiceProtectedChatEnabled',
  TextDocument: 'ExposeTextDocumentInstance',
  UIBlur: 'UIBlur',
  UIDragDetector: 'UIDragDetector',
  VideoDisplay: 'EnableVideoApiStudio',
  VideoPlayer: 'EnableVideoApiStudio',
  WrapDeformer: 'WrapDeformerTargetModifier',
  WrapTextureTransfer: 'WrapTextureTransferEnabled',
};

export function getExplorerClassFFlag(className: string): string | null {
  return REFLECTION_CLASS_FFLAGS[className] ?? null;
}

// Official Roblox Studio 0.751 PreferredParent values from ReflectionMetadata.xml (167 classes).
export const REFLECTION_PREFERRED_PARENT: Readonly<Record<string, string>> = {
  Accessory: 'Model', AdGui: 'GuiBase2d', AdPlacement: 'GuiObject', AdPortal: 'Part',
  AirController: 'ControllerManager', AlignOrientation: 'BasePart', AlignPosition: 'BasePart',
  AngularVelocity: 'BasePart', AnimationConstraint: 'BasePart', Atmosphere: 'Lighting',
  AtmosphereSensor: 'BasePart', Attachment: 'PVInstance', AvatarAccessoryRules: 'AvatarRules',
  AvatarAnimationRules: 'AvatarRules', AvatarBodyRules: 'AvatarRules',
  AvatarClothingRules: 'AvatarRules', AvatarCollisionRules: 'AvatarRules',
  BallSocketConstraint: 'BasePart', Beam: 'BasePart', BillboardGui: 'GuiBase2d',
  BlockMesh: 'BasePart', BodyAngularVelocity: 'BasePart', BodyColors: 'Model',
  BodyForce: 'BasePart', BodyGyro: 'BasePart', BodyPosition: 'BasePart', BodyThrust: 'BasePart',
  BodyVelocity: 'BasePart', Bone: 'PVInstance', BuoyancySensor: 'BasePart', Camera: 'Model',
  CanvasGroup: 'GuiBase2d', CharacterMesh: 'Model', ChorusSoundEffect: 'Sound',
  ClickDetector: 'BasePart', ClimbController: 'ControllerManager', Clouds: 'Workspace',
  CompressorSoundEffect: 'Sound', Constraint: 'BasePart', ControllerPartSensor: 'BasePart',
  ControlState: 'Player', CornerWedgePart: 'Workspace', CylinderMesh: 'BasePart',
  CylindricalConstraint: 'BasePart', Decal: 'BasePart', DistortionSoundEffect: 'Sound',
  DragDetector: 'BasePart', EchoSoundEffect: 'Sound', EditableMesh: 'BasePart',
  EqualizerSoundEffect: 'Sound', Explosion: 'BasePart', FaceControls: 'MeshPart',
  FileMesh: 'BasePart', Fire: 'BasePart', FlangeSoundEffect: 'Sound', FluidForceSensor: 'BasePart',
  FollowRotationBoneBehavior: 'Bone', FollowTwistBoneBehavior: 'Bone', ForceField: 'Model',
  Frame: 'GuiBase2d', Glue: 'BasePart', GroundController: 'ControllerManager',
  HapticEffect: 'Workspace', HingeConstraint: 'BasePart', Humanoid: 'Model',
  HumanoidRigDescription: 'Model', ImageButton: 'GuiBase2d', ImageLabel: 'GuiBase2d',
  InputAction: 'InputContext', InputActionLabel: 'GuiBase2d', InputBinding: 'InputAction',
  Light: 'PVInstance', LinearVelocity: 'BasePart', LineForce: 'BasePart', MeshPart: 'Model',
  Message: 'StarterGui', Model: 'PVInstance', Motor: 'BasePart',
  NoCollisionConstraint: 'PVInstance', Pants: 'Model', Part: 'Workspace',
  ParticleEmitter: 'BasePart', ParticleEmitter2D: 'GuiObject', Path2D: 'GuiBase2d',
  PhysicsActivitySensor: 'BasePart', PitchShiftSoundEffect: 'Sound', Plane: 'BasePart',
  PlaneConstraint: 'BasePart', PlayerRole: 'ReplicatedStorage', PluginCapabilities: 'Plugin',
  PointLight: 'PVInstance', PrismaticConstraint: 'BasePart', ProceduralModel: 'PVInstance',
  ProximityPrompt: 'BasePart', ReverbSoundEffect: 'Sound', RigidConstraint: 'PVInstance',
  RocketPropulsion: 'BasePart', RodConstraint: 'BasePart', RopeConstraint: 'BasePart',
  RotateP: 'BasePart', RotateV: 'BasePart', ScreenGui: 'BasePlayerGui',
  ScrollingFrame: 'GuiBase2d', Shirt: 'Model', ShirtGraphic: 'Model', Sky: 'Lighting',
  SlidingBallConstraint: 'BasePart', Smoke: 'BasePart', Snap: 'BasePart',
  SoundGroup: 'SoundService', Sparkles: 'BasePart', SpecialMesh: 'BasePart',
  SpotLight: 'PVInstance', SpringConstraint: 'BasePart', StyleDerive: 'StyleSheet',
  StyleQuery: 'GuiBase2d', StyleRule: 'StyleSheet', SurfaceGui: 'GuiBase2d',
  SurfaceGuiBase: 'GuiBase2d', SurfaceLight: 'PVInstance', SwimController: 'ControllerManager',
  Team: 'Teams', Teams: 'Teams', TextBox: 'GuiBase2d', TextButton: 'GuiBase2d',
  TextChannel: 'TextChatService', TextChannelWindow: 'ScreenGui',
  TextChatCommand: 'TextChatService', TextLabel: 'GuiBase2d', TextSource: 'TextChannel',
  Texture: 'BasePart', Tool: 'StarterPack', Torque: 'BasePart',
  TorsionSpringConstraint: 'BasePart', Trail: 'Model', TremoloSoundEffect: 'Sound',
  TrussPart: 'Model', UIBlur: 'GuiObject', UICorner: 'GuiBase2d', UIDragDetector: 'GuiBase2d',
  UIFlexItem: 'GuiObject', UIGradient: 'GuiBase2d', UIGridLayout: 'GuiBase2d',
  UIGridStyleLayout: 'GuiBase2d', UIListLayout: 'GuiBase2d', UIPadding: 'GuiBase2d',
  UIPageLayout: 'GuiBase2d', UIScale: 'GuiBase2d', UIShadow: 'GuiBase2d',
  UISizeConstraint: 'GuiBase2d', UIStroke: 'GuiBase2d', UITableLayout: 'GuiBase2d',
  UITextSizeConstraint: 'GuiBase2d', UniversalConstraint: 'BasePart', VectorForce: 'Model',
  VehicleSeat: 'Model', VelocityMotor: 'BasePart', VideoFrame: 'GuiBase2d',
  ViewportCamera: 'Model', ViewportFrame: 'GuiBase2d', WedgePart: 'Model', Weld: 'BasePart',
  WeldConstraint: 'PVInstance', WrapDeformer: 'BasePart', WrapLayer: 'BasePart',
  WrapTarget: 'BasePart', WrapTextureTransfer: 'Decal',
};

export function getExplorerPreferredParent(className: string): string | null {
  return REFLECTION_PREFERRED_PARENT[className] ?? null;
}

/**
 * Returns true if `parentClass` satisfies the official Roblox Studio 0.751
 * `PreferredParent` constraint for `childClass` (using `isExplorerClassA`).
 */
export function isPreferredParentFor(childClass: string, parentClass: string): boolean {
  const preferred = getExplorerPreferredParent(childClass);
  if (!preferred) return false;
  return isExplorerClassA(parentClass, preferred);
}

export function getExplorerImageIndex(className: string): number {
  const idx = REFLECTION_EXPLORER_IMAGE_INDEX[className];
  return idx !== undefined ? idx : 0;
}

export function getExplorerOrder(className: string): number {
  const order = REFLECTION_EXPLORER_ORDER[className];
  return order !== undefined ? order : 1000;
}

// Hoisted collators avoid allocating a new Intl.Collator per comparison during large-place sorts.
const EXPLORER_NAME_COLLATOR =
  typeof Intl !== 'undefined' && typeof Intl.Collator === 'function'
    ? new Intl.Collator(undefined, { numeric: true, sensitivity: 'base' })
    : null;
const EXPLORER_EXACT_COLLATOR =
  typeof Intl !== 'undefined' && typeof Intl.Collator === 'function' ? new Intl.Collator() : null;

export function compareExplorerNodes(
  a: Pick<ExplorerNodeData, 'className' | 'name'>,
  b: Pick<ExplorerNodeData, 'className' | 'name'>,
): number {
  const orderDiff = getExplorerOrder(a.className) - getExplorerOrder(b.className);
  if (orderDiff !== 0) return orderDiff;
  const nameDiff = EXPLORER_NAME_COLLATOR
    ? EXPLORER_NAME_COLLATOR.compare(a.name, b.name)
    : a.name.localeCompare(b.name, undefined, { numeric: true, sensitivity: 'base' });
  if (nameDiff !== 0) return nameDiff;
  if (a.name !== b.name) {
    const exactNameDiff = EXPLORER_EXACT_COLLATOR
      ? EXPLORER_EXACT_COLLATOR.compare(a.name, b.name)
      : a.name.localeCompare(b.name);
    if (exactNameDiff !== 0) return exactNameDiff;
  }
  if (a.className === b.className) return 0;
  return EXPLORER_EXACT_COLLATOR
    ? EXPLORER_EXACT_COLLATOR.compare(a.className, b.className)
    : a.className.localeCompare(b.className);
}

export function sortExplorerChildren<T extends Pick<ExplorerNodeData, 'className' | 'name'>>(
  children: readonly T[],
): T[] {
  return children.slice().sort(compareExplorerNodes);
}

/**
 * Returns true if `nodeId` can be reparented under `targetParentId` in Roblox Studio Explorer.
 * Rejects built-in services/singletons (`id < 100` or `parentId === 0`), self-parenting,
 * no-op same-parent moves, missing targets, and ancestor->descendant cycles.
 */
export function canReparentExplorerNode(
  nodes: readonly (Pick<ExplorerNodeData, 'id' | 'parentId'> & { className?: string })[],
  nodeId: number,
  targetParentId: number,
): boolean {
  if (!Number.isFinite(nodeId) || !Number.isFinite(targetParentId)) return false;
  if (nodeId < 100 || targetParentId <= 0 || nodeId === targetParentId) return false;
  const byId = new Map<number, Pick<ExplorerNodeData, 'id' | 'parentId'> & { className?: string }>();
  for (const n of nodes) byId.set(n.id, n);
  const src = byId.get(nodeId);
  const dst = byId.get(targetParentId);
  if (!src || !dst) return false;
  if (isExplorerNodeProtected(src) || src.parentId === targetParentId) return false;
  // Walk ancestors of targetParentId to reject cycles
  const seen = new Set<number>();
  let cur: Pick<ExplorerNodeData, 'id' | 'parentId'> | undefined = dst;
  while (cur && !seen.has(cur.id)) {
    if (cur.id === nodeId) return false;
    seen.add(cur.id);
    cur = cur.parentId > 0 ? byId.get(cur.parentId) : undefined;
  }
  return true;
}

/**
 * Filters a multi-select drag set down to the top-most reparentable node IDs for `targetParentId`.
 * Rejects built-in/root services, self-drops, no-op moves, and any ancestor->descendant cycles;
 * also strips selected descendants whose ancestor is already being dragged so hierarchy is preserved.
 * Returns an empty array if the multi-select drop is invalid (e.g. target is inside a dragged subtree).
 */
export function filterReparentableExplorerNodes(
  nodes: readonly (Pick<ExplorerNodeData, 'id' | 'parentId'> & { className?: string })[],
  nodeIds: readonly number[],
  targetParentId: number,
): number[] {
  if (!Number.isFinite(targetParentId) || targetParentId <= 0 || nodeIds.length === 0) return [];
  const byId = new Map<number, Pick<ExplorerNodeData, 'id' | 'parentId'> & { className?: string }>();
  for (const n of nodes) byId.set(n.id, n);
  if (!byId.has(targetParentId)) return [];

  const uniqueIds: number[] = [];
  const selectedSet = new Set<number>();
  for (const raw of nodeIds) {
    const id = Number(raw);
    if (Number.isFinite(id) && id > 0 && !selectedSet.has(id)) {
      selectedSet.add(id);
      uniqueIds.push(id);
    }
  }
  if (uniqueIds.length === 0) return [];

  // Reject the entire drop if any dragged node is protected or is an ancestor of (or equal to) targetParentId
  for (const id of uniqueIds) {
    const n = byId.get(id);
    if (!n || isExplorerNodeProtected(n) || id === targetParentId) return [];
  }
  const targetAncestors = new Set<number>();
  let cur: Pick<ExplorerNodeData, 'id' | 'parentId'> | undefined = byId.get(targetParentId);
  while (cur && !targetAncestors.has(cur.id)) {
    if (selectedSet.has(cur.id)) return [];
    targetAncestors.add(cur.id);
    cur = cur.parentId > 0 ? byId.get(cur.parentId) : undefined;
  }

  // Keep only top-most dragged nodes (strip descendants whose ancestor is already in selectedSet)
  const movable: number[] = [];
  for (const id of uniqueIds) {
    let hasSelectedAncestor = false;
    const seen = new Set<number>([id]);
    let p = byId.get(id);
    while (p && p.parentId > 0 && !seen.has(p.parentId)) {
      if (selectedSet.has(p.parentId)) {
        hasSelectedAncestor = true;
        break;
      }
      seen.add(p.parentId);
      p = byId.get(p.parentId);
    }
    if (!hasSelectedAncestor && canReparentExplorerNode(nodes, id, targetParentId)) {
      movable.push(id);
    }
  }
  return movable;
}

export function canReparentExplorerNodes(
  nodes: readonly (Pick<ExplorerNodeData, 'id' | 'parentId'> & { className?: string })[],
  nodeIds: readonly number[],
  targetParentId: number,
): boolean {
  return filterReparentableExplorerNodes(nodes, nodeIds, targetParentId).length > 0;
}

/**
 * Returns the ancestor chain of `id` from top-level service down to its immediate parent.
 */
export function getExplorerAncestors<T extends Pick<ExplorerNodeData, 'id' | 'parentId'>>(
  nodes: readonly T[],
  id: number,
): T[] {
  if (id <= 0) return [];
  const byId = new Map<number, T>();
  for (const n of nodes) byId.set(n.id, n);
  const chain: T[] = [];
  const seen = new Set<number>([id]);
  let cur = byId.get(id);
  while (cur && cur.parentId > 0 && !seen.has(cur.parentId)) {
    seen.add(cur.parentId);
    const parent = byId.get(cur.parentId);
    if (!parent) break;
    chain.push(parent);
    cur = parent;
  }
  chain.reverse();
  return chain;
}

/**
 * Returns all descendants of `id` in canonical pre-order (cycle-safe).
 */
export function getExplorerDescendants<T extends Pick<ExplorerNodeData, 'id' | 'parentId' | 'className' | 'name'>>(
  nodes: readonly T[],
  id: number,
): T[] {
  if (id <= 0) return [];
  const byParent = new Map<number, T[]>();
  for (const n of nodes) {
    let list = byParent.get(n.parentId);
    if (!list) {
      list = [];
      byParent.set(n.parentId, list);
    }
    list.push(n);
  }
  for (const list of byParent.values()) list.sort(compareExplorerNodes);
  const out: T[] = [];
  const visited = new Set<number>([id]);
  const walk = (pid: number) => {
    const kids = byParent.get(pid);
    if (!kids) return;
    for (const k of kids) {
      if (visited.has(k.id)) continue;
      visited.add(k.id);
      out.push(k);
      walk(k.id);
    }
  };
  walk(id);
  return out;
}

/**
 * Returns the canonical Roblox `GetFullName()` dotted path for an Explorer node (e.g. `Workspace.Model.Part`).
 */
export function getExplorerNodePath(
  nodes: readonly Pick<ExplorerNodeData, 'id' | 'parentId' | 'name'>[],
  id: number,
): string {
  if (id <= 0) return '';
  const byId = new Map<number, Pick<ExplorerNodeData, 'id' | 'parentId' | 'name'>>();
  for (const n of nodes) byId.set(n.id, n);
  const target = byId.get(id);
  if (!target) return '';
  const parts = getExplorerAncestors(nodes, id).map((a) => a.name);
  parts.push(target.name);
  return parts.join('.');
}

/**
 * Queries `nodes` using the Roblox Studio Explorer filter syntax (`parseExplorerFilter`)
 * and returns matching nodes in canonical Explorer sort order.
 */
export function findExplorerNodes<T extends Pick<ExplorerNodeData, 'id' | 'parentId' | 'name' | 'className'>>(
  nodes: readonly T[],
  query: string,
): T[] {
  const terms = parseExplorerFilter(query);
  if (terms.length === 0) return sortExplorerChildren(nodes);
  const byId = new Map<number, T>();
  for (const n of nodes) byId.set(n.id, n);
  const matched: T[] = [];
  for (const n of nodes) {
    const parent = n.parentId > 0 ? byId.get(n.parentId) || null : null;
    const extra = n as { tags?: readonly string[]; attributes?: Readonly<Record<string, unknown>> };
    if (matchesExplorerFilter(n.name, n.className, terms, parent, extra.tags || null, extra.attributes || null)) {
      matched.push(n);
    }
  }
  return sortExplorerChildren(matched);
}

// Common Roblox class hierarchy groups for Explorer `is:<Class>` / `c:<Class>` queries.
const EXPLORER_CLASS_GROUPS: Readonly<Record<string, ReadonlySet<string>>> = {
  basepart: new Set([
    'Part', 'MeshPart', 'WedgePart', 'CornerWedgePart', 'TrussPart', 'UnionOperation',
    'NegateOperation', 'SpawnLocation', 'Seat', 'VehicleSeat', 'SkateboardPlatform',
    'Platform', 'FlagStand', 'Terrain', 'PrismPart', 'PyramidPart', 'ParallelRampPart',
    'RightAngleRampPart', 'BasePart',
  ]),
  basescript: new Set(['Script', 'LocalScript', 'AuroraScript']),
  luasourcecontainer: new Set(['Script', 'LocalScript', 'ModuleScript', 'AuroraScript']),
  guiobject: new Set([
    'Frame', 'ScrollingFrame', 'CanvasGroup', 'TextLabel', 'TextButton', 'TextBox',
    'ImageLabel', 'ImageButton', 'ViewportFrame', 'VideoFrame', 'GuiButton',
  ]),
  guibase2d: new Set([
    'GuiBase2d', 'GuiObject', 'LayerCollector', 'ScreenGui', 'BillboardGui', 'SurfaceGui',
    'SurfaceGuiBase', 'AdGui', 'GuiMain', 'Frame', 'ScrollingFrame', 'CanvasGroup',
    'TextLabel', 'TextButton', 'TextBox', 'ImageLabel', 'ImageButton', 'ViewportFrame',
    'VideoFrame', 'GuiButton', 'Path2D', 'ParticleEmitter2D',
  ]),
  baseplayergui: new Set(['PlayerGui', 'StarterGui', 'CoreGui', 'PluginGuiService', 'RobloxPluginGuiService']),
  layercollector: new Set(['ScreenGui', 'BillboardGui', 'SurfaceGui', 'SurfaceGuiBase', 'AdGui', 'GuiMain']),
  constraint: new Set([
    'Constraint', 'AlignOrientation', 'AlignPosition', 'AngularVelocity', 'AnimationConstraint',
    'BallSocketConstraint', 'CylindricalConstraint', 'HingeConstraint', 'LinearVelocity',
    'LineForce', 'NoCollisionConstraint', 'PlaneConstraint', 'PrismaticConstraint',
    'RigidConstraint', 'RodConstraint', 'RopeConstraint', 'SlidingBallConstraint',
    'SpringConstraint', 'Torque', 'TorsionSpringConstraint', 'UniversalConstraint',
    'VectorForce', 'WeldConstraint',
  ]),
  jointinstance: new Set([
    'JointInstance', 'Weld', 'Snap', 'Motor', 'Motor6D', 'Rotate', 'RotateP', 'RotateV',
    'Glue', 'ManualWeld', 'ManualGlue',
  ]),
  light: new Set(['Light', 'PointLight', 'SpotLight', 'SurfaceLight']),
  posteffect: new Set([
    'BloomEffect', 'BlurEffect', 'ColorCorrectionEffect', 'ColorGradingEffect',
    'DepthOfFieldEffect', 'SunRaysEffect',
  ]),
  soundeffect: new Set([
    'ChorusSoundEffect', 'CompressorSoundEffect', 'DistortionSoundEffect', 'EchoSoundEffect',
    'EqualizerSoundEffect', 'FlangeSoundEffect', 'PitchShiftSoundEffect', 'ReverbSoundEffect',
    'TremoloSoundEffect',
  ]),
  valuebase: new Set([
    'ValueBase', 'BoolValue', 'BrickColorValue', 'CFrameValue', 'Color3Value',
    'DoubleConstrainedValue', 'IntConstrainedValue', 'IntValue', 'NumberValue',
    'ObjectValue', 'RayValue', 'StringValue', 'Vector3Value',
  ]),
  uibase: new Set([
    'UIAspectRatioConstraint', 'UIBlur', 'UICorner', 'UIDragDetector', 'UIFlexItem',
    'UIGradient', 'UIGridLayout', 'UIListLayout', 'UIPadding', 'UIPageLayout',
    'UIScale', 'UIShadow', 'UISizeConstraint', 'UIStroke', 'UITableLayout',
    'UITextSizeConstraint',
  ]),
  uicomponent: new Set([
    'UIBlur', 'UICorner', 'UIDragDetector', 'UIFlexItem', 'UIGradient', 'UIPadding',
    'UIScale', 'UIShadow', 'UIStroke',
  ]),
  uilayout: new Set(['UIGridLayout', 'UIListLayout', 'UIPageLayout', 'UITableLayout', 'UIGridStyleLayout']),
  uiconstraint: new Set(['UIAspectRatioConstraint', 'UISizeConstraint', 'UITextSizeConstraint']),
  pvinstance: new Set([
    'Part', 'MeshPart', 'WedgePart', 'CornerWedgePart', 'TrussPart', 'UnionOperation',
    'NegateOperation', 'SpawnLocation', 'Seat', 'VehicleSeat', 'SkateboardPlatform',
    'Platform', 'FlagStand', 'Terrain', 'BasePart', 'Model', 'WorldModel', 'Workspace',
    'Actor', 'Accessory', 'Accoutrement', 'Hat', 'Tool', 'HopperBin', 'Camera',
  ]),
  bodymover: new Set([
    'BodyAngularVelocity', 'BodyForce', 'BodyGyro', 'BodyPosition', 'BodyThrust',
    'BodyVelocity', 'RocketPropulsion',
  ]),
  handleadornment: new Set([
    'BoxHandleAdornment', 'ConeHandleAdornment', 'CylinderHandleAdornment',
    'ImageHandleAdornment', 'LineHandleAdornment', 'PyramidHandleAdornment',
    'SphereHandleAdornment', 'WireframeHandleAdornment',
  ]),
  guibase3d: new Set([
    'ArcHandles', 'Handles', 'PartPairLasso', 'SelectionBox', 'SelectionPartLasso',
    'SelectionPointLasso', 'SelectionSphere', 'SurfaceSelection', 'FloorWire',
  ]),
  backpackitem: new Set(['Tool', 'HopperBin', 'Flag']),
  accoutrement: new Set(['Accessory', 'Accoutrement', 'Hat']),
  faceinstance: new Set(['Decal', 'Texture']),
  stylebase: new Set(['StyleBase', 'StyleDerive', 'StyleLink', 'StyleQuery', 'StyleRule', 'StyleSheet']),
  sensorbase: new Set(['AtmosphereSensor', 'BuoyancySensor', 'ControllerPartSensor', 'FluidForceSensor', 'PhysicsActivitySensor']),
  sensor: new Set(['AtmosphereSensor', 'BuoyancySensor', 'ControllerPartSensor', 'FluidForceSensor', 'PhysicsActivitySensor']),
  controllerbase: new Set(['AirController', 'ClimbController', 'GroundController', 'SwimController', 'ControllerManager']),
  audio: new Set([
    'AudioAnalyzer', 'AudioChannelMixer', 'AudioChannelSplitter', 'AudioChorus',
    'AudioCompressor', 'AudioDeviceInput', 'AudioDeviceOutput', 'AudioDistortion',
    'AudioEcho', 'AudioEmitter', 'AudioEqualizer', 'AudioFader', 'AudioFDNReverb',
    'AudioFilter', 'AudioFlanger', 'AudioGate', 'AudioLimiter', 'AudioListener',
    'AudioPitchShifter', 'AudioPlayer', 'AudioRecorder', 'AudioReverb',
    'AudioSpeechToText', 'AudioStreamReader', 'AudioStreamWriter', 'AudioTextToSpeech',
    'AudioTremolo', 'AudioWindSynthesizer', 'Sound', 'SoundGroup', 'Wire',
  ]),
  service: new Set([
    ...EXPLORER_SERVICE_ORDER,
    'ChatService', 'CoreGui', 'CorePackages', 'Debris', 'MarketplaceService',
    'NetworkClient', 'NetworkServer', 'PlatformLibraries', 'PluginDebugService',
    'PluginGuiService', 'Preloaded', 'RobloxPluginGuiService', 'SessionStorage',
  ]),
  worldroot: new Set(['Workspace', 'WorldModel']),
  datamodelmesh: new Set(['BlockMesh', 'CylinderMesh', 'SpecialMesh', 'FileMesh', 'DataModelMesh']),
  clothing: new Set(['Shirt', 'Pants', 'Clothing']),
  basewrap: new Set(['WrapDeformer', 'WrapLayer', 'WrapTarget']),
  guibutton: new Set(['GuiButton', 'TextButton', 'ImageButton']),
  guilabel: new Set(['TextLabel', 'ImageLabel']),
  formfactorpart: new Set([
    'Part', 'WedgePart', 'CornerWedgePart', 'SpawnLocation', 'Seat', 'VehicleSeat',
    'Platform', 'FlagStand', 'SkateboardPlatform',
  ]),
};

/**
 * Returns true if `className` is `superClass` or inherits from `superClass`
 * in the Roblox Studio 0.751 class hierarchy (`Instance` matches all classes).
 */
export function isExplorerClassA(className: string, superClass: string): boolean {
  const cls = (className || '').trim();
  const sup = (superClass || '').trim().toLowerCase();
  if (!cls || !sup) return false;
  if (sup === 'instance') return true;
  if (cls.toLowerCase() === sup) return true;
  const group = EXPLORER_CLASS_GROUPS[sup];
  return Boolean(group && group.has(cls));
}

export interface ExplorerFilterTerm {
  field: 'any' | 'name' | 'class' | 'is' | 'parent' | 'category' | 'tag' | 'attr';
  value: string;
  negate: boolean;
  exact?: boolean;
}

/**
 * Parse a Roblox Studio Explorer filter string into structured AND-ed terms.
 * Supports plain text, `c:`/`class:`/`classname:`, `n:`/`name:`, `is:<SuperClass>`,
 * `p:`/`parent:`, `cat:`/`category:`, `t:`/`tag:`, `a:`/`attr:` (e.g. `attr:Damage`,
 * `attr:Enabled=true`), `=` exact match (e.g. `=Part`, `c:=Part`), `-` negation, and
 * quoted phrases (e.g. `p:Workspace c:Part -"Left Arm"`).
 */
export function parseExplorerFilter(query: string): ExplorerFilterTerm[] {
  const trimmed = (query || '').trim();
  if (!trimmed) return [];
  const terms: ExplorerFilterTerm[] = [];
  let i = 0;
  const len = trimmed.length;
  while (i < len) {
    while (i < len && /\s/.test(trimmed[i])) i++;
    if (i >= len) break;

    let negate = false;
    if (trimmed[i] === '-' && i + 1 < len && !/\s/.test(trimmed[i + 1])) {
      negate = true;
      i++;
    }

    let field: ExplorerFilterTerm['field'] = 'any';
    const prefixMatch = /^(classname|class|category|cat|c|name|n|parent|p|tag|t|attr|attribute|a|is):/i.exec(trimmed.slice(i));
    if (prefixMatch) {
      const key = prefixMatch[1].toLowerCase();
      if (key === 'c' || key === 'class' || key === 'classname') field = 'class';
      else if (key === 'cat' || key === 'category') field = 'category';
      else if (key === 'n' || key === 'name') field = 'name';
      else if (key === 'p' || key === 'parent') field = 'parent';
      else if (key === 't' || key === 'tag') field = 'tag';
      else if (key === 'a' || key === 'attr' || key === 'attribute') field = 'attr';
      else if (key === 'is') field = 'is';
      i += prefixMatch[0].length;
    }

    let exact = false;
    if (i < len && trimmed[i] === '=' && i + 1 < len && !/\s/.test(trimmed[i + 1])) {
      exact = true;
      i++;
    }

    let value = '';
    if (i < len && (trimmed[i] === '"' || trimmed[i] === "'")) {
      const quote = trimmed[i++];
      const start = i;
      while (i < len && trimmed[i] !== quote) i++;
      value = trimmed.slice(start, i);
      if (i < len && trimmed[i] === quote) i++;
    } else {
      const start = i;
      while (i < len && !/\s/.test(trimmed[i])) i++;
      value = trimmed.slice(start, i);
    }

    const lowered = value.trim().toLowerCase();
    if (lowered) {
      terms.push(exact ? { field, value: lowered, negate, exact: true } : { field, value: lowered, negate });
    }
  }
  return terms;
}

export function matchesExplorerFilter(
  name: string,
  className: string,
  terms: readonly ExplorerFilterTerm[],
  parentCtx?: { name: string; className: string } | null,
  tags?: readonly string[] | null,
  attributes?: Readonly<Record<string, unknown>> | null,
): boolean {
  if (terms.length === 0) return true;
  const nameLower = name.toLowerCase();
  const classLower = className.toLowerCase();
  const parentNameLower = parentCtx ? parentCtx.name.toLowerCase() : '';
  const parentClassLower = parentCtx ? parentCtx.className.toLowerCase() : '';
  for (const term of terms) {
    let matched = false;
    if (term.field === 'name') {
      matched = term.exact ? nameLower === term.value : nameLower.includes(term.value);
    } else if (term.field === 'class') {
      matched = term.exact
        ? classLower === term.value
        : classLower.includes(term.value) || isExplorerClassA(className, term.value);
    } else if (term.field === 'is') {
      matched = term.exact ? classLower === term.value : isExplorerClassA(className, term.value);
    } else if (term.field === 'category') {
      const cat = (getExplorerClassCategory(className) || '').toLowerCase();
      matched = Boolean(cat && (term.exact ? cat === term.value : cat.includes(term.value)));
    } else if (term.field === 'tag') {
      matched = Boolean(
        tags &&
          tags.some((tg) => {
            const tl = tg.toLowerCase();
            return term.exact ? tl === term.value : tl.includes(term.value);
          }),
      );
    } else if (term.field === 'attr') {
      if (attributes) {
        const eqIdx = term.value.indexOf('=');
        if (eqIdx > 0) {
          const wantKey = term.value.slice(0, eqIdx).trim();
          const wantVal = term.value.slice(eqIdx + 1).trim();
          matched = Object.entries(attributes).some(([k, v]) => {
            if (k.toLowerCase() !== wantKey) return false;
            return String(v).toLowerCase() === wantVal;
          });
        } else {
          matched = Object.keys(attributes).some((k) => {
            const kl = k.toLowerCase();
            return term.exact ? kl === term.value : kl.includes(term.value);
          });
        }
      }
    } else if (term.field === 'parent') {
      matched = Boolean(
        parentCtx &&
          (term.exact
            ? parentNameLower === term.value || parentClassLower === term.value
            : parentNameLower.includes(term.value) ||
              parentClassLower.includes(term.value) ||
              isExplorerClassA(parentCtx.className, term.value)),
      );
    } else {
      matched = term.exact
        ? nameLower === term.value || classLower === term.value
        : nameLower.includes(term.value) || classLower.includes(term.value);
    }
    if (term.negate ? matched : !matched) return false;
  }
  return true;
}

export const EXPLORER_TREE_SELECTOR = '#st-explorer-tree';
export const EXPLORER_ROW_CLASS = 'st-exp-row';
export const EXPLORER_SELECTED_CLASS = 'is-selected';
export const EXPLORER_DROP_TARGET_CLASS = 'is-drop-target';
export const EXPLORER_DROP_INVALID_CLASS = 'is-drop-invalid';
export const EXPLORER_DRAGGING_CLASS = 'is-dragging';
export const EXPLORER_FILTER_ANCESTOR_CLASS = 'is-filter-ancestor';
export const EXPLORER_ROW_HEIGHT_PX = 20;
export const EXPLORER_INDENT_PX = 12;
export const EXPLORER_INDENT_LINE_WIDTH_PX = 1;
export const EXPLORER_ICON_SIZE_PX = 16;
export const EXPLORER_TWISTY_SIZE_PX = 12;
export const EXPLORER_SEARCH_BAR_HEIGHT_PX = 29;
export const EXPLORER_BASE_PAD_PX = 6;
export const PROPERTIES_BODY_SELECTOR = '#st-properties-body';
const EXPLORER_SCOPED_STYLE_ID = 'st-explorer-scoped-css';

const EXPLORER_SCOPED_CSS = `
.st-exp-filter-wrap {
  box-sizing: border-box;
  gap: 4px;
}

.st-exp-filter {
  border: 1px solid rgba(0, 0, 0, 0.14);
  line-height: normal;
  transition: border-color 0.12s ease, background-color 0.12s ease;
}

html[data-studio-theme="dark"] .st-exp-filter {
  border-color: #383B45;
}

.st-exp-filter::-webkit-search-cancel-button {
  cursor: pointer;
  margin-right: 12px;
  opacity: 0.72;
}

.st-exp-filter::-webkit-search-cancel-button:hover {
  opacity: 1;
}

#st-explorer-tree:focus-visible {
  outline: 1px solid var(--st-accent, #0078d4);
  outline-offset: -1px;
}

#st-explorer-tree .st-exp-row {
  position: relative;
  display: flex;
  box-sizing: border-box;
  height: 20px;
  min-height: 20px;
  align-items: center;
  line-height: 1.2;
}

#st-explorer-tree .st-exp-row[data-depth]:not([data-depth="0"])::before {
  content: '';
  position: absolute;
  top: 0;
  bottom: 0;
  left: 11px;
  width: calc(var(--exp-depth, 0) * 12px);
  pointer-events: none;
  background-image: repeating-linear-gradient(
    to right,
    rgba(0, 0, 0, 0.08) 0px,
    rgba(0, 0, 0, 0.08) 1px,
    transparent 1px,
    transparent 12px
  );
}

html[data-studio-theme="dark"] #st-explorer-tree .st-exp-row[data-depth]:not([data-depth="0"])::before {
  background-image: repeating-linear-gradient(
    to right,
    rgba(255, 255, 255, 0.08) 0px,
    rgba(255, 255, 255, 0.08) 1px,
    transparent 1px,
    transparent 12px
  );
}

#st-explorer-tree .st-exp-row.is-selected::before {
  opacity: 0.35;
}

#st-explorer-tree .st-exp-twisty {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  flex: 0 0 12px;
  width: 12px;
  height: 12px;
}

#st-explorer-tree .st-exp-twisty-img {
  width: 12px;
  height: 12px;
  object-fit: contain;
  display: block;
}

#st-explorer-tree .st-exp-icon {
  flex: 0 0 16px;
  width: 16px;
  height: 16px;
  display: block;
  object-fit: contain;
}

#st-explorer-tree .st-exp-name {
  flex: 1 1 auto;
  min-width: 0;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
  line-height: 1.25;
}

#st-explorer-tree .st-exp-add-btn {
  flex: 0 0 16px;
  width: 16px;
  height: 16px;
  align-items: center;
  justify-content: center;
  margin-left: auto;
  margin-right: 1px;
  box-sizing: border-box;
}

#st-explorer-tree .st-exp-add-btn img {
  width: 12px;
  height: 12px;
  display: block;
  object-fit: contain;
}

#st-explorer-tree .st-exp-row.is-filter-ancestor:not(.is-selected) {
  opacity: 0.58;
}

#st-explorer-tree .st-exp-row.is-drop-invalid {
  outline: 1px dashed #e05252;
  outline-offset: -1px;
  cursor: no-drop;
}

#st-explorer-tree .st-exp-empty {
  padding: 16px 12px;
  text-align: center;
  font-size: 12px;
  color: rgba(0, 0, 0, 0.52);
  user-select: none;
}

html[data-studio-theme="dark"] #st-explorer-tree .st-exp-empty {
  color: rgba(255, 255, 255, 0.52);
}
`;

function ensureExplorerScopedStyles(doc?: Document | null): void {
  const targetDoc = doc || (typeof document !== 'undefined' ? document : null);
  if (!targetDoc || !targetDoc.head) return;
  if (targetDoc.getElementById(EXPLORER_SCOPED_STYLE_ID)) return;
  const style = targetDoc.createElement('style');
  style.id = EXPLORER_SCOPED_STYLE_ID;
  style.textContent = EXPLORER_SCOPED_CSS;
  targetDoc.head.appendChild(style);
}

export interface ExplorerNodeData {
  id: number;
  parentId: number;
  name: string;
  className: string;
  icon: string;
  tags?: readonly string[];
  attributes?: Readonly<Record<string, unknown>>;
}

export interface ExplorerLiveExtra {
  label: string;
  className: string;
  icon: string;
  livePartId?: number;
  liveNodeKey?: string;
  children?: ExplorerLiveExtra[];
}

export interface SelectExplorerInstanceOpts {
  scrollIntoView?: boolean;
  expandParents?: boolean;
  syncHost?: boolean;
  focusTree?: boolean;
}

export interface ExplorerSelectionOpts {
  scrollIntoView?: boolean;
  expandParents?: boolean;
  syncHost?: boolean;
}

export interface ExplorerRefreshOpts {
  parentId?: number;
  force?: boolean;
}

export interface ExplorerRenderStats {
  totalVisibleRows: number;
  createdRows: number;
  patchedRows: number;
  removedRows: number;
  reusedRows: number;
  lastRenderMs: number;
}

export interface StudioExplorerHost {
  treeEl?: HTMLElement | null;
  propsEl?: HTMLElement | null;
  filterInputEl?: HTMLInputElement | null;
  getNodes: () => ExplorerNodeData[];
  getSelectedId: () => number;
  getSelectedIds: () => Set<number>;
  getExpandedNodes: () => Set<number>;
  getExpandedLiveNodes?: () => Set<string>;
  getLiveSelection?: () => { livePartId: number | null; liveNodeKey: string | null };
  clearLiveSelection?: () => void;
  getThemeKey?: () => 'light' | 'dark';
  getFilterQuery?: () => string;
  getLiveExtrasFor?: (node: ExplorerNodeData) => ExplorerLiveExtra[];
  shouldHideNode?: (node: ExplorerNodeData) => boolean;
  renderClassIconHtml?: (className: string, icon: string, cls: string) => string;
  onSelectPrimary?: (primaryId: number, selectedIds: number[]) => void;
  onRenderProperties?: () => void;
  onRenderRibbon?: () => void;
  onActivateNode?: (id: number) => void;
  onBeginRename?: (id: number) => void;
  onDeleteSelected?: () => void;
  onExpandChanged?: (id: number, expanded: boolean) => void;
  onSelectLivePart?: (livePartId: number) => void;
  onSelectLiveNode?: (liveNodeKey: string) => void;
  onToggleLiveNode?: (liveNodeKey: string, expanded: boolean) => void;
}

export interface StudioExplorerController {
  render: (force?: boolean) => ExplorerRenderStats;
  updateSubtree: (parentId: number) => ExplorerRenderStats;
  updateRowName: (id: number, name: string) => boolean;
  setSelection: (ids: number[], opts?: ExplorerSelectionOpts) => void;
  selectInstance: (id: number, opts?: SelectExplorerInstanceOpts) => void;
  expandParentsOf: (id: number) => boolean;
  expandSubtree: (rootId: number) => ExplorerRenderStats;
  collapseSubtree: (rootId: number) => ExplorerRenderStats;
  expandAll: () => ExplorerRenderStats;
  collapseAll: () => ExplorerRenderStats;
  selectChildren: () => number[];
  selectParent: () => number[];
  invertSelection: () => number[];
  canDropSelectionOnto: (targetParentId: number, dragIds?: readonly number[]) => boolean;
  getVisibleIds: () => number[];
  focus: () => void;
  syncCursorFromMouse: (id: number, opts?: { focusTree?: boolean; preserveAnchor?: boolean }) => void;
  installKeyboardNav: () => () => void;
  getStats: () => ExplorerRenderStats;
  destroy: () => void;
}

interface FlattenedRowSpec {
  key: string;
  kind: 'exp' | 'live-part' | 'live-node';
  id: number;
  parentId: number;
  livePartId?: number;
  liveNodeKey?: string;
  name: string;
  className: string;
  icon: string;
  depth: number;
  hasKids: boolean;
  open: boolean;
  selected: boolean;
  filterAncestor: boolean;
  draggable: boolean;
  themeKey: 'light' | 'dark';
  tagsKey: string;
  attrCount: number;
}

interface CachedRowEntry {
  el: HTMLElement;
  sig: string;
  spec: FlattenedRowSpec;
}

function escapeAttr(s: string): string {
  return s
    .replace(/&/g, '&amp;')
    .replace(/"/g, '&quot;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;');
}

function getTreeEl(host?: StudioExplorerHost | null): HTMLElement | null {
  if (host?.treeEl) return host.treeEl;
  if (typeof document === 'undefined') return null;
  return document.querySelector(EXPLORER_TREE_SELECTOR) as HTMLElement | null;
}

function getPropsEl(host?: StudioExplorerHost | null): HTMLElement | null {
  if (host?.propsEl) return host.propsEl;
  if (typeof document === 'undefined') return null;
  return document.querySelector(PROPERTIES_BODY_SELECTOR) as HTMLElement | null;
}

function scrollRowIntoViewIfNeeded(container: HTMLElement, row: HTMLElement | null): void {
  if (!row) return;
  const cRect = container.getBoundingClientRect();
  const rRect = row.getBoundingClientRect();
  // Never call scrollIntoView when the container or row is hidden/collapsed (zero height),
  // which can otherwise scroll the outer page viewport.
  if (cRect.height <= 0 || rRect.height <= 0) return;
  if (rRect.top < cRect.top || rRect.bottom > cRect.bottom) {
    row.scrollIntoView({ block: 'nearest' });
  }
}

function findRowById(container: HTMLElement, id: number): HTMLElement | null {
  return (
    (container.querySelector(`.${EXPLORER_ROW_CLASS}[data-exp-id="${id}"]`) as HTMLElement | null) ||
    (container.querySelector(`.${EXPLORER_ROW_CLASS}[data-explorer-id="${id}"]`) as HTMLElement | null)
  );
}

function rowSignature(spec: FlattenedRowSpec): string {
  return `${spec.kind}|${spec.id}|${spec.livePartId ?? ''}|${spec.liveNodeKey ?? ''}|${spec.depth}|${spec.hasKids ? 1 : 0}|${spec.open ? 1 : 0}|${spec.filterAncestor ? 1 : 0}|${spec.draggable ? 1 : 0}|${spec.themeKey}|${spec.tagsKey}|${spec.attrCount}|${spec.className}|${spec.icon}|${spec.name}`;
}

function isElementNode(node: unknown): node is HTMLElement {
  return Boolean(node && typeof node === 'object' && (node as { nodeType?: number }).nodeType === 1);
}

function asElement(target: EventTarget | null): HTMLElement | null {
  if (!target || typeof target !== 'object') return null;
  const node = target as { nodeType?: number; parentElement?: HTMLElement | null; closest?: unknown };
  const el = node.nodeType === 3 ? node.parentElement : (node as unknown as HTMLElement);
  return el && typeof el.closest === 'function' ? el : null;
}

function createRowElement(
  spec: FlattenedRowSpec,
  renderClassIconHtml?: (className: string, icon: string, cls: string) => string,
  doc: Document = document,
): HTMLElement {
  const row = doc.createElement('div');
  const baseCls = spec.kind === 'exp' ? EXPLORER_ROW_CLASS : `${EXPLORER_ROW_CLASS} st-exp-row-live`;
  row.className = `${baseCls}${spec.selected ? ` ${EXPLORER_SELECTED_CLASS}` : ''}${spec.filterAncestor ? ` ${EXPLORER_FILTER_ANCESTOR_CLASS}` : ''}`;
  row.setAttribute('role', 'treeitem');
  row.setAttribute('aria-level', String(spec.depth + 1));
  row.setAttribute('aria-selected', spec.selected ? 'true' : 'false');
  if (spec.hasKids) {
    row.setAttribute('aria-expanded', spec.open ? 'true' : 'false');
  }
  row.style.paddingLeft = `${spec.depth * EXPLORER_INDENT_PX + EXPLORER_BASE_PAD_PX}px`;
  row.style.height = `${EXPLORER_ROW_HEIGHT_PX}px`;
  row.dataset.depth = String(spec.depth);
  row.dataset.explorerOrder = String(getExplorerOrder(spec.className));
  row.dataset.explorerImageIndex = String(getExplorerImageIndex(spec.className));
  row.dataset.insertable = isClassInsertable(spec.className) ? 'true' : 'false';
  const cat = getExplorerClassCategory(spec.className);
  if (cat) row.dataset.classCategory = cat;
  if (isClassDeprecated(spec.className)) {
    row.dataset.deprecated = 'true';
  }
  if (spec.tagsKey) {
    row.dataset.tags = spec.tagsKey;
  }
  if (spec.attrCount > 0) {
    row.dataset.attrCount = String(spec.attrCount);
  }
  row.style.setProperty('--exp-depth', String(spec.depth));

  if (spec.kind === 'exp') {
    row.dataset.expId = String(spec.id);
    row.dataset.explorerId = String(spec.id);
    if (spec.draggable) row.draggable = true;
  } else if (spec.kind === 'live-part' && spec.livePartId !== undefined) {
    row.dataset.livePartId = String(spec.livePartId);
  } else if (spec.kind === 'live-node') {
    row.dataset.liveNode = spec.liveNodeKey ?? `${spec.parentId}:${spec.name}`;
  }

  // Twisty
  const twisty = doc.createElement('span');
  twisty.className = 'st-exp-twisty';
  if (spec.kind === 'exp') {
    twisty.dataset.twistyId = String(spec.id);
  } else if (spec.kind === 'live-node' && spec.hasKids && spec.liveNodeKey) {
    twisty.dataset.liveTwisty = spec.liveNodeKey;
  }
  if (spec.hasKids) {
    const img = doc.createElement('img');
    img.className = 'st-exp-twisty-img';
    img.src = `/studio-icons/nextgen/explorer/${spec.themeKey}/${spec.open ? 'expanded' : 'collapsed'}.png`;
    img.alt = '';
    img.width = EXPLORER_TWISTY_SIZE_PX;
    img.height = EXPLORER_TWISTY_SIZE_PX;
    img.draggable = false;
    twisty.appendChild(img);
  }
  row.appendChild(twisty);

  // Class icon
  if (renderClassIconHtml) {
    const tpl = doc.createElement('template');
    tpl.innerHTML = renderClassIconHtml(spec.className, spec.icon, 'st-exp-icon').trim();
    const iconEl = tpl.content.firstElementChild;
    if (iconEl) {
      if (isElementNode(iconEl)) {
        iconEl.style.width = '16px';
        iconEl.style.height = '16px';
      }
      row.appendChild(iconEl);
    }
  } else {
    const nextGenSrc = getNextGenClassIcon(spec.className, spec.themeKey === 'dark' ? 'dark' : 'light');
    if (nextGenSrc) {
      const iconImg = doc.createElement('img');
      iconImg.className = 'st-exp-icon';
      iconImg.src = nextGenSrc;
      iconImg.alt = '';
      iconImg.width = 16;
      iconImg.height = 16;
      iconImg.style.width = '16px';
      iconImg.style.height = '16px';
      iconImg.draggable = false;
      iconImg.dataset.className = spec.className;
      row.appendChild(iconImg);
    } else {
      const iconEl = doc.createElement('span');
      iconEl.className = 'st-exp-icon';
      iconEl.style.width = '16px';
      iconEl.style.height = '16px';
      iconEl.dataset.className = spec.className;
      row.appendChild(iconEl);
    }
  }

  // Name
  const nameEl = doc.createElement('span');
  nameEl.className = 'st-exp-name';
  nameEl.textContent = spec.name;
  row.appendChild(nameEl);

  // Insert (+) button for regular DataModel rows whose class is Insertable in ReflectionMetadata.xml
  if (spec.kind === 'exp' && isClassInsertable(spec.className)) {
    const addBtn = doc.createElement('button');
    addBtn.type = 'button';
    addBtn.className = 'st-exp-add-btn';
    addBtn.dataset.expAdd = String(spec.id);
    addBtn.title = 'Insert Object...';
    addBtn.setAttribute('aria-label', 'Insert Object');
    const plusImg = doc.createElement('img');
    plusImg.src = `/studio-icons/nextgen/explorer/${spec.themeKey}/insertObject.png`;
    plusImg.alt = '';
    plusImg.width = 12;
    plusImg.height = 12;
    plusImg.draggable = false;
    addBtn.appendChild(plusImg);
    row.appendChild(addBtn);
  }

  return row;
}

function patchRowElement(
  el: HTMLElement,
  prev: FlattenedRowSpec,
  next: FlattenedRowSpec,
  renderClassIconHtml?: (className: string, icon: string, cls: string) => string,
  doc: Document = el.ownerDocument || document,
): void {
  if (el.getAttribute('role') !== 'treeitem') {
    el.setAttribute('role', 'treeitem');
  }
  if (prev.depth !== next.depth || el.getAttribute('aria-level') !== String(next.depth + 1)) {
    el.style.paddingLeft = `${next.depth * EXPLORER_INDENT_PX + EXPLORER_BASE_PAD_PX}px`;
    el.dataset.depth = String(next.depth);
    el.style.setProperty('--exp-depth', String(next.depth));
    el.setAttribute('aria-level', String(next.depth + 1));
  }
  if (prev.draggable !== next.draggable) {
    el.draggable = next.draggable;
  }
  if (prev.selected !== next.selected || el.getAttribute('aria-selected') !== (next.selected ? 'true' : 'false')) {
    el.classList.toggle(EXPLORER_SELECTED_CLASS, next.selected);
    el.setAttribute('aria-selected', next.selected ? 'true' : 'false');
  }
  if (prev.filterAncestor !== next.filterAncestor) {
    el.classList.toggle(EXPLORER_FILTER_ANCESTOR_CLASS, next.filterAncestor);
  }
  if (next.hasKids) {
    const expStr = next.open ? 'true' : 'false';
    if (el.getAttribute('aria-expanded') !== expStr) {
      el.setAttribute('aria-expanded', expStr);
    }
  } else if (el.hasAttribute('aria-expanded')) {
    el.removeAttribute('aria-expanded');
  }

  // Patch twisty if children/open/theme/liveNodeKey changed
  if (
    prev.hasKids !== next.hasKids ||
    prev.open !== next.open ||
    prev.themeKey !== next.themeKey ||
    prev.liveNodeKey !== next.liveNodeKey
  ) {
    const twisty = el.querySelector('.st-exp-twisty') as HTMLElement | null;
    if (twisty) {
      if (next.kind === 'exp') {
        twisty.dataset.twistyId = String(next.id);
      } else if (next.kind === 'live-node') {
        if (next.hasKids && next.liveNodeKey) {
          twisty.dataset.liveTwisty = next.liveNodeKey;
        } else {
          delete twisty.dataset.liveTwisty;
        }
      }
      if (next.hasKids) {
        let img = twisty.querySelector('img.st-exp-twisty-img') as HTMLImageElement | null;
        if (!img) {
          img = doc.createElement('img');
          img.className = 'st-exp-twisty-img';
          img.alt = '';
          img.width = EXPLORER_TWISTY_SIZE_PX;
          img.height = EXPLORER_TWISTY_SIZE_PX;
          img.draggable = false;
          twisty.appendChild(img);
        }
        const wantSrc = `/studio-icons/nextgen/explorer/${next.themeKey}/${next.open ? 'expanded' : 'collapsed'}.png`;
        if (!img.src.endsWith(wantSrc)) img.src = wantSrc;
      } else {
        twisty.innerHTML = '';
      }
    }
  }

  if (next.kind === 'live-node' && prev.liveNodeKey !== next.liveNodeKey) {
    el.dataset.liveNode = next.liveNodeKey ?? `${next.parentId}:${next.name}`;
  }
  if (prev.className !== next.className) {
    el.dataset.explorerOrder = String(getExplorerOrder(next.className));
    el.dataset.explorerImageIndex = String(getExplorerImageIndex(next.className));
    el.dataset.insertable = isClassInsertable(next.className) ? 'true' : 'false';
    const nextCat = getExplorerClassCategory(next.className);
    if (nextCat) {
      el.dataset.classCategory = nextCat;
    } else {
      delete el.dataset.classCategory;
    }
    if (isClassDeprecated(next.className)) {
      el.dataset.deprecated = 'true';
    } else {
      delete el.dataset.deprecated;
    }
  }
  if (prev.tagsKey !== next.tagsKey) {
    if (next.tagsKey) {
      el.dataset.tags = next.tagsKey;
    } else {
      delete el.dataset.tags;
    }
  }
  if (prev.attrCount !== next.attrCount) {
    if (next.attrCount > 0) {
      el.dataset.attrCount = String(next.attrCount);
    } else {
      delete el.dataset.attrCount;
    }
  }

  // Patch class icon if className, icon, or theme changed
  if (
    prev.className !== next.className ||
    prev.icon !== next.icon ||
    prev.themeKey !== next.themeKey
  ) {
    const oldIcon = el.querySelector('.st-exp-icon');
    if (oldIcon) {
      if (renderClassIconHtml) {
        const tpl = doc.createElement('template');
        tpl.innerHTML = renderClassIconHtml(next.className, next.icon, 'st-exp-icon').trim();
        const newIcon = tpl.content.firstElementChild;
        if (newIcon) {
          if (isElementNode(newIcon)) {
            newIcon.style.width = '16px';
            newIcon.style.height = '16px';
          }
          oldIcon.replaceWith(newIcon);
        }
      } else {
        const nextGenSrc = getNextGenClassIcon(next.className, next.themeKey === 'dark' ? 'dark' : 'light');
        if (nextGenSrc) {
          const iconImg = doc.createElement('img');
          iconImg.className = 'st-exp-icon';
          iconImg.src = nextGenSrc;
          iconImg.alt = '';
          iconImg.width = 16;
          iconImg.height = 16;
          iconImg.style.width = '16px';
          iconImg.style.height = '16px';
          iconImg.draggable = false;
          iconImg.dataset.className = next.className;
          oldIcon.replaceWith(iconImg);
        } else {
          const iconEl = doc.createElement('span');
          iconEl.className = 'st-exp-icon';
          iconEl.style.width = '16px';
          iconEl.style.height = '16px';
          iconEl.dataset.className = next.className;
          oldIcon.replaceWith(iconEl);
        }
      }
    }
  }

  // Patch name: never clobber an active inline rename <input>
  if (prev.name !== next.name && !el.querySelector('.st-exp-rename-input')) {
    const nameEl = el.querySelector('.st-exp-name') as HTMLElement | null;
    if (nameEl) nameEl.textContent = next.name;
  }

  // Patch add-button presence (Insertable="false" enforcement) and icon on theme/class change
  if (next.kind === 'exp') {
    const shouldHaveAdd = isClassInsertable(next.className);
    const existingAdd = el.querySelector('.st-exp-add-btn') as HTMLButtonElement | null;
    if (!shouldHaveAdd && existingAdd) {
      existingAdd.remove();
    } else if (shouldHaveAdd && !existingAdd) {
      const addBtn = doc.createElement('button');
      addBtn.type = 'button';
      addBtn.className = 'st-exp-add-btn';
      addBtn.dataset.expAdd = String(next.id);
      addBtn.title = 'Insert Object...';
      addBtn.setAttribute('aria-label', 'Insert Object');
      const plusImg = doc.createElement('img');
      plusImg.src = `/studio-icons/nextgen/explorer/${next.themeKey}/insertObject.png`;
      plusImg.alt = '';
      plusImg.width = 12;
      plusImg.height = 12;
      plusImg.draggable = false;
      addBtn.appendChild(plusImg);
      el.appendChild(addBtn);
    } else if (shouldHaveAdd && existingAdd && prev.themeKey !== next.themeKey) {
      const addImg = existingAdd.querySelector('img') as HTMLImageElement | null;
      if (addImg) {
        addImg.src = `/studio-icons/nextgen/explorer/${next.themeKey}/insertObject.png`;
      }
    }
  }
}

export function createStudioExplorerController(host: StudioExplorerHost): StudioExplorerController {
  ensureExplorerScopedStyles(host.treeEl?.ownerDocument);
  const rowCache = new Map<string, CachedRowEntry>();
  const domSelectedIds = new Set<number>();
  let cursorId = 0;
  let anchorId = 0;
  let typeaheadBuf = '';
  let typeaheadTimer: number | null = null;
  let keyNavCleanup: (() => void) | null = null;
  let destroyed = false;

  let lastStats: ExplorerRenderStats = {
    totalVisibleRows: 0,
    createdRows: 0,
    patchedRows: 0,
    removedRows: 0,
    reusedRows: 0,
    lastRenderMs: 0,
  };

  function buildIndex(): {
    byId: Map<number, ExplorerNodeData>;
    byParent: Map<number, ExplorerNodeData[]>;
  } {
    const byId = new Map<number, ExplorerNodeData>();
    const byParent = new Map<number, ExplorerNodeData[]>();
    const nodes = host.getNodes() || [];
    for (const n of nodes) {
      if (!n || !Number.isFinite(n.id) || n.id <= 0 || byId.has(n.id)) continue;
      byId.set(n.id, n);
      let list = byParent.get(n.parentId);
      if (!list) {
        list = [];
        byParent.set(n.parentId, list);
      }
      list.push(n);
    }
    for (const list of byParent.values()) {
      list.sort(compareExplorerNodes);
    }
    return { byId, byParent };
  }

  function liveExtraMatchesFilter(
    ex: ExplorerLiveExtra,
    terms: readonly ExplorerFilterTerm[],
    parentCtx?: { name: string; className: string } | null,
  ): boolean {
    if (terms.length === 0) return true;
    if (matchesExplorerFilter(ex.label, ex.className, terms, parentCtx)) {
      return true;
    }
    const selfCtx = { name: ex.label, className: ex.className };
    return Boolean(ex.children && ex.children.some((c) => liveExtraMatchesFilter(c, terms, selfCtx)));
  }

  function buildFlattenedSpecs(): FlattenedRowSpec[] {
    const { byId, byParent } = buildIndex();
    const expanded = host.getExpandedNodes();
    const expandedLive = host.getExpandedLiveNodes?.() ?? new Set<string>();
    const liveSel = host.getLiveSelection?.() ?? { livePartId: null, liveNodeKey: null };
    const selectedIds = host.getSelectedIds();
    const primarySelId = host.getSelectedId();
    const themeKey = host.getThemeKey?.() ?? 'light';
    const filterTerms = parseExplorerFilter(host.getFilterQuery?.() ?? host.filterInputEl?.value ?? '');
    const hasFilter = filterTerms.length > 0;

    const extrasByNodeId = new Map<number, ExplorerLiveExtra[]>();
    const getExtras = (n: ExplorerNodeData): ExplorerLiveExtra[] => {
      let cached = extrasByNodeId.get(n.id);
      if (!cached) {
        cached = host.getLiveExtrasFor?.(n) || [];
        extrasByNodeId.set(n.id, cached);
      }
      return cached;
    };

    const keepIds = new Set<number>();
    const directMatchIds = new Set<number>();
    if (hasFilter) {
      for (const n of byId.values()) {
        if (host.shouldHideNode?.(n)) continue;
        const parentNode = n.parentId > 0 ? byId.get(n.parentId) || null : null;
        const selfMatch = matchesExplorerFilter(
          n.name,
          n.className,
          filterTerms,
          parentNode,
          n.tags || null,
          n.attributes || null,
        );
        const liveMatch =
          !selfMatch && getExtras(n).some((ex) => liveExtraMatchesFilter(ex, filterTerms, n));
        if (selfMatch) directMatchIds.add(n.id);
        if (selfMatch || liveMatch) {
          let cur: ExplorerNodeData | undefined = n;
          const seen = new Set<number>();
          while (cur && !seen.has(cur.id)) {
            seen.add(cur.id);
            keepIds.add(cur.id);
            cur = cur.parentId ? byId.get(cur.parentId) : undefined;
          }
        }
      }
    }

    const specs: FlattenedRowSpec[] = [];

    const MAX_EXPLORER_DEPTH = 128;

    const walkLiveExtras = (
      items: ExplorerLiveExtra[],
      parentId: number,
      depth: number,
      parentCtx?: { name: string; className: string } | null,
    ) => {
      if (depth > MAX_EXPLORER_DEPTH) return;
      for (const ex of items) {
        if (hasFilter && !liveExtraMatchesFilter(ex, filterTerms, parentCtx)) continue;
        const selfMatched = !hasFilter || matchesExplorerFilter(ex.label, ex.className, filterTerms, parentCtx);
        const selfCtx = { name: ex.label, className: ex.className };
        const visibleChildren = hasFilter
          ? (ex.children || []).filter((c) => liveExtraMatchesFilter(c, filterTerms, selfCtx))
          : ex.children || [];
        const hasKids = visibleChildren.length > 0;
        const open = hasFilter ? hasKids : Boolean(ex.liveNodeKey && expandedLive.has(ex.liveNodeKey));
        const isLiveSel =
          (ex.livePartId !== undefined && liveSel.livePartId === ex.livePartId) ||
          (ex.liveNodeKey !== undefined && liveSel.liveNodeKey === ex.liveNodeKey);
        const isPart = ex.livePartId !== undefined;
        const effectiveLiveKey = ex.liveNodeKey ?? `${parentId}:${ex.label}`;
        const key = isPart
          ? `live-part:${ex.livePartId}`
          : `live-node:${escapeAttr(effectiveLiveKey)}`;
        specs.push({
          key,
          kind: isPart ? 'live-part' : 'live-node',
          id: isPart ? (ex.livePartId as number) : 0,
          parentId,
          livePartId: ex.livePartId,
          liveNodeKey: isPart ? ex.liveNodeKey : effectiveLiveKey,
          name: ex.label,
          className: ex.className,
          icon: ex.icon,
          depth,
          hasKids,
          open,
          selected: isLiveSel,
          filterAncestor: hasFilter && !selfMatched,
          draggable: false,
          themeKey,
          tagsKey: '',
          attrCount: 0,
        });
        if (hasKids && open) {
          walkLiveExtras(visibleChildren, parentId, depth + 1, selfCtx);
        }
      }
    };

    const visitedWalk = new Set<number>();

    const walk = (parentId: number, depth: number) => {
      if (depth > MAX_EXPLORER_DEPTH) return;
      const children = byParent.get(parentId);
      if (!children) return;
      for (const n of children) {
        if (visitedWalk.has(n.id)) continue;
        if (hasFilter && !keepIds.has(n.id)) continue;
        if (host.shouldHideNode?.(n)) continue;
        visitedWalk.add(n.id);
        const kids = (byParent.get(n.id) || []).filter(
          (k) => !visitedWalk.has(k.id) && (!hasFilter || keepIds.has(k.id)) && !host.shouldHideNode?.(k),
        );
        const extras = hasFilter
          ? getExtras(n).filter((ex) => liveExtraMatchesFilter(ex, filterTerms, n))
          : getExtras(n);
        const hasKids = kids.length > 0 || extras.length > 0;
        const open = hasFilter ? hasKids : expanded.has(n.id);
        const isSel =
          liveSel.livePartId === null &&
          liveSel.liveNodeKey === null &&
          (selectedIds.size > 0 ? selectedIds.has(n.id) : primarySelId === n.id);
        specs.push({
          key: `exp:${n.id}`,
          kind: 'exp',
          id: n.id,
          parentId: n.parentId,
          name: n.name,
          className: n.className,
          icon: n.icon,
          depth,
          hasKids,
          open,
          selected: isSel,
          filterAncestor: hasFilter && !directMatchIds.has(n.id),
          draggable: !isExplorerNodeProtected(n),
          themeKey,
          tagsKey: n.tags && n.tags.length > 0 ? n.tags.join(',') : '',
          attrCount: n.attributes ? Object.keys(n.attributes).length : 0,
        });
        if (hasKids && open) {
          walk(n.id, depth + 1);
          if (extras.length > 0) {
            walkLiveExtras(extras, n.id, depth + 1, n);
          }
        }
      }
    };

    walk(0, 0);
    return { specs, hasFilter };
  }

  function reconcileDom(specs: FlattenedRowSpec[], force = false, hasFilter = false): ExplorerRenderStats {
    const t0 = typeof performance !== 'undefined' ? performance.now() : Date.now();
    const tree = getTreeEl(host);
    if (!tree || destroyed) {
      return lastStats;
    }

    const doc = tree.ownerDocument || document;
    ensureExplorerScopedStyles(doc);
    if (tree.getAttribute('role') !== 'tree') {
      tree.setAttribute('role', 'tree');
      tree.setAttribute('aria-multiselectable', 'true');
    }

    let createdRows = 0;
    let patchedRows = 0;
    let removedRows = 0;
    let reusedRows = 0;

    // Adopt any existing rows rendered by studio-wasm-ui.ts if our cache is empty
    // so the very first incremental pass doesn't need to recreate everything.
    if (force) {
      rowCache.clear();
    } else if (rowCache.size === 0 && tree.childElementCount > 0) {
      const existing = tree.querySelectorAll<HTMLElement>(`.${EXPLORER_ROW_CLASS}`);
      existing.forEach((el) => {
        const expId = Number(el.dataset.expId || el.dataset.explorerId || 0);
        const livePid = el.dataset.livePartId ? Number(el.dataset.livePartId) : 0;
        const liveKey = el.dataset.liveNode || '';
        const key =
          expId > 0
            ? `exp:${expId}`
            : livePid > 0
              ? `live-part:${livePid}`
              : liveKey
                ? `live-node:${escapeAttr(liveKey)}`
                : '';
        if (!key) return;
        const padLeft = parseInt(el.style.paddingLeft || String(EXPLORER_BASE_PAD_PX), 10);
        const depth =
          el.dataset.depth !== undefined
            ? Math.max(0, Number(el.dataset.depth) || 0)
            : Math.max(0, Math.round((padLeft - EXPLORER_BASE_PAD_PX) / EXPLORER_INDENT_PX));
        const nameText = el.querySelector('.st-exp-name')?.textContent || '';
        const twistyImg = el.querySelector('.st-exp-twisty-img') as HTMLImageElement | null;
        const hasKids = Boolean(twistyImg);
        const open = Boolean(twistyImg?.src.includes('expanded'));
        const themeKey: 'light' | 'dark' = twistyImg?.src.includes('/dark/') || twistyImg?.src.includes('_dark') ? 'dark' : 'light';
        const adopted: FlattenedRowSpec = {
          key,
          kind: expId > 0 ? 'exp' : livePid > 0 ? 'live-part' : 'live-node',
          id: expId || livePid,
          parentId: 0,
          livePartId: livePid || undefined,
          liveNodeKey: liveKey || undefined,
          name: nameText,
          className: '',
          icon: '',
          depth,
          hasKids,
          open,
          selected: el.classList.contains(EXPLORER_SELECTED_CLASS),
          filterAncestor: el.classList.contains(EXPLORER_FILTER_ANCESTOR_CLASS),
          draggable: el.draggable,
          themeKey,
          tagsKey: el.dataset.tags || '',
          attrCount: Number(el.dataset.attrCount || 0) || 0,
        };
        rowCache.set(key, { el, sig: '', spec: adopted });
      });
    }

    const nextKeys = new Set<string>();
    for (const s of specs) nextKeys.add(s.key);

    // Remove rows no longer visible
    for (const [key, entry] of rowCache.entries()) {
      if (!nextKeys.has(key)) {
        entry.el.remove();
        rowCache.delete(key);
        removedRows++;
      }
    }

    // Remove any untracked stray elements if force-rebuilding
    if (force) {
      tree.textContent = '';
    } else {
      tree.querySelector('.st-exp-empty')?.remove();
    }

    domSelectedIds.clear();

    // Reconcile order and attributes in a single forward pass
    const skipStrayNodes = (node: ChildNode | null): ChildNode | null => {
      let cur = node;
      while (cur && !(isElementNode(cur) && cur.classList.contains(EXPLORER_ROW_CLASS))) {
        const stray = cur;
        cur = cur.nextSibling;
        stray.parentNode?.removeChild(stray);
      }
      return cur;
    };
    let cursorNode: ChildNode | null = skipStrayNodes(tree.firstChild);
    for (let i = 0; i < specs.length; i++) {
      const spec = specs[i];
      if (spec.kind === 'exp' && spec.selected) {
        domSelectedIds.add(spec.id);
      }
      const sig = rowSignature(spec);
      let entry = rowCache.get(spec.key);
      if (!entry) {
        const el = createRowElement(spec, host.renderClassIconHtml, doc);
        entry = { el, sig, spec };
        rowCache.set(spec.key, entry);
        createdRows++;
      } else {
        reusedRows++;
        if (entry.sig !== sig || entry.spec.selected !== spec.selected) {
          patchRowElement(entry.el, entry.spec, spec, host.renderClassIconHtml, doc);
          entry.sig = sig;
          entry.spec = spec;
          patchedRows++;
        }
      }

      cursorNode = skipStrayNodes(cursorNode);
      if (entry.el !== cursorNode) {
        tree.insertBefore(entry.el, cursorNode);
      } else {
        cursorNode = cursorNode.nextSibling;
      }
    }

    // Trim any leftover trailing nodes not in specs
    while (cursorNode) {
      const next = cursorNode.nextSibling;
      if (!isElementNode(cursorNode) || !nextKeys.has(rowKeyOfEl(cursorNode))) {
        cursorNode.parentNode?.removeChild(cursorNode);
        if (isElementNode(cursorNode)) removedRows++;
      }
      cursorNode = next;
    }

    if (hasFilter && specs.length === 0) {
      const emptyEl = doc.createElement('div');
      emptyEl.className = 'st-exp-empty';
      emptyEl.setAttribute('role', 'status');
      emptyEl.textContent = 'No matching instances';
      tree.appendChild(emptyEl);
    }

    const dt = (typeof performance !== 'undefined' ? performance.now() : Date.now()) - t0;
    lastStats = {
      totalVisibleRows: specs.length,
      createdRows,
      patchedRows,
      removedRows,
      reusedRows,
      lastRenderMs: dt,
    };
    return lastStats;
  }

  function rowKeyOfEl(el: HTMLElement): string {
    const expId = el.dataset.expId || el.dataset.explorerId;
    if (expId) return `exp:${expId}`;
    if (el.dataset.livePartId) return `live-part:${el.dataset.livePartId}`;
    if (el.dataset.liveNode) return `live-node:${escapeAttr(el.dataset.liveNode)}`;
    return '';
  }

  function render(force = false): ExplorerRenderStats {
    const { specs, hasFilter } = buildFlattenedSpecs();
    return reconcileDom(specs, force, hasFilter);
  }

  function updateSubtree(_parentId: number): ExplorerRenderStats {
    // Keyed reconciliation reuses every row outside the changed subtree with
    // zero DOM mutations (sig equality short-circuit), while patching/inserting/
    // removing only rows under _parentId.
    const { specs, hasFilter } = buildFlattenedSpecs();
    return reconcileDom(specs, false, hasFilter);
  }

  function updateRowName(id: number, name: string): boolean {
    if (destroyed) return false;
    const tree = getTreeEl(host);
    if (!tree) return false;
    const entry = rowCache.get(`exp:${id}`);
    const el = entry?.el || findRowById(tree, id);
    if (!el) return false;
    if (!el.querySelector('.st-exp-rename-input')) {
      const nameEl = el.querySelector('.st-exp-name') as HTMLElement | null;
      if (nameEl) nameEl.textContent = name;
    }
    if (entry) {
      const nextSpec = { ...entry.spec, name };
      entry.spec = nextSpec;
      entry.sig = rowSignature(nextSpec);
      // Check if renaming changed filter visibility or alphabetical order among same-parent siblings
      // (only re-render when host state already reflects the new name so we never revert it)
      const { byParent } = buildIndex();
      const siblings = byParent.get(nextSpec.parentId);
      const hostNode = siblings?.find((s) => s.id === id);
      if (hostNode && hostNode.name === name) {
        const hasActiveFilter = (host.getFilterQuery?.() ?? host.filterInputEl?.value ?? '').trim().length > 0;
        if (hasActiveFilter) {
          render(false);
        } else if (siblings && siblings.length > 1) {
          const domSiblingIds: number[] = [];
          for (const s of siblings) {
            if (rowCache.has(`exp:${s.id}`)) domSiblingIds.push(s.id);
          }
          if (domSiblingIds.length > 1) {
            const domOrder: number[] = [];
            const siblingSet = new Set(domSiblingIds);
            tree.querySelectorAll<HTMLElement>(`.${EXPLORER_ROW_CLASS}[data-exp-id]`).forEach((r) => {
              const rid = Number(r.dataset.expId || 0);
              if (siblingSet.has(rid)) domOrder.push(rid);
            });
            if (
              domOrder.length === domSiblingIds.length &&
              domOrder.some((rid, idx) => rid !== domSiblingIds[idx])
            ) {
              render(false);
            }
          }
        }
      }
    }
    return true;
  }

  function expandParentsOf(id: number): boolean {
    if (id <= 0) return false;
    const { byId } = buildIndex();
    const expanded = host.getExpandedNodes();
    let changed = false;
    const visited = new Set<number>();
    let cur = byId.get(id);
    while (cur && cur.parentId > 0 && !visited.has(cur.parentId)) {
      visited.add(cur.parentId);
      if (!expanded.has(cur.parentId)) {
        expanded.add(cur.parentId);
        host.onExpandChanged?.(cur.parentId, true);
        changed = true;
      }
      cur = byId.get(cur.parentId);
    }
    return changed;
  }

  function setSubtreeExpandedState(rootId: number, expand: boolean): ExplorerRenderStats {
    if (destroyed) return lastStats;
    const { byParent } = buildIndex();
    const expanded = host.getExpandedNodes();
    const stack = [rootId];
    const visited = new Set<number>();
    while (stack.length > 0) {
      const cid = stack.pop()!;
      if (visited.has(cid)) continue;
      visited.add(cid);
      const kids = byParent.get(cid) || [];
      if (kids.length > 0 || cid === rootId) {
        if (expand) {
          if (!expanded.has(cid)) {
            expanded.add(cid);
            host.onExpandChanged?.(cid, true);
          }
        } else if (expanded.has(cid)) {
          expanded.delete(cid);
          host.onExpandChanged?.(cid, false);
        }
      }
      for (const k of kids) stack.push(k.id);
    }
    return updateSubtree(rootId);
  }

  function expandSubtree(rootId: number): ExplorerRenderStats {
    return setSubtreeExpandedState(rootId, true);
  }

  function collapseSubtree(rootId: number): ExplorerRenderStats {
    return setSubtreeExpandedState(rootId, false);
  }

  function expandAll(): ExplorerRenderStats {
    if (destroyed) return lastStats;
    const { byParent } = buildIndex();
    const expanded = host.getExpandedNodes();
    for (const [parentId, kids] of byParent.entries()) {
      if (parentId > 0 && kids.length > 0 && !expanded.has(parentId)) {
        expanded.add(parentId);
        host.onExpandChanged?.(parentId, true);
      }
    }
    return render(false);
  }

  function collapseAll(): ExplorerRenderStats {
    if (destroyed) return lastStats;
    const expanded = host.getExpandedNodes();
    for (const id of Array.from(expanded)) {
      expanded.delete(id);
      host.onExpandChanged?.(id, false);
    }
    return render(false);
  }

  function selectChildren(): number[] {
    if (destroyed) return [];
    const { byParent } = buildIndex();
    const current = Array.from(host.getSelectedIds());
    if (current.length === 0) {
      const pid = host.getSelectedId();
      if (pid > 0) current.push(pid);
    }
    const expanded = host.getExpandedNodes();
    const childIds: number[] = [];
    const seen = new Set<number>();
    for (const pid of current) {
      const kids = (byParent.get(pid) || []).filter((k) => !host.shouldHideNode?.(k));
      if (kids.length > 0 && !expanded.has(pid)) {
        expanded.add(pid);
        host.onExpandChanged?.(pid, true);
      }
      for (const k of kids) {
        if (!seen.has(k.id)) {
          seen.add(k.id);
          childIds.push(k.id);
        }
      }
    }
    if (childIds.length > 0) {
      setSelection(childIds, { expandParents: true, scrollIntoView: true, syncHost: true });
    }
    return childIds;
  }

  function selectParent(): number[] {
    if (destroyed) return [];
    const { byId } = buildIndex();
    const current = Array.from(host.getSelectedIds());
    if (current.length === 0) {
      const pid = host.getSelectedId();
      if (pid > 0) current.push(pid);
    }
    const parentIds: number[] = [];
    const seen = new Set<number>();
    for (const id of current) {
      const node = byId.get(id);
      if (node && node.parentId > 0 && !seen.has(node.parentId)) {
        seen.add(node.parentId);
        parentIds.push(node.parentId);
      }
    }
    if (parentIds.length > 0) {
      setSelection(parentIds, { expandParents: true, scrollIntoView: true, syncHost: true });
    }
    return parentIds;
  }

  function invertSelection(): number[] {
    if (destroyed) return [];
    const tree = getTreeEl(host);
    if (!tree) return [];
    const current = new Set<number>(host.getSelectedIds());
    if (current.size === 0) {
      const pid = host.getSelectedId();
      if (pid > 0) current.add(pid);
    }
    const { byId } = buildIndex();
    const visibleIds: number[] = [];
    const nonServiceIds: number[] = [];
    for (const row of getVisibleExpRows(tree)) {
      const rid = Number(row.dataset.expId || 0);
      if (rid <= 0) continue;
      visibleIds.push(rid);
      const node = byId.get(rid);
      if (rid >= 100 && (!node || node.parentId > 0)) {
        nonServiceIds.push(rid);
      }
    }
    const pool = nonServiceIds.length > 0 ? nonServiceIds : visibleIds;
    const inverted = pool.filter((id) => !current.has(id));
    setSelection(inverted, { scrollIntoView: false, expandParents: false, syncHost: true });
    return inverted;
  }

  function applySelectionClassesOnly(nextIds: Set<number>): void {
    const tree = getTreeEl(host);
    if (!tree) return;

    // Clear any previously selected live rows when selecting DataModel instances
    if (nextIds.size > 0) {
      tree.querySelectorAll<HTMLElement>(`.st-exp-row-live.${EXPLORER_SELECTED_CLASS}`).forEach((el) => {
        el.classList.remove(EXPLORER_SELECTED_CLASS);
        el.setAttribute('aria-selected', 'false');
        const key = rowKeyOfEl(el);
        const entry = rowCache.get(key);
        if (entry) entry.spec = { ...entry.spec, selected: false };
      });
    }

    // Remove .is-selected only from rows leaving selection
    for (const prevId of Array.from(domSelectedIds)) {
      if (!nextIds.has(prevId)) {
        const entry = rowCache.get(`exp:${prevId}`);
        const el = entry?.el || findRowById(tree, prevId);
        if (el) {
          el.classList.remove(EXPLORER_SELECTED_CLASS);
          el.setAttribute('aria-selected', 'false');
        }
        if (entry) entry.spec = { ...entry.spec, selected: false };
        domSelectedIds.delete(prevId);
      }
    }

    // Also clear any untracked .is-selected rows (e.g. if studio-wasm-ui.ts rendered directly)
    tree.querySelectorAll<HTMLElement>(`.${EXPLORER_ROW_CLASS}.${EXPLORER_SELECTED_CLASS}[data-exp-id]`).forEach((el) => {
      const rid = Number(el.dataset.expId || 0);
      if (!nextIds.has(rid)) {
        el.classList.remove(EXPLORER_SELECTED_CLASS);
        el.setAttribute('aria-selected', 'false');
        const entry = rowCache.get(`exp:${rid}`);
        if (entry) entry.spec = { ...entry.spec, selected: false };
      }
    });

    // Add .is-selected only to rows entering selection
    for (const nextId of nextIds) {
      const entry = rowCache.get(`exp:${nextId}`);
      const el = entry?.el || findRowById(tree, nextId);
      if (el) {
        if (!el.classList.contains(EXPLORER_SELECTED_CLASS)) {
          el.classList.add(EXPLORER_SELECTED_CLASS);
        }
        el.setAttribute('aria-selected', 'true');
      }
      if (entry) entry.spec = { ...entry.spec, selected: true };
      domSelectedIds.add(nextId);
    }
  }

  function setSelection(ids: number[], opts?: ExplorerSelectionOpts): void {
    if (destroyed) return;
    const cleanIds: number[] = [];
    const seen = new Set<number>();
    for (const raw of ids) {
      const n = Number(raw);
      if (Number.isFinite(n) && n > 0 && !seen.has(n)) {
        seen.add(n);
        cleanIds.push(n);
      }
    }

    const primaryId = cleanIds.length > 0 ? cleanIds[cleanIds.length - 1] : 0;
    const expandParents = opts?.expandParents ?? false;
    const scrollIntoView = opts?.scrollIntoView ?? false;
    const syncHost = opts?.syncHost ?? true;

    host.clearLiveSelection?.();

    const hostSel = host.getSelectedIds();
    hostSel.clear();
    for (const id of cleanIds) hostSel.add(id);

    if (primaryId > 0) {
      cursorId = primaryId;
      if (cleanIds.length === 1) anchorId = primaryId;
    } else {
      cursorId = 0;
      anchorId = 0;
    }

    const tree = getTreeEl(host);
    let expandedAny = false;
    if (expandParents && cleanIds.length > 0) {
      for (const id of cleanIds) {
        if (expandParentsOf(id)) expandedAny = true;
      }
    }

    // Only touch tree structure if a parent was expanded or a target row isn't mounted yet
    const missingRow = Boolean(tree && cleanIds.some((id) => !findRowById(tree, id)));
    if (expandedAny || missingRow) {
      render(false);
    } else {
      // Fast path: O(k) class toggle, zero DOM rebuild
      applySelectionClassesOnly(seen);
    }

    if (syncHost) {
      host.onSelectPrimary?.(primaryId, cleanIds);
      host.onRenderProperties?.();
      host.onRenderRibbon?.();
    }

    if (scrollIntoView && tree && primaryId > 0) {
      scrollRowIntoViewIfNeeded(tree, findRowById(tree, primaryId));
    }
  }

  function selectInstance(id: number, opts?: SelectExplorerInstanceOpts): void {
    const targetId = Number(id) || 0;
    setSelection(targetId > 0 ? [targetId] : [], {
      expandParents: opts?.expandParents ?? true,
      scrollIntoView: opts?.scrollIntoView ?? true,
      syncHost: opts?.syncHost ?? true,
    });
    if (opts?.focusTree) {
      const tree = getTreeEl(host);
      const doc = tree?.ownerDocument || (typeof document !== 'undefined' ? document : null);
      if (tree && doc && doc.activeElement !== tree) {
        tree.focus({ preventScroll: true });
      }
    }
  }

  function canDropSelectionOnto(targetParentId: number, dragIds?: readonly number[]): boolean {
    const ids = dragIds && dragIds.length > 0 ? dragIds : Array.from(host.getSelectedIds());
    if (ids.length === 0) {
      const pid = host.getSelectedId();
      if (pid > 0) return canReparentExplorerNodes(host.getNodes() || [], [pid], targetParentId);
      return false;
    }
    return canReparentExplorerNodes(host.getNodes() || [], ids, targetParentId);
  }
  function getVisibleIds(): number[] {
    const tree = getTreeEl(host);
    if (!tree) return [];
    const out: number[] = [];
    for (const row of getVisibleExpRows(tree)) {
      const id = Number(row.dataset.expId || 0);
      if (id > 0) out.push(id);
    }
    return out;
  }

  function focus(): void {
    const tree = getTreeEl(host);
    if (!tree) return;
    if (tree.tabIndex < 0) tree.tabIndex = 0;
    const doc = tree.ownerDocument || (typeof document !== 'undefined' ? document : null);
    if (!doc || doc.activeElement !== tree) {
      tree.focus({ preventScroll: true });
    }
  }

  function syncCursorFromMouse(id: number, opts?: { focusTree?: boolean; preserveAnchor?: boolean }): void {
    if (id > 0) {
      cursorId = id;
      if (!opts?.preserveAnchor || anchorId <= 0) {
        anchorId = id;
      }
    }
    if (opts?.focusTree !== false) {
      const tree = getTreeEl(host);
      const doc = tree?.ownerDocument || (typeof document !== 'undefined' ? document : null);
      if (tree && doc && doc.activeElement !== tree) {
        tree.focus({ preventScroll: true });
      }
    }
  }

  function getVisibleExpRows(tree: HTMLElement): HTMLElement[] {
    return Array.from(tree.querySelectorAll<HTMLElement>(`.${EXPLORER_ROW_CLASS}[data-exp-id]`));
  }

  function installKeyboardNav(): () => void {
    if (keyNavCleanup) {
      keyNavCleanup();
      keyNavCleanup = null;
    }
    if (destroyed) return () => {};
    const tree = getTreeEl(host);
    if (!tree) return () => {};
    if (tree.tabIndex < 0) tree.tabIndex = 0;
    const doc = tree.ownerDocument || document;
    ensureExplorerScopedStyles(doc);
    if (tree.getAttribute('role') !== 'tree') {
      tree.setAttribute('role', 'tree');
      tree.setAttribute('aria-multiselectable', 'true');
    }

    const hasLiveNav = Boolean(host.onSelectLivePart || host.onSelectLiveNode);
    const getNavRows = (): HTMLElement[] =>
      hasLiveNav
        ? Array.from(tree.querySelectorAll<HTMLElement>(`.${EXPLORER_ROW_CLASS}`))
        : getVisibleExpRows(tree);

    const onKeyDown = (ev: KeyboardEvent) => {
      if (!ev.key || ev.isComposing || ev.keyCode === 229 || ev.key === 'Process' || ev.key === 'Dead') return;
      // Do not hijack typing inside an inline rename input
      const target = asElement(ev.target);
      if (
        target &&
        (target.tagName === 'INPUT' ||
          target.tagName === 'TEXTAREA' ||
          target.isContentEditable ||
          target.getAttribute?.('role') === 'textbox')
      ) {
        return;
      }

      const rows = getNavRows();
      if (rows.length === 0) return;

      const liveSel = host.getLiveSelection?.() ?? { livePartId: null, liveNodeKey: null };
      const activeId = liveSel.livePartId === null && liveSel.liveNodeKey === null ? cursorId || host.getSelectedId() || 0 : 0;
      const curIdx =
        liveSel.livePartId !== null
          ? rows.findIndex((r) => Number(r.dataset.livePartId || 0) === liveSel.livePartId)
          : liveSel.liveNodeKey !== null
            ? rows.findIndex((r) => r.dataset.liveNode === liveSel.liveNodeKey)
            : rows.findIndex((r) => Number(r.dataset.expId || 0) === activeId);

      const moveToIndex = (nextIdx: number, extendRange: boolean) => {
        const clamped = Math.max(0, Math.min(rows.length - 1, nextIdx));
        const nextRow = rows[clamped];
        if (!nextRow) return;
        const nextId = Number(nextRow.dataset.expId || 0);
        if (nextId <= 0) {
          if (nextRow.dataset.livePartId && host.onSelectLivePart) {
            host.onSelectLivePart(Number(nextRow.dataset.livePartId));
            scrollRowIntoViewIfNeeded(tree, nextRow);
          } else if (nextRow.dataset.liveNode && host.onSelectLiveNode) {
            host.onSelectLiveNode(nextRow.dataset.liveNode);
            scrollRowIntoViewIfNeeded(tree, nextRow);
          }
          return;
        }

        if (extendRange) {
          const baseAnchor = anchorId || activeId || nextId;
          const aIdx = rows.findIndex((r) => Number(r.dataset.expId) === baseAnchor);
          const startIdx = aIdx >= 0 ? aIdx : clamped;
          const step = startIdx <= clamped ? 1 : -1;
          const rangeIds: number[] = [];
          for (let i = startIdx; step > 0 ? i <= clamped : i >= clamped; i += step) {
            const rid = Number(rows[i].dataset.expId || 0);
            if (rid > 0) rangeIds.push(rid);
          }
          anchorId = baseAnchor;
          cursorId = nextId;
          setSelection(rangeIds, { scrollIntoView: true, expandParents: false, syncHost: true });
        } else {
          anchorId = nextId;
          cursorId = nextId;
          setSelection([nextId], { scrollIntoView: true, expandParents: false, syncHost: true });
        }
      };

      const setSubtreeExpanded = (rootId: number, expand: boolean) => {
        setSubtreeExpandedState(rootId, expand);
      };

      if ((ev.ctrlKey || ev.metaKey) && !ev.altKey && (ev.key.toLowerCase() === 'f' || (ev.shiftKey && ev.key.toLowerCase() === 'x'))) {
        const filterEl = host.filterInputEl || (doc?.getElementById('st-explorer-filter') as HTMLInputElement | null);
        if (filterEl) {
          ev.preventDefault();
          ev.stopPropagation();
          filterEl.focus();
          filterEl.select?.();
          return;
        }
      }

      if ((ev.ctrlKey || ev.metaKey) && !ev.altKey && ev.key.toLowerCase() === 'a') {
        ev.preventDefault();
        ev.stopPropagation();
        const allIds: number[] = [];
        for (const r of rows) {
          const rid = Number(r.dataset.expId || 0);
          if (rid > 0) allIds.push(rid);
        }
        if (allIds.length > 0) {
          setSelection(allIds, { scrollIntoView: false, expandParents: false, syncHost: true });
        }
        return;
      }

      if (ev.key === 'Escape') {
        ev.preventDefault();
        ev.stopPropagation();
        if (typeaheadBuf) {
          typeaheadBuf = '';
          if (typeaheadTimer !== null) {
            globalThis.clearTimeout(typeaheadTimer);
            typeaheadTimer = null;
          }
        } else if (host.getSelectedIds().size > 0 || host.getSelectedId() > 0) {
          cursorId = 0;
          anchorId = 0;
          setSelection([], { scrollIntoView: false, expandParents: false, syncHost: true });
        }
        return;
      }

      if (ev.key === 'ArrowDown') {
        ev.preventDefault();
        ev.stopPropagation();
        moveToIndex(curIdx < 0 ? 0 : curIdx + 1, ev.shiftKey);
        return;
      }

      if (ev.key === 'ArrowUp') {
        ev.preventDefault();
        ev.stopPropagation();
        moveToIndex(curIdx < 0 ? rows.length - 1 : curIdx - 1, ev.shiftKey);
        return;
      }

      if (ev.key === 'Home') {
        ev.preventDefault();
        ev.stopPropagation();
        moveToIndex(0, ev.shiftKey);
        return;
      }

      if (ev.key === 'End') {
        ev.preventDefault();
        ev.stopPropagation();
        moveToIndex(rows.length - 1, ev.shiftKey);
        return;
      }

      if (ev.key === 'PageDown' || ev.key === 'PageUp') {
        ev.preventDefault();
        ev.stopPropagation();
        const pageStep = Math.max(1, Math.floor((tree.clientHeight || 200) / EXPLORER_ROW_HEIGHT_PX) - 1);
        const delta = ev.key === 'PageDown' ? pageStep : -pageStep;
        const baseIdx = curIdx < 0 ? (ev.key === 'PageDown' ? 0 : rows.length - 1) : curIdx;
        moveToIndex(baseIdx + delta, ev.shiftKey);
        return;
      }

      if (ev.key === 'ArrowRight' && curIdx >= 0 && activeId === 0 && liveSel.liveNodeKey) {
        ev.preventDefault();
        ev.stopPropagation();
        const expandedLive = host.getExpandedLiveNodes?.();
        const curRow = rows[curIdx];
        const hasTwisty = Boolean(curRow?.querySelector('.st-exp-twisty-img'));
        if (hasTwisty && expandedLive && !expandedLive.has(liveSel.liveNodeKey)) {
          expandedLive.add(liveSel.liveNodeKey);
          host.onToggleLiveNode?.(liveSel.liveNodeKey, true);
          render(false);
        } else if (curIdx + 1 < rows.length) {
          const curDepth = Number(curRow.dataset.depth || 0);
          const nextDepth = Number(rows[curIdx + 1].dataset.depth || 0);
          if (nextDepth > curDepth) moveToIndex(curIdx + 1, false);
        }
        return;
      }

      if (ev.key === 'ArrowLeft' && curIdx >= 0 && activeId === 0 && (liveSel.liveNodeKey || liveSel.livePartId !== null)) {
        ev.preventDefault();
        ev.stopPropagation();
        const expandedLive = host.getExpandedLiveNodes?.();
        const curRow = rows[curIdx];
        const curDepth = Number(curRow.dataset.depth || 0);
        const hasVisibleChild =
          curIdx + 1 < rows.length && Number(rows[curIdx + 1].dataset.depth || 0) > curDepth;
        if (liveSel.liveNodeKey && expandedLive?.has(liveSel.liveNodeKey) && hasVisibleChild) {
          expandedLive.delete(liveSel.liveNodeKey);
          host.onToggleLiveNode?.(liveSel.liveNodeKey, false);
          render(false);
        } else {
          for (let i = curIdx - 1; i >= 0; i--) {
            if (Number(rows[i].dataset.depth || 0) < curDepth) {
              moveToIndex(i, false);
              break;
            }
          }
        }
        return;
      }

      if (ev.key === 'ArrowRight' && activeId > 0 && curIdx >= 0) {
        ev.preventDefault();
        ev.stopPropagation();
        if (ev.altKey) {
          setSubtreeExpanded(activeId, true);
          return;
        }
        const { byId, byParent } = buildIndex();
        const expanded = host.getExpandedNodes();
        const kids = (byParent.get(activeId) || []).filter((k) => !host.shouldHideNode?.(k));
        const activeNode = byId.get(activeId);
        const extras = activeNode ? host.getLiveExtrasFor?.(activeNode) || [] : [];
        if (kids.length > 0 || extras.length > 0) {
          const rawQuery = (host.getFilterQuery?.() ?? host.filterInputEl?.value ?? '').trim();
          if (!rawQuery && !expanded.has(activeId)) {
            expanded.add(activeId);
            host.onExpandChanged?.(activeId, true);
            updateSubtree(activeId);
          } else if (curIdx >= 0 && curIdx + 1 < rows.length) {
            const curDepth = Number(rows[curIdx].dataset.depth || 0);
            const nextDepth = Number(rows[curIdx + 1].dataset.depth || 0);
            if (nextDepth > curDepth) {
              // Already expanded: move focus/selection to first visible child
              moveToIndex(curIdx + 1, false);
            }
          }
        }
        return;
      }

      if (ev.key === 'ArrowLeft' && activeId > 0 && curIdx >= 0) {
        ev.preventDefault();
        ev.stopPropagation();
        if (ev.altKey) {
          setSubtreeExpanded(activeId, false);
          return;
        }
        const { byId } = buildIndex();
        const expanded = host.getExpandedNodes();
        const rawQuery = (host.getFilterQuery?.() ?? host.filterInputEl?.value ?? '').trim();
        const hasVisibleChild =
          curIdx >= 0 &&
          curIdx + 1 < rows.length &&
          Number(rows[curIdx + 1].dataset.depth || 0) > Number(rows[curIdx].dataset.depth || 0);
        if (!rawQuery && expanded.has(activeId) && hasVisibleChild) {
          expanded.delete(activeId);
          host.onExpandChanged?.(activeId, false);
          updateSubtree(activeId);
        } else {
          // Already collapsed, filtered, or leaf: jump to parent row
          const node = byId.get(activeId);
          if (node && node.parentId > 0) {
            const parentIdx = rows.findIndex((r) => Number(r.dataset.expId) === node.parentId);
            if (parentIdx >= 0) {
              moveToIndex(parentIdx, false);
            }
          }
        }
        return;
      }

      if ((ev.key === 'ContextMenu' || (ev.shiftKey && ev.key === 'F10')) && curIdx >= 0 && rows[curIdx]) {
        ev.preventDefault();
        ev.stopPropagation();
        const row = rows[curIdx];
        const rect = row.getBoundingClientRect();
        row.dispatchEvent(
          new MouseEvent('contextmenu', {
            bubbles: true,
            cancelable: true,
            clientX: Math.round(rect.left + Math.min(48, rect.width / 2)),
            clientY: Math.round(rect.top + rect.height / 2),
            button: 2,
          }),
        );
        return;
      }

      if (ev.key === '*' && !ev.ctrlKey && !ev.metaKey && !ev.altKey && !typeaheadBuf && activeId > 0 && curIdx >= 0) {
        ev.preventDefault();
        ev.stopPropagation();
        setSubtreeExpanded(activeId, true);
        return;
      }

      if (ev.key === 'Enter' && activeId > 0 && curIdx >= 0) {
        ev.preventDefault();
        ev.stopPropagation();
        host.onActivateNode?.(activeId);
        return;
      }

      if (ev.key === 'F2' && activeId >= 100 && curIdx >= 0) {
        const activeNode = host.getNodes().find((n) => n.id === activeId);
        if (activeNode && !isExplorerNodeProtected(activeNode)) {
          ev.preventDefault();
          ev.stopPropagation();
          host.onBeginRename?.(activeId);
        }
        return;
      }

      if (ev.key === 'Delete' || ev.key === 'Backspace') {
        const hasLivePart = (host.getLiveSelection?.()?.livePartId ?? null) !== null;
        const hasSel = activeId > 0 || host.getSelectedIds().size > 0 || hasLivePart;
        if (hasSel) {
          ev.preventDefault();
          ev.stopPropagation();
          host.onDeleteSelected?.();
        }
        return;
      }

      // Type-to-search (printable single character, no Ctrl/Meta/Alt; ignore leading Space)
      if (ev.key.length === 1 && !ev.ctrlKey && !ev.metaKey && !ev.altKey && (ev.key !== ' ' || typeaheadBuf.length > 0)) {
        const ch = ev.key.toLowerCase();
        if (typeaheadTimer !== null) globalThis.clearTimeout(typeaheadTimer);
        const repeatedSingle = typeaheadBuf.length === 1 && typeaheadBuf === ch;
        typeaheadBuf = repeatedSingle ? ch : typeaheadBuf + ch;
        typeaheadTimer = globalThis.setTimeout(() => {
          typeaheadBuf = '';
          typeaheadTimer = null;
        }, 700) as unknown as number;

        const startIdx = repeatedSingle ? (curIdx + 1) % rows.length : Math.max(0, curIdx);
        let matchIdx = -1;
        // Prefer prefix match first
        for (let offset = 0; offset < rows.length; offset++) {
          const i = (startIdx + offset) % rows.length;
          const label = (rows[i].querySelector('.st-exp-name')?.textContent || '').trim().toLowerCase();
          if (label.startsWith(typeaheadBuf)) {
            matchIdx = i;
            break;
          }
        }
        // Fallback to substring match
        if (matchIdx < 0 && typeaheadBuf.length > 1) {
          for (let offset = 0; offset < rows.length; offset++) {
            const i = (startIdx + offset) % rows.length;
            const label = (rows[i].querySelector('.st-exp-name')?.textContent || '').trim().toLowerCase();
            if (label.includes(typeaheadBuf)) {
              matchIdx = i;
              break;
            }
          }
        }
        if (matchIdx >= 0) {
          ev.preventDefault();
          ev.stopPropagation();
          moveToIndex(matchIdx, false);
        }
      }
    };

    const onMouseDown = (ev: MouseEvent) => {
      const targetEl = asElement(ev.target);
      const row = targetEl?.closest(`.${EXPLORER_ROW_CLASS}`) as HTMLElement | null;
      if (!row) return;
      // Middle-click on an Explorer row suppresses autoscroll and never triggers a tree re-render.
      if (ev.button === 1) {
        ev.preventDefault();
        return;
      }
      if (ev.button === 0) {
        // Toggling a twisty, clicking Insert (+), or clicking an inline rename input does not move selection cursor.
        if (targetEl?.closest('.st-exp-twisty, .st-exp-add-btn, .st-exp-rename-input')) {
          return;
        }
        const id = Number(row.dataset.expId || 0);
        if (id > 0) {
          syncCursorFromMouse(id, { focusTree: true, preserveAnchor: ev.shiftKey });
        } else if (row.dataset.livePartId || row.dataset.liveNode) {
          if (doc && doc.activeElement !== tree) {
            tree.focus({ preventScroll: true });
          }
          if (row.dataset.livePartId) {
            host.onSelectLivePart?.(Number(row.dataset.livePartId));
          } else if (row.dataset.liveNode) {
            host.onSelectLiveNode?.(row.dataset.liveNode);
          }
        }
      }
    };

    const onAuxClick = (ev: MouseEvent) => {
      if (ev.button !== 1) return;
      const row = asElement(ev.target)?.closest(`.${EXPLORER_ROW_CLASS}`) as HTMLElement | null;
      if (row) {
        ev.preventDefault();
        ev.stopPropagation();
      }
    };

    let lastInvalidDropEl: HTMLElement | null = null;
    const clearInvalidDrop = () => {
      if (lastInvalidDropEl) {
        lastInvalidDropEl.classList.remove(EXPLORER_DROP_INVALID_CLASS);
        lastInvalidDropEl = null;
      }
    };

    const onDragOver = (ev: DragEvent) => {
      const row = asElement(ev.target)?.closest(`.${EXPLORER_ROW_CLASS}[data-exp-id]`) as HTMLElement | null;
      if (!row) {
        clearInvalidDrop();
        return;
      }
      const targetId = Number(row.dataset.expId || 0);
      if (targetId <= 0) {
        clearInvalidDrop();
        return;
      }
      const hasDragSel = host.getSelectedIds().size > 0 || host.getSelectedId() > 0;
      if (hasDragSel && !canDropSelectionOnto(targetId)) {
        if (lastInvalidDropEl && lastInvalidDropEl !== row) {
          lastInvalidDropEl.classList.remove(EXPLORER_DROP_INVALID_CLASS);
        }
        row.classList.add(EXPLORER_DROP_INVALID_CLASS);
        lastInvalidDropEl = row;
        if (ev.dataTransfer) ev.dataTransfer.dropEffect = 'none';
      } else {
        clearInvalidDrop();
      }
    };

    const onDropCapture = (ev: DragEvent) => {
      clearInvalidDrop();
      const row = asElement(ev.target)?.closest(`.${EXPLORER_ROW_CLASS}[data-exp-id]`) as HTMLElement | null;
      if (!row) return;
      const targetId = Number(row.dataset.expId || 0);
      if (targetId <= 0) return;
      const hasDragSel = host.getSelectedIds().size > 0 || host.getSelectedId() > 0;
      if (hasDragSel && !canDropSelectionOnto(targetId)) {
        ev.preventDefault();
        ev.stopPropagation();
      }
    };

    const filterEl = host.filterInputEl || (doc?.getElementById('st-explorer-filter') as HTMLInputElement | null);
    const onFilterKeyDown = (ev: KeyboardEvent) => {
      if (!filterEl || !ev.key || ev.isComposing || ev.keyCode === 229 || ev.key === 'Process' || ev.key === 'Dead') return;
      if (ev.key === 'Escape') {
        ev.preventDefault();
        ev.stopPropagation();
        if (filterEl.value) {
          filterEl.value = '';
          filterEl.dispatchEvent(new Event('input', { bubbles: true }));
        } else {
          tree.focus({ preventScroll: true });
        }
        return;
      }
      if (ev.key === 'ArrowDown' || ev.key === 'Enter') {
        const rows = getVisibleExpRows(tree);
        if (rows.length > 0) {
          ev.preventDefault();
          ev.stopPropagation();
          const targetRow =
            rows.find((r) => !r.classList.contains(EXPLORER_FILTER_ANCESTOR_CLASS)) || rows[0];
          const targetId = Number(targetRow.dataset.expId || 0);
          tree.focus({ preventScroll: true });
          if (targetId > 0) {
            anchorId = targetId;
            cursorId = targetId;
            setSelection([targetId], { scrollIntoView: true, expandParents: false, syncHost: true });
          }
        }
      }
    };

    tree.addEventListener('keydown', onKeyDown);
    tree.addEventListener('mousedown', onMouseDown);
    tree.addEventListener('auxclick', onAuxClick);
    tree.addEventListener('dragover', onDragOver);
    tree.addEventListener('dragleave', clearInvalidDrop);
    tree.addEventListener('drop', onDropCapture, true);
    tree.addEventListener('dragend', clearInvalidDrop);
    filterEl?.addEventListener('keydown', onFilterKeyDown);
    keyNavCleanup = () => {
      clearInvalidDrop();
      tree.removeEventListener('keydown', onKeyDown);
      tree.removeEventListener('mousedown', onMouseDown);
      tree.removeEventListener('auxclick', onAuxClick);
      tree.removeEventListener('dragover', onDragOver);
      tree.removeEventListener('dragleave', clearInvalidDrop);
      tree.removeEventListener('drop', onDropCapture, true);
      tree.removeEventListener('dragend', clearInvalidDrop);
      filterEl?.removeEventListener('keydown', onFilterKeyDown);
      if (typeaheadTimer !== null) {
        globalThis.clearTimeout(typeaheadTimer);
        typeaheadTimer = null;
      }
    };
    return keyNavCleanup;
  }

  const controller: StudioExplorerController = {
    render,
    updateSubtree,
    updateRowName,
    setSelection,
    selectInstance,
    expandParentsOf,
    expandSubtree,
    collapseSubtree,
    expandAll,
    collapseAll,
    selectChildren,
    selectParent,
    invertSelection,
    canDropSelectionOnto,
    getVisibleIds,
    focus,
    syncCursorFromMouse,
    installKeyboardNav,
    getStats: () => ({ ...lastStats }),
    destroy() {
      if (destroyed) return;
      destroyed = true;
      if (keyNavCleanup) {
        keyNavCleanup();
        keyNavCleanup = null;
      }
      rowCache.clear();
      domSelectedIds.clear();
      if (activeController === controller) {
        activeController = null;
        activeHost = null;
      }
    },
  };
  return controller;
}

// ---- Module-level singleton helpers (work both bound to host and standalone on DOM) ----

let activeController: StudioExplorerController | null = null;
let activeHost: StudioExplorerHost | null = null;

export function bindExplorerHost(host: StudioExplorerHost): StudioExplorerController {
  if (activeController) {
    activeController.destroy();
  }
  activeHost = host;
  activeController = createStudioExplorerController(host);
  return activeController;
}

export function getExplorerController(): StudioExplorerController | null {
  return activeController;
}

export function selectExplorerInstance(id: number, opts?: SelectExplorerInstanceOpts): void {
  const targetId = Number(id) || 0;
  if (activeController) {
    activeController.selectInstance(targetId, opts);
    return;
  }

  // Standalone DOM fallback when studio-wasm-ui.ts hasn't called bindExplorerHost yet
  const tree = getTreeEl(null);
  if (!tree) return;

  tree.querySelectorAll<HTMLElement>(`.${EXPLORER_ROW_CLASS}.${EXPLORER_SELECTED_CLASS}`).forEach((el) => {
    const rid = Number(el.dataset.expId || el.dataset.explorerId || 0);
    if (rid !== targetId) {
      el.classList.remove(EXPLORER_SELECTED_CLASS);
      el.setAttribute('aria-selected', 'false');
    }
  });

  if (targetId > 0) {
    const row = findRowById(tree, targetId);
    if (row) {
      row.classList.add(EXPLORER_SELECTED_CLASS);
      row.setAttribute('aria-selected', 'true');
      if (opts?.scrollIntoView !== false) {
        scrollRowIntoViewIfNeeded(tree, row);
      }
    }
  }

  if (opts?.focusTree && typeof document !== 'undefined' && document.activeElement !== tree) {
    if (tree.tabIndex < 0) tree.tabIndex = 0;
    tree.focus({ preventScroll: true });
  }

  const propsEl = getPropsEl(null);
  const detail = { ids: targetId > 0 ? [targetId] : [], primaryId: targetId };
  propsEl?.dispatchEvent(new CustomEvent('studio:explorer-selection', { detail, bubbles: true }));
  if (typeof window !== 'undefined') {
    window.dispatchEvent(new CustomEvent('studio:explorer-selection', { detail }));
  }
}

export function explorerSetSelection(ids: number[], opts?: ExplorerSelectionOpts): void {
  if (activeController) {
    activeController.setSelection(ids, opts);
    return;
  }

  const tree = getTreeEl(null);
  if (!tree) return;
  const clean = new Set<number>();
  let primaryId = 0;
  for (const raw of ids) {
    const n = Number(raw);
    if (Number.isFinite(n) && n > 0) {
      clean.add(n);
      primaryId = n;
    }
  }

  tree.querySelectorAll<HTMLElement>(`.${EXPLORER_ROW_CLASS}.${EXPLORER_SELECTED_CLASS}`).forEach((el) => {
    const rid = Number(el.dataset.expId || el.dataset.explorerId || 0);
    if (!clean.has(rid)) {
      el.classList.remove(EXPLORER_SELECTED_CLASS);
      el.setAttribute('aria-selected', 'false');
    }
  });

  for (const id of clean) {
    const row = findRowById(tree, id);
    if (row) {
      row.classList.add(EXPLORER_SELECTED_CLASS);
      row.setAttribute('aria-selected', 'true');
    }
  }

  if (opts?.scrollIntoView && primaryId > 0) {
    scrollRowIntoViewIfNeeded(tree, findRowById(tree, primaryId));
  }

  const propsEl = getPropsEl(null);
  const detail = { ids: Array.from(clean), primaryId };
  propsEl?.dispatchEvent(new CustomEvent('studio:explorer-selection', { detail, bubbles: true }));
  if (typeof window !== 'undefined') {
    window.dispatchEvent(new CustomEvent('studio:explorer-selection', { detail }));
  }
}

export function explorerRefresh(opts?: ExplorerRefreshOpts): void {
  if (activeController) {
    if (opts?.parentId !== undefined) {
      activeController.updateSubtree(opts.parentId);
    } else {
      activeController.render(Boolean(opts?.force));
    }
    activeHost?.onRenderProperties?.();
    return;
  }

  const tree = getTreeEl(null);
  tree?.dispatchEvent(new CustomEvent('studio:explorer-refresh', { detail: opts || {}, bubbles: true }));
  if (typeof window !== 'undefined') {
    window.dispatchEvent(new CustomEvent('studio:explorer-refresh', { detail: opts || {} }));
  }
}
