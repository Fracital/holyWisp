export type NextGenTheme = 'dark' | 'light';

const BASE = '/studio-icons/nextgen';

type IconCategory = 'ribbon/medium' | 'ribbon/standard' | 'clipboard' | 'widgets' | 'nav' | 'utility';

interface IconTarget {
  cat: IconCategory;
  name: string;
}

const rMed = (name: string): IconTarget => ({ cat: 'ribbon/medium', name });
const rStd = (name: string): IconTarget => ({ cat: 'ribbon/standard', name });
const wdg = (name: string): IconTarget => ({ cat: 'widgets', name });
const nav = (name: string): IconTarget => ({ cat: 'nav', name });
const clip = (name: string): IconTarget => ({ cat: 'clipboard', name });
const util = (name: string): IconTarget => ({ cat: 'utility', name });

function buildPath(target: IconTarget, theme: NextGenTheme): string {
  if (target.cat === 'ribbon/medium') {
    return `${BASE}/ribbon/${theme}/medium/${target.name}.png`;
  }
  if (target.cat === 'ribbon/standard') {
    return `${BASE}/ribbon/${theme}/standard/${target.name}.png`;
  }
  return `${BASE}/${target.cat}/${theme}/${target.name}.png`;
}

const RIBBON_MEDIUM_SET: ReadonlySet<string> = new Set([
  'Geometric', 'Physical', 'Ribbon3DImport', 'RibbonAI', 'RibbonAccessory',
  'RibbonAdGUI', 'RibbonAdPlacementManager', 'RibbonAddTools', 'RibbonAlignOrientation',
  'RibbonAlignPosition', 'RibbonAlignTool', 'RibbonAnalysis', 'RibbonAnchor',
  'RibbonAnchorTool', 'RibbonAngularVelocity', 'RibbonAnimation', 'RibbonAnimationConstraint',
  'RibbonAssetManager', 'RibbonAttachment', 'RibbonAvatarSettings', 'RibbonBack',
  'RibbonBallSocketConstraint', 'RibbonBillboardGUI', 'RibbonBone', 'RibbonBreakpoints',
  'RibbonCallStack', 'RibbonCanvasGroup', 'RibbonCharacter', 'RibbonCodeSnippet',
  'RibbonColor', 'RibbonCommand', 'RibbonCylindricalConstraint', 'RibbonEditPivot',
  'RibbonEffect_Beam', 'RibbonEffect_Explosion', 'RibbonEffect_Fire', 'RibbonEffect_Highlight',
  'RibbonEffect_ParticleEmitter', 'RibbonEffect_PointLight', 'RibbonEffect_Smoke',
  'RibbonEffect_Sparkles', 'RibbonEffect_SpotLight', 'RibbonEffect_SurfaceLight',
  'RibbonEffect_Trail', 'RibbonExplorer', 'RibbonFind', 'RibbonFindAll', 'RibbonFindNext',
  'RibbonFindPrevious', 'RibbonFormatDocument', 'RibbonFormatSelection', 'RibbonFrame',
  'RibbonFwd', 'RibbonGUI', 'RibbonGeometric', 'RibbonGoToLine', 'RibbonGroup',
  'RibbonGroupAsAFolder', 'RibbonHingeConstraint', 'RibbonImageButton', 'RibbonImageLabel',
  'RibbonIntersectOperation', 'RibbonLayered', 'RibbonLineForce', 'RibbonLinearVelocity',
  'RibbonLocalScript', 'RibbonLock', 'RibbonLockTool', 'RibbonMaterial', 'RibbonModuleScript',
  'RibbonMove', 'RibbonMove_Physical', 'RibbonNegateOperation', 'RibbonNoCollisionConstraint',
  'RibbonOutput', 'RibbonPart', 'RibbonPart_CornerWedge', 'RibbonPart_Cylinder',
  'RibbonPart_Sphere', 'RibbonPart_Wedge', 'RibbonPerformance', 'RibbonPhysical',
  'RibbonPlaceholder', 'RibbonPlaneConstraint', 'RibbonPrismaticConstraint', 'RibbonProperties',
  'RibbonR6toR15', 'RibbonReactDevTools', 'RibbonRemapRig', 'RibbonResetPivot',
  'RibbonRigidConstraint', 'RibbonRodConstraint', 'RibbonRopeConstraint', 'RibbonRotate',
  'RibbonRotate_Physical', 'RibbonScale', 'RibbonScale_Physical', 'RibbonScript',
  'RibbonScrollingFrame', 'RibbonSelect', 'RibbonSelect_Physical', 'RibbonSeparateOperation',
  'RibbonSetup', 'RibbonSpringConstraint', 'RibbonStepInto', 'RibbonStepOut', 'RibbonStepOver',
  'RibbonStyleEditor', 'RibbonSurfaceGui', 'RibbonTerrain', 'RibbonTextBox', 'RibbonTextButton',
  'RibbonTextLabel', 'RibbonToolbox', 'RibbonTorque', 'RibbonTorsionSpringConstraint',
  'RibbonTransform', 'RibbonTransform_Physical', 'RibbonUIAspectRatioConstraint',
  'RibbonUICorner', 'RibbonUIFlexItem', 'RibbonUIGradient', 'RibbonUIGridLayout',
  'RibbonUIListLayout', 'RibbonUIPadding', 'RibbonUIPageLayout', 'RibbonUIScale',
  'RibbonUIShadow', 'RibbonUISizeConstraint', 'RibbonUIStroke', 'RibbonUITableLayout',
  'RibbonUITextSizeConstraint', 'RibbonUnionOperation', 'RibbonUniversalConstraint',
  'RibbonVectorForce', 'RibbonVideoFrame', 'RibbonViewportFrame', 'RibbonWatch',
  'RibbonWeldConstraint',
]);

