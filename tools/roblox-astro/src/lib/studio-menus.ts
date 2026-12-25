import './studio-menus.css';

export interface StudioMenuSelectionItem {
  id: number;
  name: string;
  className: string;
}

export interface StudioMenuScriptItem {
  path: string;
  name: string;
}

export interface StudioMenusApi {
  runCommand(id: string, args?: unknown): void;
  getSelection(): Array<StudioMenuSelectionItem>;
  getScript(path: string): string | undefined;
  listScripts(): Array<StudioMenuScriptItem>;
  state: Record<string, unknown>;
}

export interface CommandBarLogEntry {
  kind: 'input' | 'ok' | 'warn' | 'err';
  text: string;
}

export interface CommandBarResult {
  ok: boolean;
  output: string[];
  warnings: string[];
  value?: string;
  error?: string;
}

export type ToolboxCategoryId =
  | 'All'
  | 'Favorites'
  | 'Recent'
  | 'Marketplace'
  | 'Characters'
  | 'Clothing'
  | 'Decals'
  | 'Models'
  | 'Audio'
  | 'Plugins'
  | 'ServerStorage';

export type GameSettingsTabId =
  | 'Home'
  | 'Places'
  | 'Publishing'
  | 'Avatar'
  | 'Security'
  | 'Plugins'
  | 'Game'
  | 'Advanced';

export type AdvancedSettingsTabId =
  | 'Lighting'
  | 'Materials'
  | 'Terrain'
  | 'Fog'
  | 'Bloom'
  | 'ShadowMap'
  | 'Atmosphere'
  | 'ColorCorrection'
  | 'DepthOfField'
  | 'SunRays';

export interface StudioMenusHandle {
  destroy(): void;
  openContextMenu(x: number, y: number, target: string): void;
  refresh(): void;
  openCommandBar(): void;
  runCommandBarLine(source: string): CommandBarResult;
  openToolbox(category?: ToolboxCategoryId): void;
  openGameSettings(tab?: GameSettingsTabId, advancedSub?: AdvancedSettingsTabId): void;
  closeAll(): void;
}

// Recovered reflection metadata from Lua/Reflection/api_summary.json (983 classes, 26 categories).
export const RECOVERED_CLASSES_BY_CATEGORY: Record<string, readonly string[]> = {
  "3D Interfaces": ["ClickDetector", "Decal", "Dialog", "DialogChoice", "DragDetector", "MaterialVariant", "ProximityPrompt", "SurfaceAppearance", "TerrainDetail", "Texture"],
  "Adornments": ["ArcHandles", "BoxHandleAdornment", "ConeHandleAdornment", "CylinderHandleAdornment", "Handles", "ImageHandleAdornment", "LineHandleAdornment", "PathfindingLink", "PathfindingModifier", "PyramidHandleAdornment", "SelectionBox", "SelectionSphere", "SphereHandleAdornment", "SurfaceSelection", "WireframeHandleAdornment"],
  "Ads": ["AdGui", "AdPortal"],
  "Animations": ["Animation", "AnimationController", "Animator", "Bone", "FaceControls", "HumanoidRigDescription", "IKControl", "Motor6D"],
  "Avatar": ["Accessory", "AirController", "BodyColors", "BuoyancySensor", "ClimbController", "ControllerManager", "ControllerPartSensor", "ForceField", "GroundController", "Hat", "Humanoid", "Pants", "Shirt", "ShirtGraphic", "SwimController"],
  "Constraints": ["AlignOrientation", "AlignPosition", "AngularVelocity", "AnimationConstraint", "Attachment", "BallSocketConstraint", "CylindricalConstraint", "HingeConstraint", "LineForce", "LinearVelocity", "NoCollisionConstraint", "Plane", "PlaneConstraint", "PrismaticConstraint", "RigidConstraint", "RodConstraint", "RopeConstraint", "SlidingBallConstraint", "SpringConstraint", "Torque", "TorsionSpringConstraint", "UniversalConstraint", "VectorForce", "WeldConstraint"],
  "Effects": ["Beam", "Explosion", "Fire", "Highlight", "ParticleEmitter", "Smoke", "Sparkles", "Trail", "WrapDeformer", "WrapLayer", "WrapTarget", "WrapTextureTransfer"],
  "Environment": ["Atmosphere", "Clouds", "Sky"],
  "GUI": ["BillboardGui", "CanvasGroup", "Frame", "GuiButton", "ImageButton", "ImageLabel", "InputActionLabel", "Path2D", "ScreenGui", "ScrollingFrame", "SurfaceGui", "SurfaceGuiBase", "TextBox", "TextButton", "TextLabel", "UIAspectRatioConstraint", "UICorner", "UIDragDetector", "UIFlexItem", "UIGradient", "UIGridLayout", "UIGridStyleLayout", "UIListLayout", "UIPadding", "UIPageLayout", "UIScale", "UIShadow", "UISizeConstraint", "UIStroke", "UITableLayout", "UITextSizeConstraint", "VideoFrame", "ViewportFrame"],
  "Input": ["InputAction", "InputBinding", "InputContext"],
  "Interaction": ["Seat", "SpawnLocation", "Team", "Tool", "VehicleSeat"],
  "Legacy Body Movers": ["BodyAngularVelocity", "BodyForce", "BodyGyro", "BodyPosition", "BodyThrust", "BodyVelocity", "RocketPropulsion"],
  "Lights": ["Light", "PointLight", "SpotLight", "SurfaceLight"],
  "Localization": ["LocalizationTable"],
  "Meshes": ["BevelMesh", "BlockMesh", "CharacterMesh", "CylinderMesh", "SpecialMesh"],
  "Parts": ["CornerWedgePart", "MeshPart", "Part", "TrussPart", "WedgePart"],
  "Physics": ["Constraint"],
  "Post Processing Effects": ["BloomEffect", "BlurEffect", "ColorCorrectionEffect", "ColorGradingEffect", "DepthOfFieldEffect", "SunRaysEffect"],
  "Scripting": ["Actor", "AuroraScript", "BindableEvent", "BindableFunction", "LocalScript", "ModuleScript", "RemoteEvent", "RemoteFunction", "RenderingTest", "Script", "UnreliableRemoteEvent"],
  "Sensors": ["AtmosphereSensor", "FluidForceSensor"],
  "Sounds": ["AudioAnalyzer", "AudioChannelMixer", "AudioChannelSplitter", "AudioChorus", "AudioCompressor", "AudioDeviceInput", "AudioDeviceOutput", "AudioDistortion", "AudioEcho", "AudioEmitter", "AudioEqualizer", "AudioFader", "AudioFilter", "AudioFlanger", "AudioGate", "AudioLimiter", "AudioListener", "AudioPitchShifter", "AudioPlayer", "AudioRecorder", "AudioReverb", "AudioSpeechToText", "AudioTextToSpeech", "AudioTremolo", "AudioWindSynthesizer", "ChorusSoundEffect", "CompressorSoundEffect", "DistortionSoundEffect", "EchoSoundEffect", "EqualizerSoundEffect", "FlangeSoundEffect", "PitchShiftSoundEffect", "ReverbSoundEffect", "Sound", "SoundGroup", "TremoloSoundEffect", "Wire"],
  "Styling": ["StyleBase", "StyleDerive", "StyleLink", "StyleQuery", "StyleRule", "StyleSheet"],
  "Text Chat": ["BubbleChatConfiguration", "ChannelTabsConfiguration", "ChatInputBarConfiguration", "ChatWindowConfiguration", "TextChannel", "TextChannelWindow", "TextChatCommand", "TextChatService", "TextSource"],
  "Uncategorized": ["AccessoryDescription", "AccountService", "Accoutrement", "AchievementService", "ActivityHistoryEventService", "AdPlacement", "AdService", "AdvancedDragger", "AnalyticsService", "AnimatedImageService", "AnimationBinding", "AnimationClip", "AnimationClipProvider", "AnimationFromVideoCreatorService", "AnimationFromVideoCreatorStudioService", "AnimationGraphDefinition", "AnimationImportData", "AnimationNode", "AnimationNodeDefinition", "AnimationPlayer", "AnimationRigData", "AnimationStreamTrack", "AnimationTrack", "AnimationValueNodeDefinition", "AnimationValueOutputDefinition", "Annotation", "AnnotationsService", "AppAgeSignalsService", "AppHandle", "AppLifecycleObserverService", "AppRatingPromptService", "AppStorageService", "AppUpdateService", "AssetCounterService", "AssetDeliveryProxy", "AssetImportService", "AssetImportSession", "AssetManagerService", "AssetPatchSettings", "AssetQualityService", "AssetService", "AssetSoundEffect", "AudioFocusService", "AudioPages", "AudioSearchParams", "AudioStreamReader", "AudioStreamWriter", "AuroraScriptObject", "AuroraScriptService", "AuroraService", "AuthService", "AvatarAbilityRules", "AvatarAccessoryRules", "AvatarAnimationRules", "AvatarBodyRules", "AvatarChatService", "AvatarClothingRules", "AvatarCollisionRules", "AvatarCreationService", "AvatarEditorService", "AvatarEffectDescription", "AvatarImportService", "AvatarRules", "AvatarSettings", "BackendReplicatedStorage", "BackendServerScriptService", "BackendServerStorage", "Backpack", "BackpackItem", "BadgeService", "BanHistoryPages", "BaseCoreGuiConfiguration", "BaseImportData", "BasePart", "BasePlayerGui", "BaseRemoteEvent", "BaseScript", "BaseWrap", "BinaryStringValue", "BodyMover", "BodyPartDescription", "BranchService", "Breakpoint", "BrowserService", "BubbleChatMessageProperties", "BugReporterService", "CSGDictionaryService", "CacheableContentProvider", "CallingService", "CalloutService", "Camera", "Capture", "CaptureService", "CapturesPages", "CapturesViewConfiguration", "CatalogPages", "ChangeHistoryService", "ChangeHistoryStreamingService", "ChannelSelectorSoundEffect", "CharacterAppearance", "Chat", "ChatWindowMessageProperties", "ClientReplicator", "ClientStorageService", "Clothing", "CloudCRUDService", "CloudClientService", "CloudExecutionService", "CloudLocalizationTable", "ClusterPacketCache", "Collaborator", "CollaboratorsService", "CollectionService", "CommerceService", "CompositeValueCurve", "ComputeFunctionEditingService", "ComputeFunctionService", "ConfigService", "ConfigSnapshot", "Configuration", "ConfigureServerService", "ConnectivityService", "ContentProvider", "ContextActionService", "ControlState", "Controller", "ControllerBase", "ControllerSensor", "ControllerService", "CookiesService", "CoreGui", "CoreGuiConfiguration", "CorePackages", "CoreScript", "CoreScriptDebuggingManagerHelper", "CoreScriptSyncService", "CreationDBService", "CreatorStoreService", "CrossDMCommandService", "CrossDMScriptChangeListener", "CurveAnimation", "CustomEvent", "CustomEventReceiver", "CustomFaceControls", "CustomLog", "CustomSoundEffect", "DataModel", "DataModelChangeLogService", "DataModelDiff", "DataModelMesh", "DataModelSession", "DataStore", "DataStoreGetOptions", "DataStoreIncrementOptions", "DataStoreInfo", "DataStoreKey", "DataStoreKeyInfo", "DataStoreKeyPages", "DataStoreListingPages", "DataStoreObjectVersionInfo", "DataStoreOptions", "DataStorePages", "DataStoreService", "DataStoreSetOptions", "DataStoreVersionPages", "Debris", "DebugSettings", "DebuggablePluginWatcher", "DebuggerBreakpoint", "DebuggerConnection", "DebuggerConnectionManager", "DebuggerLuaResponse", "DebuggerManager", "DebuggerUIService", "DebuggerVariable", "DebuggerWatch", "DeferredAssetManagerService", "DesignFoundationsService", "DeviceDisplayService", "DeviceIdService", "DigitsRigDescription", "DisplayWakeLock", "DockWidgetPluginGui", "DraftsService", "Dragger", "DraggerService", "DynamicRotate", "EditableImage", "EditableMesh", "EditableService", "EditorSourceService", "EncodingService", "EulerRotationCurve", "EventIngestService", "ExampleV2Service", "ExecutedRemoteCommand", "ExperienceAuthService", "ExperienceInviteOptions", "ExperienceNotificationService", "ExperienceService", "ExperienceStateCaptureService", "ExperienceStateRecordingService", "ExplorerFilter", "ExplorerFilterAutocompleter", "ExplorerServiceVisibilityService", "ExternalIdentityService", "FaceAnimatorService", "FaceInstance", "FacialAgeEstimationService", "FacialAnimationRecordingService", "FacialAnimationStreamingServiceStats", "FacialAnimationStreamingServiceV2", "FacialAnimationStreamingSubsessionStats", "FacsImportData", "Feature", "FeatureMatchingService", "FeatureMatchingSession", "FeatureMatchingTable", "FeatureRestrictionManager", "FeatureSearchParams", "File", "FileManagerService", "FileMesh", "FilePickerService", "FileSyncReplicationService", "Flag", "FlagStand", "FlagStandService", "FloatCurve", "FloorWire", "FlyweightService", "Folder", "FollowRotationBoneBehavior", "FollowTwistBoneBehavior", "FormFactorPart", "FriendPages", "FriendService", "FriendsCallingInstance", "FriendsCallingParticipant", "FriendsCallingService", "FunctionalTest", "GameDownloaderService", "GamePassService", "GameSettings", "GamepadService", "GeneratedFolder", "GenerationService", "GenericChallengeService", "GenericSettings", "Geometry", "GeometryService", "GetTextBoundsParams", "GlobalDataStore", "GlobalSettings", "Glue", "GongService", "GroupImportData", "GroupService", "GuiBase", "GuiBase2d", "GuiBase3d", "GuiLabel", "GuiMain", "GuiObject", "GuiService", "GuidRegistryService", "HSRDataContentProvider", "HandleAdornment", "HandlesBase", "HapticEffect", "HapticService", "HarmonyService", "HeapProfilerService", "HeatmapQueryService", "HeatmapService", "HeightmapImporterService", "HiddenPlayerService", "HiddenSurfaceRemovalAsset", "Hint", "Hole", "Hopper", "HopperBin", "HttpRbxApiService", "HttpRequest", "HttpService", "HumanoidController", "HumanoidDescription", "ILegacyStudioBridge", "IXPService", "ImageScreenCaptureService", "ImportSession", "IncrementalPatchBuilder", "InputDebugService", "InputObject", "InputReplayService", "InsertService", "Instance", "InstanceAdornment", "InstanceExtensionsService", "InstanceFileSyncService", "InstanceRegistryService", "IntegrityService", "IntentService", "InternalMessagingService", "InternalMessagingServiceVerifier", "InternalSyncItem", "InternalSyncService", "IntersectOperation", "InventoryPages", "JointImportData", "JointInstance", "JointsService", "KeyboardService", "Keyframe", "KeyframeMarker", "KeyframeSequence", "KeyframeSequenceProvider", "LanguageService", "LayerCollector", "LegacyStudioBridge", "Lighting", "LinkedInstanceService", "LinkingService", "LiveScriptingService", "LiveSyncService", "LoadedFile", "LoadedFileService", "LocalDebuggerConnection", "LocalStorageService", "LocalizationService", "LodDataEntity", "LodDataService", "LogReporterService", "LogService", "Logger", "LoginService", "LuaSettings", "LuaSourceContainer", "LuaWebService", "LuauExpression", "LuauExpressionService", "LuauScriptAnalyzerService", "MLModelDeliveryService", "MLService", "MLSession", "MakeupDescription", "ManualGlue", "ManualSurfaceJointInstance", "ManualWeld", "MarkerCurve", "MarketplaceService", "MatchmakingService", "MaterialGenerationService", "MaterialImportData", "MaterialService", "MemStorageConnection", "MemStorageService", "MemoryStoreDistributedCounter", "MemoryStoreHashMap", "MemoryStoreHashMapPages", "MemoryStoreQueue", "MemoryStoreService", "MemoryStoreSortedMap", "MeshContentProvider", "MeshImportData", "Message", "MessageBusConnection", "MessageBusService", "MessagingService", "MetaBreakpoint", "MetaBreakpointContext", "MetaBreakpointManager", "MicroProfilerService", "Model", "ModelInfoService", "ModerationService", "MomentsService", "Motor", "MotorFeature", "Mouse", "MouseService", "MultipleDocumentInterfaceInstance", "NavigationGenerator", "NavigationLink", "NavigationMeshConfiguration", "NavigationModifier", "NavigationPathFollower", "NavigationService", "NegateOperation", "NetworkClient", "NetworkMarker", "NetworkPeer", "NetworkReplicator", "NetworkServer", "NetworkSettings", "Noise", "NonReplicatedCSGDictionaryService", "NotificationService", "NumberPose", "Object", "OmniRecommendationsService", "OpenCloudApiV1", "OpenCloudService", "OperationGraph", "OrderedDataStore", "OutfitPages", "OutputLink", "PVAdornment", "PVInstance", "PackageLink", "PackageService", "PackageUIService", "Packages", "Pages", "ParabolaAdornment", "PartAdornment", "PartOperation", "PartOperationAsset", "ParticipantHandle", "ParticleEmitter2D", "PartyEmulatorService", "PatchBundlerFileWatch", "PatchMapping", "Path", "Path3D", "PathfindingService", "PausedState", "PausedStateBreakpoint", "PausedStateException", "PerformanceControlService", "PermissionsService", "PhysicsActivitySensor", "PhysicsService", "PhysicsSettings", "PickedFile", "PinShortcutService", "PlaceAssetIdsService", "PlaceSettings", "PlaceStatsService", "PlacesService", "Platform", "PlatformCloudStorageService", "PlatformFriendsService", "PlatformLibraries", "Player", "PlayerData", "PlayerDataService", "PlayerEmulatorService", "PlayerGui", "PlayerHydrationService", "PlayerListConfiguration", "PlayerMouse", "PlayerRole", "PlayerScripts", "PlayerViewService", "Players", "Plugin", "PluginAction", "PluginCapabilities", "PluginConnection", "PluginConnectionService", "PluginDebugService", "PluginDragEvent", "PluginGui", "PluginGuiService", "PluginManagementService", "PluginManager", "PluginManagerInterface", "PluginMenu", "PluginMouse", "PluginPolicyService", "PluginService", "PluginToolbar", "PluginToolbarButton", "PointsService", "PolicyService", "PopLatencyService", "Pose", "PoseBase", "PostEffect", "Preloaded", "ProceduralBehaviorSchedulerService", "ProceduralModel", "ProcessInstancePhysicsService", "ProjectService", "ProximityPromptService", "PublishService", "QWidgetPluginGui", "QueueMessage", "QueueService", "RTAnimationTracker", "RbxAnalyticsService", "RealtimeMedia", "RecommendationPages", "RecommendationService", "ReflectionMetadata", "ReflectionMetadataCallbacks", "ReflectionMetadataClass", "ReflectionMetadataClasses", "ReflectionMetadataEnum", "ReflectionMetadataEnumItem", "ReflectionMetadataEnums", "ReflectionMetadataEvents", "ReflectionMetadataFunctions", "ReflectionMetadataItem", "ReflectionMetadataMember", "ReflectionMetadataProperties", "ReflectionMetadataYieldFunctions", "ReflectionService", "RelativeGui", "RemoteCommandService", "RemoteCursorService", "RemoteDebuggerServer", "RenderSettings", "ReplicatedFirst", "ReplicatedStorage", "RequestOrchestratorService", "RibbonNotificationService", "RobloxPluginGuiService", "RobloxReplicatedStorage", "RobloxSerializableInstance", "RobloxServerStorage", "RolloutValidation", "RolloutValidationService", "RomarkRbxAnalyticsService", "RomarkService", "RootImportData", "Rotate", "RotateP", "RotateV", "RotationCurve", "RtMessagingService", "RunService", "RunningAverageItemDouble", "RunningAverageItemInt", "RunningAverageTimeIntervalItem", "RuntimeContentService", "RuntimeScriptService", "SafetyService", "SceneAnalysisService", "SceneSnapshot", "ScreenshotCapture", "ScreenshotHud", "ScriptBuilder", "ScriptChangeService", "ScriptCloneWatcher", "ScriptCloneWatcherHelper", "ScriptCommitService", "ScriptContext", "ScriptDebugger", "ScriptDebuggerService", "ScriptDiagnosticsService", "ScriptDocument", "ScriptEditorService", "ScriptProfilerService", "ScriptRegistrationService", "ScriptRuntime", "ScriptScannerService", "ScriptService", "Selection", "SelectionHighlightManager", "SelectionLasso", "SelectionPartLasso", "SelectionPointLasso", "SelfViewConfiguration", "SensorBase", "SerializationService", "ServerReplicator", "ServerScriptService", "ServerStorage", "ServiceProvider", "ServiceVisibilityService", "SessionCheckService", "SessionService", "SessionStorage", "SharedTableRegistry", "SkateboardController", "SkateboardPlatform", "Skin", "SlimAnimationDataEntity", "SlimAnimationReplicationService", "SlimContentProvider", "SlimDebugSettings", "SlimReplicationService", "SlimService", "SmoothVoxelsUpgraderService", "Snap", "SocialService", "SolidModelContentProvider", "SoundEffect", "SoundService", "SoundShimService", "SpawnerService", "StackFrame", "StandalonePluginScripts", "StandardPages", "StandardQueue", "StartPageService", "StarterCharacterScripts", "StarterGear", "StarterGui", "StarterPack", "StarterPlayer", "StarterPlayerScripts", "StartupMessageService", "StateMachineDefinition", "StateMachineTransitionDefinition", "Stats", "StatsItem", "Status", "StopWatchReporter", "Studio", "StudioActionOverride", "StudioAssetService", "StudioAttachment", "StudioCallout", "StudioCameraService", "StudioCaptureService", "StudioData", "StudioDeviceEmulatorService", "StudioDeviceSimulatorService", "StudioObjectBase", "StudioPublishService", "StudioScreenshotCapture", "StudioScriptDebugEventListener", "StudioSdkService", "StudioService", "StudioTestService", "StudioTheme", "StudioUserService", "StudioWidget", "StudioWidgetsService", "StylingService", "SyncScriptBuilder", "SystemThemeService", "TaskScheduler", "TeamCreateData", "TeamCreatePublishService", "TeamCreateService", "Teams", "TelemetryService", "TeleportAsyncResult", "TeleportOptions", "TeleportService", "TemporaryCageMeshProvider", "TemporaryScriptService", "Terrain", "TerrainIterateOperation", "TerrainModifyOperation", "TerrainReadOperation", "TerrainRegion", "TerrainWriteOperation", "TestCase", "TestCoordinatorService", "TestDiscovery", "TestExecutionContext", "TestFailure", "TestResult", "TestRunRequest", "TestRunResult", "TestService", "TestSuite", "TextBoxService", "TextChatConfigurations", "TextChatMessage", "TextChatMessageProperties", "TextDocument", "TextFilterResult", "TextFilterTranslatedResult", "TextGenerator", "TextService", "TextureGenerationPartGroup", "TextureGenerationService", "TextureGenerationUnwrappingRequest", "ThirdPartyUserService", "ThreadState", "TimerService", "ToastNotificationService", "TotalCountTimeIntervalItem", "TouchInputService", "TouchTransmitter", "TraceRouteService", "TracerService", "TrackerLodController", "TrackerStreamAnimation", "Translator", "TriangleMeshPart", "TutorialService", "Tween", "TweenBase", "TweenService", "UGCAvatarService", "UGCValidationService", "UIBase", "UIBlur", "UIComponent", "UIConstraint", "UIDragDetectorService", "UILayout", "UnionOperation", "UniqueIdLookupService", "UnvalidatedAssetService", "UserGameSettings", "UserInputService", "UserService", "UserSettings", "UserStorageService", "VRService", "VRStatusService", "ValueCurve", "Vector3Curve", "VehicleController", "VelocityMotor", "VersionControlService", "VideoCapture", "VideoCaptureService", "VideoDeviceInput", "VideoDisplay", "VideoPlayer", "VideoSampler", "VideoScreenCaptureService", "VideoService", "ViewportCamera", "VirtualFileSystem", "VirtualInput", "VirtualInputManager", "VirtualUser", "VisibilityCheckDispatcher", "Visit", "VisualizationMode", "VisualizationModeCategory", "VisualizationModeService", "VoiceChatInternal", "VoiceChatService", "VoxelBuffer", "WebSocketClient", "WebSocketService", "WebStreamClient", "WebViewService", "Weld", "WindowProtocolService", "Workspace", "WorkspaceAnnotation", "WorldRoot", "WrapContentProvider"],
  "Values": ["BoolValue", "BrickColorValue", "CFrameValue", "Color3Value", "DoubleConstrainedValue", "IntConstrainedValue", "IntValue", "NumberValue", "ObjectValue", "RayValue", "StringValue", "ValueBase", "Vector3Value"],
  "World": ["WorldModel"],
};

export const RECOVERED_CLASS_NAMES: readonly string[] = Object.values(
  RECOVERED_CLASSES_BY_CATEGORY,
).flat();

export const RECOVERED_CLASS_SET: ReadonlySet<string> = new Set(RECOVERED_CLASS_NAMES);
export const RECOVERED_CLASS_COUNT = RECOVERED_CLASS_NAMES.length;

// Real Roblox Enum.Material values used by Material submenu and Command Bar Enum.Material.
const STUDIO_MATERIALS: readonly string[] = [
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
  'CrackedLava',
  'Glacier',
  'Ground',
  'LeafyGrass',
  'Limestone',
  'Mud',
  'Pavement',
  'Rock',
  'Salt',
  'Sandstone',
  'Snow',
];

interface BrickColorEntry {
  number: number;
  name: string;
  rgb: readonly [number, number, number];
}

// Canonical Roblox BrickColor palette entries.
const STUDIO_BRICK_COLORS: readonly BrickColorEntry[] = [
  { number: 1, name: 'White', rgb: [242, 243, 243] },
  { number: 208, name: 'Light stone grey', rgb: [229, 228, 223] },
  { number: 194, name: 'Medium stone grey', rgb: [163, 162, 165] },
  { number: 199, name: 'Dark stone grey', rgb: [99, 95, 98] },
  { number: 26, name: 'Black', rgb: [27, 42, 53] },
  { number: 1001, name: 'Institutional white', rgb: [248, 248, 248] },
  { number: 21, name: 'Bright red', rgb: [196, 40, 28] },
  { number: 1004, name: 'Really red', rgb: [255, 0, 0] },
  { number: 106, name: 'Bright orange', rgb: [218, 133, 65] },
  { number: 24, name: 'Bright yellow', rgb: [245, 205, 48] },
  { number: 37, name: 'Bright green', rgb: [75, 151, 75] },
  { number: 23, name: 'Bright blue', rgb: [13, 105, 172] },
  { number: 1010, name: 'Really blue', rgb: [0, 0, 255] },
  { number: 1019, name: 'Toothpaste', rgb: [0, 255, 255] },
  { number: 104, name: 'Bright violet', rgb: [107, 50, 124] },
  { number: 1003, name: 'Really black', rgb: [17, 17, 17] },
];

const TRANSPARENCY_PRESETS: readonly { label: string; value: number }[] = [
  { label: '0.0 (Opaque)', value: 0 },
  { label: '0.25', value: 0.25 },
  { label: '0.5', value: 0.5 },
  { label: '0.75', value: 0.75 },
  { label: '1.0 (Invisible)', value: 1 },
];

// ============================================================================
// Context Menu Definitions
// ============================================================================

interface MenuEntry {
  kind: 'item' | 'sep';
  id?: string;
  label?: string;
  command?: string;
  args?: unknown;
  shortcut?: string;
  icon?: string | null;
  disabled?: boolean;
  checked?: boolean;
  badge?: string;
  swatchRgb?: readonly [number, number, number];
  insertClass?: string;
  submenu?: MenuEntry[];
  searchableClasses?: boolean;
  onSelect?: () => void;
}

// ============================================================================
// Canonical Roblox Studio 0.578 Context Menu Definitions & Renderer
// Grounded in ScriptTextEditor.cpp, RobloxTextOutputWidget.cpp,
// Studio.App.DocTabManager, QLineEdit::createStandardContextMenu, and
// docs/studio-0578-ida-ui-spec.json. Uses ONLY real /studio-icons/*.png assets.
// ============================================================================

export type StudioQtContextMenuItem =
  | {
      kind: 'separator';
    }
  | {
      kind: 'item';
      id: string;
      label: string;
      shortcut?: string;
      icon?: string | null;
      disabled?: boolean;
      checked?: boolean;
      submenu?: StudioQtContextMenuItem[];
      onSelect?: () => void;
    };

export interface ScriptEditorContextState {
  hasSelection?: boolean;
  isEmpty?: boolean;
  readOnly?: boolean;
  canUndo?: boolean;
  canRedo?: boolean;
  hasSymbolAtCursor?: boolean;
  hasBreakpointAtLine?: boolean;
}

export interface ScriptEditorContextCallbacks {
  onUndo?: () => void;
  onRedo?: () => void;
  onCut?: () => void;
  onCopy?: () => void;
  onPaste?: () => void;
  onDelete?: () => void;
  onSelectAll?: () => void;
  onGoToDeclaration?: () => void;
  onFind?: () => void;
  onReplace?: () => void;
  onToggleBreakpoint?: () => void;
  onToggleComment?: () => void;
  onFormatSelection?: () => void;
  onFormatDocument?: () => void;
  onExpandAllFolds?: () => void;
  onCollapseAllFolds?: () => void;
}

export function buildScriptEditorContextMenu(
  ctx: ScriptEditorContextState = {},
  cb: ScriptEditorContextCallbacks = {},
): StudioQtContextMenuItem[] {
  const hasSel = Boolean(ctx.hasSelection);
  const isEmpty = Boolean(ctx.isEmpty);
  const ro = Boolean(ctx.readOnly);
  const canUndo = ctx.canUndo !== false;
  const canRedo = ctx.canRedo !== false;
  const hasSym = ctx.hasSymbolAtCursor !== false;

  return [
    {
      kind: 'item',
      id: 'script.undo',
      label: 'Undo',
      shortcut: 'Ctrl+Z',
      icon: '/studio-icons/qab_undo.png',
      disabled: ro || !canUndo,
      onSelect: cb.onUndo,
    },
    {
      kind: 'item',
      id: 'script.redo',
      label: 'Redo',
      shortcut: 'Ctrl+Y',
      icon: '/studio-icons/qab_redo.png',
      disabled: ro || !canRedo,
      onSelect: cb.onRedo,
    },
    { kind: 'separator' },
    {
      kind: 'item',
      id: 'script.cut',
      label: 'Cut',
      shortcut: 'Ctrl+X',
      icon: '/studio-icons/ribbon_cut_16.png',
      disabled: ro || !hasSel,
      onSelect: cb.onCut,
    },
    {
      kind: 'item',
      id: 'script.copy',
      label: 'Copy',
      shortcut: 'Ctrl+C',
      icon: '/studio-icons/ribbon_copy_16.png',
      disabled: !hasSel,
      onSelect: cb.onCopy,
    },
    {
      kind: 'item',
      id: 'script.paste',
      label: 'Paste',
      shortcut: 'Ctrl+V',
      icon: '/studio-icons/ribbon_paste_16.png',
      disabled: ro,
      onSelect: cb.onPaste,
    },
    {
      kind: 'item',
      id: 'script.delete',
      label: 'Delete',
      shortcut: 'Del',
      icon: '/studio-icons/ctx_delete.png',
      disabled: ro || !hasSel,
      onSelect: cb.onDelete,
    },
    { kind: 'separator' },
    {
      kind: 'item',
      id: 'script.selectAll',
      label: 'Select All',
      shortcut: 'Ctrl+A',
      icon: '/studio-icons/ribbon_selectall_16.png',
      disabled: isEmpty,
      onSelect: cb.onSelectAll,
    },
    {
      kind: 'item',
      id: 'script.goToDeclaration',
      label: 'Go To Declaration',
      shortcut: 'F12',
      icon: '/studio-icons/ctx_gotoline.png',
      disabled: !hasSym || isEmpty,
      onSelect: cb.onGoToDeclaration,
    },
    {
      kind: 'item',
      id: 'script.find',
      label: 'Find...',
      shortcut: 'Ctrl+F',
      icon: '/studio-icons/ctx_find.png',
      onSelect: cb.onFind,
    },
    {
      kind: 'item',
      id: 'script.replace',
      label: 'Replace...',
      shortcut: 'Ctrl+H',
      icon: '/studio-icons/ctx_replace.png',
      disabled: ro,
      onSelect: cb.onReplace,
    },
    { kind: 'separator' },
    {
      kind: 'item',
      id: 'script.toggleBreakpoint',
      label: 'Toggle Breakpoint',
      shortcut: 'F9',
      icon: '/studio-icons/ctx_breakpoint.png',
      checked: Boolean(ctx.hasBreakpointAtLine),
      onSelect: cb.onToggleBreakpoint,
    },
    { kind: 'separator' },
    {
      kind: 'item',
      id: 'script.toggleComment',
      label: 'Toggle Comment',
      shortcut: 'Ctrl+/',
      icon: null,
      disabled: ro || isEmpty,
      onSelect: cb.onToggleComment,
    },
    {
      kind: 'item',
      id: 'script.formatSelection',
      label: 'Format Selection',
      icon: '/studio-icons/ctx_formatselection.png',
      disabled: ro || !hasSel,
      onSelect: cb.onFormatSelection,
    },
    {
      kind: 'item',
      id: 'script.formatDocument',
      label: 'Format Document',
      shortcut: 'Alt+Shift+F',
      icon: '/studio-icons/ctx_formatdocument.png',
      disabled: ro || isEmpty,
      onSelect: cb.onFormatDocument,
    },
    { kind: 'separator' },
    {
      kind: 'item',
      id: 'script.expandAllFolds',
      label: 'Expand All Folds',
      shortcut: 'Ctrl+E',
      icon: '/studio-icons/ctx_expandall.png',
      disabled: isEmpty,
      onSelect: cb.onExpandAllFolds,
    },
    {
      kind: 'item',
      id: 'script.collapseAllFolds',
      label: 'Collapse All Folds',
      shortcut: 'Ctrl+Shift+E',
      icon: '/studio-icons/ctx_collapseall.png',
      disabled: isEmpty,
      onSelect: cb.onCollapseAllFolds,
    },
  ];
}

export interface PropertiesContextState {
  hasProperty?: boolean;
  readOnly?: boolean;
  hasClipboardValue?: boolean;
  isDefaultValue?: boolean;
}

export interface PropertiesContextCallbacks {
  onCopyValue?: () => void;
  onPasteValue?: () => void;
  onResetToDefault?: () => void;
  onCollapseAllCategories?: () => void;
  onExpandAllCategories?: () => void;
}

export function buildPropertiesContextMenu(
  ctx: PropertiesContextState = {},
  cb: PropertiesContextCallbacks = {},
): StudioQtContextMenuItem[] {
  const hasProp = Boolean(ctx.hasProperty);
  const ro = Boolean(ctx.readOnly);
  const hasClip = ctx.hasClipboardValue !== false;
  const isDefault = Boolean(ctx.isDefaultValue);

  return [
    {
      kind: 'item',
      id: 'props.copyValue',
      label: 'Copy Value',
      shortcut: 'Ctrl+C',
      icon: '/studio-icons/ribbon_copy_16.png',
      disabled: !hasProp,
      onSelect: cb.onCopyValue,
    },
    {
      kind: 'item',
      id: 'props.pasteValue',
      label: 'Paste Value',
      shortcut: 'Ctrl+V',
      icon: '/studio-icons/ribbon_paste_16.png',
      disabled: !hasProp || ro || !hasClip,
      onSelect: cb.onPasteValue,
    },
    {
      kind: 'item',
      id: 'props.resetToDefault',
      label: 'Reset to Default',
      icon: '/studio-icons/terrain/Reset.png',
      disabled: !hasProp || ro || isDefault,
      onSelect: cb.onResetToDefault,
    },
    { kind: 'separator' },
    {
      kind: 'item',
      id: 'props.collapseAllCategories',
      label: 'Collapse All Categories',
      icon: '/studio-icons/ctx_collapseall.png',
      onSelect: cb.onCollapseAllCategories,
    },
    {
      kind: 'item',
      id: 'props.expandAllCategories',
      label: 'Expand All Categories',
      icon: '/studio-icons/ctx_expandall.png',
      onSelect: cb.onExpandAllCategories,
    },
  ];
}

export interface OutputContextState {
  hasSelection?: boolean;
  isEmpty?: boolean;
  showTimestamp?: boolean;
  showContext?: boolean;
  wordWrap?: boolean;
}

export interface OutputContextCallbacks {
  onCopy?: () => void;
  onSelectAll?: () => void;
  onClearOutput?: () => void;
  onToggleShowTimestamp?: () => void;
  onToggleShowContext?: () => void;
  onToggleWordWrap?: () => void;
}

export function buildOutputContextMenu(
  ctx: OutputContextState = {},
  cb: OutputContextCallbacks = {},
): StudioQtContextMenuItem[] {
  const isEmpty = Boolean(ctx.isEmpty);
  const hasSel = ctx.hasSelection !== undefined ? Boolean(ctx.hasSelection) : !isEmpty;

  return [
    {
      kind: 'item',
      id: 'output.copy',
      label: 'Copy',
      shortcut: 'Ctrl+C',
      icon: '/studio-icons/ribbon_copy_16.png',
      disabled: !hasSel,
      onSelect: cb.onCopy,
    },
    { kind: 'separator' },
    {
      kind: 'item',
      id: 'output.selectAll',
      label: 'Select All',
      shortcut: 'Ctrl+A',
      icon: '/studio-icons/ribbon_selectall_16.png',
      disabled: isEmpty,
      onSelect: cb.onSelectAll,
    },
    {
      kind: 'item',
      id: 'output.clearOutput',
      label: 'Clear Output',
      icon: '/studio-icons/ctx_clear.png',
      disabled: isEmpty,
      onSelect: cb.onClearOutput,
    },
    { kind: 'separator' },
    {
      kind: 'item',
      id: 'output.showTimestamp',
      label: 'Show Timestamp',
      checked: Boolean(ctx.showTimestamp),
      icon: ctx.showTimestamp ? '/studio-icons/ribbon_checkbox_checked_16.png' : null,
      onSelect: cb.onToggleShowTimestamp,
    },
    {
      kind: 'item',
      id: 'output.showContext',
      label: 'Show Context',
      checked: Boolean(ctx.showContext),
      icon: ctx.showContext ? '/studio-icons/ribbon_checkbox_checked_16.png' : null,
      onSelect: cb.onToggleShowContext,
    },
    {
      kind: 'item',
      id: 'output.wordWrap',
      label: 'Word Wrap',
      checked: Boolean(ctx.wordWrap),
      icon: ctx.wordWrap ? '/studio-icons/ribbon_checkbox_checked_16.png' : null,
      onSelect: cb.onToggleWordWrap,
    },
  ];
}