const RIBBON_STANDARD_SET: ReadonlySet<string> = new Set([
  'AddCollaborator', 'AddCollaboratorInverse', 'ArrowDownAngle', 'ArrowDownOutline',
  'ArrowRightOutline', 'ArrowUpOutline', 'CheckboxCheckedDefault', 'CheckboxCheckedDisabled',
  'CheckboxMixDefault', 'CheckboxMixDisabled', 'CheckboxOffDefault', 'CheckboxOffDisabled',
  'CheckboxOffHover', 'Checkmark', 'DropDownArrowDown', 'DropDownArrowUp', 'MoveSpinbox',
  'RibbonAISmall', 'RibbonAddAnnotationSmall', 'RibbonAddClientSmall',
  'RibbonAddCollaboratorSmall', 'RibbonAddNoBorderSmall', 'RibbonAnnotationsSmall',
  'RibbonArrowDownAngleSmall', 'RibbonArrowDownSmall', 'RibbonArrowRightSmall',
  'RibbonArrowUpSmall', 'RibbonAssistantSmall', 'RibbonCheckBoxOffDisabledSmall',
  'RibbonCheckboxCheckedDefaultSmall', 'RibbonCheckboxCheckedDisabledSmall',
  'RibbonCheckboxMixDefaultSmall', 'RibbonCheckboxMixDisabledSmall',
  'RibbonCheckboxOffDefaultSmall', 'RibbonCheckboxOffHoverSmall', 'RibbonCheckmarkSmall',
  'RibbonChevronRightSmall', 'RibbonClientServerSmall', 'RibbonClientSmall',
  'RibbonConnectionDangerSmall', 'RibbonDeleteSmall', 'RibbonDropDownArrowDownSmall',
  'RibbonDropDownArrowUpSmall', 'RibbonExitGameSmall', 'RibbonExitTestSessionSmall',
  'RibbonJoinTeamTestSmall', 'RibbonLogoutSmall', 'RibbonMoreSmall', 'RibbonMoveSpinboxSmall',
  'RibbonNotificationMuteSmall', 'RibbonNotificationNewSmall', 'RibbonNotificationSmall',
  'RibbonPauseClientSmall', 'RibbonPauseServerSmall', 'RibbonPauseSmall',
  'RibbonPlaceholderSmall', 'RibbonPlayHereSmall', 'RibbonPlaySmall', 'RibbonPlayerSmall',
  'RibbonRadioButtonCheckedDefaultSmall', 'RibbonRadioButtonCheckedDisabledSmall',
  'RibbonRadioButtonUncheckedDefaultSmall', 'RibbonRadioButtonUncheckedDisabledSmall',
  'RibbonRadioButtonUncheckedHoverSmall', 'RibbonResumeClientSmall', 'RibbonResumeScriptsSmall',
  'RibbonResumeServerSmall', 'RibbonResumeSmall', 'RibbonRotateSpinboxSmall', 'RibbonRunSmall',
  'RibbonServerSmall', 'RibbonShareSmall', 'RibbonShieldCheckedSmall',
  'RibbonSpinboxControllerDownDefaultSmall', 'RibbonSpinboxControllerDownDisabledSmall',
  'RibbonSpinboxControllerDownHoverSmall', 'RibbonSpinboxControllerUpDefaultSmall',
  'RibbonSpinboxControllerUpDisabledSmall', 'RibbonSpinboxControllerUpHoverSmall',
  'RibbonStartServerAndClientSmall', 'RibbonStatus_GreenSmall', 'RibbonStatus_RedSmall',
  'RibbonStatus_YellowSmall', 'RibbonStepForwardClientSmall', 'RibbonStepForwardServerSmall',
  'RibbonStepForwardSmall', 'RibbonStepIntoSmall', 'RibbonStepOutSmall', 'RibbonStepOverSmall',
  'RibbonStopActiveSmall', 'RibbonStopInactiveSmall', 'RibbonTeamTestSmall',
  'RibbonUpdateSmall', 'RotateSpinbox', 'SpinboxControllerDownDefault',
  'SpinboxControllerDownDisabled', 'SpinboxControllerDownHover', 'SpinboxControllerUpDefault',
  'SpinboxControllerUpDisabled', 'SpinboxControllerUpHover',
]);

const WIDGET_SET: ReadonlySet<string> = new Set([
  'AccessoryFittingTool', 'ActivityHistory', 'AddAnnotation', 'AlignTool', 'AnimationEditor',
  'Annotations', 'AssetManager', 'Assistant', 'AvatarImporter', 'Breakpoints', 'CallStack',
  'Checked', 'CheckedDisabled', 'CollisionGroups', 'CommandBar', 'CompositorDebugger',
  'DeviceSafeArea', 'Draft', 'Explorer', 'GlobalWindControl', 'InsertObject', 'ManagePlugins',
  'ObjectBrowser', 'Output', 'Performance', 'PluginsFolder', 'Properties', 'RunScript',
  'ScriptAnalysis', 'ScriptPerformance', 'ScriptRecovery', 'StyleEditor', 'Subtract',
  'SubtractDisabled', 'TagEditor', 'TeamCreate', 'TerrainEditor', 'Toolbox', 'Unchecked',
  'UncheckedDisabled', 'VisualizationModes', 'Watch',
]);