export interface DocTabContextState {
  canClose?: boolean;
  canCloseOthers?: boolean;
  canCloseAll?: boolean;
  canCloseRight?: boolean;
  path?: string | null;
}

export interface DocTabContextCallbacks {
  onClose?: () => void;
  onCloseOtherTabs?: () => void;
  onCloseAllTabs?: () => void;
  onCloseTabsToRight?: () => void;
  onCopyPath?: () => void;
}

export function buildDocTabContextMenu(
  ctx: DocTabContextState = {},
  cb: DocTabContextCallbacks = {},
): StudioQtContextMenuItem[] {
  const canClose = ctx.canClose !== false;
  const canCloseOthers = ctx.canCloseOthers !== false;
  const canCloseAll = ctx.canCloseAll !== false;
  const canCloseRight = ctx.canCloseRight !== false;
  const hasPath = Boolean(ctx.path && ctx.path.trim().length > 0);

  return [
    {
      kind: 'item',
      id: 'doctab.close',
      label: 'Close',
      shortcut: 'Ctrl+F4',
      icon: '/studio-icons/ctx_close.png',
      disabled: !canClose,
      onSelect: cb.onClose,
    },
    {
      kind: 'item',
      id: 'doctab.closeOthers',
      label: 'Close Other Tabs',
      icon: null,
      disabled: !canCloseOthers,
      onSelect: cb.onCloseOtherTabs,
    },
    {
      kind: 'item',
      id: 'doctab.closeAll',
      label: 'Close All Tabs',
      icon: null,
      disabled: !canCloseAll,
      onSelect: cb.onCloseAllTabs,
    },
    {
      kind: 'item',
      id: 'doctab.closeRight',
      label: 'Close Tabs to the Right',
      icon: null,
      disabled: !canCloseRight,
      onSelect: cb.onCloseTabsToRight,
    },
    { kind: 'separator' },
    {
      kind: 'item',
      id: 'doctab.copyPath',
      label: 'Copy Path',
      icon: '/studio-icons/ribbon_copy_16.png',
      disabled: !hasPath,
      onSelect: cb.onCopyPath,
    },
  ];
}

export interface CommandBarContextState {
  hasSelection?: boolean;
  isEmpty?: boolean;
}

export interface CommandBarContextCallbacks {
  onCut?: () => void;
  onCopy?: () => void;
  onPaste?: () => void;
  onSelectAll?: () => void;
  onClear?: () => void;
}

export function buildCommandBarContextMenu(
  ctx: CommandBarContextState = {},
  cb: CommandBarContextCallbacks = {},
): StudioQtContextMenuItem[] {
  const hasSel = Boolean(ctx.hasSelection);
  const isEmpty = Boolean(ctx.isEmpty);

  return [
    {
      kind: 'item',
      id: 'cmdbar.cut',
      label: 'Cut',
      shortcut: 'Ctrl+X',
      icon: '/studio-icons/ribbon_cut_16.png',
      disabled: !hasSel,
      onSelect: cb.onCut,
    },
    {
      kind: 'item',
      id: 'cmdbar.copy',
      label: 'Copy',
      shortcut: 'Ctrl+C',
      icon: '/studio-icons/ribbon_copy_16.png',
      disabled: !hasSel,
      onSelect: cb.onCopy,
    },
    {
      kind: 'item',
      id: 'cmdbar.paste',
      label: 'Paste',
      shortcut: 'Ctrl+V',
      icon: '/studio-icons/ribbon_paste_16.png',
      onSelect: cb.onPaste,
    },
    { kind: 'separator' },
    {
      kind: 'item',
      id: 'cmdbar.selectAll',
      label: 'Select All',
      shortcut: 'Ctrl+A',
      icon: '/studio-icons/ribbon_selectall_16.png',
      disabled: isEmpty,
      onSelect: cb.onSelectAll,
    },
    {
      kind: 'item',
      id: 'cmdbar.clear',
      label: 'Clear',
      icon: '/studio-icons/ctx_clear.png',
      disabled: isEmpty,
      onSelect: cb.onClear,
    },
  ];
}

let activeStandaloneCtxCleanup: (() => void) | null = null;

export function closeStudioContextMenu(): void {
  if (activeStandaloneCtxCleanup) {
    const fn = activeStandaloneCtxCleanup;
    activeStandaloneCtxCleanup = null;
    fn();
  }
}

/**
 * Renders a Studio 0.578 Qtitan `.st-ctx-menu` at `(x, y)` with a 22px left
 * icon gutter, real 16x16 `/studio-icons/*.png` icons, indented separators,
 * right-aligned shortcuts, submenu chevrons, disabled states, and automatic
 * viewport clamping + Escape/outside-click/scroll/resize dismissal.
 */
export function openStudioContextMenu(
  x: number,
  y: number,
  items: readonly StudioQtContextMenuItem[],
  opts?: { container?: HTMLElement; onClose?: () => void; menuId?: string },
): () => void {
  closeStudioContextMenu();
  if (typeof document === 'undefined') return () => {};

  const host = opts?.container || document.body;
  const openPanels: HTMLElement[] = [];

  const closeFrom = (level: number) => {
    while (openPanels.length > level) {
      const p = openPanels.pop();
      p?.remove();
    }
  };

  const clampPanel = (panel: HTMLElement, px: number, py: number, anchor?: DOMRect) => {
    const pad = 6;
    const vw = window.innerWidth;
    const vh = window.innerHeight;
    panel.style.left = '0px';
    panel.style.top = '0px';
    const rect = panel.getBoundingClientRect();
    let left = px;
    let top = py;
    if (anchor) {
      if (anchor.right + rect.width + pad <= vw) {
        left = anchor.right - 2;
      } else if (anchor.left - rect.width - pad >= 0) {
        left = anchor.left - rect.width + 2;
      } else {
        left = Math.max(pad, vw - rect.width - pad);
      }
      top = anchor.top + rect.height + pad <= vh ? anchor.top : Math.max(pad, vh - rect.height - pad);
    } else {
      if (left + rect.width + pad > vw) left = Math.max(pad, px - rect.width);
      if (top + rect.height + pad > vh) top = Math.max(pad, vh - rect.height - pad);
      left = Math.max(pad, Math.min(left, vw - rect.width - pad));
      top = Math.max(pad, Math.min(top, vh - rect.height - pad));
    }
    panel.style.left = `${Math.round(left)}px`;
    panel.style.top = `${Math.round(top)}px`;
  };

  const renderLevel = (
    list: readonly StudioQtContextMenuItem[],
    level: number,
    px: number,
    py: number,
    anchor?: DOMRect,
  ) => {
    closeFrom(level);
    const panel = document.createElement('div');
    panel.className = level === 0 ? 'st-ctx-menu' : 'st-ctx-submenu';
    panel.setAttribute('role', 'menu');
    if (level === 0 && opts?.menuId) {
      panel.dataset.ctxMenuId = opts.menuId;
    }
    panel.addEventListener('contextmenu', (ev) => {
      ev.preventDefault();
      ev.stopPropagation();
    });

    for (const entry of list) {
      if (entry.kind === 'separator') {
        const sep = document.createElement('div');
        sep.className = 'st-ctx-sep';
        sep.setAttribute('role', 'separator');
        panel.appendChild(sep);
        continue;
      }

      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'st-ctx-item';
      btn.setAttribute('role', entry.checked !== undefined ? 'menuitemcheckbox' : 'menuitem');
      if (entry.checked !== undefined) {
        btn.setAttribute('aria-checked', entry.checked ? 'true' : 'false');
      }
      btn.dataset.ctxId = entry.id;
      if (entry.disabled) {
        btn.disabled = true;
        btn.classList.add('is-disabled');
      }

      const ico = document.createElement('span');
      ico.className = 'st-ctx-icon';
      ico.setAttribute('aria-hidden', 'true');
      const iconUrl = entry.icon || (entry.checked ? '/studio-icons/ribbon_checkbox_checked_16.png' : null);
      if (iconUrl) {
        const img = document.createElement('img');
        img.src = iconUrl;
        img.width = 16;
        img.height = 16;
        img.alt = '';
        img.draggable = false;
        ico.appendChild(img);
      }
      btn.appendChild(ico);

      const lbl = document.createElement('span');
      lbl.className = 'st-ctx-label';
      lbl.textContent = entry.label;
      btn.appendChild(lbl);

      if (entry.shortcut) {
        const sc = document.createElement('span');
        sc.className = 'st-ctx-shortcut';
        sc.textContent = entry.shortcut;
        btn.appendChild(sc);
      }

      if (entry.submenu && entry.submenu.length > 0) {
        const arrow = document.createElement('span');
        arrow.className = 'st-ctx-arrow';
        arrow.setAttribute('aria-hidden', 'true');
        btn.appendChild(arrow);
        const openSub = () => {
          if (entry.disabled) return;
          panel.querySelectorAll('.st-ctx-item.is-active').forEach((el) => el.classList.remove('is-active'));
          btn.classList.add('is-active');
          const r = btn.getBoundingClientRect();
          renderLevel(entry.submenu!, level + 1, r.right, r.top, r);
        };
        btn.addEventListener('mouseenter', openSub);
        btn.addEventListener('click', (ev) => {
          ev.stopPropagation();
          openSub();
        });
      } else if (!entry.disabled) {
        btn.addEventListener('mouseenter', () => {
          panel.querySelectorAll('.st-ctx-item.is-active').forEach((el) => el.classList.remove('is-active'));
          closeFrom(level + 1);
        });
        btn.addEventListener('click', (ev) => {
          ev.stopPropagation();
          cleanup();
          entry.onSelect?.();
        });
      }

      panel.appendChild(btn);
    }

    host.appendChild(panel);
    openPanels.push(panel);
    clampPanel(panel, px, py, anchor);
  };

  const onMouseDown = (ev: MouseEvent) => {
    const t = ev.target as Node | null;
    if (t && openPanels.some((p) => p.contains(t))) return;
    cleanup();
  };
  const onKeyDown = (ev: KeyboardEvent) => {
    if (ev.key === 'Escape') {
      ev.preventDefault();
      cleanup();
    }
  };
  const onResizeOrScroll = () => cleanup();

  let cleaned = false;
  const cleanup = () => {
    if (cleaned) return;
    cleaned = true;
    closeFrom(0);
    document.removeEventListener('mousedown', onMouseDown, true);
    document.removeEventListener('keydown', onKeyDown, true);
    window.removeEventListener('resize', onResizeOrScroll);
    window.removeEventListener('blur', onResizeOrScroll);
    if (activeStandaloneCtxCleanup === cleanup) {
      activeStandaloneCtxCleanup = null;
    }
    opts?.onClose?.();
  };

  activeStandaloneCtxCleanup = cleanup;
  renderLevel(items, 0, x, y);
  document.addEventListener('mousedown', onMouseDown, true);
  document.addEventListener('keydown', onKeyDown, true);
  window.addEventListener('resize', onResizeOrScroll);
  window.addEventListener('blur', onResizeOrScroll);
  return cleanup;
}

function buildInsertObjectSubmenu(parentId?: number): MenuEntry[] {
  const categoryNames = Object.keys(RECOVERED_CLASSES_BY_CATEGORY).sort((a, b) => {
    if (a === 'Uncategorized') return 1;
    if (b === 'Uncategorized') return -1;
    return a.localeCompare(b);
  });

  const allClassEntries: MenuEntry[] = RECOVERED_CLASS_NAMES.slice()
    .sort((a, b) => a.localeCompare(b))
    .map((cls) => ({
      kind: 'item',
      id: `insert-class-${cls}`,
      label: cls,
      command: 'insertObjectAction',
      args: { className: cls, parentId },
      insertClass: cls,
    }));

  const entries: MenuEntry[] = [
    {
      kind: 'item',
      id: 'insert-all-classes',
      label: 'All Classes',
      badge: String(RECOVERED_CLASS_COUNT),
      submenu: allClassEntries,
    },
    { kind: 'sep' },
  ];

  for (const cat of categoryNames) {
    const list = RECOVERED_CLASSES_BY_CATEGORY[cat] || [];
    entries.push({
      kind: 'item',
      id: `insert-cat-${cat}`,
      label: cat,
      badge: String(list.length),
      submenu: list.map((cls) => ({
        kind: 'item',
        id: `insert-${cat}-${cls}`,
        label: cls,
        command: 'insertObjectAction',
        args: { className: cls, parentId },
        insertClass: cls,
      })),
    });
  }

  return entries;
}

function buildAlignSubmenu(): MenuEntry[] {
  return [
    { kind: 'item', label: 'Align Tool', command: 'alignToolAction' },
    { kind: 'sep' },
    { kind: 'item', label: 'Align Left', command: 'alignLeftAction', args: { axis: 'X', mode: 'Min' } },
    { kind: 'item', label: 'Align Center', command: 'alignCenterAction', args: { axis: 'X', mode: 'Center' } },
    { kind: 'item', label: 'Align Right', command: 'alignRightAction', args: { axis: 'X', mode: 'Max' } },
    { kind: 'item', label: 'Align Top', command: 'alignTopAction', args: { axis: 'Y', mode: 'Max' } },
    { kind: 'item', label: 'Align Bottom', command: 'alignBottomAction', args: { axis: 'Y', mode: 'Min' } },
  ];
}

function buildMaterialSubmenu(): MenuEntry[] {
  return STUDIO_MATERIALS.map((mat) => ({
    kind: 'item',
    label: mat,
    command: 'materialManagerAction',
    args: { material: mat },
  }));
}

function buildColorSubmenu(): MenuEntry[] {
  return STUDIO_BRICK_COLORS.map((bc) => ({
    kind: 'item',
    label: bc.name,
    swatchRgb: bc.rgb,
    command: 'actionColorSelector',
    args: { brickColor: bc.name, number: bc.number, rgb: bc.rgb },
  }));
}

function buildTransparencySubmenu(): MenuEntry[] {
  return TRANSPARENCY_PRESETS.map((p) => ({
    kind: 'item',
    label: p.label,
    command: 'setTransparencyAction',
    args: { transparency: p.value },
  }));
}

function buildExplorerMenu(
  selection: StudioMenuSelectionItem[],
  openCommandBar: () => void,
): MenuEntry[] {
  const parentId = selection.length > 0 ? selection[0].id : undefined;
  return [
    {
      kind: 'item',
      id: 'ctx-insert-object',
      label: 'Insert Object',
      badge: String(RECOVERED_CLASS_COUNT),
      searchableClasses: true,
      submenu: buildInsertObjectSubmenu(parentId),
    },
    { kind: 'sep' },
    { kind: 'item', label: 'Paste', command: 'pasteAction', shortcut: 'Ctrl+V' },
    { kind: 'item', label: 'Paste Into', command: 'pasteIntoAction', shortcut: 'Ctrl+Shift+V', args: { parentId } },
    { kind: 'item', label: 'Delete', command: 'deleteSelectedAction', shortcut: 'Del' },
    { kind: 'item', label: 'Duplicate', command: 'duplicateSelectionAction', shortcut: 'Ctrl+D' },
    { kind: 'item', label: 'Rename', command: 'renameObjectAction', shortcut: 'F2', args: { id: parentId } },
    { kind: 'sep' },
    { kind: 'item', label: 'Select All', command: 'selectAllAction', shortcut: 'Ctrl+A' },
    { kind: 'item', label: 'Deselect', command: 'clearSelectionAction' },
    { kind: 'item', label: 'Invert Selection', command: 'invertSelectionAction' },
    { kind: 'sep' },
    { kind: 'item', label: 'Group', command: 'groupSelectionAction', shortcut: 'Ctrl+G' },
    { kind: 'item', label: 'Ungroup', command: 'ungroupSelectionAction', shortcut: 'Ctrl+U' },
    { kind: 'item', label: 'Model From Selection', command: 'groupSelectionModelAction' },
    {
      kind: 'item',
      label: 'Pivot',
      submenu: [
        { kind: 'item', label: 'Edit Pivot', command: 'editPivotAction' },
        { kind: 'item', label: 'Reset Pivot', command: 'resetPivotAction' },
        { kind: 'item', label: 'Snap to Geometry', command: 'snapPivotToGeometryAction' },
      ],
    },
    { kind: 'item', label: 'Align', submenu: buildAlignSubmenu() },
    {
      kind: 'item',
      label: 'Distribute',
      submenu: [
        { kind: 'item', label: 'Distribute Horizontally', command: 'distributeHorizontalAction', args: { axis: 'X' } },
        { kind: 'item', label: 'Distribute Vertically', command: 'distributeVerticalAction', args: { axis: 'Y' } },
        { kind: 'item', label: 'Distribute Depth', command: 'distributeDepthAction', args: { axis: 'Z' } },
      ],
    },
    {
      kind: 'item',
      label: 'Snap to Grid',
      submenu: [
        { kind: 'item', label: 'Toggle Snap to Grid', command: 'snapToGridAction' },
        { kind: 'sep' },
        { kind: 'item', label: 'Move Grid 1 Stud', command: 'setMoveGridAction', args: { studs: 1 } },
        { kind: 'item', label: 'Move Grid 0.5 Stud', command: 'setMoveGridAction', args: { studs: 0.5 } },
        { kind: 'item', label: 'Move Grid 0.25 Stud', command: 'setMoveGridAction', args: { studs: 0.25 } },
        { kind: 'item', label: 'Rotate Grid 45 deg', command: 'setRotateGridAction', args: { degrees: 45 } },
        { kind: 'item', label: 'Rotate Grid 15 deg', command: 'setRotateGridAction', args: { degrees: 15 } },
      ],
    },
    { kind: 'sep' },
    { kind: 'item', label: 'Anchor', command: 'anchorAction', args: { anchored: true } },
    { kind: 'item', label: 'Unanchor', command: 'unanchorAction', args: { anchored: false } },
    { kind: 'item', label: 'Material', submenu: buildMaterialSubmenu() },
    { kind: 'item', label: 'Color', submenu: buildColorSubmenu() },
    { kind: 'item', label: 'Transparency', submenu: buildTransparencySubmenu() },
    { kind: 'sep' },
    { kind: 'item', label: 'Edit', command: 'editObjectAction', args: { id: parentId } },
    { kind: 'item', label: 'Script', command: 'insertObjectAction', args: { className: 'Script', parentId } },
    { kind: 'item', label: 'LocalScript', command: 'insertObjectAction', args: { className: 'LocalScript', parentId } },
    { kind: 'item', label: 'ModuleScript', command: 'insertObjectAction', args: { className: 'ModuleScript', parentId } },
    {
      kind: 'item',
      label: 'Plugin',
      submenu: [
        { kind: 'item', label: 'Manage Plugins', command: 'managePluginsAction' },
        { kind: 'item', label: 'Save as Local Plugin', command: 'selectionSaveAsPluginAction' },
        { kind: 'item', label: 'Publish as Plugin', command: 'publishAsPluginAction' },
        { kind: 'item', label: 'Open Plugins Folder', command: 'openPluginsFolderAction' },
      ],
    },
    {
      kind: 'item',
      label: 'Command Bar',
      command: 'viewCommandBarAction',
      onSelect: openCommandBar,
    },
    { kind: 'item', label: 'Bookmark', command: 'toggleBookmarkAction', args: { id: parentId } },
    { kind: 'sep' },
    { kind: 'item', label: 'Lock', command: 'lockAction', args: { locked: true } },
    { kind: 'item', label: 'Unlock', command: 'unlockAllAction', args: { locked: false } },
  ];
}