const CLASS_SET: ReadonlySet<string> = new Set([
  'Accessory', 'Actor', 'AdGui', 'AdPortal', 'AirController', 'AlignOrientation',
  'AlignPosition', 'AngularVelocity', 'Animation', 'AnimationConstraint', 'AnimationController',
  'AnimationFromVideoCreatorService', 'Animator', 'ArcHandles', 'Atmosphere', 'Attachment',
  'AudioAnalyzer', 'AudioChannelMixer', 'AudioChannelSplitter', 'AudioChorus',
  'AudioCompressor', 'AudioDeviceInput', 'AudioDeviceOutput', 'AudioDistortion', 'AudioEcho',
  'AudioEmitter', 'AudioEqualizer', 'AudioFader', 'AudioFilter', 'AudioFlanger', 'AudioGate',
  'AudioLimiter', 'AudioListener', 'AudioPitchShifter', 'AudioPlayer', 'AudioRecorder',
  'AudioReverb', 'AudioSpeechToText', 'AudioTextToSpeech', 'AudioTremolo',
  'AudioWindSynthesizer', 'AuroraScript', 'AvatarEditorService', 'AvatarSettings', 'Backpack',
  'BallSocketConstraint', 'BasePlate', 'Beam', 'BillboardGui', 'BindableEvent',
  'BindableFunction', 'BlockMesh', 'BloomEffect', 'BlurEffect', 'BodyAngularVelocity',
  'BodyColors', 'BodyForce', 'BodyGyro', 'BodyPosition', 'BodyThrust', 'BodyVelocity', 'Bone',
  'BoolValue', 'BoxHandleAdornment', 'Breakpoint', 'BrickColorValue',
  'BubbleChatConfiguration', 'Buggaroo', 'CFrameValue', 'Camera', 'CanvasGroup',
  'ChannelTabsConfiguration', 'CharacterControllerManager', 'CharacterMesh', 'Chat',
  'ChatInputBarConfiguration', 'ChatWindowConfiguration', 'ChorusSoundEffect', 'Class',
  'Cleanup', 'ClickDetector', 'ClientReplicator', 'ClimbController', 'Clouds', 'Color',
  'ColorCorrectionEffect', 'CompressorSoundEffect', 'ConeHandleAdornment', 'Configuration',
  'Constant', 'Constructor', 'Controller', 'CoreGui', 'CornerWedgePart',
  'CylinderHandleAdornment', 'CylindricalConstraint', 'Decal', 'DepthOfFieldEffect', 'Dialog',
  'DialogChoice', 'DistortionSoundEffect', 'DragDetector', 'EchoSoundEffect', 'EditableImage',
  'EditableMesh', 'Enum', 'EnumMember', 'EqualizerSoundEffect', 'Event', 'Explosion',
  'FaceControls', 'Field', 'File', 'Fire', 'FlangeSoundEffect', 'Folder', 'ForceField',
  'Frame', 'Function', 'GameSettings', 'GeneratedFolder', 'GroundController', 'Handles',
  'HapticEffect', 'HapticService', 'HeightmapImporterService', 'Highlight', 'HingeConstraint',
  'Humanoid', 'HumanoidDescription', 'IKControl', 'ImageButton', 'ImageHandleAdornment',
  'ImageLabel', 'InputAction', 'InputActionLabel', 'InputBinding', 'InputContext', 'Interface',
  'IntersectOperation', 'Keyword', 'Lighting', 'LineForce', 'LineHandleAdornment',
  'LinearVelocity', 'LocalFile', 'LocalScript', 'LocalizationService', 'LocalizationTable',
  'MaterialService', 'MaterialVariant', 'MemoryStoreService', 'MeshPart', 'Meshparts',
  'MessagingService', 'Method', 'Model', 'Modelgroups', 'Module', 'ModuleScript', 'Motor6D',
  'NegateOperation', 'NetworkClient', 'NoCollisionConstraint', 'Operator', 'PackageLink',
  'Pants', 'Part', 'ParticleEmitter', 'Path2D', 'PathfindingLink', 'PathfindingModifier',
  'PathfindingService', 'PitchShiftSoundEffect', 'Place', 'Plane', 'PlaneConstraint', 'Player',
  'PlayerControlState', 'Players', 'PluginGuiService', 'PointLight', 'PrismaticConstraint',
  'ProceduralModel', 'Property', 'ProximityPrompt', 'PublishService', 'Reference',
  'RemoteEvent', 'RemoteFunction', 'RenderingTest', 'ReplicatedFirst',
  'ReplicatedScriptService', 'ReplicatedStorage', 'ReverbSoundEffect', 'RigidConstraint',
  'RobloxPluginGuiService', 'RocketPropulsion', 'RodConstraint', 'RopeConstraint', 'Rotate',
  'ScreenGui', 'Script', 'ScrollingFrame', 'Seat', 'Selected_Workspace', 'SelectionBox',
  'SelectionSphere', 'ServerScriptService', 'ServerStorage', 'Service', 'Shirt', 'ShirtGraphic',
  'SkinnedMeshPart', 'Sky', 'Smoke', 'Snap', 'Snippet', 'SocialService', 'Sound',
  'SoundEffect', 'SoundGroup', 'SoundService', 'Sparkles', 'SpawnLocation', 'SpecialMesh',
  'SphereHandleAdornment', 'SpotLight', 'SpringConstraint', 'StandalonePluginScripts',
  'StarterCharacterScripts', 'StarterGui', 'StarterPack', 'StarterPlayer',
  'StarterPlayerScripts', 'Struct', 'StyleDerive', 'StyleLink', 'StyleQuery', 'StyleRule',
  'StyleSheet', 'SunRaysEffect', 'SurfaceAppearance', 'SurfaceGui', 'SurfaceLight',
  'SurfaceSelection', 'SwimController', 'TaskScheduler', 'Team', 'Teams', 'Terrain',
  'TerrainDetail', 'TestService', 'TextBox', 'TextBoxService', 'TextButton', 'TextChannel',
  'TextChannelWindow', 'TextChatCommand', 'TextChatService', 'TextLabel', 'TextString',
  'Texture', 'Tool', 'Torque', 'TorsionSpringConstraint', 'Trail', 'TremoloSoundEffect',
  'TrussPart', 'TypeParameter', 'UGCValidationService', 'UIAspectRatioConstraint', 'UICorner',
  'UIDragDetector', 'UIFlexItem', 'UIGradient', 'UIGridLayout', 'UIListLayout', 'UIPadding',
  'UIPageLayout', 'UIScale', 'UIShadow', 'UISizeConstraint', 'UIStroke', 'UITableLayout',
  'UITextSizeConstraint', 'UnionOperation', 'Unit', 'UniversalConstraint',
  'UnreliableRemoteEvent', 'UpdateAvailable', 'UserService', 'VRService', 'Value', 'Variable',
  'VectorForce', 'VehicleSeat', 'VideoDisplay', 'VideoFrame', 'VideoPlayer', 'ViewportFrame',
  'VirtualUser', 'VoiceChannel', 'VoiceChatService', 'Voicechat', 'WedgePart', 'Weld',
  'WeldConstraint', 'Wire', 'WireframeHandleAdornment', 'Workspace', 'WorldModel',
  'WrapDeformer', 'WrapLayer', 'WrapTarget', 'WrapTextureTransfer',
]);

const CLASS_ALIASES: Readonly<Record<string, string>> = {
  Light: 'PointLight',
  BasePart: 'Part',
  PVInstance: 'Model',
  Constraint: 'WeldConstraint',
  GuiObject: 'Frame',
  LuaSourceContainer: 'Script',
  SoundEffectBase: 'SoundEffect',
  UILayout: 'UIListLayout',
  UIComponent: 'UICorner',
  UIBase: 'Frame',
};

const STARTPAGE_DARK_SET: ReadonlySet<string> = new Set([
  'Alert', 'Archive', 'ArchiveFilled', 'Bundle', 'CancelLarge', 'Experience',
  'ExperienceFilled', 'Experiences', 'Grid', 'Home', 'HomeFilled', 'Kebab', 'Lilst', 'List',
  'LockFilled', 'Recent', 'RecentFilled', 'Recents', 'RightChevron', 'Search',
  'SidebarCollapse', 'SidebarOpen', 'StudioLogo', 'Template', 'TemplateFill',
]);

const STARTPAGE_LIGHT_SET: ReadonlySet<string> = new Set([
  'Alert', 'Archive', 'CancelLarge', 'Experiences', 'Grid', 'Home', 'Kebab', 'List', 'Recents',
  'RightChevron', 'Search', 'StudioLogo', 'Template',
]);

const STARTPAGE_ACTIVE_MAP: Readonly<Record<string, string>> = {
  Home: 'HomeFilled',
  Archive: 'ArchiveFilled',
  Experience: 'ExperienceFilled',
  Experiences: 'ExperienceFilled',
  Recent: 'RecentFilled',
  Recents: 'RecentFilled',
  Template: 'TemplateFill',
};

const STARTPAGE_ALIASES: Readonly<Record<string, string>> = {
  home: 'Home',
  recent: 'Recent',
  recents: 'Recents',
  experience: 'Experience',
  experiences: 'Experiences',
  archive: 'Archive',
  template: 'Template',
  templates: 'Template',
  bundle: 'Bundle',
  alert: 'Alert',
  search: 'Search',
  grid: 'Grid',
  list: 'List',
  kebab: 'Kebab',
  more: 'Kebab',
  cancel: 'CancelLarge',
  cancellarge: 'CancelLarge',
  close: 'CancelLarge',
  lock: 'LockFilled',
  rightchevron: 'RightChevron',
  chevronright: 'RightChevron',
  sidebarcollapse: 'SidebarCollapse',
  sidebaropen: 'SidebarOpen',
  studiologo: 'StudioLogo',
  logo: 'StudioLogo',
};