function buildPropertiesViewportMenu(selection: StudioMenuSelectionItem[]): MenuEntry[] {
  const parentId = selection.length > 0 ? selection[0].id : undefined;
  return [
    { kind: 'item', label: 'Cut', command: 'cutAction', shortcut: 'Ctrl+X' },
    { kind: 'item', label: 'Copy', command: 'copyAction', shortcut: 'Ctrl+C' },
    { kind: 'item', label: 'Paste', command: 'pasteAction', shortcut: 'Ctrl+V' },
    { kind: 'item', label: 'Paste Into', command: 'pasteIntoAction', shortcut: 'Ctrl+Shift+V', args: { parentId } },
    { kind: 'item', label: 'Delete', command: 'deleteSelectedAction', shortcut: 'Del' },
    { kind: 'item', label: 'Duplicate', command: 'duplicateSelectionAction', shortcut: 'Ctrl+D' },
    { kind: 'item', label: 'Rename', command: 'renameObjectAction', shortcut: 'F2', args: { id: parentId } },
    { kind: 'sep' },
    {
      kind: 'item',
      label: 'Frame',
      submenu: [
        { kind: 'item', label: 'Focus', command: 'focusSelectionAction', shortcut: 'F' },
        { kind: 'item', label: 'Zoom to Selection', command: 'zoomExtentsAction', shortcut: 'Shift+F' },
        { kind: 'item', label: 'Reset', command: 'resetCameraAction' },
      ],
    },
    {
      kind: 'item',
      label: 'Camera',
      submenu: [
        { kind: 'item', label: 'Play From Camera', command: 'simulationPlayFromCameraAction' },
        { kind: 'item', label: 'Camera Speed Slow', command: 'cameraSpeedAction', args: { speed: 'slow' } },
        { kind: 'item', label: 'Camera Speed Normal', command: 'cameraSpeedAction', args: { speed: 'normal' } },
        { kind: 'item', label: 'Camera Speed Fast', command: 'cameraSpeedAction', args: { speed: 'fast' } },
        { kind: 'item', label: 'Toggle Wireframe', command: 'toggleWireframeRenderingAction' },
      ],
    },
    { kind: 'item', label: 'Align', submenu: buildAlignSubmenu() },
    { kind: 'sep' },
    { kind: 'item', label: 'Group', command: 'groupSelectionAction', shortcut: 'Ctrl+G' },
    { kind: 'item', label: 'Ungroup', command: 'ungroupSelectionAction', shortcut: 'Ctrl+U' },
    { kind: 'sep' },
    { kind: 'item', label: 'Anchor', command: 'anchorAction', args: { anchored: true } },
    { kind: 'item', label: 'Unanchor', command: 'unanchorAction', args: { anchored: false } },
    { kind: 'item', label: 'Material', submenu: buildMaterialSubmenu() },
    { kind: 'item', label: 'Color', submenu: buildColorSubmenu() },
    { kind: 'item', label: 'Transparency', submenu: buildTransparencySubmenu() },
    { kind: 'sep' },
    { kind: 'item', label: 'Lock', command: 'lockAction', args: { locked: true } },
    { kind: 'item', label: 'Unlock', command: 'unlockAllAction', args: { locked: false } },
  ];
}

function buildScriptEditorMenu(openCommandBar: () => void): MenuEntry[] {
  return [
    { kind: 'item', label: 'Undo', command: 'undoAction', shortcut: 'Ctrl+Z', icon: '/studio-icons/qab_undo.png' },
    { kind: 'item', label: 'Redo', command: 'redoAction', shortcut: 'Ctrl+Y', icon: '/studio-icons/qab_redo.png' },
    { kind: 'sep' },
    { kind: 'item', label: 'Cut', command: 'cutAction', shortcut: 'Ctrl+X', icon: '/studio-icons/ribbon_cut_16.png' },
    { kind: 'item', label: 'Copy', command: 'copyAction', shortcut: 'Ctrl+C', icon: '/studio-icons/ribbon_copy_16.png' },
    { kind: 'item', label: 'Paste', command: 'pasteAction', shortcut: 'Ctrl+V', icon: '/studio-icons/ribbon_paste_16.png' },
    { kind: 'item', label: 'Delete', command: 'deleteSelectedAction', shortcut: 'Del', icon: '/studio-icons/ctx_delete.png' },
    { kind: 'sep' },
    { kind: 'item', label: 'Select All', command: 'selectAllAction', shortcut: 'Ctrl+A', icon: '/studio-icons/ribbon_selectall_16.png' },
    { kind: 'item', label: 'Go To Declaration', command: 'goToDefinitionAction', shortcut: 'F12', icon: '/studio-icons/ctx_gotoline.png' },
    { kind: 'item', label: 'Find...', command: 'findAction', shortcut: 'Ctrl+F', icon: '/studio-icons/ctx_find.png' },
    { kind: 'item', label: 'Replace...', command: 'findReplaceAction', shortcut: 'Ctrl+H', icon: '/studio-icons/ctx_replace.png' },
    { kind: 'sep' },
    { kind: 'item', label: 'Toggle Breakpoint', command: 'toggleBreakpointAction', shortcut: 'F9', icon: '/studio-icons/ctx_breakpoint.png' },
    { kind: 'sep' },
    { kind: 'item', label: 'Toggle Comment', command: 'commentSelectionAction', shortcut: 'Ctrl+/' },
    { kind: 'item', label: 'Format Selection', command: 'formatSelectionAction', icon: '/studio-icons/ctx_formatselection.png' },
    { kind: 'item', label: 'Format Document', command: 'formatDocumentAction', shortcut: 'Alt+Shift+F', icon: '/studio-icons/ctx_formatdocument.png' },
    { kind: 'sep' },
    { kind: 'item', label: 'Expand All Folds', command: 'expandAllFoldsAction', shortcut: 'Ctrl+E', icon: '/studio-icons/ctx_expandall.png' },
    { kind: 'item', label: 'Collapse All Folds', command: 'collapseAllFoldsAction', shortcut: 'Ctrl+Shift+E', icon: '/studio-icons/ctx_collapseall.png' },
    { kind: 'sep' },
    {
      kind: 'item',
      label: 'Command Bar',
      command: 'viewCommandBarAction',
      icon: '/studio-icons/ribbon_commandbar_16.png',
      onSelect: openCommandBar,
    },
  ];
}

function buildPropertiesPanelMenu(): MenuEntry[] {
  return [
    { kind: 'item', label: 'Copy Value', command: 'copyPropertyValueAction', shortcut: 'Ctrl+C', icon: '/studio-icons/ribbon_copy_16.png' },
    { kind: 'item', label: 'Paste Value', command: 'pastePropertyValueAction', shortcut: 'Ctrl+V', icon: '/studio-icons/ribbon_paste_16.png' },
    { kind: 'item', label: 'Reset to Default', command: 'resetPropertyValueAction', icon: '/studio-icons/terrain/Reset.png' },
    { kind: 'sep' },
    { kind: 'item', label: 'Collapse All Categories', command: 'collapseAllPropertyCategoriesAction', icon: '/studio-icons/ctx_collapseall.png' },
    { kind: 'item', label: 'Expand All Categories', command: 'expandAllPropertyCategoriesAction', icon: '/studio-icons/ctx_expandall.png' },
  ];
}

function buildOutputPanelMenu(): MenuEntry[] {
  return [
    { kind: 'item', label: 'Copy', command: 'outputCopyAction', shortcut: 'Ctrl+C', icon: '/studio-icons/ribbon_copy_16.png' },
    { kind: 'sep' },
    { kind: 'item', label: 'Select All', command: 'outputSelectAllAction', shortcut: 'Ctrl+A', icon: '/studio-icons/ribbon_selectall_16.png' },
    { kind: 'item', label: 'Clear Output', command: 'clearOutputAction', icon: '/studio-icons/ctx_clear.png' },
    { kind: 'sep' },
    { kind: 'item', label: 'Show Timestamp', command: 'outputToggleTimestampAction' },
    { kind: 'item', label: 'Show Context', command: 'outputToggleContextAction' },
    { kind: 'item', label: 'Word Wrap', command: 'outputToggleWordWrapAction' },
  ];
}

function buildDocTabPanelMenu(): MenuEntry[] {
  return [
    { kind: 'item', label: 'Close', command: 'closeTabAction', shortcut: 'Ctrl+F4', icon: '/studio-icons/ctx_close.png' },
    { kind: 'item', label: 'Close Other Tabs', command: 'closeOtherTabsAction' },
    { kind: 'item', label: 'Close All Tabs', command: 'closeAllTabsAction' },
    { kind: 'item', label: 'Close Tabs to the Right', command: 'closeTabsToRightAction' },
    { kind: 'sep' },
    { kind: 'item', label: 'Copy Path', command: 'copyTabPathAction', icon: '/studio-icons/ribbon_copy_16.png' },
  ];
}

function buildCommandBarPanelMenu(): MenuEntry[] {
  return [
    { kind: 'item', label: 'Cut', command: 'cutAction', shortcut: 'Ctrl+X', icon: '/studio-icons/ribbon_cut_16.png' },
    { kind: 'item', label: 'Copy', command: 'copyAction', shortcut: 'Ctrl+C', icon: '/studio-icons/ribbon_copy_16.png' },
    { kind: 'item', label: 'Paste', command: 'pasteAction', shortcut: 'Ctrl+V', icon: '/studio-icons/ribbon_paste_16.png' },
    { kind: 'sep' },
    { kind: 'item', label: 'Select All', command: 'selectAllAction', shortcut: 'Ctrl+A', icon: '/studio-icons/ribbon_selectall_16.png' },
    { kind: 'item', label: 'Clear', command: 'clearCommandBarAction', icon: '/studio-icons/ctx_clear.png' },
  ];
}

// ============================================================================
// Studio-Style Lua Parser and Evaluator for Command Bar
// ============================================================================

type LuaTokKind =
  | 'eof'
  | 'num'
  | 'str'
  | 'id'
  | 'op'
  | 'punc';

interface LuaToken {
  kind: LuaTokKind;
  value: string;
  pos: number;
}

const LUA_KEYWORDS = new Set([
  'and', 'break', 'do', 'else', 'elseif', 'end', 'false', 'for', 'function',
  'if', 'in', 'local', 'nil', 'not', 'or', 'repeat', 'return', 'then', 'true',
  'until', 'while',
]);

function tokenizeLua(src: string): LuaToken[] {
  const toks: LuaToken[] = [];
  let i = 0;
  const n = src.length;

  while (i < n) {
    const ch = src[i];
    if (ch === ' ' || ch === '\t' || ch === '\r' || ch === '\n') {
      i++;
      continue;
    }
    if (ch === '-' && src[i + 1] === '-') {
      i += 2;
      while (i < n && src[i] !== '\n') i++;
      continue;
    }
    if (ch === '"' || ch === "'") {
      const quote = ch;
      const start = i++;
      let out = '';
      let closed = false;
      while (i < n) {
        const c = src[i++];
        if (c === '\\' && i < n) {
          const esc = src[i++];
          if (esc === 'n') out += '\n';
          else if (esc === 't') out += '\t';
          else if (esc === 'r') out += '\r';
          else out += esc;
        } else if (c === quote) {
          closed = true;
          break;
        } else {
          out += c;
        }
      }
      if (!closed) {
        throw new Error(`Lua syntax error at col ${start + 1}: unterminated string`);
      }
      toks.push({ kind: 'str', value: out, pos: start });
      continue;
    }
    if ((ch >= '0' && ch <= '9') || (ch === '.' && i + 1 < n && src[i + 1] >= '0' && src[i + 1] <= '9')) {
      const start = i;
      if (ch === '0' && (src[i + 1] === 'x' || src[i + 1] === 'X')) {
        i += 2;
        while (i < n && /[0-9a-fA-F]/.test(src[i])) i++;
      } else {
        while (i < n && src[i] >= '0' && src[i] <= '9') i++;
        if (src[i] === '.' && src[i + 1] !== '.') {
          i++;
          while (i < n && src[i] >= '0' && src[i] <= '9') i++;
        }
        if (src[i] === 'e' || src[i] === 'E') {
          i++;
          if (src[i] === '+' || src[i] === '-') i++;
          while (i < n && src[i] >= '0' && src[i] <= '9') i++;
        }
      }
      toks.push({ kind: 'num', value: src.slice(start, i), pos: start });
      continue;
    }
    if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch === '_') {
      const start = i++;
      while (i < n && /[a-zA-Z0-9_]/.test(src[i])) i++;
      toks.push({ kind: 'id', value: src.slice(start, i), pos: start });
      continue;
    }
    const two = src.slice(i, i + 2);
    if (two === '==' || two === '~=' || two === '<=' || two === '>=' || two === '..') {
      toks.push({ kind: 'op', value: two, pos: i });
      i += 2;
      continue;
    }
    if ('+-*/%^#<>='.includes(ch)) {
      toks.push({ kind: 'op', value: ch, pos: i });
      i++;
      continue;
    }
    if ('(){}[],;.:'.includes(ch)) {
      toks.push({ kind: 'punc', value: ch, pos: i });
      i++;
      continue;
    }
    throw new Error(`Lua syntax error at col ${i + 1}: unexpected character '${ch}'`);
  }

  toks.push({ kind: 'eof', value: '', pos: n });
  return toks;
}

type LuaVal = unknown;

interface LuaInstanceObj {
  __isInstance: true;
  id: number;
  ClassName: string;
  Name: string;
  Parent: LuaInstanceObj | null;
  Children: LuaInstanceObj[];
  Props: Record<string, LuaVal>;
}

function luaTruthy(v: LuaVal): boolean {
  return v !== false && v !== null && v !== undefined;
}

function formatLuaVal(v: LuaVal): string {
  if (v === null || v === undefined) return 'nil';
  if (typeof v === 'boolean' || typeof v === 'number') return String(v);
  if (typeof v === 'string') return v;
  if (typeof v === 'function') return 'function';
  if (typeof v === 'object') {
    const obj = v as Record<string, unknown>;
    if (obj.__isInstance) {
      return `${String(obj.Name)} (${String(obj.ClassName)})`;
    }
    if (obj.__luaType === 'Vector3') {
      return `${obj.X}, ${obj.Y}, ${obj.Z}`;
    }
    if (obj.__luaType === 'Color3') {
      return `${obj.R}, ${obj.G}, ${obj.B}`;
    }
    if (obj.__luaType === 'CFrame') {
      return `CFrame(${obj.X}, ${obj.Y}, ${obj.Z})`;
    }
    if (obj.__luaType === 'UDim2') {
      return `UDim2({${obj.XS}, ${obj.XO}}, {${obj.YS}, ${obj.YO}})`;
    }
    if (Array.isArray(v)) {
      return `{ ${v.map(formatLuaVal).join(', ')} }`;
    }
    try {
      return JSON.stringify(v);
    } catch {
      return 'table';
    }
  }
  return String(v);
}

class StudioLuaRuntime {
  private env: Record<string, LuaVal>;
  private services = new Map<string, LuaInstanceObj>();
  private nextId = 10000;
  private api: StudioMenusApi;
  private out: string[] = [];
  private warns: string[] = [];

  constructor(api: StudioMenusApi) {
    this.api = api;
    this.env = this.buildBaseEnv();
  }

  private makeInstance(className: string, name?: string, parent?: LuaInstanceObj | null): LuaInstanceObj {
    const inst: LuaInstanceObj = {
      __isInstance: true,
      id: this.nextId++,
      ClassName: className,
      Name: name || className,
      Parent: parent ?? null,
      Children: [],
      Props: {},
    };
    if (parent) {
      parent.Children.push(inst);
    }
    return inst;
  }

  private getService(name: string): LuaInstanceObj {
    const existing = this.services.get(name);
    if (existing) return existing;
    const svc = this.makeInstance(name, name, null);
    this.services.set(name, svc);
    return svc;
  }

  private buildBaseEnv(): Record<string, LuaVal> {
    const workspace = this.getService('Workspace');
    const game = this.makeInstance('DataModel', 'game', null);
    this.services.set('DataModel', game);

    const enumMaterial: Record<string, string> = {};
    for (const m of STUDIO_MATERIALS) {
      enumMaterial[m] = `Enum.Material.${m}`;
    }

    const base: Record<string, LuaVal> = {
      game,
      workspace,
      Workspace: workspace,
      print: (...args: LuaVal[]) => {
        this.out.push(args.map(formatLuaVal).join(' '));
        return null;
      },
      warn: (...args: LuaVal[]) => {
        this.warns.push(args.map(formatLuaVal).join(' '));
        return null;
      },
      error: (msg: LuaVal) => {
        throw new Error(formatLuaVal(msg));
      },
      tostring: (v: LuaVal) => formatLuaVal(v),
      tonumber: (v: LuaVal) => {
        const n = Number(v);
        return Number.isNaN(n) ? null : n;
      },
      type: (v: LuaVal) => {
        if (v === null || v === undefined) return 'nil';
        if (typeof v === 'object') return 'table';
        return typeof v;
      },
      typeof: (v: LuaVal) => {
        if (v === null || v === undefined) return 'nil';
        if (typeof v === 'object') {
          const obj = v as Record<string, unknown>;
          if (obj.__isInstance) return 'Instance';
          if (typeof obj.__luaType === 'string') return obj.__luaType;
          return 'table';
        }
        return typeof v;
      },
      Instance: {
        new: (className: LuaVal, parent?: LuaVal) => {
          const cls = String(className || '');
          if (!RECOVERED_CLASS_SET.has(cls)) {
            throw new Error(`Unable to create an Instance of type "${cls}"`);
          }
          const parentInst =
            parent && typeof parent === 'object' && (parent as LuaInstanceObj).__isInstance
              ? (parent as LuaInstanceObj)
              : null;
          const inst = this.makeInstance(cls, cls, parentInst);
          this.api.runCommand('insertObjectAction', {
            className: cls,
            parentName: parentInst ? parentInst.Name : undefined,
            source: 'commandBar',
          });
          return inst;
        },
      },
      Vector3: {
        new: (x = 0, y = 0, z = 0) => ({
          __luaType: 'Vector3',
          X: Number(x) || 0,
          Y: Number(y) || 0,
          Z: Number(z) || 0,
        }),
      },
      Color3: {
        new: (r = 0, g = 0, b = 0) => ({
          __luaType: 'Color3',
          R: Number(r) || 0,
          G: Number(g) || 0,
          B: Number(b) || 0,
        }),
        fromRGB: (r = 0, g = 0, b = 0) => ({
          __luaType: 'Color3',
          R: (Number(r) || 0) / 255,
          G: (Number(g) || 0) / 255,
          B: (Number(b) || 0) / 255,
        }),
      },
      CFrame: {
        new: (x = 0, y = 0, z = 0) => ({
          __luaType: 'CFrame',
          X: Number(x) || 0,
          Y: Number(y) || 0,
          Z: Number(z) || 0,
        }),
      },
      UDim2: {
        new: (xs = 0, xo = 0, ys = 0, yo = 0) => ({
          __luaType: 'UDim2',
          XS: Number(xs) || 0,
          XO: Number(xo) || 0,
          YS: Number(ys) || 0,
          YO: Number(yo) || 0,
        }),
      },
      BrickColor: {
        new: (nameOrNum: LuaVal) => {
          const hit = STUDIO_BRICK_COLORS.find(
            (b) => b.name.toLowerCase() === String(nameOrNum).toLowerCase() || b.number === Number(nameOrNum),
          );
          return {
            __luaType: 'BrickColor',
            Name: hit ? hit.name : String(nameOrNum),
            Number: hit ? hit.number : 194,
          };
        },
      },
      Enum: {
        Material: enumMaterial,
      },
      math: {
        abs: Math.abs,
        floor: Math.floor,
        ceil: Math.ceil,
        sqrt: Math.sqrt,
        sin: Math.sin,
        cos: Math.cos,
        tan: Math.tan,
        min: Math.min,
        max: Math.max,
        pi: Math.PI,
        huge: Infinity,
        random: (a?: number, b?: number) => {
          if (a === undefined) return Math.random();
          if (b === undefined) return Math.floor(Math.random() * Number(a)) + 1;
          return Math.floor(Math.random() * (Number(b) - Number(a) + 1)) + Number(a);
        },
      },
      string: {
        len: (s: LuaVal) => String(s ?? '').length,
        upper: (s: LuaVal) => String(s ?? '').toUpperCase(),
        lower: (s: LuaVal) => String(s ?? '').toLowerCase(),
        sub: (s: LuaVal, i: number, j?: number) => {
          const str = String(s ?? '');
          const start = i >= 1 ? i - 1 : Math.max(0, str.length + i);
          const end = j === undefined ? str.length : j >= 0 ? j : str.length + j + 1;
          return str.slice(start, end);
        },
      },
      table: {
        insert: (t: LuaVal, v: LuaVal) => {
          if (Array.isArray(t)) t.push(v);
          return null;
        },
        concat: (t: LuaVal, sep = '') => (Array.isArray(t) ? t.map(formatLuaVal).join(String(sep)) : ''),
      },
      scripts: () => this.api.listScripts(),
      getScript: (path: LuaVal) => this.api.getScript(String(path ?? '')) ?? null,
    };
    return base;
  }

  public callInstanceMethod(inst: LuaInstanceObj, method: string, args: LuaVal[]): LuaVal {
    if (inst.ClassName === 'DataModel' && method === 'GetService') {
      const svcName = String(args[0] || '');
      if (!svcName) throw new Error('game:GetService requires a service name');
      return this.getService(svcName);
    }
    if (inst.ClassName === 'Selection' && method === 'Get') {
      return this.api.getSelection().map((s) => this.makeInstance(s.className, s.name, null));
    }
    if (method === 'GetChildren') {
      return inst.Children.slice();
    }
    if (method === 'FindFirstChild') {
      const target = String(args[0] || '');
      return inst.Children.find((c) => c.Name === target) ?? null;
    }
    if (method === 'IsA') {
      const cls = String(args[0] || '');
      return cls === 'Instance' || inst.ClassName === cls;
    }
    if (method === 'Destroy') {
      if (inst.Parent) {
        inst.Parent.Children = inst.Parent.Children.filter((c) => c !== inst);
        inst.Parent = null;
      }
      this.api.runCommand('deleteSelectedAction', { id: inst.id, name: inst.Name, source: 'commandBar' });
      return null;
    }
    if (method === 'Clone') {
      const copy = this.makeInstance(inst.ClassName, inst.Name, null);
      copy.Props = { ...inst.Props };
      this.api.runCommand('duplicateSelectionAction', { id: inst.id, className: inst.ClassName, source: 'commandBar' });
      return copy;
    }
    throw new Error(`${method} is not a valid member of ${inst.ClassName} "${inst.Name}"`);
  }

  public getMember(obj: LuaVal, key: string): LuaVal {
    if (obj === null || obj === undefined) {
      throw new Error(`attempt to index nil with '${key}'`);
    }
    if (typeof obj === 'object') {
      const rec = obj as Record<string, LuaVal>;
      if (rec.__isInstance) {
        const inst = obj as LuaInstanceObj;
        if (key === 'Name') return inst.Name;
        if (key === 'ClassName') return inst.ClassName;
        if (key === 'Parent') return inst.Parent;
        if (inst.ClassName === 'DataModel') {
          if (key === 'Workspace' || key === 'Lighting' || key === 'Players' || key === 'Selection' || key === 'ServerStorage' || key === 'ReplicatedStorage' || key === 'StarterGui') {
            return this.getService(key);
          }
        }
        if (Object.prototype.hasOwnProperty.call(inst.Props, key)) {
          return inst.Props[key];
        }
        const child = inst.Children.find((c) => c.Name === key);
        if (child) return child;
        return null;
      }
      return rec[key] ?? null;
    }
    throw new Error(`attempt to index ${typeof obj} with '${key}'`);
  }

  public setMember(obj: LuaVal, key: string, val: LuaVal): void {
    if (obj === null || obj === undefined) {
      throw new Error(`attempt to index nil with '${key}'`);
    }
    if (typeof obj === 'object') {
      const rec = obj as Record<string, LuaVal>;
      if (rec.__isInstance) {
        const inst = obj as LuaInstanceObj;
        if (key === 'Name') {
          inst.Name = formatLuaVal(val);
        } else if (key === 'Parent') {
          if (inst.Parent) {
            inst.Parent.Children = inst.Parent.Children.filter((c) => c !== inst);
          }
          const nextParent =
            val && typeof val === 'object' && (val as LuaInstanceObj).__isInstance
              ? (val as LuaInstanceObj)
              : null;
          inst.Parent = nextParent;
          if (nextParent) nextParent.Children.push(inst);
        } else {
          inst.Props[key] = val;
        }
        this.api.runCommand('setPropertyAction', {
          id: inst.id,
          name: inst.Name,
          className: inst.ClassName,
          property: key,
          value: formatLuaVal(val),
          source: 'commandBar',
        });
        return;
      }
      rec[key] = val;
      return;
    }
    throw new Error(`attempt to index ${typeof obj} with '${key}'`);
  }

  public evalSource(source: string): CommandBarResult {
    this.out = [];
    this.warns = [];
    const trimmed = source.trim();
    if (!trimmed) {
      return { ok: true, output: [], warnings: [] };
    }
    try {
      const tokens = tokenizeLua(trimmed);
      const parser = new LuaExecParser(tokens, this, this.env);
      const val = parser.runChunk();
      return {
        ok: true,
        output: this.out.slice(),
        warnings: this.warns.slice(),
        value: val !== undefined ? formatLuaVal(val) : undefined,
      };
    } catch (err) {
      return {
        ok: false,
        output: this.out.slice(),
        warnings: this.warns.slice(),
        error: err instanceof Error ? err.message : String(err),
      };
    }
  }
}

class LuaExecParser {
  private toks: LuaToken[];
  private idx = 0;
  private rt: StudioLuaRuntime;
  private scopes: Record<string, LuaVal>[];
  private stepCount = 0;
  private readonly maxSteps = 5000;

  constructor(toks: LuaToken[], rt: StudioLuaRuntime, globalEnv: Record<string, LuaVal>) {
    this.toks = toks;
    this.rt = rt;
    this.scopes = [globalEnv];
  }

  private peek(offset = 0): LuaToken {
    return this.toks[Math.min(this.idx + offset, this.toks.length - 1)];
  }

  private next(): LuaToken {
    const t = this.peek();
    if (this.idx < this.toks.length - 1) this.idx++;
    return t;
  }

  private isKw(kw: string): boolean {
    const t = this.peek();
    return t.kind === 'id' && t.value === kw;
  }

  private expect(kind: LuaTokKind, value?: string): LuaToken {
    const t = this.peek();
    if (t.kind !== kind || (value !== undefined && t.value !== value)) {
      throw new Error(
        `Lua syntax error at col ${t.pos + 1}: expected ${value || kind}, got '${t.value || t.kind}'`,
      );
    }
    return this.next();
  }

  private tick(): void {
    this.stepCount++;
    if (this.stepCount > this.maxSteps) {
      throw new Error('Command Bar execution limit exceeded');
    }
  }

  private lookup(name: string): LuaVal {
    for (let i = this.scopes.length - 1; i >= 0; i--) {
      if (Object.prototype.hasOwnProperty.call(this.scopes[i], name)) {
        return this.scopes[i][name];
      }
    }
    return null;
  }

  private assignVar(name: string, val: LuaVal, isLocal: boolean): void {
    if (isLocal) {
      this.scopes[this.scopes.length - 1][name] = val;
      return;
    }
    for (let i = this.scopes.length - 1; i >= 0; i--) {
      if (Object.prototype.hasOwnProperty.call(this.scopes[i], name)) {
        this.scopes[i][name] = val;
        return;
      }
    }
    this.scopes[0][name] = val;
  }

  public runChunk(): LuaVal {
    let lastVal: LuaVal = undefined;
    while (this.peek().kind !== 'eof') {
      if (this.peek().kind === 'punc' && this.peek().value === ';') {
        this.next();
        continue;
      }
      const res = this.execStmt();
      if (res.returned) return res.value;
      if (res.value !== undefined) lastVal = res.value;
    }
    return lastVal;
  }

  private execBlock(stopKeywords: string[]): { returned: boolean; value?: LuaVal } {
    this.scopes.push({});
    try {
      while (this.peek().kind !== 'eof') {
        const t = this.peek();
        if (t.kind === 'id' && stopKeywords.includes(t.value)) {
          break;
        }
        if (t.kind === 'punc' && t.value === ';') {
          this.next();
          continue;
        }
        const res = this.execStmt();
        if (res.returned) return res;
      }
      return { returned: false };
    } finally {
      this.scopes.pop();
    }
  }

  private skipBlock(stopKeywords: string[]): void {
    let depth = 0;
    while (this.peek().kind !== 'eof') {
      const t = this.peek();
      if (t.kind === 'id') {
        if (depth === 0 && stopKeywords.includes(t.value)) return;
        if (t.value === 'if' || t.value === 'for' || t.value === 'while' || t.value === 'function') {
          depth++;
        } else if (t.value === 'end') {
          if (depth === 0) return;
          depth--;
        }
      }
      this.next();
    }
  }

  private execStmt(): { returned: boolean; value?: LuaVal } {
    this.tick();
    if (this.isKw('return')) {
      this.next();
      if (this.peek().kind === 'eof' || this.isKw('end') || this.isKw('else') || this.isKw('elseif')) {
        return { returned: true, value: null };
      }
      return { returned: true, value: this.evalExpr() };
    }

    if (this.isKw('local')) {
      this.next();
      const name = this.expect('id').value;
      let val: LuaVal = null;
      if (this.peek().kind === 'op' && this.peek().value === '=') {
        this.next();
        val = this.evalExpr();
      }
      this.assignVar(name, val, true);
      return { returned: false };
    }

    if (this.isKw('if')) {
      this.next();
      let matched = false;
      const cond = luaTruthy(this.evalExpr());
      this.expect('id', 'then');
      if (cond) {
        matched = true;
        const r = this.execBlock(['elseif', 'else', 'end']);
        if (r.returned) return r;
      } else {
        this.skipBlock(['elseif', 'else', 'end']);
      }
      while (this.isKw('elseif')) {
        this.next();
        if (!matched) {
          const c2 = luaTruthy(this.evalExpr());
          this.expect('id', 'then');
          if (c2) {
            matched = true;
            const r = this.execBlock(['elseif', 'else', 'end']);
            if (r.returned) return r;
          } else {
            this.skipBlock(['elseif', 'else', 'end']);
          }
        } else {
          while (this.peek().kind !== 'eof' && !this.isKw('then')) this.next();
          this.expect('id', 'then');
          this.skipBlock(['elseif', 'else', 'end']);
        }
      }
      if (this.isKw('else')) {
        this.next();
        if (!matched) {
          const r = this.execBlock(['end']);
          if (r.returned) return r;
        } else {
          this.skipBlock(['end']);
        }
      }
      this.expect('id', 'end');
      return { returned: false };
    }

    if (this.isKw('for')) {
      this.next();
      const varName = this.expect('id').value;
      this.expect('op', '=');
      const startVal = Number(this.evalExpr());
      this.expect('punc', ',');
      const endVal = Number(this.evalExpr());
      let stepVal = 1;
      if (this.peek().kind === 'punc' && this.peek().value === ',') {
        this.next();
        stepVal = Number(this.evalExpr());
      }
      this.expect('id', 'do');
      const bodyStart = this.idx;
      if (stepVal === 0) throw new Error('for loop step cannot be 0');
      let ran = false;
      for (let v = startVal; stepVal > 0 ? v <= endVal : v >= endVal; v += stepVal) {
        ran = true;
        this.idx = bodyStart;
        this.scopes.push({ [varName]: v });
        try {
          const r = this.execBlock(['end']);
          if (r.returned) return r;
        } finally {
          this.scopes.pop();
        }
      }
      if (!ran) {
        this.skipBlock(['end']);
      }
      this.expect('id', 'end');
      return { returned: false };
    }

    if (this.isKw('while')) {
      this.next();
      const condPos = this.idx;
      while (true) {
        this.tick();
        this.idx = condPos;
        const c = luaTruthy(this.evalExpr());
        this.expect('id', 'do');
        if (!c) {
          this.skipBlock(['end']);
          this.expect('id', 'end');
          break;
        }
        const r = this.execBlock(['end']);
        if (r.returned) return r;
        this.expect('id', 'end');
      }
      return { returned: false };
    }

    // Assignment or expression statement
    const target = this.evalPrefix(true);
    if (this.peek().kind === 'op' && this.peek().value === '=') {
      this.next();
      const rhs = this.evalExpr();
      if (target.kind === 'var') {
        this.assignVar(target.name, rhs, false);
      } else if (target.kind === 'member') {
        this.rt.setMember(target.obj, target.key, rhs);
      } else {
        throw new Error('Lua syntax error: invalid assignment target');
      }
      return { returned: false };
    }
    return { returned: false, value: target.value };
  }

  private evalExpr(): LuaVal {
    return this.evalOr();
  }

  private evalOr(): LuaVal {
    let left = this.evalAnd();
    while (this.isKw('or')) {
      this.next();
      const right = this.evalAnd();
      left = luaTruthy(left) ? left : right;
    }
    return left;
  }

  private evalAnd(): LuaVal {
    let left = this.evalCompare();
    while (this.isKw('and')) {
      this.next();
      const right = this.evalCompare();
      left = luaTruthy(left) ? right : left;
    }
    return left;
  }

  private evalCompare(): LuaVal {
    let left = this.evalConcat();
    while (this.peek().kind === 'op' && ['==', '~=', '<', '<=', '>', '>='].includes(this.peek().value)) {
      const op = this.next().value;
      const right = this.evalConcat();
      if (op === '==') left = left === right;
      else if (op === '~=') left = left !== right;
      else if (op === '<') left = Number(left) < Number(right);
      else if (op === '<=') left = Number(left) <= Number(right);
      else if (op === '>') left = Number(left) > Number(right);
      else if (op === '>=') left = Number(left) >= Number(right);
    }
    return left;
  }

  private evalConcat(): LuaVal {
    let left = this.evalAdd();
    while (this.peek().kind === 'op' && this.peek().value === '..') {
      this.next();
      const right = this.evalAdd();
      left = formatLuaVal(left) + formatLuaVal(right);
    }
    return left;
  }

  private evalAdd(): LuaVal {
    let left = this.evalMul();
    while (this.peek().kind === 'op' && (this.peek().value === '+' || this.peek().value === '-')) {
      const op = this.next().value;
      const right = this.evalMul();
      left = op === '+' ? Number(left) + Number(right) : Number(left) - Number(right);
    }
    return left;
  }

  private evalMul(): LuaVal {
    let left = this.evalUnary();
    while (this.peek().kind === 'op' && (this.peek().value === '*' || this.peek().value === '/' || this.peek().value === '%')) {
      const op = this.next().value;
      const right = this.evalUnary();
      if (op === '*') left = Number(left) * Number(right);
      else if (op === '/') left = Number(left) / Number(right);
      else left = Number(left) % Number(right);
    }
    return left;
  }

  private evalUnary(): LuaVal {
    if (this.isKw('not')) {
      this.next();
      return !luaTruthy(this.evalUnary());
    }
    if (this.peek().kind === 'op' && this.peek().value === '-') {
      this.next();
      return -Number(this.evalUnary());
    }
    if (this.peek().kind === 'op' && this.peek().value === '#') {
      this.next();
      const v = this.evalUnary();
      if (typeof v === 'string') return v.length;
      if (Array.isArray(v)) return v.length;
      if (v && typeof v === 'object') return Object.keys(v).length;
      return 0;
    }
    return this.evalPow();
  }

  private evalPow(): LuaVal {
    let left = this.evalPrefix(false).value;
    if (this.peek().kind === 'op' && this.peek().value === '^') {
      this.next();
      const right = this.evalUnary();
      left = Math.pow(Number(left), Number(right));
    }
    return left;
  }