const RIBBON_ICON_MAP: Readonly<Record<string, IconTarget>> = {
  // Next Gen transform & tools
  Select: rMed('RibbonSelect'),
  SelectPhysical: rMed('RibbonSelect_Physical'),
  Move: rMed('RibbonMove'),
  MovePhysical: rMed('RibbonMove_Physical'),
  Scale: rMed('RibbonScale'),
  ScalePhysical: rMed('RibbonScale_Physical'),
  Rotate: rMed('RibbonRotate'),
  RotatePhysical: rMed('RibbonRotate_Physical'),
  Transform: rMed('RibbonTransform'),
  TransformPhysical: rMed('RibbonTransform_Physical'),
  Geometric: rMed('RibbonGeometric'),
  Physical: rMed('RibbonPhysical'),

  // Insert & build
  Part: rMed('RibbonPart'),
  Block: rMed('RibbonPart'),
  Sphere: rMed('RibbonPart_Sphere'),
  Wedge: rMed('RibbonPart_Wedge'),
  CornerWedge: rMed('RibbonPart_CornerWedge'),
  Cylinder: rMed('RibbonPart_Cylinder'),
  Terrain: rMed('RibbonTerrain'),
  Character: rMed('RibbonCharacter'),
  Rig: rMed('RibbonCharacter'),
  GUI: rMed('RibbonGUI'),
  UI: rMed('RibbonGUI'),
  ScreenGui: rMed('RibbonGUI'),
  Frame: rMed('RibbonFrame'),
  ScrollingFrame: rMed('RibbonScrollingFrame'),
  TextLabel: rMed('RibbonTextLabel'),
  TextButton: rMed('RibbonTextButton'),
  TextBox: rMed('RibbonTextBox'),
  ImageLabel: rMed('RibbonImageLabel'),
  ImageButton: rMed('RibbonImageButton'),
  CanvasGroup: rMed('RibbonCanvasGroup'),
  BillboardGui: rMed('RibbonBillboardGUI'),
  SurfaceGui: rMed('RibbonSurfaceGui'),
  AdGui: rMed('RibbonAdGUI'),
  ViewportFrame: rMed('RibbonViewportFrame'),
  VideoFrame: rMed('RibbonVideoFrame'),
  Script: rMed('RibbonScript'),
  LocalScript: rMed('RibbonLocalScript'),
  ModuleScript: rMed('RibbonModuleScript'),
  MeshImporter: rMed('Ribbon3DImport'),
  Import3D: rMed('Ribbon3DImport'),
  Material: rMed('RibbonMaterial'),
  Color: rMed('RibbonColor'),
  Group: rMed('RibbonGroup'),
  GroupAsFolder: rMed('RibbonGroupAsAFolder'),
  Lock: rMed('RibbonLock'),
  LockTool: rMed('RibbonLockTool'),
  Anchor: rMed('RibbonAnchor'),
  AnchorTool: rMed('RibbonAnchorTool'),
  Accessory: rMed('RibbonAccessory'),
  LayeredClothing: rMed('RibbonLayered'),
  Animation: rMed('RibbonAnimation'),
  AvatarSettings: rMed('RibbonAvatarSettings'),
  R6toR15: rMed('RibbonR6toR15'),
  RemapRig: rMed('RibbonRemapRig'),
  StyleEditor: rMed('RibbonStyleEditor'),
  Setup: rMed('RibbonSetup'),
  AddTools: rMed('RibbonAddTools'),
  CodeSnippet: rMed('RibbonCodeSnippet'),

  // Dock widgets & panels
  Explorer: rMed('RibbonExplorer'),
  Properties: rMed('RibbonProperties'),
  Toolbox: rMed('RibbonToolbox'),
  AssetManager: rMed('RibbonAssetManager'),
  Output: rMed('RibbonOutput'),
  CommandBar: rMed('RibbonCommand'),
  Breakpoints: rMed('RibbonBreakpoints'),
  CallStack: rMed('RibbonCallStack'),
  Watch: rMed('RibbonWatch'),
  Performance: rMed('RibbonPerformance'),
  Analysis: rMed('RibbonAnalysis'),
  ScriptAnalysis: rMed('RibbonAnalysis'),
  ReactDevTools: rMed('RibbonReactDevTools'),

  // Pivot & align
  Pivot: rMed('RibbonEditPivot'),
  EditPivot: rMed('RibbonEditPivot'),
  ResetPivot: rMed('RibbonResetPivot'),
  Align: rMed('RibbonAlignTool'),
  AlignTool: rMed('RibbonAlignTool'),

  // Effects
  Effect: rMed('RibbonEffect_ParticleEmitter'),
  Beam: rMed('RibbonEffect_Beam'),
  Explosion: rMed('RibbonEffect_Explosion'),
  Fire: rMed('RibbonEffect_Fire'),
  Highlight: rMed('RibbonEffect_Highlight'),
  ParticleEmitter: rMed('RibbonEffect_ParticleEmitter'),
  PointLight: rMed('RibbonEffect_PointLight'),
  Smoke: rMed('RibbonEffect_Smoke'),
  Sparkles: rMed('RibbonEffect_Sparkles'),
  SpotLight: rMed('RibbonEffect_SpotLight'),
  SurfaceLight: rMed('RibbonEffect_SurfaceLight'),
  Trail: rMed('RibbonEffect_Trail'),

  // Attachments, constraints, forces
  Attachment: rMed('RibbonAttachment'),
  Bone: rMed('RibbonBone'),
  Constraint: rMed('RibbonSpringConstraint'),
  Weld: rMed('RibbonWeldConstraint'),
  WeldConstraint: rMed('RibbonWeldConstraint'),
  AlignOrientation: rMed('RibbonAlignOrientation'),
  AlignPosition: rMed('RibbonAlignPosition'),
  AngularVelocity: rMed('RibbonAngularVelocity'),
  AnimationConstraint: rMed('RibbonAnimationConstraint'),
  BallSocketConstraint: rMed('RibbonBallSocketConstraint'),
  CylindricalConstraint: rMed('RibbonCylindricalConstraint'),
  HingeConstraint: rMed('RibbonHingeConstraint'),
  LineForce: rMed('RibbonLineForce'),
  LinearVelocity: rMed('RibbonLinearVelocity'),
  NoCollisionConstraint: rMed('RibbonNoCollisionConstraint'),
  PlaneConstraint: rMed('RibbonPlaneConstraint'),
  PrismaticConstraint: rMed('RibbonPrismaticConstraint'),
  RigidConstraint: rMed('RibbonRigidConstraint'),
  RodConstraint: rMed('RibbonRodConstraint'),
  RopeConstraint: rMed('RibbonRopeConstraint'),
  SpringConstraint: rMed('RibbonSpringConstraint'),
  Torque: rMed('RibbonTorque'),
  TorsionSpringConstraint: rMed('RibbonTorsionSpringConstraint'),
  UniversalConstraint: rMed('RibbonUniversalConstraint'),
  VectorForce: rMed('RibbonVectorForce'),

  // CSG
  Union: rMed('RibbonUnionOperation'),
  Intersect: rMed('RibbonIntersectOperation'),
  Separate: rMed('RibbonSeparateOperation'),
  Negate: rMed('RibbonNegateOperation'),

  // Script & navigation
  Find: rMed('RibbonFind'),
  FindAll: rMed('RibbonFindAll'),
  FindNext: rMed('RibbonFindNext'),
  FindPrevious: rMed('RibbonFindPrevious'),
  Format: rMed('RibbonFormatDocument'),
  FormatDocument: rMed('RibbonFormatDocument'),
  FormatSelection: rMed('RibbonFormatSelection'),
  Line: rMed('RibbonGoToLine'),
  GoToLine: rMed('RibbonGoToLine'),
  StepInto: rMed('RibbonStepInto'),
  StepOut: rMed('RibbonStepOut'),
  StepOver: rMed('RibbonStepOver'),
  Back: rMed('RibbonBack'),
  Forward: rMed('RibbonFwd'),
  Fwd: rMed('RibbonFwd'),

  // Play / test / collaborate / shell (standard ribbon icons)
  Play: rStd('RibbonPlaySmall'),
  PlayHere: rStd('RibbonPlayHereSmall'),
  Run: rStd('RibbonRunSmall'),
  Pause: rStd('RibbonPauseSmall'),
  PauseClient: rStd('RibbonPauseClientSmall'),
  PauseServer: rStd('RibbonPauseServerSmall'),
  Resume: rStd('RibbonResumeSmall'),
  ResumeClient: rStd('RibbonResumeClientSmall'),
  ResumeServer: rStd('RibbonResumeServerSmall'),
  ResumeScripts: rStd('RibbonResumeScriptsSmall'),
  Stop: rStd('RibbonStopActiveSmall'),
  StopInactive: rStd('RibbonStopInactiveSmall'),
  ExitGame: rStd('RibbonExitGameSmall'),
  ExitTestSession: rStd('RibbonExitTestSessionSmall'),
  Server: rStd('RibbonServerSmall'),
  Client: rStd('RibbonClientSmall'),
  ClientServer: rStd('RibbonClientServerSmall'),
  StartServerAndClient: rStd('RibbonStartServerAndClientSmall'),
  AddClient: rStd('RibbonAddClientSmall'),
  TeamTest: rStd('RibbonTeamTestSmall'),
  JoinTeamTest: rStd('RibbonJoinTeamTestSmall'),
  StepForward: rStd('RibbonStepForwardSmall'),
  StepForwardClient: rStd('RibbonStepForwardClientSmall'),
  StepForwardServer: rStd('RibbonStepForwardServerSmall'),
  Collaborate: rStd('RibbonAddCollaboratorSmall'),
  AddCollaborator: rStd('RibbonAddCollaboratorSmall'),
  Publish: rStd('RibbonShareSmall'),
  Share: rStd('RibbonShareSmall'),
  Assistant: rStd('RibbonAssistantSmall'),
  AI: rMed('RibbonAI'),
  Notifications: rStd('RibbonNotificationSmall'),
  NotificationNew: rStd('RibbonNotificationNewSmall'),
  NotificationMute: rStd('RibbonNotificationMuteSmall'),
  Annotations: rStd('RibbonAnnotationsSmall'),
  AddAnnotation: rStd('RibbonAddAnnotationSmall'),
  Delete: rStd('RibbonDeleteSmall'),
  More: rStd('RibbonMoreSmall'),
  Update: rStd('RibbonUpdateSmall'),
  Settings: nav('Settings'),
  Logout: rStd('RibbonLogoutSmall'),

  // Next Gen ribbon registry iconKeys not yet mapped
  AdaptiveAnimationSupport: rMed('RibbonRemapRig'),
  AnimatedImageImporter: rMed('RibbonVideoFrame'),
  AnimationGraphEditor: rMed('RibbonAnimationConstraint'),
  Appearance: rMed('RibbonUIStroke'),
  Clothing: rMed('RibbonLayered'),
  DraggerMode: rMed('RibbonGeometric'),
  Input: rMed('RibbonTextBox'),
  Label: rMed('RibbonTextLabel'),
  Layout: rMed('RibbonUIListLayout'),
  ManagePlugins: wdg('ManagePlugins'),
  Plugins: wdg('ManagePlugins'),
  PluginsFolder: wdg('PluginsFolder'),
  SnapToGrid: rStd('RibbonMoveSpinboxSmall'),

  // Clipboard shortcuts
  Undo: clip('Undo'),
  Redo: clip('Redo'),
  Copy: clip('Copy'),
  Cut: clip('Cut'),
  Paste: clip('Paste'),
  Duplicate: clip('Duplicate'),

  // Legacy Studio action IDs (from studio-ribbon-registry.ts & studio-wasm-ui.ts)
  adaptiveAnimationSupportAction: rMed('RibbonRemapRig'),
  animatedImageImporterAction: rMed('RibbonVideoFrame'),
  animationGraphEditorAction: rMed('RibbonAnimationConstraint'),
  playGameActionGroup: rStd('RibbonPlaySmall'),
  simulationPauseActionV2: rStd('RibbonPauseSmall'),
  assistantAction: rStd('RibbonAssistantSmall'),
  notificationsAction: rStd('RibbonNotificationSmall'),
  collaborateAction: rStd('RibbonAddCollaboratorSmall'),
  placeAnnotationsAction: rStd('RibbonAnnotationsSmall'),
  actionColorSelector: rMed('RibbonColor'),
  avatarSetupAction: rMed('RibbonSetup'),
  createAttachmentAction: rMed('RibbonAttachment'),
  createWeldAction: rMed('RibbonWeldConstraint'),
  draggerMode: rMed('RibbonGeometric'),
  findInScriptsAction: rMed('RibbonFind'),
  formatDocumentAction: rMed('RibbonFormatDocument'),
  goToLineAction: rMed('RibbonGoToLine'),
  insertEffectAction: rMed('RibbonEffect_ParticleEmitter'),
  insertFrameAction: rMed('RibbonFrame'),
  insertScriptAction: rMed('RibbonScript'),
  insertTextButtonAction: rMed('RibbonTextButton'),
  insertTextLabelAction: rMed('RibbonTextLabel'),
  insertUiAppearanceAction: rMed('RibbonUIStroke'),
  insertUiConstraintAction: rMed('RibbonUIAspectRatioConstraint'),
  insertUiLayoutAction: rMed('RibbonUIListLayout'),
  pluginsSlotAction: wdg('ManagePlugins'),
  resetPivotAction: rMed('RibbonResetPivot'),
  scriptNavigateBackAction: rMed('RibbonBack'),
  scriptNavigateForwardAction: rMed('RibbonFwd'),
  styleEditorAction: rMed('RibbonStyleEditor'),
  toggleAssetManagerAction: rMed('RibbonAssetManager'),
  toggleBreakpointsAction: rMed('RibbonBreakpoints'),
  toggleCallStackAction: rMed('RibbonCallStack'),
  toggleCommandBarAction: rMed('RibbonCommand'),
  toggleExplorerAction: rMed('RibbonExplorer'),
  toggleOutputAction: rMed('RibbonOutput'),
  togglePerformanceAction: rMed('RibbonPerformance'),
  togglePropertiesAction: rMed('RibbonProperties'),
  toggleScriptAnalysisAction: rMed('RibbonAnalysis'),
  toggleWatchAction: rMed('RibbonWatch'),
  advArrowToolAction: rMed('RibbonSelect'),
  advTranslateAction: rMed('RibbonMove'),
  resizeAction: rMed('RibbonScale'),
  advRotateAction: rMed('RibbonRotate'),
  alignToolAction: rMed('RibbonAlignTool'),
  anchorAction: rMed('RibbonAnchor'),
  lockAction: rMed('RibbonLock'),
  groupSelectionAction: rMed('RibbonGroup'),
  placePartAction: rMed('RibbonPart'),
  unionSelectionAction: rMed('RibbonUnionOperation'),
  intersectSelectionAction: rMed('RibbonIntersectOperation'),
  separateSelectionAction: rMed('RibbonSeparateOperation'),
  negateSelectionAction: rMed('RibbonNegateOperation'),
  editPivotAction: rMed('RibbonEditPivot'),
  clearPivotAction: rMed('RibbonResetPivot'),
  createConstraintAction: rMed('RibbonSpringConstraint'),
  createAccessoryAction: rMed('RibbonAccessory'),
  layeredClothingEditorAction: rMed('RibbonLayered'),
  animationEditorAction: rMed('RibbonAnimation'),
  rigBuilderAction: rMed('RibbonCharacter'),
  r15migratorAction: rMed('RibbonR6toR15'),
  meshImporterAction: rMed('Ribbon3DImport'),
  materialManagerAction: rMed('RibbonMaterial'),
  materialGeneratorAction: rMed('RibbonMaterial'),
  insertModelAction: rMed('RibbonToolbox'),
  insertServiceAction: wdg('InsertObject'),
  luaToolboxAction: rMed('RibbonToolbox'),
  toggleObjectExplorerDockAction: rMed('RibbonExplorer'),
  togglePropertiesDockAction: rMed('RibbonProperties'),
  toggleAssetManagerDockAction: rMed('RibbonAssetManager'),
  toggleOutputWindowDockAction: rMed('RibbonOutput'),
  viewCommandBarAction: rMed('RibbonCommand'),
  toggleTerrainToolsDockAction: rMed('RibbonTerrain'),
  toggleTerrainToolsDockAliasAction: rMed('RibbonTerrain'),
  toggleCodeSnippetsDockAction: rMed('RibbonCodeSnippet'),
  toggleFindReplaceWidgetAction: rMed('RibbonFind'),
  scriptMenuFindAction: rMed('RibbonFind'),
  scriptMenuFormatDocumentAction: rMed('RibbonFormatDocument'),
  scriptMenuGoToLineAction: rMed('RibbonGoToLine'),
  toggleScriptAnalysisDockAction: rMed('RibbonAnalysis'),
  toggleScriptPerformanceDockAction: rMed('RibbonPerformance'),
  toggleScriptRecoveryDockAction: wdg('ScriptRecovery'),
  toggleStudioInternalDebuggerDockAction: rMed('RibbonCallStack'),
  remoteDebugDockWidgetAction: rMed('RibbonBreakpoints'),
  toggleTagEditorDockAction: wdg('TagEditor'),
  toggleTeamCreateDockAction: wdg('TeamCreate'),
  toggleDraftsDockAction: wdg('Draft'),
  toggleGlobalWindControlDockAction: wdg('GlobalWindControl'),
  collisionGroupsEditorAction: wdg('CollisionGroups'),
  managePluginsAction: wdg('ManagePlugins'),
  openPluginsFolderAction: wdg('PluginsFolder'),
  objectBrowserAction: wdg('ObjectBrowser'),
  executeScriptAction: wdg('RunScript'),
  simulationPlayAction: rStd('RibbonPlaySmall'),
  simulationResetAction: rStd('RibbonStopActiveSmall'),
  simulationToggleAccuratePlaySoloAction: rStd('RibbonPlayHereSmall'),
  startServerAndPlayersAction: rStd('RibbonStartServerAndClientSmall'),
  cleanupServersAndPlayersAction: rStd('RibbonExitTestSessionSmall'),
  startTeamTestAction: rStd('RibbonTeamTestSmall'),
  cleanupTeamTestAction: rStd('RibbonExitGameSmall'),
  filePublishToRobloxAsAction: rStd('RibbonShareSmall'),
  fileSaveToRobloxAction: rStd('RibbonShareSmall'),
  luaGameSettingsAction: nav('Settings'),
  gameSecuritySettingsAction: rStd('RibbonShieldCheckedSmall'),
  copyAction: clip('Copy'),
  cutAction: clip('Cut'),
  pasteAction: clip('Paste'),
  duplicateSelectionAction: clip('Duplicate'),
  showWeldsAction: rMed('RibbonRigidConstraint'),
  showConstraintDetailsAction: rMed('RibbonBallSocketConstraint'),
  toggleCollisionCheckAction: rMed('RibbonNoCollisionConstraint'),
  toggleUIMenuAction: rMed('RibbonGUI'),
  toggleUIVisibilityAction: rMed('RibbonGUI'),
  toggleBasicObjectsDockAction: wdg('InsertObject'),
  toggleChatDockAction: rStd('RibbonAnnotationsSmall'),
  toggleDiagnosticsDockAction: wdg('Performance'),
  toggleTaskSchedulerDockAction: wdg('Performance'),
  testStatsAction: rMed('RibbonPerformance'),
  testRenderStatsAction: rMed('RibbonPerformance'),
  testPhysicsStatsAction: rMed('RibbonPerformance'),
  testNetworkStatsAction: rMed('RibbonPerformance'),
  testSummaryStatsAction: rMed('RibbonPerformance'),
  testClearStatsAction: rStd('RibbonDeleteSmall'),
  toggleDragGridAction: util('Group'),
  toggleRotateGridAction: rMed('RibbonRotate'),
  toggle3DGridAction: rMed('RibbonGeometric'),
  toggleGridMaterialAction: rMed('RibbonMaterial'),
  togglePivotSnapAction: rMed('RibbonEditPivot'),
  toggleWireframeRenderingAction: rMed('RibbonGeometric'),
  deviceEmulatorToggleAction: wdg('DeviceSafeArea'),
  playerEmulatorToggleAction: rStd('RibbonPlayerSmall'),
  viewSelectorAction: rMed('RibbonSelect'),
};