  private evalPrefix(allowLValue: boolean): { kind: 'val' | 'var' | 'member'; value: LuaVal; name: string; obj: LuaVal; key: string } {
    const t = this.peek();
    let cur: LuaVal;
    let kind: 'val' | 'var' | 'member' = 'val';
    let varName = '';
    let owner: LuaVal = null;
    let memberKey = '';

    if (t.kind === 'num') {
      this.next();
      cur = Number(t.value);
    } else if (t.kind === 'str') {
      this.next();
      cur = t.value;
    } else if (t.kind === 'id' && t.value === 'true') {
      this.next();
      cur = true;
    } else if (t.kind === 'id' && t.value === 'false') {
      this.next();
      cur = false;
    } else if (t.kind === 'id' && t.value === 'nil') {
      this.next();
      cur = null;
    } else if (t.kind === 'punc' && t.value === '(') {
      this.next();
      cur = this.evalExpr();
      this.expect('punc', ')');
    } else if (t.kind === 'punc' && t.value === '{') {
      cur = this.evalTableLiteral();
    } else if (t.kind === 'id' && !LUA_KEYWORDS.has(t.value)) {
      this.next();
      varName = t.value;
      kind = 'var';
      cur = this.lookup(varName);
    } else {
      throw new Error(`Lua syntax error at col ${t.pos + 1}: unexpected token '${t.value || t.kind}'`);
    }

    while (true) {
      const p = this.peek();
      if (p.kind === 'punc' && p.value === '.') {
        this.next();
        const key = this.expect('id').value;
        owner = cur;
        memberKey = key;
        kind = 'member';
        if (allowLValue && this.peek().kind === 'op' && this.peek().value === '=') {
          cur = null;
          break;
        }
        cur = this.rt.getMember(owner, key);
      } else if (p.kind === 'punc' && p.value === '[') {
        this.next();
        const keyVal = this.evalExpr();
        this.expect('punc', ']');
        owner = cur;
        memberKey = String(keyVal);
        kind = 'member';
        if (allowLValue && this.peek().kind === 'op' && this.peek().value === '=') {
          cur = null;
          break;
        }
        cur = this.rt.getMember(owner, memberKey);
      } else if (p.kind === 'punc' && p.value === ':') {
        this.next();
        const method = this.expect('id').value;
        const args = this.evalCallArgs();
        if (cur && typeof cur === 'object' && (cur as LuaInstanceObj).__isInstance) {
          cur = this.rt.callInstanceMethod(cur as LuaInstanceObj, method, args);
        } else {
          const fn = this.rt.getMember(cur, method);
          if (typeof fn !== 'function') {
            throw new Error(`attempt to call method '${method}' (a ${typeof fn} value)`);
          }
          cur = (fn as (...a: LuaVal[]) => LuaVal)(cur, ...args);
        }
        kind = 'val';
      } else if (p.kind === 'punc' && p.value === '(') {
        const args = this.evalCallArgs();
        if (typeof cur !== 'function') {
          throw new Error(`attempt to call a ${cur === null ? 'nil' : typeof cur} value`);
        }
        cur = (cur as (...a: LuaVal[]) => LuaVal)(...args);
        kind = 'val';
      } else if (p.kind === 'str') {
        const arg = this.next().value;
        if (typeof cur !== 'function') {
          throw new Error(`attempt to call a ${cur === null ? 'nil' : typeof cur} value`);
        }
        cur = (cur as (...a: LuaVal[]) => LuaVal)(arg);
        kind = 'val';
      } else {
        break;
      }
    }

    return { kind, value: cur, name: varName, obj: owner, key: memberKey };
  }

  private evalCallArgs(): LuaVal[] {
    this.expect('punc', '(');
    const args: LuaVal[] = [];
    if (!(this.peek().kind === 'punc' && this.peek().value === ')')) {
      while (true) {
        args.push(this.evalExpr());
        if (this.peek().kind === 'punc' && this.peek().value === ',') {
          this.next();
        } else {
          break;
        }
      }
    }
    this.expect('punc', ')');
    return args;
  }

  private evalTableLiteral(): LuaVal {
    this.expect('punc', '{');
    const obj: Record<string, LuaVal> = {};
    const arr: LuaVal[] = [];
    let isArray = true;
    while (!(this.peek().kind === 'punc' && this.peek().value === '}')) {
      if (this.peek().kind === 'id' && this.peek(1).kind === 'op' && this.peek(1).value === '=') {
        isArray = false;
        const k = this.next().value;
        this.next();
        obj[k] = this.evalExpr();
      } else {
        const v = this.evalExpr();
        arr.push(v);
        obj[String(arr.length)] = v;
      }
      if (this.peek().kind === 'punc' && (this.peek().value === ',' || this.peek().value === ';')) {
        this.next();
      } else {
        break;
      }
    }
    this.expect('punc', '}');
    return isArray ? arr : obj;
  }
}

// ============================================================================
// Toolbox Catalog Loader
// ============================================================================

interface ToolboxCatalogItem {
  assetId: number;
  name: string;
  assetType: string;
  className: string;
  creatorName: string;
  creatorVerified: boolean;
  category: ToolboxCategoryId;
  thumbnailUrl: string;
  voteUp?: number;
  favoriteCount?: number;
}

const TOOLBOX_CATEGORIES: readonly ToolboxCategoryId[] = [
  'All',
  'Favorites',
  'Recent',
  'Marketplace',
  'Characters',
  'Clothing',
  'Decals',
  'Models',
  'Audio',
  'Plugins',
  'ServerStorage',
];

const TOOLBOX_FAV_KEY = 'rbx-studio-menus-toolbox-favs';
const TOOLBOX_RECENT_KEY = 'rbx-studio-menus-toolbox-recent';

function assetTypeToClassName(assetType: string): string {
  const t = assetType.toLowerCase();
  if (t.includes('model')) return 'Model';
  if (t.includes('mesh')) return 'MeshPart';
  if (t.includes('decal') || t.includes('image')) return 'Decal';
  if (t.includes('audio') || t.includes('sound')) return 'Sound';
  if (t.includes('plugin')) return 'Plugin';
  if (t.includes('shirt')) return 'Shirt';
  if (t.includes('pants')) return 'Pants';
  if (t.includes('hat') || t.includes('accessory')) return 'Accessory';
  if (t.includes('animation')) return 'Animation';
  return 'Model';
}

async function fetchJsonSafe(url: string): Promise<unknown | null> {
  try {
    const resp = await fetch(url);
    if (!resp.ok) return null;
    return await resp.json();
  } catch {
    return null;
  }
}

// ============================================================================
// Game Settings / Advanced Settings Schema
// ============================================================================

const GAME_SETTINGS_TABS: readonly GameSettingsTabId[] = [
  'Home',
  'Places',
  'Publishing',
  'Avatar',
  'Security',
  'Plugins',
  'Game',
  'Advanced',
];

const ADVANCED_SETTINGS_TABS: readonly AdvancedSettingsTabId[] = [
  'Lighting',
  'Materials',
  'Terrain',
  'Fog',
  'Bloom',
  'ShadowMap',
  'Atmosphere',
  'ColorCorrection',
  'DepthOfField',
  'SunRays',
];

interface SettingsFieldSpec {
  label: string;
  key: string;
  type: 'text' | 'number' | 'boolean' | 'select';
  options?: readonly string[];
  read: (state: Record<string, unknown>) => unknown;
}

function readNested(state: Record<string, unknown>, section: string, key: string): unknown {
  const bucket = state[section];
  if (bucket && typeof bucket === 'object' && !Array.isArray(bucket)) {
    const rec = bucket as Record<string, unknown>;
    if (Object.prototype.hasOwnProperty.call(rec, key) && rec[key] !== undefined) {
      return rec[key];
    }
  }
  return undefined;
}

const ADVANCED_CLASS_MAP: Record<AdvancedSettingsTabId, string> = {
  Lighting: 'Lighting',
  Materials: 'MaterialService',
  Terrain: 'Terrain',
  Fog: 'Lighting',
  Bloom: 'BloomEffect',
  ShadowMap: 'Lighting',
  Atmosphere: 'Atmosphere',
  ColorCorrection: 'ColorCorrectionEffect',
  DepthOfField: 'DepthOfFieldEffect',
  SunRays: 'SunRaysEffect',
};

function getAdvancedFields(sub: AdvancedSettingsTabId): SettingsFieldSpec[] {
  switch (sub) {
    case 'Lighting':
      return [
        { label: 'Ambient', key: 'Ambient', type: 'text', read: (s) => readNested(s, 'lighting', 'Ambient') },
        { label: 'Brightness', key: 'Brightness', type: 'number', read: (s) => readNested(s, 'lighting', 'Brightness') },
        { label: 'ClockTime', key: 'ClockTime', type: 'number', read: (s) => readNested(s, 'lighting', 'ClockTime') },
        { label: 'OutdoorAmbient', key: 'OutdoorAmbient', type: 'text', read: (s) => readNested(s, 'lighting', 'OutdoorAmbient') },
        { label: 'ExposureCompensation', key: 'ExposureCompensation', type: 'number', read: (s) => readNested(s, 'lighting', 'ExposureCompensation') },
        { label: 'GlobalShadows', key: 'GlobalShadows', type: 'boolean', read: (s) => readNested(s, 'lighting', 'GlobalShadows') },
        { label: 'Technology', key: 'Technology', type: 'select', options: ['Voxel', 'ShadowMap', 'Future', 'Compatibility'], read: (s) => readNested(s, 'lighting', 'Technology') },
      ];
    case 'Materials':
      return [
        { label: 'Use2022MaterialsXml', key: 'Use2022MaterialsXml', type: 'boolean', read: (s) => readNested(s, 'materialService', 'Use2022MaterialsXml') },
        { label: 'AsphaltName', key: 'AsphaltName', type: 'text', read: (s) => readNested(s, 'materialService', 'AsphaltName') },
        { label: 'ConcreteName', key: 'ConcreteName', type: 'text', read: (s) => readNested(s, 'materialService', 'ConcreteName') },
        { label: 'GrassName', key: 'GrassName', type: 'text', read: (s) => readNested(s, 'materialService', 'GrassName') },
        { label: 'MetalName', key: 'MetalName', type: 'text', read: (s) => readNested(s, 'materialService', 'MetalName') },
      ];
    case 'Terrain':
      return [
        { label: 'WaterColor', key: 'WaterColor', type: 'text', read: (s) => readNested(s, 'terrain', 'WaterColor') },
        { label: 'WaterReflectance', key: 'WaterReflectance', type: 'number', read: (s) => readNested(s, 'terrain', 'WaterReflectance') },
        { label: 'WaterTransparency', key: 'WaterTransparency', type: 'number', read: (s) => readNested(s, 'terrain', 'WaterTransparency') },
        { label: 'WaterWaveSize', key: 'WaterWaveSize', type: 'number', read: (s) => readNested(s, 'terrain', 'WaterWaveSize') },
        { label: 'WaterWaveSpeed', key: 'WaterWaveSpeed', type: 'number', read: (s) => readNested(s, 'terrain', 'WaterWaveSpeed') },
        { label: 'Decoration', key: 'Decoration', type: 'boolean', read: (s) => readNested(s, 'terrain', 'Decoration') },
      ];
    case 'Fog':
      return [
        { label: 'FogColor', key: 'FogColor', type: 'text', read: (s) => readNested(s, 'lighting', 'FogColor') },
        { label: 'FogStart', key: 'FogStart', type: 'number', read: (s) => readNested(s, 'lighting', 'FogStart') },
        { label: 'FogEnd', key: 'FogEnd', type: 'number', read: (s) => readNested(s, 'lighting', 'FogEnd') },
      ];
    case 'Bloom':
      return [
        { label: 'Enabled', key: 'Enabled', type: 'boolean', read: (s) => readNested(s, 'bloom', 'Enabled') },
        { label: 'Intensity', key: 'Intensity', type: 'number', read: (s) => readNested(s, 'bloom', 'Intensity') },
        { label: 'Size', key: 'Size', type: 'number', read: (s) => readNested(s, 'bloom', 'Size') },
        { label: 'Threshold', key: 'Threshold', type: 'number', read: (s) => readNested(s, 'bloom', 'Threshold') },
      ];
    case 'ShadowMap':
      return [
        { label: 'ShadowSoftness', key: 'ShadowSoftness', type: 'number', read: (s) => readNested(s, 'lighting', 'ShadowSoftness') },
        { label: 'EnvironmentDiffuseScale', key: 'EnvironmentDiffuseScale', type: 'number', read: (s) => readNested(s, 'lighting', 'EnvironmentDiffuseScale') },
        { label: 'EnvironmentSpecularScale', key: 'EnvironmentSpecularScale', type: 'number', read: (s) => readNested(s, 'lighting', 'EnvironmentSpecularScale') },
      ];
    case 'Atmosphere':
      return [
        { label: 'Density', key: 'Density', type: 'number', read: (s) => readNested(s, 'atmosphere', 'Density') },
        { label: 'Offset', key: 'Offset', type: 'number', read: (s) => readNested(s, 'atmosphere', 'Offset') },
        { label: 'Color', key: 'Color', type: 'text', read: (s) => readNested(s, 'atmosphere', 'Color') },
        { label: 'Decay', key: 'Decay', type: 'text', read: (s) => readNested(s, 'atmosphere', 'Decay') },
        { label: 'Glare', key: 'Glare', type: 'number', read: (s) => readNested(s, 'atmosphere', 'Glare') },
        { label: 'Haze', key: 'Haze', type: 'number', read: (s) => readNested(s, 'atmosphere', 'Haze') },
      ];
    case 'ColorCorrection':
      return [
        { label: 'Enabled', key: 'Enabled', type: 'boolean', read: (s) => readNested(s, 'colorCorrection', 'Enabled') },
        { label: 'Brightness', key: 'Brightness', type: 'number', read: (s) => readNested(s, 'colorCorrection', 'Brightness') },
        { label: 'Contrast', key: 'Contrast', type: 'number', read: (s) => readNested(s, 'colorCorrection', 'Contrast') },
        { label: 'Saturation', key: 'Saturation', type: 'number', read: (s) => readNested(s, 'colorCorrection', 'Saturation') },
        { label: 'TintColor', key: 'TintColor', type: 'text', read: (s) => readNested(s, 'colorCorrection', 'TintColor') },
      ];
    case 'DepthOfField':
      return [
        { label: 'Enabled', key: 'Enabled', type: 'boolean', read: (s) => readNested(s, 'depthOfField', 'Enabled') },
        { label: 'FarIntensity', key: 'FarIntensity', type: 'number', read: (s) => readNested(s, 'depthOfField', 'FarIntensity') },
        { label: 'FocusDistance', key: 'FocusDistance', type: 'number', read: (s) => readNested(s, 'depthOfField', 'FocusDistance') },
        { label: 'InFocusRadius', key: 'InFocusRadius', type: 'number', read: (s) => readNested(s, 'depthOfField', 'InFocusRadius') },
        { label: 'NearIntensity', key: 'NearIntensity', type: 'number', read: (s) => readNested(s, 'depthOfField', 'NearIntensity') },
      ];
    case 'SunRays':
      return [
        { label: 'Enabled', key: 'Enabled', type: 'boolean', read: (s) => readNested(s, 'sunRays', 'Enabled') },
        { label: 'Intensity', key: 'Intensity', type: 'number', read: (s) => readNested(s, 'sunRays', 'Intensity') },
        { label: 'Spread', key: 'Spread', type: 'number', read: (s) => readNested(s, 'sunRays', 'Spread') },
      ];
  }
}

function getGameSettingsFields(tab: GameSettingsTabId): SettingsFieldSpec[] {
  switch (tab) {
    case 'Home':
      return [
        { label: 'Place Name', key: 'name', type: 'text', read: (s) => readNested(s, 'gameSettings', 'name') ?? s.placeTitle },
        { label: 'Description', key: 'description', type: 'text', read: (s) => readNested(s, 'gameSettings', 'description') },
        { label: 'Creator', key: 'creator', type: 'text', read: (s) => readNested(s, 'gameSettings', 'creator') ?? s.user },
        { label: 'Genre', key: 'genre', type: 'select', options: ['All', 'Adventure', 'Building', 'Comedy', 'Fighting', 'FPS', 'Horror', 'Medieval', 'Military', 'Naval', 'RPG', 'Sci-Fi', 'Sports', 'Town and City', 'Western'], read: (s) => readNested(s, 'gameSettings', 'genre') },
        { label: 'Game Icon AssetId', key: 'iconAssetId', type: 'text', read: (s) => readNested(s, 'gameSettings', 'iconAssetId') },
        { label: 'Playable Devices', key: 'playableDevices', type: 'text', read: (s) => readNested(s, 'gameSettings', 'playableDevices') },
      ];
    case 'Places':
      return [
        { label: 'Start Place ID', key: 'startPlaceId', type: 'number', read: (s) => readNested(s, 'gameSettings', 'startPlaceId') ?? s.placeId },
        { label: 'Max Players', key: 'maxPlayers', type: 'number', read: (s) => readNested(s, 'gameSettings', 'maxPlayers') },
        { label: 'Server Fill Type', key: 'serverFill', type: 'select', options: ['RobloxOptimized', 'Maximum', 'Custom'], read: (s) => readNested(s, 'gameSettings', 'serverFill') },
        { label: 'Allow Copying', key: 'allowCopying', type: 'boolean', read: (s) => readNested(s, 'gameSettings', 'allowCopying') },
      ];
    case 'Publishing':
      return [
        { label: 'Playability', key: 'playability', type: 'select', options: ['Private', 'Friends', 'Public'], read: (s) => readNested(s, 'gameSettings', 'playability') },
        { label: 'Universe ID', key: 'universeId', type: 'number', read: (s) => readNested(s, 'gameSettings', 'universeId') },
        { label: 'Creator Group ID', key: 'creatorGroupId', type: 'number', read: (s) => readNested(s, 'gameSettings', 'creatorGroupId') },
        { label: 'Shutdown Servers on Update', key: 'shutdownOnUpdate', type: 'boolean', read: (s) => readNested(s, 'gameSettings', 'shutdownOnUpdate') },
      ];
    case 'Avatar':
      return [
        { label: 'Avatar Type', key: 'avatarType', type: 'select', options: ['R15', 'R6', 'Player Choice'], read: (s) => readNested(s, 'gameSettings', 'avatarType') },
        { label: 'Collision', key: 'avatarCollision', type: 'select', options: ['Outer Box', 'Inner Box'], read: (s) => readNested(s, 'gameSettings', 'avatarCollision') },
        { label: 'Animation', key: 'avatarAnimation', type: 'select', options: ['Standard', 'Player Choice'], read: (s) => readNested(s, 'gameSettings', 'avatarAnimation') },
        { label: 'Scale Height Range', key: 'scaleHeight', type: 'text', read: (s) => readNested(s, 'gameSettings', 'scaleHeight') },
        { label: 'Body Part Overrides', key: 'bodyPartOverrides', type: 'text', read: (s) => readNested(s, 'gameSettings', 'bodyPartOverrides') },
      ];
    case 'Security':
      return [
        { label: 'Allow HTTP Requests', key: 'httpEnabled', type: 'boolean', read: (s) => readNested(s, 'gameSettings', 'httpEnabled') },
        { label: 'Enable Studio Access to API Services', key: 'apiAccess', type: 'boolean', read: (s) => readNested(s, 'gameSettings', 'apiAccess') },
        { label: 'Allow Third Party Sales', key: 'thirdPartySales', type: 'boolean', read: (s) => readNested(s, 'gameSettings', 'thirdPartySales') },
        { label: 'Allow Third Party Teleports', key: 'thirdPartyTeleports', type: 'boolean', read: (s) => readNested(s, 'gameSettings', 'thirdPartyTeleports') },
        { label: 'Allow Mesh / Image APIs', key: 'meshImageApi', type: 'boolean', read: (s) => readNested(s, 'gameSettings', 'meshImageApi') },
        { label: 'Secrets Store', key: 'secretsStore', type: 'text', read: (s) => readNested(s, 'gameSettings', 'secretsStore') },
      ];
    case 'Plugins':
      return [
        { label: 'Installed Plugins Count', key: 'pluginsCount', type: 'number', read: (s) => (Array.isArray(s.plugins) ? s.plugins.length : undefined) },
        { label: 'Plugin Script Injection Permission', key: 'pluginScriptInjection', type: 'boolean', read: (s) => readNested(s, 'gameSettings', 'pluginScriptInjection') },
        { label: 'Plugin HTTP Permissions', key: 'pluginHttpPermissions', type: 'text', read: (s) => readNested(s, 'gameSettings', 'pluginHttpPermissions') },
      ];
    case 'Game':
      return [
        { label: 'Gravity', key: 'gravity', type: 'number', read: (s) => readNested(s, 'gameSettings', 'gravity') },
        { label: 'Jump Power', key: 'jumpPower', type: 'number', read: (s) => readNested(s, 'gameSettings', 'jumpPower') },
        { label: 'Walk Speed', key: 'walkSpeed', type: 'number', read: (s) => readNested(s, 'gameSettings', 'walkSpeed') },
        { label: 'Use Jump Power', key: 'useJumpPower', type: 'boolean', read: (s) => readNested(s, 'gameSettings', 'useJumpPower') },
        { label: 'Spatial Voice', key: 'spatialVoice', type: 'boolean', read: (s) => readNested(s, 'gameSettings', 'spatialVoice') },
        { label: 'Private Servers Price', key: 'privateServersPrice', type: 'number', read: (s) => readNested(s, 'gameSettings', 'privateServersPrice') },
      ];
    case 'Advanced':
      return [];
  }
}