const RIBBON_STEP_SMALL_EQUIVALENTS: Readonly<Record<string, string>> = {
  RibbonStepInto: 'RibbonStepIntoSmall',
  RibbonStepOut: 'RibbonStepOutSmall',
  RibbonStepOver: 'RibbonStepOverSmall',
  RibbonAI: 'RibbonAISmall',
};

const RIBBON_ICON_MAP_LOWER: Readonly<Record<string, IconTarget>> = Object.fromEntries(
  Object.entries(RIBBON_ICON_MAP).map(([k, v]) => [k.toLowerCase(), v]),
);

const WIDGET_MAP_LOWER: Readonly<Record<string, string>> = Object.fromEntries(
  Array.from(WIDGET_SET).map((name) => [name.toLowerCase(), name]),
);

export function getNextGenRibbonIcon(
  actionOrKey: string,
  theme: NextGenTheme,
  size?: 'medium' | 'standard',
): string | null {
  if (!actionOrKey) return null;

  const target =
    RIBBON_ICON_MAP[actionOrKey] ??
    RIBBON_ICON_MAP_LOWER[actionOrKey.toLowerCase()] ??
    (RIBBON_MEDIUM_SET.has(actionOrKey) ? rMed(actionOrKey) : undefined) ??
    (RIBBON_STANDARD_SET.has(actionOrKey) ? rStd(actionOrKey) : undefined) ??
    (WIDGET_SET.has(actionOrKey) ? wdg(actionOrKey) : undefined);

  if (!target) return null;

  if (size === 'standard' && target.cat === 'ribbon/medium') {
    const smallName = RIBBON_STEP_SMALL_EQUIVALENTS[target.name] ?? `${target.name}Small`;
    if (RIBBON_STANDARD_SET.has(smallName)) {
      return buildPath(rStd(smallName), theme);
    }
  } else if (size === 'medium' && target.cat === 'ribbon/standard') {
    const medName = target.name.endsWith('Small') ? target.name.slice(0, -5) : target.name;
    if (RIBBON_MEDIUM_SET.has(medName)) {
      return buildPath(rMed(medName), theme);
    }
  }

  return buildPath(target, theme);
}

export function getNextGenClassIcon(className: string, theme: NextGenTheme): string | null {
  if (!className) return null;
  if (CLASS_SET.has(className)) {
    return `${BASE}/classes/${theme}/${className}.png`;
  }
  const alias = CLASS_ALIASES[className];
  if (alias && CLASS_SET.has(alias)) {
    return `${BASE}/classes/${theme}/${alias}.png`;
  }
  return null;
}

export function getNextGenStartPageIcon(
  name: string,
  theme: NextGenTheme,
  active?: boolean,
): string | null {
  if (!name) return null;
  const canonical = STARTPAGE_ALIASES[name.toLowerCase()] ?? name;
  const available = theme === 'dark' ? STARTPAGE_DARK_SET : STARTPAGE_LIGHT_SET;

  if (active) {
    const activeName = STARTPAGE_ACTIVE_MAP[canonical];
    if (activeName && available.has(activeName)) {
      return `${BASE}/startpage/${theme}/${activeName}.png`;
    }
  }

  if (available.has(canonical)) {
    return `${BASE}/startpage/${theme}/${canonical}.png`;
  }

  // Light startpage source omits several singular/filled variants that exist as plural or base in light.
  if (canonical === 'Experience' && available.has('Experiences')) {
    return `${BASE}/startpage/${theme}/Experiences.png`;
  }
  if (canonical === 'Recent' && available.has('Recents')) {
    return `${BASE}/startpage/${theme}/Recents.png`;
  }
  if (canonical === 'ArchiveFilled' && available.has('Archive')) {
    return `${BASE}/startpage/${theme}/Archive.png`;
  }
  if (canonical === 'HomeFilled' && available.has('Home')) {
    return `${BASE}/startpage/${theme}/Home.png`;
  }
  if (canonical === 'TemplateFill' && available.has('Template')) {
    return `${BASE}/startpage/${theme}/Template.png`;
  }
  if (canonical === 'RecentFilled' && available.has('Recents')) {
    return `${BASE}/startpage/${theme}/Recents.png`;
  }
  if (canonical === 'ExperienceFilled' && available.has('Experiences')) {
    return `${BASE}/startpage/${theme}/Experiences.png`;
  }

  return null;
}

export function getNextGenWidgetIcon(name: string, theme: NextGenTheme): string | null {
  if (!name) return null;
  const resolved = WIDGET_SET.has(name) ? name : WIDGET_MAP_LOWER[name.toLowerCase()];
  if (!resolved) return null;
  return `${BASE}/widgets/${theme}/${resolved}.png`;
}

export function getNextGenClipboardIcon(
  name: 'Undo' | 'Redo' | 'Paste' | 'Copy' | 'Cut' | 'Duplicate',
  theme: NextGenTheme,
): string {
  return `${BASE}/clipboard/${theme}/${name}.png`;
}

export function getNextGenExplorerIcon(
  name: 'expanded' | 'collapsed' | 'indentGuide' | 'insertObject' | 'clearSearch' | 'searchHistory',
  theme: NextGenTheme,
): string {
  return `${BASE}/explorer/${theme}/${name}.png`;
}