// ============================================================================
// Main Mount Entrypoint
// ============================================================================

export function mountStudioMenus(api: StudioMenusApi): StudioMenusHandle {
  const root = document.createElement('div');
  root.className = 'stm-root';
  root.setAttribute('data-studio-menus', '1');
  document.body.appendChild(root);

  // Active cascading menu panels (index 0 = root menu, 1+ = submenus)
  const openMenus: HTMLElement[] = [];
  let lastContextTarget = 'explorer';

  // Command Bar state
  const luaRuntime = new StudioLuaRuntime(api);
  const cmdHistory: string[] = [];
  let cmdHistIdx = -1;
  const cmdLog: CommandBarLogEntry[] = [];

  // Toolbox state
  let toolboxCat: ToolboxCategoryId = 'Models';
  let toolboxQuery = '';
  let toolboxLoaded = false;
  let toolboxLoading = false;
  let allCatalogItems: ToolboxCatalogItem[] = [];
  const favSet = new Set<number>(
    (() => {
      try {
        const raw = window.localStorage.getItem(TOOLBOX_FAV_KEY);
        const arr = raw ? JSON.parse(raw) : [];
        return Array.isArray(arr) ? arr.map(Number).filter(Number.isFinite) : [];
      } catch {
        return [];
      }
    })(),
  );
  let recentItems: ToolboxCatalogItem[] = (() => {
    try {
      const raw = window.localStorage.getItem(TOOLBOX_RECENT_KEY);
      const arr = raw ? JSON.parse(raw) : [];
      return Array.isArray(arr) ? (arr as ToolboxCatalogItem[]) : [];
    } catch {
      return [];
    }
  })();

  // Game Settings state
  let settingsTab: GameSettingsTabId = 'Home';
  let advancedTab: AdvancedSettingsTabId = 'Lighting';

  // ---- Build persistent surface containers ----

  // 1. Command Bar
  const cmdBarEl = document.createElement('section');
  cmdBarEl.className = 'stm-cmdbar';
  cmdBarEl.id = 'stm-cmdbar';
  cmdBarEl.hidden = true;

  const cmdHead = document.createElement('div');
  cmdHead.className = 'stm-cmdbar-head';
  const cmdTitle = document.createElement('span');
  cmdTitle.textContent = 'Command Bar (Studio Lua)';
  const cmdActions = document.createElement('div');
  cmdActions.className = 'stm-cmdbar-actions';
  const cmdClearBtn = document.createElement('button');
  cmdClearBtn.type = 'button';
  cmdClearBtn.className = 'stm-btn';
  cmdClearBtn.textContent = 'Clear';
  const cmdCloseBtn = document.createElement('button');
  cmdCloseBtn.type = 'button';
  cmdCloseBtn.className = 'stm-icon-btn';
  cmdCloseBtn.textContent = 'x';
  cmdCloseBtn.title = 'Close Command Bar';
  cmdActions.append(cmdClearBtn, cmdCloseBtn);
  cmdHead.append(cmdTitle, cmdActions);

  const cmdLogEl = document.createElement('div');
  cmdLogEl.className = 'stm-cmdbar-log';
  cmdLogEl.id = 'stm-cmdbar-log';

  const cmdRow = document.createElement('div');
  cmdRow.className = 'stm-cmdbar-row';
  const cmdPrompt = document.createElement('span');
  cmdPrompt.className = 'stm-cmdbar-prompt';
  cmdPrompt.textContent = '>';
  const cmdInput = document.createElement('input');
  cmdInput.type = 'text';
  cmdInput.className = 'stm-cmdbar-input';
  cmdInput.id = 'stm-cmdbar-input';
  cmdInput.placeholder = 'Run Studio Lua (e.g. local p = Instance.new("Part", workspace); print(p.Name))';
  cmdInput.autocomplete = 'off';
  cmdInput.addEventListener('contextmenu', (ev) => {
    ev.preventDefault();
    ev.stopPropagation();
    const selStart = cmdInput.selectionStart ?? 0;
    const selEnd = cmdInput.selectionEnd ?? 0;
    const hasSelection = selEnd > selStart;
    const isEmpty = cmdInput.value.length === 0;
    const items = buildCommandBarContextMenu(
      { hasSelection, isEmpty },
      {
        onCut: () => {
          if (!hasSelection) return;
          const selected = cmdInput.value.slice(selStart, selEnd);
          void navigator.clipboard?.writeText?.(selected).catch(() => {});
          cmdInput.value = cmdInput.value.slice(0, selStart) + cmdInput.value.slice(selEnd);
          cmdInput.setSelectionRange(selStart, selStart);
          cmdInput.focus();
        },
        onCopy: () => {
          if (!hasSelection) return;
          const selected = cmdInput.value.slice(selStart, selEnd);
          void navigator.clipboard?.writeText?.(selected).catch(() => {});
          cmdInput.focus();
        },
        onPaste: () => {
          void navigator.clipboard?.readText?.().then((clip) => {
            if (typeof clip !== 'string') return;
            const s = cmdInput.selectionStart ?? cmdInput.value.length;
            const e = cmdInput.selectionEnd ?? cmdInput.value.length;
            cmdInput.value = cmdInput.value.slice(0, s) + clip + cmdInput.value.slice(e);
            const next = s + clip.length;
            cmdInput.setSelectionRange(next, next);
            cmdInput.focus();
          }).catch(() => {});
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
    openStudioContextMenu(ev.clientX, ev.clientY, items, { menuId: 'command-bar' });
  });
  const cmdRunBtn = document.createElement('button');
  cmdRunBtn.type = 'button';
  cmdRunBtn.className = 'stm-btn is-primary';
  cmdRunBtn.textContent = 'Run';
  cmdRow.append(cmdPrompt, cmdInput, cmdRunBtn);
  cmdBarEl.append(cmdHead, cmdLogEl, cmdRow);

  // 2. Toolbox
  const toolboxEl = document.createElement('section');
  toolboxEl.className = 'stm-toolbox';
  toolboxEl.id = 'stm-toolbox';
  toolboxEl.hidden = true;

  const tbHead = document.createElement('div');
  tbHead.className = 'stm-toolbox-head';
  const tbTitle = document.createElement('span');
  tbTitle.textContent = 'Toolbox';
  const tbCloseBtn = document.createElement('button');
  tbCloseBtn.type = 'button';
  tbCloseBtn.className = 'stm-icon-btn';
  tbCloseBtn.textContent = 'x';
  tbCloseBtn.title = 'Close Toolbox';
  tbHead.append(tbTitle, tbCloseBtn);

  const tbCatsEl = document.createElement('div');
  tbCatsEl.className = 'stm-toolbox-cats';

  const tbToolbar = document.createElement('div');
  tbToolbar.className = 'stm-toolbox-toolbar';
  const tbSearch = document.createElement('input');
  tbSearch.type = 'search';
  tbSearch.className = 'stm-toolbox-search';
  tbSearch.id = 'stm-toolbox-search';
  tbSearch.placeholder = 'Search catalog...';
  tbToolbar.append(tbSearch);

  const tbStatusEl = document.createElement('div');
  tbStatusEl.className = 'stm-toolbox-status';

  const tbGridEl = document.createElement('div');
  tbGridEl.className = 'stm-toolbox-grid';

  toolboxEl.append(tbHead, tbCatsEl, tbToolbar, tbStatusEl, tbGridEl);

  // 3. Game Settings modal
  const settingsBackdrop = document.createElement('div');
  settingsBackdrop.className = 'stm-settings-backdrop';
  settingsBackdrop.id = 'stm-game-settings';
  settingsBackdrop.hidden = true;

  const settingsDialog = document.createElement('div');
  settingsDialog.className = 'stm-settings-dialog';

  const settingsHead = document.createElement('div');
  settingsHead.className = 'stm-settings-head';
  const settingsTitle = document.createElement('span');
  settingsTitle.textContent = 'Game Settings';
  const settingsCloseBtn = document.createElement('button');
  settingsCloseBtn.type = 'button';
  settingsCloseBtn.className = 'stm-icon-btn';
  settingsCloseBtn.textContent = 'x';
  settingsHead.append(settingsTitle, settingsCloseBtn);

  const settingsBody = document.createElement('div');
  settingsBody.className = 'stm-settings-body';
  const settingsSidebar = document.createElement('div');
  settingsSidebar.className = 'stm-settings-sidebar';
  const settingsContent = document.createElement('div');
  settingsContent.className = 'stm-settings-content';
  settingsBody.append(settingsSidebar, settingsContent);

  const settingsFoot = document.createElement('div');
  settingsFoot.className = 'stm-settings-foot';
  const settingsDoneBtn = document.createElement('button');
  settingsDoneBtn.type = 'button';
  settingsDoneBtn.className = 'stm-btn is-primary';
  settingsDoneBtn.textContent = 'Close';
  settingsFoot.append(settingsDoneBtn);

  settingsDialog.append(settingsHead, settingsBody, settingsFoot);
  settingsBackdrop.append(settingsDialog);

  root.append(cmdBarEl, toolboxEl, settingsBackdrop);

  // ---- Context Menu Helpers ----

  function closeContextMenusFrom(level: number): void {
    while (openMenus.length > level) {
      const panel = openMenus.pop();
      panel?.remove();
    }
  }

  function positionMenu(panel: HTMLElement, x: number, y: number, anchorRect?: DOMRect): void {
    const pad = 8;
    const vw = window.innerWidth;
    const vh = window.innerHeight;
    panel.style.left = '0px';
    panel.style.top = '0px';
    const rect = panel.getBoundingClientRect();

    let left = x;
    let top = y;

    if (anchorRect) {
      // Cascading submenu: prefer right of parent, flip to left if overflowing right edge
      if (anchorRect.right + rect.width + pad <= vw) {
        left = anchorRect.right - 2;
      } else if (anchorRect.left - rect.width - pad >= 0) {
        left = anchorRect.left - rect.width + 2;
      } else {
        left = Math.max(pad, vw - rect.width - pad);
      }
      // Prefer aligned with anchor top, flip upward if overflowing bottom edge
      if (anchorRect.top + rect.height + pad <= vh) {
        top = anchorRect.top;
      } else {
        top = Math.max(pad, vh - rect.height - pad);
      }
    } else {
      if (left + rect.width + pad > vw) {
        left = Math.max(pad, x - rect.width);
      }
      if (top + rect.height + pad > vh) {
        top = Math.max(pad, vh - rect.height - pad);
      }
      left = Math.max(pad, Math.min(left, vw - rect.width - pad));
      top = Math.max(pad, Math.min(top, vh - rect.height - pad));
    }

    panel.style.left = `${Math.round(left)}px`;
    panel.style.top = `${Math.round(top)}px`;
  }

  function renderMenuPanel(
    entries: MenuEntry[],
    level: number,
    x: number,
    y: number,
    opts?: { title?: string; anchorRect?: DOMRect; searchableClasses?: boolean },
  ): HTMLElement {
    closeContextMenusFrom(level);

    const panel = document.createElement('div');
    panel.className = 'stm-menu';
    panel.setAttribute('role', 'menu');
    panel.dataset.menuLevel = String(level);
    panel.addEventListener('contextmenu', (ev) => {
      ev.preventDefault();
      ev.stopPropagation();
    });
    if (opts?.searchableClasses) {
      panel.dataset.insertObjectMenu = '1';
      panel.dataset.insertClassCount = String(RECOVERED_CLASS_COUNT);
    }

    if (opts?.title) {
      const hdr = document.createElement('div');
      hdr.className = 'stm-menu-header';
      hdr.textContent = opts.title;
      panel.append(hdr);
    }

    const listHost = document.createElement('div');

    const populateList = (items: MenuEntry[]) => {
      listHost.innerHTML = '';
      if (items.length === 0) {
        const empty = document.createElement('div');
        empty.className = 'stm-menu-empty';
        empty.textContent = 'No matching entries';
        listHost.append(empty);
        return;
      }

      for (const entry of items) {
        if (entry.kind === 'sep') {
          const sep = document.createElement('div');
          sep.className = 'stm-menu-sep';
          listHost.append(sep);
          continue;
        }

        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'stm-menu-item';
        btn.setAttribute('role', entry.checked !== undefined ? 'menuitemcheckbox' : 'menuitem');
        if (entry.checked !== undefined) {
          btn.setAttribute('aria-checked', entry.checked ? 'true' : 'false');
        }
        if (entry.disabled) {
          btn.disabled = true;
          btn.classList.add('is-disabled');
        }
        if (entry.id) btn.dataset.menuId = entry.id;
        if (entry.command) btn.dataset.command = entry.command;
        if (entry.insertClass) btn.dataset.insertClass = entry.insertClass;

        const ico = document.createElement('span');
        ico.className = 'stm-menu-icon';
        ico.setAttribute('aria-hidden', 'true');
        const iconUrl = entry.icon || (entry.checked ? '/studio-icons/ribbon_checkbox_checked_16.png' : null);
        if (entry.swatchRgb) {
          const sw = document.createElement('span');
          sw.className = 'stm-menu-swatch';
          sw.style.backgroundColor = `rgb(${entry.swatchRgb[0]}, ${entry.swatchRgb[1]}, ${entry.swatchRgb[2]})`;
          ico.append(sw);
        } else if (iconUrl) {
          const img = document.createElement('img');
          img.src = iconUrl;
          img.width = 16;
          img.height = 16;
          img.alt = '';
          img.draggable = false;
          ico.append(img);
        }

        const left = document.createElement('span');
        left.className = 'stm-menu-item-left';
        const lbl = document.createElement('span');
        lbl.className = 'stm-menu-item-label';
        lbl.textContent = entry.label || '';
        left.append(lbl);

        const right = document.createElement('span');
        right.className = 'stm-menu-item-right';
        if (entry.badge) {
          const badge = document.createElement('span');
          badge.className = 'stm-menu-badge';
          badge.textContent = entry.badge;
          right.append(badge);
        }
        if (entry.shortcut) {
          const sc = document.createElement('span');
          sc.className = 'stm-menu-shortcut';
          sc.textContent = entry.shortcut;
          right.append(sc);
        }
        if (entry.submenu) {
          const arrow = document.createElement('span');
          arrow.className = 'stm-menu-arrow';
          arrow.setAttribute('aria-hidden', 'true');
          right.append(arrow);
        }

        btn.append(ico, left, right);

        if (entry.submenu) {
          const openSub = () => {
            panel.querySelectorAll('.stm-menu-item.is-active').forEach((el) => el.classList.remove('is-active'));
            btn.classList.add('is-active');
            const anchorRect = btn.getBoundingClientRect();
            renderMenuPanel(entry.submenu!, level + 1, anchorRect.right, anchorRect.top, {
              title: entry.label,
              anchorRect,
              searchableClasses: entry.searchableClasses,
            });
          };
          btn.addEventListener('mouseenter', openSub);
          btn.addEventListener('click', (ev) => {
            ev.stopPropagation();
            openSub();
          });
        } else {
          btn.addEventListener('mouseenter', () => {
            panel.querySelectorAll('.stm-menu-item.is-active').forEach((el) => el.classList.remove('is-active'));
            closeContextMenusFrom(level + 1);
          });
          btn.addEventListener('click', (ev) => {
            ev.stopPropagation();
            closeContextMenusFrom(0);
            if (entry.onSelect) entry.onSelect();
            if (entry.command) {
              api.runCommand(entry.command, entry.args);
            }
          });
        }

        listHost.append(btn);
      }
    };

    if (opts?.searchableClasses) {
      const searchWrap = document.createElement('div');
      searchWrap.className = 'stm-menu-search-wrap';
      const searchInp = document.createElement('input');
      searchInp.type = 'search';
      searchInp.className = 'stm-menu-search';
      searchInp.placeholder = `Filter ${RECOVERED_CLASS_COUNT} classes...`;
      searchInp.addEventListener('click', (ev) => ev.stopPropagation());
      searchInp.addEventListener('input', () => {
        const q = searchInp.value.trim().toLowerCase();
        closeContextMenusFrom(level + 1);
        if (!q) {
          populateList(entries);
          return;
        }
        const sel = api.getSelection();
        const parentId = sel.length > 0 ? sel[0].id : undefined;
        const filtered: MenuEntry[] = RECOVERED_CLASS_NAMES.filter((c) =>
          c.toLowerCase().includes(q),
        )
          .sort((a, b) => a.localeCompare(b))
          .map((cls) => ({
            kind: 'item',
            id: `insert-filter-${cls}`,
            label: cls,
            command: 'insertObjectAction',
            args: { className: cls, parentId },
            insertClass: cls,
          }));
        populateList(filtered);
      });
      searchWrap.append(searchInp);
      panel.append(searchWrap);
    }

    populateList(entries);
    panel.append(listHost);
    root.append(panel);
    openMenus.push(panel);
    positionMenu(panel, x, y, opts?.anchorRect);
    return panel;
  }

  function openContextMenu(x: number, y: number, target: string): void {
    const norm = (target || 'explorer').trim().toLowerCase();
    lastContextTarget = norm;
    const selection = api.getSelection();
    let entries: MenuEntry[];
    let title: string;

    if (norm === 'properties') {
      entries = buildPropertiesPanelMenu();
      title = 'Properties';
    } else if (norm === 'viewport') {
      entries = buildPropertiesViewportMenu(selection);
      title = 'Viewport';
    } else if (norm === 'script' || norm === 'editor' || norm === 'script-editor') {
      entries = buildScriptEditorMenu(openCommandBar);
      title = 'Script Editor';
    } else if (norm === 'output') {
      entries = buildOutputPanelMenu();
      title = 'Output';
    } else if (norm === 'doctab' || norm === 'doc-tab') {
      entries = buildDocTabPanelMenu();
      title = 'Document Tab';
    } else if (norm === 'commandbar' || norm === 'command-bar') {
      entries = buildCommandBarPanelMenu();
      title = 'Command Bar';
    } else {
      entries = buildExplorerMenu(selection, openCommandBar);
      title = selection.length > 0 ? `Explorer: ${selection[0].name}` : 'Explorer';
    }

    renderMenuPanel(entries, 0, x, y, { title });
  }

  // ---- Command Bar Logic ----

  function renderCmdLog(): void {
    cmdLogEl.innerHTML = '';
    for (const entry of cmdLog) {
      const line = document.createElement('div');
      line.className = `stm-cmd-line is-${entry.kind}`;
      line.textContent = entry.text;
      cmdLogEl.append(line);
    }
    cmdLogEl.scrollTop = cmdLogEl.scrollHeight;
  }

  function runCommandBarLine(source: string): CommandBarResult {
    const trimmed = source.trim();
    if (!trimmed) {
      return { ok: true, output: [], warnings: [] };
    }
    cmdHistory.unshift(trimmed);
    if (cmdHistory.length > 100) cmdHistory.pop();
    cmdHistIdx = -1;

    cmdLog.push({ kind: 'input', text: `> ${trimmed}` });
    const res = luaRuntime.evalSource(trimmed);
    for (const line of res.output) {
      cmdLog.push({ kind: 'ok', text: line });
    }
    for (const w of res.warnings) {
      cmdLog.push({ kind: 'warn', text: `[warn] ${w}` });
    }
    if (res.ok && res.output.length === 0 && res.warnings.length === 0 && res.value !== undefined) {
      cmdLog.push({ kind: 'ok', text: res.value });
    }
    if (!res.ok && res.error) {
      cmdLog.push({ kind: 'err', text: `Error: ${res.error}` });
    }
    renderCmdLog();
    return res;
  }

  function openCommandBar(): void {
    cmdBarEl.hidden = false;
    cmdInput.focus();
  }

  cmdRunBtn.addEventListener('click', () => {
    const val = cmdInput.value;
    if (val.trim()) {
      runCommandBarLine(val);
      cmdInput.value = '';
    }
    cmdInput.focus();
  });

  cmdClearBtn.addEventListener('click', () => {
    cmdLog.length = 0;
    renderCmdLog();
  });

  cmdCloseBtn.addEventListener('click', () => {
    cmdBarEl.hidden = true;
  });

  cmdInput.addEventListener('keydown', (ev) => {
    if (ev.key === 'Enter') {
      ev.preventDefault();
      const val = cmdInput.value;
      if (val.trim()) {
        runCommandBarLine(val);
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

  // ---- Toolbox Logic ----

  function saveFavs(): void {
    try {
      window.localStorage.setItem(TOOLBOX_FAV_KEY, JSON.stringify(Array.from(favSet)));
    } catch {
      // ignore storage quota errors
    }
  }

  function recordRecent(item: ToolboxCatalogItem): void {
    recentItems = [item, ...recentItems.filter((r) => r.assetId !== item.assetId)].slice(0, 40);
    try {
      window.localStorage.setItem(TOOLBOX_RECENT_KEY, JSON.stringify(recentItems));
    } catch {
      // ignore storage quota errors
    }
  }

  async function ensureToolboxLoaded(): Promise<void> {
    if (toolboxLoaded || toolboxLoading) return;
    toolboxLoading = true;
    renderToolbox();

    const sources: Array<{ url: string; cat: ToolboxCategoryId; kind: 'toolbox' | 'marketplace' }> = [
      { url: '/data/toolbox/models.json', cat: 'Models', kind: 'toolbox' },
      { url: '/data/toolbox/meshes.json', cat: 'Models', kind: 'toolbox' },
      { url: '/data/toolbox/decals.json', cat: 'Decals', kind: 'toolbox' },
      { url: '/data/toolbox/audio.json', cat: 'Audio', kind: 'toolbox' },
      { url: '/data/toolbox/plugins.json', cat: 'Plugins', kind: 'toolbox' },
      { url: '/data/marketplace-featured.json', cat: 'Marketplace', kind: 'marketplace' },
    ];

    const results = await Promise.all(sources.map((s) => fetchJsonSafe(s.url)));
    const items: ToolboxCatalogItem[] = [];
    const seen = new Set<string>();

    results.forEach((raw, idx) => {
      if (!raw) return;
      const src = sources[idx];
      if (src.kind === 'toolbox' && typeof raw === 'object' && Array.isArray((raw as { data?: unknown[] }).data)) {
        for (const row of (raw as { data: Record<string, unknown>[] }).data) {
          const id = Number(row.assetId || 0);
          const key = `${src.cat}:${id}`;
          if (!id || seen.has(key)) continue;
          seen.add(key);
          const assetType = String(row.assetType || src.cat);
          items.push({
            assetId: id,
            name: String(row.name || `Asset ${id}`),
            assetType,
            className: assetTypeToClassName(assetType),
            creatorName: String(row.creatorName || 'Roblox'),
            creatorVerified: Boolean(row.creatorVerified),
            category: src.cat,
            thumbnailUrl: String(row.thumbnailUrl || ''),
            voteUp: typeof row.voteUp === 'number' ? row.voteUp : undefined,
          });
        }
      } else if (src.kind === 'marketplace' && Array.isArray(raw)) {
        for (const row of raw as Record<string, unknown>[]) {
          const id = Number(row.id || 0);
          if (!id) continue;
          const rawCat = String(row.category || '').toLowerCase();
          const cat: ToolboxCategoryId =
            rawCat === 'characters'
              ? 'Characters'
              : rawCat === 'clothing'
                ? 'Clothing'
                : 'Marketplace';
          const key = `${cat}:${id}`;
          if (seen.has(key)) continue;
          seen.add(key);
          const assetType = String(row.assetType || 'Asset');
          items.push({
            assetId: id,
            name: String(row.name || `Item ${id}`),
            assetType,
            className: assetTypeToClassName(assetType),
            creatorName: String(row.creatorName || 'Roblox'),
            creatorVerified: Boolean(row.creatorHasVerifiedBadge),
            category: cat,
            thumbnailUrl: String(row.thumbUrl || ''),
            favoriteCount: typeof row.favoriteCount === 'number' ? row.favoriteCount : undefined,
          });
        }
      }
    });

    allCatalogItems = items;
    toolboxLoaded = true;
    toolboxLoading = false;
    renderToolbox();
  }

  function getServerStorageItems(): ToolboxCatalogItem[] {
    const raw = api.state.serverStorage;
    if (!Array.isArray(raw)) return [];
    return raw.map((it, i) => {
      const rec = it as Record<string, unknown>;
      const cls = String(rec.className || 'Model');
      return {
        assetId: Number(rec.id || i + 1),
        name: String(rec.name || cls),
        assetType: cls,
        className: cls,
        creatorName: 'ServerStorage',
        creatorVerified: false,
        category: 'ServerStorage',
        thumbnailUrl: '',
      };
    });
  }

  function renderToolbox(): void {
    tbCatsEl.innerHTML = '';
    for (const cat of TOOLBOX_CATEGORIES) {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'stm-toolbox-cat';
      if (cat === toolboxCat) btn.classList.add('is-active');
      btn.textContent = cat;
      btn.dataset.toolboxCat = cat;
      btn.addEventListener('click', () => {
        toolboxCat = cat;
        renderToolbox();
      });
      tbCatsEl.append(btn);
    }

    let list: ToolboxCatalogItem[];
    if (toolboxCat === 'Favorites') {
      list = allCatalogItems.filter((it) => favSet.has(it.assetId));
    } else if (toolboxCat === 'Recent') {
      list = recentItems.slice();
    } else if (toolboxCat === 'ServerStorage') {
      list = getServerStorageItems();
    } else if (toolboxCat === 'All') {
      list = allCatalogItems;
    } else if (toolboxCat === 'Marketplace') {
      list = allCatalogItems.filter(
        (it) => it.category === 'Marketplace' || it.category === 'Characters' || it.category === 'Clothing',
      );
    } else {
      list = allCatalogItems.filter((it) => it.category === toolboxCat);
    }

    const q = toolboxQuery.trim().toLowerCase();
    if (q) {
      list = list.filter(
        (it) =>
          it.name.toLowerCase().includes(q) ||
          it.creatorName.toLowerCase().includes(q) ||
          it.assetType.toLowerCase().includes(q) ||
          String(it.assetId).includes(q),
      );
    }

    tbStatusEl.innerHTML = '';
    const leftStat = document.createElement('span');
    leftStat.textContent = toolboxLoading ? 'Loading catalog...' : `${toolboxCat} (${list.length} items)`;
    const rightStat = document.createElement('span');
    rightStat.textContent = toolboxLoaded ? 'Recovered catalog' : '';
    tbStatusEl.append(leftStat, rightStat);

    tbGridEl.innerHTML = '';
    if (list.length === 0) {
      const empty = document.createElement('div');
      empty.className = 'stm-tb-empty';
      empty.textContent = toolboxLoading
        ? 'Loading recovered catalog data...'
        : toolboxCat === 'ServerStorage'
          ? 'No ServerStorage items in current runtime state.'
          : 'No items match the current category and filter.';
      tbGridEl.append(empty);
      return;
    }

    const slice = list.slice(0, 80);
    for (const item of slice) {
      const card = document.createElement('div');
      card.className = 'stm-tb-card';
      card.dataset.assetId = String(item.assetId);

      const thumbWrap = document.createElement('div');
      thumbWrap.className = 'stm-tb-thumb-wrap';
      if (item.thumbnailUrl) {
        const img = document.createElement('img');
        img.className = 'stm-tb-thumb';
        img.src = item.thumbnailUrl;
        img.alt = item.name;
        img.loading = 'lazy';
        img.addEventListener('error', () => {
          img.remove();
          const fb = document.createElement('span');
          fb.textContent = item.className;
          thumbWrap.append(fb);
        });
        thumbWrap.append(img);
      } else {
        const fb = document.createElement('span');
        fb.textContent = item.className;
        thumbWrap.append(fb);
      }

      const favBtn = document.createElement('button');
      favBtn.type = 'button';
      favBtn.className = 'stm-tb-fav';
      if (favSet.has(item.assetId)) favBtn.classList.add('is-fav');
      favBtn.textContent = favSet.has(item.assetId) ? '*' : '+';
      favBtn.title = favSet.has(item.assetId) ? 'Remove from Favorites' : 'Add to Favorites';
      favBtn.addEventListener('click', (ev) => {
        ev.stopPropagation();
        if (favSet.has(item.assetId)) favSet.delete(item.assetId);
        else favSet.add(item.assetId);
        saveFavs();
        renderToolbox();
      });
      thumbWrap.append(favBtn);

      const nameEl = document.createElement('div');
      nameEl.className = 'stm-tb-name';
      nameEl.textContent = item.name;
      nameEl.title = item.name;

      const metaEl = document.createElement('div');
      metaEl.className = 'stm-tb-meta';
      metaEl.textContent = `${item.creatorName} | ${item.assetType}`;

      const insertBtn = document.createElement('button');
      insertBtn.type = 'button';
      insertBtn.className = 'stm-btn';
      insertBtn.textContent = `Insert ${item.className}`;
      insertBtn.addEventListener('click', () => {
        recordRecent(item);
        const sel = api.getSelection();
        const parentId = sel.length > 0 ? sel[0].id : undefined;
        api.runCommand('insertToolboxAssetAction', {
          assetId: item.assetId,
          name: item.name,
          assetType: item.assetType,
          className: item.className,
          creatorName: item.creatorName,
          category: item.category,
          parentId,
        });
        api.runCommand('insertObjectAction', {
          className: item.className,
          name: item.name,
          assetId: item.assetId,
          parentId,
          source: 'toolbox',
        });
      });

      card.append(thumbWrap, nameEl, metaEl, insertBtn);
      tbGridEl.append(card);
    }
  }

  function openToolbox(category?: ToolboxCategoryId): void {
    if (category) toolboxCat = category;
    toolboxEl.hidden = false;
    void ensureToolboxLoaded();
    renderToolbox();
  }

  tbSearch.addEventListener('input', () => {
    toolboxQuery = tbSearch.value;
    renderToolbox();
  });

  tbCloseBtn.addEventListener('click', () => {
    toolboxEl.hidden = true;
  });

  // ---- Game Settings Logic ----

  function renderFieldRow(tabName: string, spec: SettingsFieldSpec): HTMLElement {
    const row = document.createElement('div');
    row.className = 'stm-settings-row';

    const label = document.createElement('div');
    label.className = 'stm-settings-label';
    label.textContent = spec.label;

    const control = document.createElement('div');
    control.className = 'stm-settings-control';

    const val = spec.read(api.state);
    if (val === undefined || val === null) {
      const badge = document.createElement('span');
      badge.className = 'stm-not-recovered';
      badge.textContent = 'not recovered';
      control.append(badge);
    } else if (spec.type === 'boolean') {
      const chk = document.createElement('input');
      chk.type = 'checkbox';
      chk.checked = Boolean(val);
      chk.addEventListener('change', () => {
        api.runCommand('setGameSettingAction', { tab: tabName, key: spec.key, value: chk.checked });
      });
      control.append(chk);
    } else if (spec.type === 'select' && spec.options) {
      const sel = document.createElement('select');
      sel.className = 'stm-settings-select';
      const strVal = String(val);
      for (const opt of spec.options) {
        const o = document.createElement('option');
        o.value = opt;
        o.textContent = opt;
        if (opt === strVal) o.selected = true;
        sel.append(o);
      }
      sel.addEventListener('change', () => {
        api.runCommand('setGameSettingAction', { tab: tabName, key: spec.key, value: sel.value });
      });
      control.append(sel);
    } else {
      const inp = document.createElement('input');
      inp.className = 'stm-settings-input';
      inp.type = spec.type === 'number' ? 'number' : 'text';
      inp.value = String(val);
      inp.addEventListener('change', () => {
        const nextVal = spec.type === 'number' ? Number(inp.value) : inp.value;
        api.runCommand('setGameSettingAction', { tab: tabName, key: spec.key, value: nextVal });
      });
      control.append(inp);
    }

    row.append(label, control);
    return row;
  }

  function renderGameSettings(): void {
    settingsSidebar.innerHTML = '';
    for (const tab of GAME_SETTINGS_TABS) {
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'stm-settings-tab';
      if (tab === settingsTab) btn.classList.add('is-active');
      btn.textContent = tab;
      btn.dataset.settingsTab = tab;
      btn.addEventListener('click', () => {
        settingsTab = tab;
        renderGameSettings();
      });
      settingsSidebar.append(btn);
    }

    settingsContent.innerHTML = '';
    if (settingsTab === 'Advanced') {
      const subBar = document.createElement('div');
      subBar.className = 'stm-settings-subtabs';
      for (const sub of ADVANCED_SETTINGS_TABS) {
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'stm-settings-subtab';
        if (sub === advancedTab) btn.classList.add('is-active');
        btn.textContent = sub;
        btn.dataset.advancedTab = sub;
        btn.addEventListener('click', () => {
          advancedTab = sub;
          renderGameSettings();
        });
        subBar.append(btn);
      }
      settingsContent.append(subBar);

      const className = ADVANCED_CLASS_MAP[advancedTab];
      const sec = document.createElement('div');
      sec.className = 'stm-settings-section';
      const title = document.createElement('span');
      title.textContent = `${advancedTab} (${className})`;
      const insBtn = document.createElement('button');
      insBtn.type = 'button';
      insBtn.className = 'stm-btn';
      insBtn.textContent = `Insert ${className}`;
      insBtn.addEventListener('click', () => {
        api.runCommand('insertObjectAction', { className, source: 'gameSettings' });
      });
      sec.append(title, insBtn);
      settingsContent.append(sec);

      for (const field of getAdvancedFields(advancedTab)) {
        settingsContent.append(renderFieldRow(`Advanced.${advancedTab}`, field));
      }
    } else {
      const sec = document.createElement('div');
      sec.className = 'stm-settings-section';
      sec.textContent = settingsTab;
      settingsContent.append(sec);

      for (const field of getGameSettingsFields(settingsTab)) {
        settingsContent.append(renderFieldRow(settingsTab, field));
      }
    }
  }

  function openGameSettings(tab?: GameSettingsTabId, advancedSub?: AdvancedSettingsTabId): void {
    if (tab) settingsTab = tab;
    if (advancedSub) advancedTab = advancedSub;
    settingsBackdrop.hidden = false;
    renderGameSettings();
  }

  settingsCloseBtn.addEventListener('click', () => {
    settingsBackdrop.hidden = true;
  });
  settingsDoneBtn.addEventListener('click', () => {
    settingsBackdrop.hidden = true;
  });
  settingsBackdrop.addEventListener('click', (ev) => {
    if (ev.target === settingsBackdrop) {
      settingsBackdrop.hidden = true;
    }
  });

  // ---- Global Listeners & Lifecycle ----

  const onDocMouseDown = (ev: MouseEvent) => {
    const target = ev.target as Node | null;
    if (openMenus.length > 0 && target && !openMenus.some((m) => m.contains(target))) {
      closeContextMenusFrom(0);
    }
  };

  const onDocKeyDown = (ev: KeyboardEvent) => {
    if (ev.key === 'Escape') {
      if (openMenus.length > 0) {
        closeContextMenusFrom(0);
      } else if (!settingsBackdrop.hidden) {
        settingsBackdrop.hidden = true;
      }
    }
  };

  const onWinResize = () => {
    if (openMenus.length > 0) {
      closeContextMenusFrom(0);
    }
  };

  document.addEventListener('mousedown', onDocMouseDown);
  document.addEventListener('keydown', onDocKeyDown);
  window.addEventListener('resize', onWinResize);

  function closeAll(): void {
    closeContextMenusFrom(0);
    cmdBarEl.hidden = true;
    toolboxEl.hidden = true;
    settingsBackdrop.hidden = true;
  }

  function refresh(): void {
    if (!toolboxEl.hidden) renderToolbox();
    if (!settingsBackdrop.hidden) renderGameSettings();
    if (openMenus.length > 0) {
      const rect = openMenus[0].getBoundingClientRect();
      openContextMenu(rect.left, rect.top, lastContextTarget);
    }
  }

  const handle: StudioMenusHandle = {
    destroy() {
      document.removeEventListener('mousedown', onDocMouseDown);
      document.removeEventListener('keydown', onDocKeyDown);
      window.removeEventListener('resize', onWinResize);
      closeContextMenusFrom(0);
      root.remove();
      delete api.state.commandBar;
      delete api.state.toolbox;
      delete api.state.gameSettingsSurface;
      delete api.state.menusHandle;
    },
    openContextMenu,
    refresh,
    openCommandBar,
    runCommandBarLine,
    openToolbox,
    openGameSettings,
    closeAll,
  };

  // Expose Command Bar, Toolbox, and Game Settings surfaces through api.state.
  api.state.commandBar = {
    open: openCommandBar,
    close: () => { cmdBarEl.hidden = true; },
    toggle: () => {
      if (cmdBarEl.hidden) openCommandBar();
      else cmdBarEl.hidden = true;
    },
    run: runCommandBarLine,
    getHistory: () => cmdHistory.slice(),
    getOutput: () => cmdLog.slice(),
  };
  api.state.toolbox = {
    open: openToolbox,
    close: () => { toolboxEl.hidden = true; },
    categories: TOOLBOX_CATEGORIES,
  };
  api.state.gameSettingsSurface = {
    open: openGameSettings,
    close: () => { settingsBackdrop.hidden = true; },
    tabs: GAME_SETTINGS_TABS,
    advancedTabs: ADVANCED_SETTINGS_TABS,
  };
  api.state.menusHandle = handle;

  return handle;
}
