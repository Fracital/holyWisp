import './studio-menus.css';
import { isClassInsertable } from './studio-explorer.ts';
export {
  REFLECTION_EXPLORER_IMAGE_INDEX,
  REFLECTION_EXPLORER_ORDER,
  REFLECTION_NON_INSERTABLE_CLASSES,
  EXPLORER_SERVICE_ORDER,
  getExplorerImageIndex,
  getExplorerOrder,
  isClassInsertable,
} from './studio-explorer.ts';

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

// Recovered reflection metadata synced with Roblox Studio 0.751 ReflectionMetadata.xml (997 classes, 26 categories).
export const RECOVERED_CLASSES_BY_CATEGORY: Record<string, readonly string[]> = {
  "3D Interfaces": ["ClickDetector","Decal","Dialog","DialogChoice","DragDetector","MaterialVariant","ProximityPrompt","SurfaceAppearance","TerrainDetail","Texture"],
  "Adornments": ["ArcHandles","BoxHandleAdornment","ConeHandleAdornment","CylinderHandleAdornment","Handles","ImageHandleAdornment","LineHandleAdornment","PathfindingLink","PathfindingModifier","PyramidHandleAdornment","SelectionBox","SelectionSphere","SphereHandleAdornment","SurfaceSelection","WireframeHandleAdornment"],
  "Ads": ["AdGui","AdPlacement","AdPortal"],
  "Animations": ["Animation","AnimationController","AnimationPlayer","Animator","Bone","FaceControls","FollowRotationBoneBehavior","FollowTwistBoneBehavior","HandRigDescription","HumanoidRigDescription","IKControl","Motor6D"],
  "Avatar": ["Accessory","AirController","AvatarAccessoryRules","AvatarAnimationRules","AvatarBodyRules","AvatarClothingRules","AvatarCollisionRules","AvatarRules","BodyColors","BuoyancySensor","ClimbController","ControllerManager","ControllerPartSensor","ForceField","GroundController","Hat","Humanoid","Pants","Shirt","ShirtGraphic","SwimController"],
  "Constraints": ["AlignOrientation","AlignPosition","AngularVelocity","AnimationConstraint","Attachment","BallSocketConstraint","CylindricalConstraint","HingeConstraint","LinearVelocity","LineForce","NoCollisionConstraint","Plane","PlaneConstraint","PrismaticConstraint","RigidConstraint","RodConstraint","RopeConstraint","SlidingBallConstraint","SpringConstraint","Torque","TorsionSpringConstraint","UniversalConstraint","VectorForce","WeldConstraint"],
  "Effects": ["Beam","Explosion","Fire","Highlight","ParticleEmitter","Smoke","Sparkles","Trail","WrapDeformer","WrapLayer","WrapTarget","WrapTextureTransfer"],
  "Environment": ["Atmosphere","Clouds","Sky"],
  "GUI": ["BillboardGui","CanvasGroup","Frame","GuiButton","ImageButton","ImageLabel","InputActionLabel","ParticleEmitter2D","Path2D","ScreenGui","ScrollingFrame","SurfaceGui","SurfaceGuiBase","TextBox","TextButton","TextLabel","UIAspectRatioConstraint","UIBlur","UICorner","UIDragDetector","UIFlexItem","UIGradient","UIGridLayout","UIGridStyleLayout","UIListLayout","UIPadding","UIPageLayout","UIScale","UIShadow","UISizeConstraint","UIStroke","UITableLayout","UITextSizeConstraint","VideoFrame","ViewportFrame"],
  "Input": ["ControlState","InputAction","InputBinding","InputContext"],
  "Interaction": ["Seat","SpawnLocation","Team","Tool","VehicleSeat"],
  "Legacy Body Movers": ["BodyAngularVelocity","BodyForce","BodyGyro","BodyPosition","BodyThrust","BodyVelocity","RocketPropulsion"],
  "Lights": ["Light","PointLight","SpotLight","SurfaceLight"],
  "Localization": ["LocalizationTable"],
  "Meshes": ["BevelMesh","BlockMesh","CharacterMesh","CylinderMesh","SpecialMesh"],
  "Parts": ["CornerWedgePart","MeshPart","Part","TrussPart","WedgePart"],
  "Physics": ["Constraint"],
  "Post Processing Effects": ["BloomEffect","BlurEffect","ColorCorrectionEffect","ColorGradingEffect","DepthOfFieldEffect","SunRaysEffect"],
  "Scripting": ["Actor","AuroraScript","BindableEvent","BindableFunction","LocalScript","ModuleScript","RemoteEvent","RemoteFunction","RenderingTest","Script","TextDocument","UnreliableRemoteEvent"],
  "Sensors": ["AtmosphereSensor","FluidForceSensor","PhysicsActivitySensor"],
  "Sounds": ["AudioAnalyzer","AudioChannelMixer","AudioChannelSplitter","AudioChorus","AudioCompressor","AudioDeviceInput","AudioDeviceOutput","AudioDistortion","AudioEcho","AudioEmitter","AudioEqualizer","AudioFader","AudioFDNReverb","AudioFilter","AudioFlanger","AudioGate","AudioLimiter","AudioListener","AudioPitchShifter","AudioPlayer","AudioRecorder","AudioReverb","AudioSpeechToText","AudioStreamReader","AudioStreamWriter","AudioTextToSpeech","AudioTremolo","AudioWindSynthesizer","ChorusSoundEffect","CompressorSoundEffect","DistortionSoundEffect","EchoSoundEffect","EqualizerSoundEffect","FlangeSoundEffect","PitchShiftSoundEffect","ReverbSoundEffect","Sound","SoundGroup","TremoloSoundEffect","Wire"],
  "Styling": ["StyleBase","StyleDerive","StyleLink","StyleQuery","StyleRule","StyleSheet"],
  "Text Chat": ["BubbleChatConfiguration","ChannelTabsConfiguration","ChatInputBarConfiguration","ChatWindowConfiguration","PlayerRole","TextChannel","TextChannelWindow","TextChatCommand","TextChatService","TextSource"],
  "Uncategorized": ["AccessoryDescription","AccountService","Accoutrement","AchievementService","ActivityHistoryEventService","AdService","AdvancedDragger","AnalyticsService","AnimatedImageService","AnimationBinding","AnimationClip","AnimationClipProvider","AnimationFromVideoCreatorService","AnimationFromVideoCreatorStudioService","AnimationGraphDefinition","AnimationImportData","AnimationNode","AnimationNodeDefinition","AnimationRigData","AnimationStreamTrack","AnimationTrack","AnimationValueNodeDefinition","AnimationValueOutputDefinition","Annotation","AnnotationsService","AppAgeSignalsService","AppHandle","AppLifecycleObserverService","AppRatingPromptService","AppStorageService","AppUpdateService","AssetCounterService","AssetDeliveryProxy","AssetImportService","AssetImportSession","AssetManagerService","AssetPatchSettings","AssetQualityService","AssetService","AssetSoundEffect","AudioFocusService","AudioPages","AudioSearchParams","AuroraScriptObject","AuroraScriptService","AuroraService","AuthService","AvatarAbilityRules","AvatarChatService","AvatarCreationService","AvatarEditorService","AvatarEffectDescription","AvatarImportService","AvatarSettings","BackendReplicatedStorage","BackendServerScriptService","BackendServerStorage","Backpack","BackpackItem","BadgeService","BanHistoryPages","BaseCoreGuiConfiguration","BaseImportData","BasePart","BasePlayerGui","BaseRemoteEvent","BaseScript","BaseWrap","BinaryStringValue","BodyMover","BodyPartDescription","BranchService","Breakpoint","BrowserService","BubbleChatMessageProperties","BugReporterService","CacheableContentProvider","CallingService","CalloutService","Camera","Capture","CaptureService","CapturesPages","CapturesViewConfiguration","CatalogPages","ChangeHistoryService","ChangeHistoryStreamingService","ChannelSelectorSoundEffect","CharacterAppearance","Chat","ChatService","ChatWindowMessageProperties","ClientReplicator","ClientStorageService","Clothing","CloudClientService","CloudCRUDService","CloudExecutionService","CloudLocalizationTable","ClusterPacketCache","Collaborator","CollaboratorsService","CollectionService","CommerceService","CompositeValueCurve","ComputeFunctionEditingService","ComputeFunctionService","ConfigService","ConfigSnapshot","Configuration","ConfigureServerService","ConnectivityService","ContentProvider","ContextActionService","Controller","ControllerBase","ControllerSensor","ControllerService","CookiesService","CoreGui","CoreGuiConfiguration","CorePackages","CoreScript","CoreScriptDebuggingManagerHelper","CoreScriptSyncService","CreationDBService","CreatorStoreService","CrossDMCommandService","CrossDMScriptChangeListener","CSGDictionaryService","CurveAnimation","CustomEvent","CustomEventReceiver","CustomFaceControls","CustomLog","CustomSoundEffect","DataModel","DataModelChangeLogService","DataModelDiff","DataModelMesh","DataModelSession","DataStore","DataStoreGetOptions","DataStoreIncrementOptions","DataStoreInfo","DataStoreKey","DataStoreKeyInfo","DataStoreKeyPages","DataStoreListingPages","DataStoreObjectVersionInfo","DataStoreOptions","DataStorePages","DataStoreService","DataStoreSetOptions","DataStoreVersionPages","Debris","DebuggablePluginWatcher","DebuggerBreakpoint","DebuggerConnection","DebuggerConnectionManager","DebuggerLuaResponse","DebuggerManager","DebuggerUIService","DebuggerVariable","DebuggerWatch","DebugSettings","DeferredAssetManagerService","DesignFoundationsService","DeviceDisplayService","DeviceIdService","DigitsRigDescription","DisplayWakeLock","DockWidgetPluginGui","DraftsService","Dragger","DraggerService","DynamicRotate","EditableImage","EditableMesh","EditableService","EditorSourceService","EncodingService","EulerRotationCurve","EventIngestService","ExampleV2Service","ExecutedRemoteCommand","ExperienceAuthService","ExperienceInviteOptions","ExperienceNotificationService","ExperienceService","ExperienceStateCaptureService","ExperienceStateRecordingService","ExplorerFilter","ExplorerFilterAutocompleter","ExplorerServiceVisibilityService","ExternalIdentityService","FaceAnimatorService","FaceInstance","FacialAgeEstimationService","FacialAnimationRecordingService","FacialAnimationStreamingServiceStats","FacialAnimationStreamingServiceV2","FacialAnimationStreamingSubsessionStats","FacsImportData","Feature","FeatureMatchingService","FeatureMatchingSession","FeatureMatchingTable","FeatureRestrictionManager","FeatureSearchParams","File","FileManagerService","FileMesh","FilePickerService","FileSyncReplicationService","Flag","FlagStand","FlagStandService","FloatCurve","FloorWire","FlyweightService","Folder","FormFactorPart","FriendPages","FriendsCallingInstance","FriendsCallingParticipant","FriendsCallingService","FriendService","FunctionalTest","GameDownloaderService","GamepadService","GamePassService","GameSettings","GeneratedFolder","GenerationService","GenericChallengeService","GenericSettings","Geometry","GeometryService","GetTextBoundsParams","GlobalDataStore","GlobalSettings","Glue","GongService","GroupImportData","GroupService","GuiBase","GuiBase2d","GuiBase3d","GuidRegistryService","GuiLabel","GuiMain","GuiObject","GuiService","HandleAdornment","HandlesBase","HapticEffect","HapticService","HarmonyService","HeapProfilerService","HeatmapQueryService","HeatmapService","HeightmapImporterService","HiddenPlayerService","HiddenSurfaceRemovalAsset","Hint","Hole","Hopper","HopperBin","HSRDataContentProvider","HttpRbxApiService","HttpRequest","HttpService","HumanoidController","HumanoidDescription","ILegacyStudioBridge","ImageScreenCaptureService","ImportSession","IncrementalPatchBuilder","InputDebugService","InputObject","InputReplayService","InsertService","Instance","InstanceAdornment","InstanceExtensionsService","InstanceFileSyncService","InstanceRegistryService","IntegrityService","IntentService","InternalMessagingService","InternalMessagingServiceVerifier","InternalSyncItem","InternalSyncService","IntersectOperation","InventoryPages","Item","IXPService","JointImportData","JointInstance","JointsService","KeyboardService","Keyframe","KeyframeMarker","KeyframeSequence","KeyframeSequenceProvider","LanguageService","LayerCollector","LegacyStudioBridge","Lighting","LinkedInstanceService","LinkingService","LiveScriptingService","LiveSyncService","LoadedFile","LoadedFileService","LocalBackpack","LocalBackpackItem","LocalDebuggerConnection","LocalizationService","LocalStorageService","LodDataEntity","LodDataService","Logger","LoginService","LogReporterService","LogService","LuaSettings","LuaSourceContainer","LuauExpression","LuauExpressionService","LuauScriptAnalyzerService","LuaWebService","MakeupDescription","ManualGlue","ManualSurfaceJointInstance","ManualWeld","MarkerCurve","MarketplaceService","MatchmakingService","MaterialGenerationService","MaterialImportData","MaterialService","MemoryStoreDistributedCounter","MemoryStoreHashMap","MemoryStoreHashMapPages","MemoryStoreQueue","MemoryStoreService","MemoryStoreSortedMap","MemStorageConnection","MemStorageService","MeshContentProvider","MeshImportData","Message","MessageBusConnection","MessageBusService","MessagingService","MetaBreakpoint","MetaBreakpointContext","MetaBreakpointManager","MicroProfilerService","MLModelDeliveryService","MLService","MLSession","Model","ModelInfoService","ModerationService","MomentsService","Motor","MotorFeature","Mouse","MouseService","MultipleDocumentInterfaceInstance","NavigationGenerator","NavigationLink","NavigationMeshConfiguration","NavigationModifier","NavigationPathFollower","NavigationService","NegateOperation","NetworkClient","NetworkMarker","NetworkPeer","NetworkReplicator","NetworkServer","NetworkSettings","Noise","NonReplicatedCSGDictionaryService","NotificationService","NumberPose","Object","OmniRecommendationsService","OpenCloudApiV1","OpenCloudService","OperationGraph","OrderedDataStore","OutfitPages","OutputLink","PackageLink","Packages","PackageService","PackageUIService","Pages","ParabolaAdornment","ParallelRampPart","PartAdornment","ParticipantHandle","PartOperation","PartOperationAsset","PartPairLasso","PartyEmulatorService","PatchBundlerFileWatch","PatchMapping","Path","Path3D","PathfindingService","PausedState","PausedStateBreakpoint","PausedStateException","PerformanceControlService","PermissionsService","PhysicsService","PhysicsSettings","PickedFile","PinShortcutService","PlaceAssetIdsService","PlaceSettings","PlacesService","PlaceStatsService","Platform","PlatformCloudStorageService","PlatformFriendsService","PlatformLibraries","Player","PlayerData","PlayerDataService","PlayerEmulatorService","PlayerGui","PlayerHydrationService","PlayerListConfiguration","PlayerMouse","Players","PlayerScripts","PlayerViewService","Plugin","PluginAction","PluginCapabilities","PluginConnection","PluginConnectionService","PluginDebugService","PluginDragEvent","PluginGui","PluginGuiService","PluginManagementService","PluginManager","PluginManagerInterface","PluginMenu","PluginMouse","PluginPolicyService","PluginService","PluginToolbar","PluginToolbarButton","PointsService","PolicyService","PopLatencyService","Pose","PoseBase","PostEffect","Preloaded","PrismPart","ProceduralBehaviorSchedulerService","ProceduralModel","ProcessInstancePhysicsService","ProfilingItem","ProjectService","ProximityPromptService","PublishService","PVAdornment","PVInstance","PyramidPart","QueueMessage","QueueService","QWidgetPluginGui","RbxAnalyticsService","RealtimeMedia","RecommendationPages","RecommendationService","ReflectionMetadata","ReflectionMetadataCallbacks","ReflectionMetadataClass","ReflectionMetadataClasses","ReflectionMetadataEnum","ReflectionMetadataEnumItem","ReflectionMetadataEnums","ReflectionMetadataEvents","ReflectionMetadataFunctions","ReflectionMetadataItem","ReflectionMetadataMember","ReflectionMetadataProperties","ReflectionMetadataYieldFunctions","ReflectionService","RelativeGui","RemoteCommandService","RemoteCursorService","RemoteDebuggerServer","RenderSettings","ReplicatedFirst","ReplicatedStorage","RequestOrchestratorService","RibbonNotificationService","RightAngleRampPart","RobloxPluginGuiService","RobloxReplicatedStorage","RobloxSerializableInstance","RobloxServerStorage","RolloutValidation","RolloutValidationService","RomarkRbxAnalyticsService","RomarkService","RootImportData","RootInstance","Rotate","RotateP","RotateV","RotationCurve","RTAnimationTracker","RtMessagingService","RunningAverageItemDouble","RunningAverageItemInt","RunningAverageTimeIntervalItem","RunService","RuntimeContentService","RuntimeScriptService","SafetyService","SceneAnalysisService","SceneSnapshot","ScreenshotCapture","ScreenshotHud","ScriptBuilder","ScriptChangeService","ScriptCloneWatcher","ScriptCloneWatcherHelper","ScriptCommitService","ScriptContext","ScriptDebugger","ScriptDebuggerService","ScriptDiagnosticsService","ScriptDocument","ScriptEditorService","ScriptProfilerService","ScriptRegistrationService","ScriptRuntime","ScriptScannerService","ScriptService","Selection","SelectionHighlightManager","SelectionLasso","SelectionPartLasso","SelectionPointLasso","SelfViewConfiguration","SensorBase","SerializationService","ServerReplicator","ServerScriptService","ServerStorage","ServiceProvider","ServiceVisibilityService","SessionCheckService","SessionService","SessionStorage","SharedTableRegistry","SkateboardController","SkateboardPlatform","Skin","SlimAnimationDataEntity","SlimAnimationReplicationService","SlimContentProvider","SlimDebugSettings","SlimReplicationService","SlimService","SmoothVoxelsUpgraderService","Snap","SocialService","SolidModelContentProvider","SoundEffect","SoundService","SoundShimService","SpawnerService","StackFrame","StandalonePluginScripts","StandardPages","StandardQueue","StarterCharacterScripts","StarterGear","StarterGui","StarterPack","StarterPlayer","StarterPlayerScripts","StartPageService","StartupMessageService","StateMachineDefinition","StateMachineTransitionDefinition","Stats","StatsItem","Status","StockSound","StopWatchReporter","Studio","StudioActionOverride","StudioAssetService","StudioAttachment","StudioCallout","StudioCameraService","StudioCaptureService","StudioData","StudioDeviceEmulatorService","StudioDeviceSimulatorService","StudioObjectBase","StudioPublishService","StudioScreenshotCapture","StudioScriptDebugEventListener","StudioSdkService","StudioService","StudioTestService","StudioTheme","StudioUserService","StudioWidget","StudioWidgetsService","StylingService","SyncScriptBuilder","SystemThemeService","TaskScheduler","TeamCreateData","TeamCreatePublishService","TeamCreateService","Teams","TelemetryService","TeleportAsyncResult","TeleportOptions","TeleportService","TemporaryCageMeshProvider","TemporaryScriptService","Terrain","TerrainIterateOperation","TerrainModifyOperation","TerrainReadOperation","TerrainRegion","TerrainWriteOperation","TestCase","TestCoordinatorService","TestDiscovery","TestExecutionContext","TestFailure","TestResult","TestRunRequest","TestRunResult","TestService","TestSuite","TextBoxService","TextChatConfigurations","TextChatMessage","TextChatMessageProperties","TextFilterResult","TextFilterTranslatedResult","TextGenerator","TextService","TextureGenerationPartGroup","TextureGenerationService","TextureGenerationUnwrappingRequest","ThirdPartyUserService","ThreadState","TimerService","ToastNotificationService","TotalCountTimeIntervalItem","TouchInputService","TouchTransmitter","TraceRouteService","TracerService","TrackerLodController","TrackerStreamAnimation","Translator","TriangleMeshPart","TutorialService","Tween","TweenBase","TweenService","UGCAvatarService","UGCValidationService","UIBase","UIComponent","UIConstraint","UIDragDetectorService","UILayout","UnionOperation","UniqueIdLookupService","UnvalidatedAssetService","UserGameSettings","UserInputService","UserService","UserSettings","UserStorageService","ValueCurve","Vector3Curve","VehicleController","VelocityMotor","VersionControlService","VideoCapture","VideoCaptureService","VideoDeviceInput","VideoDisplay","VideoPlayer","VideoSampler","VideoScreenCaptureService","VideoService","ViewportCamera","VirtualFileSystem","VirtualInput","VirtualInputManager","VirtualUser","VisibilityCheckDispatcher","Visit","VisualizationMode","VisualizationModeCategory","VisualizationModeService","VoiceChatInternal","VoiceChatService","VoxelBuffer","VRService","VRStatusService","WebSocketClient","WebSocketService","WebStreamClient","WebViewService","Weld","WindowProtocolService","Workspace","WorkspaceAnnotation","WorldRoot","WrapContentProvider"],
  "Values": ["BoolValue","BrickColorValue","CFrameValue","Color3Value","DoubleConstrainedValue","IntConstrainedValue","IntValue","NumberValue","ObjectValue","RayValue","StringValue","ValueBase","Vector3Value"],
  "World": ["WorldModel"],
};

export const RECOVERED_CLASS_NAMES: readonly string[] = Object.values(
  RECOVERED_CLASSES_BY_CATEGORY,
).flat();

export const RECOVERED_CLASS_SET: ReadonlySet<string> = new Set(RECOVERED_CLASS_NAMES);
export const RECOVERED_CLASS_COUNT = RECOVERED_CLASS_NAMES.length;

// Real Roblox Enum.Material values (Studio 0.751) used by Material submenu and Command Bar Enum.Material.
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
];

interface BrickColorEntry {
  number: number;
  name: string;
  rgb: readonly [number, number, number];
}

// Canonical Roblox BrickColor palette entries (Studio Color picker & Command Bar BrickColor.new).
const STUDIO_BRICK_COLORS: readonly BrickColorEntry[] = [
  { number: 1, name: 'White', rgb: [242, 243, 243] },
  { number: 1001, name: 'Institutional white', rgb: [248, 248, 248] },
  { number: 315, name: 'Pearl', rgb: [231, 231, 236] },
  { number: 208, name: 'Light stone grey', rgb: [229, 228, 223] },
  { number: 1002, name: 'Mid gray', rgb: [205, 205, 205] },
  { number: 194, name: 'Medium stone grey', rgb: [163, 162, 165] },
  { number: 264, name: 'Fossil', rgb: [159, 161, 172] },
  { number: 199, name: 'Dark stone grey', rgb: [99, 95, 98] },
  { number: 317, name: 'Smoky grey', rgb: [91, 93, 105] },
  { number: 26, name: 'Black', rgb: [27, 42, 53] },
  { number: 1003, name: 'Really black', rgb: [17, 17, 17] },
  { number: 21, name: 'Bright red', rgb: [196, 40, 28] },
  { number: 1004, name: 'Really red', rgb: [255, 0, 0] },
  { number: 310, name: 'Maroon', rgb: [117, 0, 0] },
  { number: 153, name: 'Sand red', rgb: [149, 121, 119] },
  { number: 192, name: 'Reddish brown', rgb: [105, 64, 40] },
  { number: 217, name: 'Brown', rgb: [124, 92, 70] },
  { number: 18, name: 'Nougat', rgb: [204, 142, 105] },
  { number: 5, name: 'Brick yellow', rgb: [215, 197, 154] },
  { number: 329, name: 'Linen', rgb: [175, 148, 131] },
  { number: 106, name: 'Bright orange', rgb: [218, 133, 65] },
  { number: 1005, name: 'Deep orange', rgb: [255, 176, 0] },
  { number: 105, name: 'Light orange', rgb: [234, 184, 146] },
  { number: 24, name: 'Bright yellow', rgb: [245, 205, 48] },
  { number: 226, name: 'Cool yellow', rgb: [253, 234, 141] },
  { number: 333, name: 'Gold', rgb: [239, 184, 56] },
  { number: 37, name: 'Bright green', rgb: [75, 151, 75] },
  { number: 1020, name: 'Lime green', rgb: [0, 255, 0] },
  { number: 28, name: 'Dark green', rgb: [40, 127, 71] },
  { number: 141, name: 'Earth green', rgb: [39, 70, 45] },
  { number: 1022, name: 'Camo', rgb: [58, 125, 21] },
  { number: 151, name: 'Sand green', rgb: [120, 144, 130] },
  { number: 330, name: 'Olive', rgb: [193, 190, 66] },
  { number: 23, name: 'Bright blue', rgb: [13, 105, 172] },
  { number: 1010, name: 'Really blue', rgb: [0, 0, 255] },
  { number: 102, name: 'Medium blue', rgb: [110, 153, 202] },
  { number: 11, name: 'Pastel Blue', rgb: [128, 187, 219] },
  { number: 1011, name: 'Navy blue', rgb: [0, 32, 96] },
  { number: 135, name: 'Sand blue', rgb: [116, 134, 157] },
  { number: 1019, name: 'Toothpaste', rgb: [0, 255, 255] },
  { number: 107, name: 'Cyan', rgb: [9, 137, 207] },
  { number: 320, name: 'Teal', rgb: [18, 238, 212] },
  { number: 104, name: 'Bright violet', rgb: [107, 50, 124] },
  { number: 1031, name: 'Royal purple', rgb: [98, 37, 209] },
  { number: 1016, name: 'Pink', rgb: [255, 102, 204] },
  { number: 1032, name: 'Hot pink', rgb: [255, 0, 191] },
  { number: 1015, name: 'Magenta', rgb: [170, 0, 170] },
  { number: 294, name: 'Quill grey', rgb: [223, 223, 222] },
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
  hasClipboard?: boolean;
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
  const hasClipboard = ctx.hasClipboard !== false;
  const hasSymbol = ctx.hasSymbolAtCursor !== false;

  // Grounded in ScriptTextEditor.cpp:107-136, DebuggerClient.cpp, and RBXMainWindow.ui.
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
      disabled: ro || !hasClipboard,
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
      label: 'Go to Declaration',
      shortcut: 'F12',
      icon: null,
      disabled: isEmpty || !hasSymbol,
      onSelect: cb.onGoToDeclaration,
    },
    { kind: 'separator' },
    {
      kind: 'item',
      id: 'script.find',
      label: 'Find...',
      shortcut: 'Ctrl+F',
      icon: null,
      onSelect: cb.onFind,
    },
    {
      kind: 'item',
      id: 'script.replace',
      label: 'Replace...',
      shortcut: 'Ctrl+H',
      icon: null,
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
      label: 'Toggle Comment Selection',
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
  const hasClipboard = ctx.hasClipboardValue !== false;
  const isDefault = Boolean(ctx.isDefaultValue);

  return [
    {
      kind: 'item',
      id: 'properties.copyValue',
      label: 'Copy Value',
      shortcut: 'Ctrl+C',
      icon: '/studio-icons/ribbon_copy_16.png',
      disabled: !hasProp,
      onSelect: cb.onCopyValue,
    },
    {
      kind: 'item',
      id: 'properties.pasteValue',
      label: 'Paste Value',
      shortcut: 'Ctrl+V',
      icon: '/studio-icons/ribbon_paste_16.png',
      disabled: !hasProp || ro || !hasClipboard,
      onSelect: cb.onPasteValue,
    },
    {
      kind: 'item',
      id: 'properties.resetToDefault',
      label: 'Reset to Default',
      icon: '/studio-icons/terrain/Reset.png',
      disabled: !hasProp || ro || isDefault,
      onSelect: cb.onResetToDefault,
    },
    { kind: 'separator' },
    {
      kind: 'item',
      id: 'properties.collapseAll',
      label: 'Collapse All Categories',
      icon: '/studio-icons/ctx_collapseall.png',
      onSelect: cb.onCollapseAllCategories,
    },
    {
      kind: 'item',
      id: 'properties.expandAll',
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

  // Grounded in RobloxTextOutputWidget.cpp:61-78 (Copy, sep, Select All, Clear Output).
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
  ];
}

export interface DocTabContextState {
  canClose?: boolean;
  canCloseOthers?: boolean;
  canCloseAll?: boolean;
  canCloseRight?: boolean;
  hasTabsToRight?: boolean;
  hasOtherTabs?: boolean;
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
  const canCloseRight =
    ctx.canCloseRight !== undefined
      ? Boolean(ctx.canCloseRight)
      : ctx.hasTabsToRight !== undefined
        ? Boolean(ctx.hasTabsToRight)
        : true;
  const canCloseOthers =
    ctx.canCloseOthers !== undefined
      ? Boolean(ctx.canCloseOthers)
      : ctx.hasOtherTabs !== undefined
        ? Boolean(ctx.hasOtherTabs)
        : true;

  // Real Studio 0.578 document tab menu has ONLY these two items (no icons, no separators).
  return [
    {
      kind: 'item',
      id: 'doctab.closeRight',
      label: 'Close Tabs to the Right',
      icon: null,
      disabled: !canCloseRight,
      onSelect: cb.onCloseTabsToRight,
    },
    {
      kind: 'item',
      id: 'doctab.closeOthers',
      label: 'Close Other Tabs',
      icon: null,
      disabled: !canCloseOthers,
      onSelect: cb.onCloseOtherTabs,
    },
  ];
}

export interface CommandBarContextState {
  hasSelection?: boolean;
  isEmpty?: boolean;
  readOnly?: boolean;
  hasClipboard?: boolean;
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
  const ro = Boolean(ctx.readOnly);
  const hasClipboard = ctx.hasClipboard !== false;

  // Standard Qt QLineEdit::createStandardContextMenu items (no Clear item).
  return [
    {
      kind: 'item',
      id: 'cmdbar.cut',
      label: 'Cut',
      shortcut: 'Ctrl+X',
      icon: '/studio-icons/ribbon_cut_16.png',
      disabled: ro || !hasSel,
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
      disabled: ro || !hasClipboard,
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
  ];
}

let activeStandaloneCtxCleanup: (() => void) | null = null;
let activeMountCtxCleanup: (() => void) | null = null;

export function closeStudioContextMenu(): void {
  if (activeStandaloneCtxCleanup) {
    const fn = activeStandaloneCtxCleanup;
    activeStandaloneCtxCleanup = null;
    fn();
  }
  if (activeMountCtxCleanup) {
    const fn = activeMountCtxCleanup;
    activeMountCtxCleanup = null;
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
  if (typeof document === 'undefined' || items.length === 0) return () => {};

  const host = opts?.container || document.body;
  const doc = host.ownerDocument || document;
  const win = doc.defaultView || window;
  const prevFocus = doc.activeElement as HTMLElement | null;
  const openPanels: HTMLElement[] = [];

  const closeFrom = (level: number) => {
    while (openPanels.length > level) {
      const p = openPanels.pop();
      p?.remove();
    }
  };

  const clampPanel = (panel: HTMLElement, px: number, py: number, anchor?: DOMRect) => {
    const pad = 6;
    const vw = win.innerWidth;
    const vh = win.innerHeight;
    panel.style.left = '0px';
    panel.style.top = '0px';
    const rect = panel.getBoundingClientRect();
    let left = Number.isFinite(px) ? px : pad;
    let top = Number.isFinite(py) ? py : pad;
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
      if (left + rect.width + pad > vw) left = Math.max(pad, left - rect.width);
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
    // Collapse leading, trailing, and consecutive separators (Qt QMenu parity)
    const normalized: StudioQtContextMenuItem[] = [];
    for (const item of list) {
      if (item.kind === 'separator') {
        if (normalized.length === 0 || normalized[normalized.length - 1].kind === 'separator') continue;
      }
      normalized.push(item);
    }
    while (normalized.length > 0 && normalized[normalized.length - 1].kind === 'separator') {
      normalized.pop();
    }

    const panel = doc.createElement('div');
    panel.className = level === 0 ? 'st-ctx-menu' : 'st-ctx-submenu';
    panel.setAttribute('role', 'menu');
    if (level === 0 && opts?.menuId) {
      panel.dataset.ctxMenuId = opts.menuId;
      panel.setAttribute('aria-label', opts.menuId);
    }
    panel.addEventListener('contextmenu', (ev) => {
      ev.preventDefault();
      ev.stopPropagation();
    });
    panel.addEventListener('mousedown', (ev) => {
      // Preserve Script Editor / Output / Command Bar text selection when clicking context menu items
      ev.preventDefault();
    });

    const totalMenuItems = normalized.filter((e) => e.kind === 'item').length;
    let menuItemPos = 0;

    for (const entry of normalized) {
      if (entry.kind === 'separator') {
        const sep = doc.createElement('div');
        sep.className = 'st-ctx-sep';
        sep.setAttribute('role', 'separator');
        panel.appendChild(sep);
        continue;
      }

      menuItemPos++;
      const btn = doc.createElement('button');
      btn.type = 'button';
      btn.className = 'st-ctx-item';
      btn.setAttribute('role', entry.checked !== undefined ? 'menuitemcheckbox' : 'menuitem');
      btn.setAttribute('aria-posinset', String(menuItemPos));
      btn.setAttribute('aria-setsize', String(totalMenuItems));
      if (entry.checked !== undefined) {
        btn.setAttribute('aria-checked', entry.checked ? 'true' : 'false');
      }
      btn.dataset.ctxId = entry.id;
      if (entry.disabled) {
        btn.disabled = true;
        btn.classList.add('is-disabled');
      }

      const ico = doc.createElement('span');
      ico.className = 'st-ctx-icon';
      ico.setAttribute('aria-hidden', 'true');
      const iconUrl = entry.icon || (entry.checked ? '/studio-icons/ribbon_checkbox_checked_16.png' : null);
      if (iconUrl) {
        const img = doc.createElement('img');
        img.src = iconUrl;
        img.width = 16;
        img.height = 16;
        img.alt = '';
        img.draggable = false;
        ico.appendChild(img);
      }
      btn.appendChild(ico);

      const lbl = doc.createElement('span');
      lbl.className = 'st-ctx-label';
      lbl.textContent = entry.label;
      btn.appendChild(lbl);

      if (entry.shortcut) {
        const sc = doc.createElement('span');
        sc.className = 'st-ctx-shortcut';
        sc.textContent = entry.shortcut;
        btn.setAttribute('aria-keyshortcuts', entry.shortcut);
        btn.appendChild(sc);
      }

      if (entry.submenu && entry.submenu.length > 0) {
        const arrow = doc.createElement('span');
        arrow.className = 'st-ctx-arrow';
        arrow.setAttribute('aria-hidden', 'true');
        btn.appendChild(arrow);
        btn.setAttribute('aria-haspopup', 'menu');
        btn.setAttribute('aria-expanded', 'false');
        const openSub = () => {
          if (entry.disabled) return;
          panel.querySelectorAll('.st-ctx-item.is-active').forEach((el) => el.classList.remove('is-active'));
          panel.querySelectorAll('.st-ctx-item[aria-expanded="true"]').forEach((el) => el.setAttribute('aria-expanded', 'false'));
          btn.classList.add('is-active');
          btn.setAttribute('aria-expanded', 'true');
          const r = btn.getBoundingClientRect();
          renderLevel(entry.submenu!, level + 1, r.right, r.top, r);
        };
        btn.addEventListener('mouseenter', openSub);
        btn.addEventListener('click', (ev) => {
          ev.stopPropagation();
          openSub();
        });
      } else {
        btn.addEventListener('mouseenter', () => {
          panel.querySelectorAll('.st-ctx-item.is-active').forEach((el) => el.classList.remove('is-active'));
          panel.querySelectorAll('.st-ctx-item[aria-expanded="true"]').forEach((el) => el.setAttribute('aria-expanded', 'false'));
          if (!entry.disabled) btn.classList.add('is-active');
          closeFrom(level + 1);
        });
        if (!entry.disabled) {
          btn.addEventListener('click', (ev) => {
            ev.stopPropagation();
            cleanup();
            entry.onSelect?.();
          });
        }
      }

      panel.appendChild(btn);
    }

    host.appendChild(panel);
    openPanels.push(panel);
    clampPanel(panel, px, py, anchor);
  };

  const getEnabledItems = (panel: HTMLElement): HTMLButtonElement[] =>
    Array.from(panel.querySelectorAll<HTMLButtonElement>('.st-ctx-item:not(:disabled)'));

  const setActiveItem = (panel: HTMLElement, btn: HTMLButtonElement | null) => {
    panel.querySelectorAll('.st-ctx-item.is-active').forEach((el) => el.classList.remove('is-active'));
    if (btn) {
      btn.classList.add('is-active');
      btn.focus({ preventScroll: true });
    }
  };

  const onMouseDown = (ev: MouseEvent) => {
    const t = ev.target as Node | null;
    if (t && openPanels.some((p) => p.contains(t))) return;
    cleanup();
  };
  const onKeyDown = (ev: KeyboardEvent) => {
    if (!ev.key || ev.isComposing || ev.keyCode === 229) return;
    if (ev.key === 'Escape') {
      ev.preventDefault();
      if (openPanels.length > 1) {
        closeFrom(openPanels.length - 1);
        const parent = openPanels[openPanels.length - 1];
        const active = parent?.querySelector<HTMLButtonElement>('.st-ctx-item.is-active');
        if (active) {
          active.setAttribute('aria-expanded', 'false');
          active.focus({ preventScroll: true });
        }
      } else {
        cleanup();
        if (prevFocus && prevFocus.isConnected && typeof prevFocus.focus === 'function') {
          prevFocus.focus({ preventScroll: true });
        }
      }
      return;
    }
    const topPanel = openPanels[openPanels.length - 1];
    if (!topPanel) return;
    const enabled = getEnabledItems(topPanel);
    if (enabled.length === 0) return;
    const curIdx = enabled.findIndex((b) => b.classList.contains('is-active') || b === doc.activeElement);

    if (ev.key === 'ArrowDown') {
      ev.preventDefault();
      const next = enabled[(curIdx + 1) % enabled.length];
      setActiveItem(topPanel, next);
    } else if (ev.key === 'ArrowUp') {
      ev.preventDefault();
      const prev = enabled[curIdx <= 0 ? enabled.length - 1 : curIdx - 1];
      setActiveItem(topPanel, prev);
    } else if (ev.key === 'Home') {
      ev.preventDefault();
      setActiveItem(topPanel, enabled[0]);
    } else if (ev.key === 'End') {
      ev.preventDefault();
      setActiveItem(topPanel, enabled[enabled.length - 1]);
    } else if (ev.key === 'PageDown') {
      ev.preventDefault();
      const nextIdx = Math.min(enabled.length - 1, (curIdx < 0 ? 0 : curIdx) + 5);
      setActiveItem(topPanel, enabled[nextIdx]);
    } else if (ev.key === 'PageUp') {
      ev.preventDefault();
      const prevIdx = Math.max(0, (curIdx < 0 ? enabled.length - 1 : curIdx) - 5);
      setActiveItem(topPanel, enabled[prevIdx]);
    } else if (ev.key === 'ArrowRight') {
      const cur = curIdx >= 0 ? enabled[curIdx] : null;
      if (cur && cur.getAttribute('aria-haspopup') === 'menu') {
        ev.preventDefault();
        cur.click();
        const sub = openPanels[openPanels.length - 1];
        if (sub && sub !== topPanel) {
          const subEnabled = getEnabledItems(sub);
          if (subEnabled.length > 0) setActiveItem(sub, subEnabled[0]);
        }
      }
    } else if (ev.key === 'ArrowLeft') {
      if (openPanels.length > 1) {
        ev.preventDefault();
        closeFrom(openPanels.length - 1);
        const parent = openPanels[openPanels.length - 1];
        const active = parent?.querySelector<HTMLButtonElement>('.st-ctx-item.is-active');
        if (active) {
          active.setAttribute('aria-expanded', 'false');
          active.focus({ preventScroll: true });
        }
      }
    } else if (ev.key === 'Enter' || ev.key === ' ') {
      const cur = curIdx >= 0 ? enabled[curIdx] : null;
      if (cur) {
        ev.preventDefault();
        cur.click();
      }
    } else if (ev.key.length === 1 && !ev.ctrlKey && !ev.metaKey && !ev.altKey) {
      // Single-character QMenu typeahead cycling
      const ch = ev.key.toLowerCase();
      const startIdx = curIdx >= 0 ? curIdx + 1 : 0;
      for (let step = 0; step < enabled.length; step++) {
        const cand = enabled[(startIdx + step) % enabled.length];
        const labelText = (cand.querySelector('.st-ctx-label')?.textContent || cand.textContent || '').trim().toLowerCase();
        if (labelText.startsWith(ch)) {
          ev.preventDefault();
          setActiveItem(topPanel, cand);
          break;
        }
      }
    }
  };
  const onResizeOrBlur = () => cleanup();
  const onScroll = (ev: Event) => {
    const t = ev.target as Node | null;
    if (t && openPanels.some((p) => p === t || p.contains(t))) return;
    cleanup();
  };

  const onVisibilityChange = () => {
    if (doc.visibilityState === 'hidden') cleanup();
  };

  let cleaned = false;
  const cleanup = () => {
    if (cleaned) return;
    cleaned = true;
    closeFrom(0);
    doc.removeEventListener('mousedown', onMouseDown, true);
    doc.removeEventListener('keydown', onKeyDown, true);
    doc.removeEventListener('visibilitychange', onVisibilityChange);
    win.removeEventListener('resize', onResizeOrBlur);
    win.removeEventListener('blur', onResizeOrBlur);
    win.removeEventListener('scroll', onScroll, true);
    if (activeStandaloneCtxCleanup === cleanup) {
      activeStandaloneCtxCleanup = null;
    }
    opts?.onClose?.();
  };

  activeStandaloneCtxCleanup = cleanup;
  renderLevel(items, 0, x, y);
  doc.addEventListener('mousedown', onMouseDown, true);
  doc.addEventListener('keydown', onKeyDown, true);
  doc.addEventListener('visibilitychange', onVisibilityChange);
  win.addEventListener('resize', onResizeOrBlur);
  win.addEventListener('blur', onResizeOrBlur);
  win.addEventListener('scroll', onScroll, true);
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
      disabled: !isClassInsertable(cls),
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
        disabled: !isClassInsertable(cls),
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

function buildShapeSubmenu(): MenuEntry[] {
  return ['Block', 'Ball', 'Cylinder', 'Wedge', 'CornerWedge', 'Capsule'].map((shape) => ({
    kind: 'item',
    label: shape,
    command: 'setPropertyAction',
    args: { property: 'Shape', value: shape },
  }));
}

function buildReflectanceSubmenu(): MenuEntry[] {
  return [
    { label: '0.0 (Matte)', value: 0 },
    { label: '0.25', value: 0.25 },
    { label: '0.5', value: 0.5 },
    { label: '0.75', value: 0.75 },
    { label: '1.0 (Mirror)', value: 1 },
  ].map((p) => ({
    kind: 'item',
    label: p.label,
    command: 'setPropertyAction',
    args: { property: 'Reflectance', value: p.value },
  }));
}

const EXPLORER_ROOT_SERVICE_CLASSES = new Set([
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
  'StarterCharacterScripts',
  'StarterPlayerScripts',
  'Teams',
  'SoundService',
  'Chat',
  'TextChatService',
  'VoiceChatService',
  'LocalizationService',
  'StylingService',
  'TestService',
  'VRService',
  'CoreGui',
]);

function buildSolidModelingSubmenu(): MenuEntry[] {
  return [
    { kind: 'item', label: 'Union', command: 'unionSelectionAction', shortcut: 'Ctrl+Shift+G' },
    { kind: 'item', label: 'Intersect', command: 'intersectSelectionAction' },
    { kind: 'item', label: 'Negate', command: 'negateSelectionAction', shortcut: 'Ctrl+Shift+N' },
    { kind: 'item', label: 'Separate', command: 'separateSelectionAction', shortcut: 'Ctrl+Shift+U' },
  ];
}

function buildTransformSubmenu(): MenuEntry[] {
  return [
    { kind: 'item', label: 'Rotate 90°', command: 'TransformRotate90', shortcut: 'Ctrl+R', args: { axis: 'Y', degrees: 90 } },
    { kind: 'item', label: 'Rotate -90°', command: 'RotateSelectedCCW', args: { axis: 'Y', degrees: -90 } },
    { kind: 'sep' },
    { kind: 'item', label: 'Tilt 90°', command: 'TiltSelectedCW', shortcut: 'Ctrl+T', args: { axis: 'Z', degrees: 90 } },
    { kind: 'item', label: 'Tilt -90°', command: 'TiltSelectedCCW', args: { axis: 'Z', degrees: -90 } },
  ];
}

function buildExplorerMenu(
  selection: StudioMenuSelectionItem[],
  openCommandBar: () => void,
): MenuEntry[] {
  const hasSelection = selection.length > 0;
  const isRootServiceOnly =
    hasSelection && selection.every((item) => EXPLORER_ROOT_SERVICE_CLASSES.has(item.className));
  const canMutateSelection = hasSelection && !isRootServiceOnly;
  const parentId = hasSelection ? selection[0].id : undefined;
  return [
    { kind: 'item', label: 'Cut', command: 'cutAction', shortcut: 'Ctrl+X', icon: '/studio-icons/ribbon_cut_16.png', disabled: !canMutateSelection },
    { kind: 'item', label: 'Copy', command: 'copyAction', shortcut: 'Ctrl+C', icon: '/studio-icons/ribbon_copy_16.png', disabled: !hasSelection },
    { kind: 'item', label: 'Paste', command: 'pasteAction', shortcut: 'Ctrl+V', icon: '/studio-icons/ribbon_paste_16.png' },
    { kind: 'item', label: 'Paste Into', command: 'pasteIntoAction', shortcut: 'Ctrl+Shift+V', args: { parentId } },
    { kind: 'item', label: 'Paste Into at Original Location', command: 'pasteIntoAtOriginalLocationAction', args: { parentId } },
    { kind: 'item', label: 'Duplicate', command: 'duplicateSelectionAction', shortcut: 'Ctrl+D', disabled: !canMutateSelection },
    { kind: 'item', label: 'Delete', command: 'deleteSelectedAction', shortcut: 'Del', icon: '/studio-icons/ctx_delete.png', disabled: !canMutateSelection },
    { kind: 'item', label: 'Rename', command: 'renameObjectAction', shortcut: 'F2', args: { id: parentId }, disabled: !canMutateSelection },
    { kind: 'sep' },
    {
      kind: 'item',
      id: 'ctx-insert-object',
      label: 'Insert Object',
      badge: String(RECOVERED_CLASS_COUNT),
      searchableClasses: true,
      submenu: buildInsertObjectSubmenu(parentId),
    },
    { kind: 'item', label: 'Insert from File...', command: 'insertIntoFileAction', args: { parentId } },
    { kind: 'item', label: 'Insert Service...', command: 'insertServiceAction' },
    { kind: 'sep' },
    { kind: 'item', label: 'Select Children', command: 'selectChildrenAction', args: { id: parentId }, disabled: !hasSelection },
    { kind: 'item', label: 'Select Parent', command: 'selectParentAction', args: { id: parentId }, disabled: !canMutateSelection },
    { kind: 'item', label: 'Select All', command: 'selectAllAction', shortcut: 'Ctrl+A', icon: '/studio-icons/ribbon_selectall_16.png' },
    { kind: 'item', label: 'Deselect', command: 'clearSelectionAction', disabled: !hasSelection },
    { kind: 'item', label: 'Invert Selection', command: 'invertSelectionAction' },
    { kind: 'sep' },
    { kind: 'item', label: 'Group as Model', command: 'groupSelectionAction', shortcut: 'Ctrl+G', disabled: !canMutateSelection },
    { kind: 'item', label: 'Group as Folder', command: 'groupSelectionFolderAction', shortcut: 'Ctrl+Alt+G', disabled: !canMutateSelection },
    { kind: 'item', label: 'Ungroup', command: 'ungroupSelectionAction', shortcut: 'Ctrl+U', disabled: !canMutateSelection },
    { kind: 'item', label: 'Model From Selection', command: 'groupSelectionModelAction', disabled: !canMutateSelection },
    { kind: 'item', label: 'Solid Modeling', submenu: buildSolidModelingSubmenu(), disabled: !canMutateSelection },
    { kind: 'item', label: 'Convert to Package', command: 'convertToPackageAction', disabled: !canMutateSelection },
    { kind: 'item', label: 'Update to Latest Package', command: 'updateToLatestPackageAction', disabled: !canMutateSelection },
    {
      kind: 'item',
      label: 'Pivot',
      disabled: !canMutateSelection,
      submenu: [
        { kind: 'item', label: 'Edit Pivot', command: 'editPivotAction' },
        { kind: 'item', label: 'Reset Pivot', command: 'resetPivotAction' },
        { kind: 'item', label: 'Snap to Geometry', command: 'snapPivotToGeometryAction' },
      ],
    },
    { kind: 'item', label: 'Align', submenu: buildAlignSubmenu(), disabled: !canMutateSelection },
    { kind: 'item', label: 'Transform', submenu: buildTransformSubmenu(), disabled: !canMutateSelection },
    {
      kind: 'item',
      label: 'Distribute',
      disabled: !canMutateSelection || selection.length < 2,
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
        { kind: 'item', label: 'Toggle Rotate Snap', command: 'snapRotateAction' },
        { kind: 'sep' },
        { kind: 'item', label: 'Move Grid 1 Stud', command: 'setMoveGridAction', args: { studs: 1 } },
        { kind: 'item', label: 'Move Grid 0.5 Stud', command: 'setMoveGridAction', args: { studs: 0.5 } },
        { kind: 'item', label: 'Move Grid 0.25 Stud', command: 'setMoveGridAction', args: { studs: 0.25 } },
        { kind: 'item', label: 'Rotate Grid 45 deg', command: 'setRotateGridAction', args: { degrees: 45 } },
        { kind: 'item', label: 'Rotate Grid 15 deg', command: 'setRotateGridAction', args: { degrees: 15 } },
      ],
    },
    { kind: 'sep' },
    { kind: 'item', label: 'Anchor', command: 'anchorAction', args: { anchored: true }, disabled: !canMutateSelection },
    { kind: 'item', label: 'Unanchor', command: 'unanchorAction', args: { anchored: false }, disabled: !canMutateSelection },
    { kind: 'item', label: 'Material', submenu: buildMaterialSubmenu(), disabled: !canMutateSelection },
    { kind: 'item', label: 'Color', submenu: buildColorSubmenu(), disabled: !canMutateSelection },
    { kind: 'item', label: 'Transparency', submenu: buildTransparencySubmenu(), disabled: !canMutateSelection },
    { kind: 'sep' },
    { kind: 'item', label: 'Edit', command: 'editObjectAction', args: { id: parentId }, disabled: !hasSelection },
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
    { kind: 'item', label: 'Lock', command: 'lockAction', args: { locked: true }, disabled: !canMutateSelection },
    { kind: 'item', label: 'Unlock All', command: 'unlockAllAction', args: { locked: false } },
  ];
}

function buildPropertiesViewportMenu(selection: StudioMenuSelectionItem[]): MenuEntry[] {
  const hasSelection = selection.length > 0;
  const isRootServiceOnly =
    hasSelection && selection.every((item) => EXPLORER_ROOT_SERVICE_CLASSES.has(item.className));
  const canMutateSelection = hasSelection && !isRootServiceOnly;
  const parentId = hasSelection ? selection[0].id : undefined;
  return [
    { kind: 'item', label: 'Cut', command: 'cutAction', shortcut: 'Ctrl+X', icon: '/studio-icons/ribbon_cut_16.png', disabled: !canMutateSelection },
    { kind: 'item', label: 'Copy', command: 'copyAction', shortcut: 'Ctrl+C', icon: '/studio-icons/ribbon_copy_16.png', disabled: !hasSelection },
    { kind: 'item', label: 'Paste', command: 'pasteAction', shortcut: 'Ctrl+V', icon: '/studio-icons/ribbon_paste_16.png' },
    { kind: 'item', label: 'Paste Into', command: 'pasteIntoAction', shortcut: 'Ctrl+Shift+V', args: { parentId } },
    { kind: 'item', label: 'Paste at Original Location', command: 'pasteAtOriginalLocationAction' },
    { kind: 'item', label: 'Paste Into at Original Location', command: 'pasteIntoAtOriginalLocationAction', args: { parentId } },
    { kind: 'item', label: 'Delete', command: 'deleteSelectedAction', shortcut: 'Del', icon: '/studio-icons/ctx_delete.png', disabled: !canMutateSelection },
    { kind: 'item', label: 'Duplicate', command: 'duplicateSelectionAction', shortcut: 'Ctrl+D', disabled: !canMutateSelection },
    { kind: 'item', label: 'Rename', command: 'renameObjectAction', shortcut: 'F2', args: { id: parentId }, disabled: !canMutateSelection },
    { kind: 'sep' },
    {
      kind: 'item',
      id: 'ctx-viewport-insert-object',
      label: 'Insert Object',
      badge: String(RECOVERED_CLASS_COUNT),
      searchableClasses: true,
      submenu: buildInsertObjectSubmenu(parentId),
    },
    { kind: 'item', label: 'Select Children', command: 'selectChildrenAction', args: { id: parentId }, disabled: !hasSelection },
    { kind: 'item', label: 'Select Parent', command: 'selectParentAction', args: { id: parentId }, disabled: !canMutateSelection },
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
        { kind: 'sep' },
        { kind: 'item', label: 'Toggle 3D Grid', command: 'toggle3DGridAction' },
        { kind: 'item', label: 'Grid Size 2 Studs', command: 'gridSizeToTwoAction' },
        { kind: 'item', label: 'Grid Size 4 Studs', command: 'gridSizeToFourAction' },
        { kind: 'item', label: 'Grid Size 16 Studs', command: 'gridSizeToSixteenAction' },
        { kind: 'item', label: 'Toggle Grid Material', command: 'toggleGridMaterialAction' },
        { kind: 'item', label: 'Toggle Wireframe', command: 'toggleWireframeRenderingAction' },
        { kind: 'item', label: 'Toggle UI Visibility', command: 'toggleUIVisibilityAction' },
        { kind: 'item', label: 'Show Welds', command: 'showWeldsAction' },
        { kind: 'item', label: 'Show Constraint Details', command: 'showConstraintDetailsAction' },
        { kind: 'item', label: 'Show Bounding Boxes', command: 'toggleBoundingBoxesAction' },
      ],
    },
    {
      kind: 'item',
      label: 'Pivot',
      disabled: !canMutateSelection,
      submenu: [
        { kind: 'item', label: 'Edit Pivot', command: 'editPivotAction' },
        { kind: 'item', label: 'Reset Pivot', command: 'resetPivotAction' },
        { kind: 'item', label: 'Snap to Geometry', command: 'snapPivotToGeometryAction' },
      ],
    },
    { kind: 'item', label: 'Align', submenu: buildAlignSubmenu(), disabled: !canMutateSelection },
    { kind: 'item', label: 'Transform', submenu: buildTransformSubmenu(), disabled: !canMutateSelection },
    { kind: 'sep' },
    { kind: 'item', label: 'Group as Model', command: 'groupSelectionAction', shortcut: 'Ctrl+G', disabled: !canMutateSelection },
    { kind: 'item', label: 'Group as Folder', command: 'groupSelectionFolderAction', shortcut: 'Ctrl+Alt+G', disabled: !canMutateSelection },
    { kind: 'item', label: 'Ungroup', command: 'ungroupSelectionAction', shortcut: 'Ctrl+U', disabled: !canMutateSelection },
    { kind: 'item', label: 'Solid Modeling', submenu: buildSolidModelingSubmenu(), disabled: !canMutateSelection },
    { kind: 'sep' },
    { kind: 'item', label: 'Anchor', command: 'anchorAction', args: { anchored: true }, disabled: !canMutateSelection },
    { kind: 'item', label: 'Unanchor', command: 'unanchorAction', args: { anchored: false }, disabled: !canMutateSelection },
    { kind: 'item', label: 'Shape', submenu: buildShapeSubmenu(), disabled: !canMutateSelection },
    { kind: 'item', label: 'Material', submenu: buildMaterialSubmenu(), disabled: !canMutateSelection },
    { kind: 'item', label: 'Color', submenu: buildColorSubmenu(), disabled: !canMutateSelection },
    { kind: 'item', label: 'Transparency', submenu: buildTransparencySubmenu(), disabled: !canMutateSelection },
    { kind: 'item', label: 'Reflectance', submenu: buildReflectanceSubmenu(), disabled: !canMutateSelection },
    { kind: 'sep' },
    { kind: 'item', label: 'Lock', command: 'lockAction', args: { locked: true }, disabled: !canMutateSelection },
    { kind: 'item', label: 'Unlock All', command: 'unlockAllAction', args: { locked: false } },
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
    { kind: 'item', label: 'Indent', command: 'INDENT_ScriptingCmd', shortcut: 'Tab' },
    { kind: 'item', label: 'Unindent', command: 'UNINDENT_ScriptingCmd', shortcut: 'Shift+Tab' },
    { kind: 'item', label: 'Format Selection', command: 'FORMATSEL_ScriptingCmd', icon: '/studio-icons/ctx_formatselection.png' },
    { kind: 'item', label: 'Format Document', command: 'FORMATALL_ScriptingCmd', shortcut: 'Alt+Shift+F', icon: '/studio-icons/ctx_formatdocument.png' },
    { kind: 'sep' },
    { kind: 'item', label: 'Expand All Folds', command: 'UNFOLDALL_ScriptingCmd', shortcut: 'Ctrl+E', icon: '/studio-icons/ctx_expandall.png' },
    { kind: 'item', label: 'Collapse All Folds', command: 'FOLDALL_ScriptingCmd', shortcut: 'Ctrl+Shift+E', icon: '/studio-icons/ctx_collapseall.png' },
    { kind: 'item', label: 'Reload Script', command: 'RELOADSCRIPT_ScriptingCmd' },
    { kind: 'item', label: 'Run Script', command: 'executeScriptAction' },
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

function buildOutputPanelMenu(state?: Record<string, unknown>): MenuEntry[] {
  const showTimestamp = Boolean(state?.outputShowTimestamp);
  const showContext = Boolean(state?.outputShowContext);
  const wordWrap = Boolean(state?.wordWrap);
  return [
    { kind: 'item', label: 'Copy', command: 'outputCopyAction', shortcut: 'Ctrl+C', icon: '/studio-icons/ribbon_copy_16.png' },
    { kind: 'sep' },
    { kind: 'item', label: 'Select All', command: 'outputSelectAllAction', shortcut: 'Ctrl+A', icon: '/studio-icons/ribbon_selectall_16.png' },
    { kind: 'item', label: 'Clear Output', command: 'clearOutputAction', icon: '/studio-icons/ctx_clear.png' },
    { kind: 'sep' },
    { kind: 'item', label: 'Show Timestamp', command: 'outputToggleTimestampAction', checked: showTimestamp },
    { kind: 'item', label: 'Show Context', command: 'outputToggleContextAction', checked: showContext },
    { kind: 'item', label: 'Word Wrap', command: 'outputToggleWordWrapAction', checked: wordWrap },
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

function readLongBracket(src: string, start: number): { text: string; end: number } | null {
  if (src[start] !== '[') return null;
  let i = start + 1;
  let eqCount = 0;
  while (i < src.length && src[i] === '=') {
    eqCount++;
    i++;
  }
  if (src[i] !== '[') return null;
  i++;
  if (src[i] === '\r' && src[i + 1] === '\n') i += 2;
  else if (src[i] === '\n') i++;
  const closeSeq = `]${'='.repeat(eqCount)}]`;
  const closeIdx = src.indexOf(closeSeq, i);
  if (closeIdx < 0) {
    throw new Error(`Lua syntax error at col ${start + 1}: unterminated long bracket`);
  }
  return { text: src.slice(i, closeIdx), end: closeIdx + closeSeq.length };
}

function readLuaStringEscape(src: string, afterBackslash: number): { text: string; nextIndex: number } {
  const esc = src[afterBackslash];
  let idx = afterBackslash + 1;
  if (esc === 'n') return { text: '\n', nextIndex: idx };
  if (esc === 't') return { text: '\t', nextIndex: idx };
  if (esc === 'r') return { text: '\r', nextIndex: idx };
  if (esc === '0') return { text: '\0', nextIndex: idx };
  if (esc === 'a') return { text: '\x07', nextIndex: idx };
  if (esc === 'b') return { text: '\b', nextIndex: idx };
  if (esc === 'f') return { text: '\f', nextIndex: idx };
  if (esc === 'v') return { text: '\v', nextIndex: idx };
  if (esc === 'x' && idx + 1 < src.length) {
    const hex = src.slice(idx, idx + 2);
    if (/^[0-9a-fA-F]{2}$/.test(hex)) {
      return { text: String.fromCharCode(parseInt(hex, 16)), nextIndex: idx + 2 };
    }
  }
  if (esc === 'u' && src[idx] === '{') {
    const closeIdx = src.indexOf('}', idx + 1);
    if (closeIdx > idx + 1) {
      const hex = src.slice(idx + 1, closeIdx);
      if (/^[0-9a-fA-F]+$/.test(hex)) {
        const cp = parseInt(hex, 16);
        if (cp >= 0 && cp <= 0x10ffff) {
          return { text: String.fromCodePoint(cp), nextIndex: closeIdx + 1 };
        }
      }
    }
  }
  return { text: esc, nextIndex: idx };
}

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
      const block = readLongBracket(src, i);
      if (block) {
        i = block.end;
      } else {
        while (i < n && src[i] !== '\n') i++;
      }
      continue;
    }
    if (ch === '[' && (src[i + 1] === '[' || src[i + 1] === '=')) {
      const longStr = readLongBracket(src, i);
      if (longStr) {
        toks.push({ kind: 'str', value: longStr.text, pos: i });
        i = longStr.end;
        continue;
      }
    }
    if (ch === '`') {
      // Luau interpolated string: `` `text {expr} text` ``
      const start = i++;
      const parts: Array<{ kind: 'lit'; text: string; pos: number } | { kind: 'expr'; code: string; pos: number }> = [];
      let lit = '';
      let litPos = start;
      let closed = false;
      while (i < n) {
        const c = src[i++];
        if (c === '\\' && i < n) {
          const decoded = readLuaStringEscape(src, i);
          lit += decoded.text;
          i = decoded.nextIndex;
        } else if (c === '`') {
          closed = true;
          break;
        } else if (c === '{') {
          if (lit.length > 0 || parts.length === 0) {
            parts.push({ kind: 'lit', text: lit, pos: litPos });
            lit = '';
          }
          const exprStart = i;
          let braceDepth = 1;
          let inStr: string | null = null;
          while (i < n && braceDepth > 0) {
            const ec = src[i++];
            if (inStr) {
              if (ec === '\\' && i < n) i++;
              else if (ec === inStr) inStr = null;
            } else if (ec === '"' || ec === "'" || ec === '`') {
              inStr = ec;
            } else if (ec === '{') {
              braceDepth++;
            } else if (ec === '}') {
              braceDepth--;
            }
          }
          if (braceDepth !== 0) {
            throw new Error(`Lua syntax error at col ${exprStart}: unterminated interpolation expression`);
          }
          parts.push({ kind: 'expr', code: src.slice(exprStart, i - 1), pos: exprStart });
          litPos = i;
        } else {
          lit += c;
        }
      }
      if (!closed) {
        throw new Error(`Lua syntax error at col ${start + 1}: unterminated interpolated string`);
      }
      if (lit.length > 0 || parts.length === 0) {
        parts.push({ kind: 'lit', text: lit, pos: litPos });
      }
      if (parts.length === 1 && parts[0].kind === 'lit') {
        toks.push({ kind: 'str', value: parts[0].text, pos: start });
      } else {
        toks.push({ kind: 'punc', value: '(', pos: start });
        parts.forEach((p, idx) => {
          if (idx > 0) toks.push({ kind: 'op', value: '..', pos: p.pos });
          if (p.kind === 'lit') {
            toks.push({ kind: 'str', value: p.text, pos: p.pos });
          } else {
            toks.push({ kind: 'id', value: 'tostring', pos: p.pos });
            toks.push({ kind: 'punc', value: '(', pos: p.pos });
            const inner = tokenizeLua(p.code);
            for (const it of inner) {
              if (it.kind !== 'eof') toks.push({ kind: it.kind, value: it.value, pos: p.pos + it.pos });
            }
            toks.push({ kind: 'punc', value: ')', pos: p.pos });
          }
        });
        toks.push({ kind: 'punc', value: ')', pos: i });
      }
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
          const decoded = readLuaStringEscape(src, i);
          out += decoded.text;
          i = decoded.nextIndex;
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
        while (i < n && /[0-9a-fA-F_]/.test(src[i])) i++;
      } else if (ch === '0' && (src[i + 1] === 'b' || src[i + 1] === 'B')) {
        i += 2;
        while (i < n && /[01_]/.test(src[i])) i++;
      } else {
        while (i < n && ((src[i] >= '0' && src[i] <= '9') || src[i] === '_')) i++;
        if (src[i] === '.' && src[i + 1] !== '.') {
          i++;
          while (i < n && ((src[i] >= '0' && src[i] <= '9') || src[i] === '_')) i++;
        }
        if (src[i] === 'e' || src[i] === 'E') {
          i++;
          if (src[i] === '+' || src[i] === '-') i++;
          while (i < n && ((src[i] >= '0' && src[i] <= '9') || src[i] === '_')) i++;
        }
      }
      toks.push({ kind: 'num', value: src.slice(start, i).replace(/_/g, ''), pos: start });
      continue;
    }
    if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch === '_') {
      const start = i++;
      while (i < n && /[a-zA-Z0-9_]/.test(src[i])) i++;
      toks.push({ kind: 'id', value: src.slice(start, i), pos: start });
      continue;
    }
    const three = src.slice(i, i + 3);
    if (three === '..=' || three === '//=') {
      toks.push({ kind: 'op', value: three, pos: i });
      i += 3;
      continue;
    }
    const two = src.slice(i, i + 2);
    if (
      two === '==' ||
      two === '~=' ||
      two === '<=' ||
      two === '>=' ||
      two === '..' ||
      two === '//' ||
      two === '+=' ||
      two === '-=' ||
      two === '*=' ||
      two === '/=' ||
      two === '%=' ||
      two === '^='
    ) {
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
  Attributes: Record<string, LuaVal>;
  Tags: Set<string>;
}

const LUA_CLASS_SUPER: Record<string, string> = {
  // 3D Parts & Models
  Part: 'FormFactorPart',
  FormFactorPart: 'BasePart',
  WedgePart: 'FormFactorPart',
  CornerWedgePart: 'BasePart',
  TrussPart: 'BasePart',
  MeshPart: 'TriangleMeshPart',
  UnionOperation: 'PartOperation',
  NegateOperation: 'PartOperation',
  IntersectOperation: 'PartOperation',
  PartOperation: 'TriangleMeshPart',
  TriangleMeshPart: 'BasePart',
  Seat: 'Part',
  SpawnLocation: 'Part',
  VehicleSeat: 'BasePart',
  Terrain: 'BasePart',
  BasePart: 'PVInstance',
  Model: 'PVInstance',
  WorldModel: 'Model',
  Workspace: 'WorldRoot',
  WorldRoot: 'Model',
  Actor: 'Model',
  PVInstance: 'Instance',
  // Scripts
  Script: 'BaseScript',
  LocalScript: 'BaseScript',
  BaseScript: 'LuaSourceContainer',
  ModuleScript: 'LuaSourceContainer',
  LuaSourceContainer: 'Instance',
  // GUI
  Frame: 'GuiObject',
  ScrollingFrame: 'GuiObject',
  CanvasGroup: 'GuiObject',
  ViewportFrame: 'GuiObject',
  VideoFrame: 'GuiObject',
  TextLabel: 'GuiLabel',
  ImageLabel: 'GuiLabel',
  GuiLabel: 'GuiObject',
  TextButton: 'GuiButton',
  ImageButton: 'GuiButton',
  GuiButton: 'GuiObject',
  TextBox: 'GuiObject',
  GuiObject: 'GuiBase2d',
  ScreenGui: 'LayerCollector',
  SurfaceGui: 'SurfaceGuiBase',
  SurfaceGuiBase: 'LayerCollector',
  BillboardGui: 'LayerCollector',
  LayerCollector: 'GuiBase2d',
  GuiBase2d: 'GuiBase',
  GuiBase: 'Instance',
  // Lights & Post-Processing
  PointLight: 'Light',
  SpotLight: 'Light',
  SurfaceLight: 'Light',
  Light: 'Instance',
  BloomEffect: 'PostEffect',
  BlurEffect: 'PostEffect',
  ColorCorrectionEffect: 'PostEffect',
  ColorGradingEffect: 'PostEffect',
  DepthOfFieldEffect: 'PostEffect',
  SunRaysEffect: 'PostEffect',
  PostEffect: 'Instance',
  // Meshes
  SpecialMesh: 'FileMesh',
  FileMesh: 'DataModelMesh',
  BlockMesh: 'BevelMesh',
  CylinderMesh: 'BevelMesh',
  BevelMesh: 'DataModelMesh',
  DataModelMesh: 'Instance',
  // Surface / Visual
  Decal: 'FaceInstance',
  Texture: 'Decal',
  FaceInstance: 'Instance',
  // Constraints & Joints
  WeldConstraint: 'Instance',
  AlignOrientation: 'Constraint',
  AlignPosition: 'Constraint',
  AngularVelocity: 'Constraint',
  BallSocketConstraint: 'Constraint',
  CylindricalConstraint: 'SlidingBallConstraint',
  PrismaticConstraint: 'SlidingBallConstraint',
  SlidingBallConstraint: 'Constraint',
  HingeConstraint: 'Constraint',
  LinearVelocity: 'Constraint',
  LineForce: 'Constraint',
  PlaneConstraint: 'Constraint',
  RigidConstraint: 'Constraint',
  RodConstraint: 'Constraint',
  RopeConstraint: 'Constraint',
  SpringConstraint: 'Constraint',
  Torque: 'Constraint',
  TorsionSpringConstraint: 'Constraint',
  UniversalConstraint: 'Constraint',
  VectorForce: 'Constraint',
  Constraint: 'Instance',
  Weld: 'JointInstance',
  Motor6D: 'Motor',
  Motor: 'JointInstance',
  Snap: 'JointInstance',
  JointInstance: 'Instance',
  // Value Objects
  BoolValue: 'ValueBase',
  BrickColorValue: 'ValueBase',
  CFrameValue: 'ValueBase',
  Color3Value: 'ValueBase',
  IntValue: 'ValueBase',
  NumberValue: 'ValueBase',
  ObjectValue: 'ValueBase',
  RayValue: 'ValueBase',
  StringValue: 'ValueBase',
  Vector3Value: 'ValueBase',
  ValueBase: 'Instance',
  // Remotes & Sound Effects
  RemoteEvent: 'BaseRemoteEvent',
  UnreliableRemoteEvent: 'BaseRemoteEvent',
  BaseRemoteEvent: 'Instance',
  ChorusSoundEffect: 'SoundEffect',
  CompressorSoundEffect: 'SoundEffect',
  DistortionSoundEffect: 'SoundEffect',
  EchoSoundEffect: 'SoundEffect',
  EqualizerSoundEffect: 'SoundEffect',
  FlangeSoundEffect: 'SoundEffect',
  PitchShiftSoundEffect: 'SoundEffect',
  ReverbSoundEffect: 'SoundEffect',
  TremoloSoundEffect: 'SoundEffect',
  SoundEffect: 'Instance',
  // UI Components, Layouts, Styling & 0.751 UI2D
  Path2D: 'GuiBase2d',
  ParticleEmitter2D: 'GuiBase2d',
  UICorner: 'UIComponent',
  UIStroke: 'UIComponent',
  UIGradient: 'UIComponent',
  UIPadding: 'UIComponent',
  UIScale: 'UIComponent',
  UIFlexItem: 'UIComponent',
  UIBlur: 'UIComponent',
  UIShadow: 'UIComponent',
  UIDragDetector: 'UIComponent',
  StyleRule: 'StyleBase',
  StyleSheet: 'StyleBase',
  StyleQuery: 'StyleBase',
  StyleBase: 'Instance',
  UIListLayout: 'UIGridStyleLayout',
  UIGridLayout: 'UIGridStyleLayout',
  UIPageLayout: 'UIGridStyleLayout',
  UITableLayout: 'UIGridStyleLayout',
  UIGridStyleLayout: 'UILayout',
  UILayout: 'UIComponent',
  UIAspectRatioConstraint: 'UIConstraint',
  UISizeConstraint: 'UIConstraint',
  UITextSizeConstraint: 'UIConstraint',
  UIConstraint: 'UIComponent',
  UIComponent: 'UIBase',
  UIBase: 'Instance',
  // Avatar, Clothing & Tools
  Tool: 'BackpackItem',
  HopperBin: 'BackpackItem',
  BackpackItem: 'Instance',
  Accessory: 'Accoutrement',
  Hat: 'Accoutrement',
  Accoutrement: 'Instance',
  Shirt: 'Clothing',
  Pants: 'Clothing',
  Clothing: 'CharacterAppearance',
  ShirtGraphic: 'CharacterAppearance',
  BodyColors: 'CharacterAppearance',
  CharacterMesh: 'CharacterAppearance',
  CharacterAppearance: 'Instance',
  // Studio 0.751 Layered Clothing & Wrapping
  WrapLayer: 'BaseWrap',
  WrapTarget: 'BaseWrap',
  WrapDeformer: 'BaseWrap',
  BaseWrap: 'Instance',
  // Studio 0.751 TextChatService Configurations
  BubbleChatConfiguration: 'TextChatConfigurations',
  ChatWindowConfiguration: 'TextChatConfigurations',
  ChatInputBarConfiguration: 'TextChatConfigurations',
  ChannelTabsConfiguration: 'TextChatConfigurations',
  TextChatConfigurations: 'Instance',
  // 3D Adornments & Selection
  SelectionBox: 'InstanceAdornment',
  SelectionSphere: 'InstanceAdornment',
  InstanceAdornment: 'GuiBase3d',
  SurfaceSelection: 'PartAdornment',
  Handles: 'HandlesBase',
  ArcHandles: 'HandlesBase',
  HandlesBase: 'PartAdornment',
  PartAdornment: 'GuiBase3d',
  BoxHandleAdornment: 'HandleAdornment',
  SphereHandleAdornment: 'HandleAdornment',
  CylinderHandleAdornment: 'HandleAdornment',
  ConeHandleAdornment: 'HandleAdornment',
  LineHandleAdornment: 'HandleAdornment',
  ImageHandleAdornment: 'HandleAdornment',
  WireframeHandleAdornment: 'HandleAdornment',
  HandleAdornment: 'PVAdornment',
  PVAdornment: 'GuiBase3d',
  GuiBase3d: 'GuiBase',
};

function luaClassIsA(className: string, targetClass: string): boolean {
  if (targetClass === 'Instance' || targetClass === 'Object') return true;
  let cur: string | undefined = className;
  for (let hops = 0; cur && hops < 16; hops++) {
    if (cur === targetClass) return true;
    cur = LUA_CLASS_SUPER[cur];
  }
  return false;
}

const LUA_DATAMODEL_SERVICES = new Set([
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
  'StylingService',
  'TestService',
  'VRService',
  'Selection',
  'TweenService',
  'RunService',
  'UserInputService',
  'CollectionService',
  'HttpService',
  'Debris',
  'InsertService',
  'ChangeHistoryService',
  'DataStoreService',
  'BadgeService',
  'MarketplaceService',
]);

function isLuaVector2(v: LuaVal): v is { __luaType: 'Vector2'; X: number; Y: number } {
  return Boolean(v && typeof v === 'object' && (v as Record<string, unknown>).__luaType === 'Vector2');
}

function makeVector2(x = 0, y = 0) {
  const vx = Number(x) || 0;
  const vy = Number(y) || 0;
  const mag = Math.hypot(vx, vy);
  return {
    __luaType: 'Vector2' as const,
    X: vx,
    Y: vy,
    Magnitude: mag,
    get Unit() {
      return mag > 0 ? makeVector2(vx / mag, vy / mag) : makeVector2(0, 0);
    },
    Dot: (_self: LuaVal, other: LuaVal) => {
      if (!isLuaVector2(other)) return 0;
      return vx * other.X + vy * other.Y;
    },
    Lerp: (_self: LuaVal, goal: LuaVal, alpha: LuaVal) => {
      if (!isLuaVector2(goal)) return makeVector2(vx, vy);
      const a = Number(alpha) || 0;
      return makeVector2(vx + (goal.X - vx) * a, vy + (goal.Y - vy) * a);
    },
    Abs: () => makeVector2(Math.abs(vx), Math.abs(vy)),
    Floor: () => makeVector2(Math.floor(vx), Math.floor(vy)),
    Ceil: () => makeVector2(Math.ceil(vx), Math.ceil(vy)),
    Min: (_self: LuaVal, other: LuaVal) =>
      isLuaVector2(other) ? makeVector2(Math.min(vx, other.X), Math.min(vy, other.Y)) : makeVector2(vx, vy),
    Max: (_self: LuaVal, other: LuaVal) =>
      isLuaVector2(other) ? makeVector2(Math.max(vx, other.X), Math.max(vy, other.Y)) : makeVector2(vx, vy),
    FuzzyEq: (_self: LuaVal, other: LuaVal, eps = 1e-5) => {
      if (!isLuaVector2(other)) return false;
      const e = Math.abs(Number(eps) || 1e-5);
      return Math.abs(vx - other.X) <= e && Math.abs(vy - other.Y) <= e;
    },
  };
}

function isLuaUDim2(
  v: LuaVal,
): v is { __luaType: 'UDim2'; XS: number; XO: number; YS: number; YO: number } {
  return Boolean(v && typeof v === 'object' && (v as Record<string, unknown>).__luaType === 'UDim2');
}

function makeUDim2(xs = 0, xo = 0, ys = 0, yo = 0) {
  const nxs = Number(xs) || 0;
  const nxo = Number(xo) || 0;
  const nys = Number(ys) || 0;
  const nyo = Number(yo) || 0;
  return {
    __luaType: 'UDim2' as const,
    XS: nxs,
    XO: nxo,
    YS: nys,
    YO: nyo,
    get X() {
      return { __luaType: 'UDim' as const, Scale: nxs, Offset: nxo };
    },
    get Y() {
      return { __luaType: 'UDim' as const, Scale: nys, Offset: nyo };
    },
    Lerp: (_self: LuaVal, goal: LuaVal, alpha: LuaVal) => {
      if (!isLuaUDim2(goal)) return makeUDim2(nxs, nxo, nys, nyo);
      const a = Number(alpha) || 0;
      return makeUDim2(
        nxs + (goal.XS - nxs) * a,
        Math.round(nxo + (goal.XO - nxo) * a),
        nys + (goal.YS - nys) * a,
        Math.round(nyo + (goal.YO - nyo) * a),
      );
    },
  };
}

function makeBrickColor(entry: BrickColorEntry) {
  return {
    __luaType: 'BrickColor' as const,
    Name: entry.name,
    Number: entry.number,
    r: entry.rgb[0] / 255,
    g: entry.rgb[1] / 255,
    b: entry.rgb[2] / 255,
    get Color() {
      return makeColor3(entry.rgb[0] / 255, entry.rgb[1] / 255, entry.rgb[2] / 255);
    },
  };
}

function isLuaCFrame(v: LuaVal): v is { __luaType: 'CFrame'; X: number; Y: number; Z: number } {
  return Boolean(v && typeof v === 'object' && (v as Record<string, unknown>).__luaType === 'CFrame');
}

function isLuaVector3(v: LuaVal): v is { __luaType: 'Vector3'; X: number; Y: number; Z: number } {
  return Boolean(v && typeof v === 'object' && (v as Record<string, unknown>).__luaType === 'Vector3');
}

function makeVector3(x = 0, y = 0, z = 0) {
  const vx = Number(x) || 0;
  const vy = Number(y) || 0;
  const vz = Number(z) || 0;
  const mag = Math.hypot(vx, vy, vz);
  return {
    __luaType: 'Vector3' as const,
    X: vx,
    Y: vy,
    Z: vz,
    Magnitude: mag,
    get Unit() {
      return mag > 0 ? makeVector3(vx / mag, vy / mag, vz / mag) : makeVector3(0, 0, 0);
    },
    Dot: (_self: LuaVal, other: LuaVal) => {
      if (!isLuaVector3(other)) return 0;
      return vx * other.X + vy * other.Y + vz * other.Z;
    },
    Cross: (_self: LuaVal, other: LuaVal) => {
      if (!isLuaVector3(other)) return makeVector3(0, 0, 0);
      return makeVector3(
        vy * other.Z - vz * other.Y,
        vz * other.X - vx * other.Z,
        vx * other.Y - vy * other.X,
      );
    },
    Lerp: (_self: LuaVal, goal: LuaVal, alpha: LuaVal) => {
      if (!isLuaVector3(goal)) return makeVector3(vx, vy, vz);
      const a = Number(alpha) || 0;
      return makeVector3(vx + (goal.X - vx) * a, vy + (goal.Y - vy) * a, vz + (goal.Z - vz) * a);
    },
    Abs: () => makeVector3(Math.abs(vx), Math.abs(vy), Math.abs(vz)),
    Floor: () => makeVector3(Math.floor(vx), Math.floor(vy), Math.floor(vz)),
    Ceil: () => makeVector3(Math.ceil(vx), Math.ceil(vy), Math.ceil(vz)),
    Min: (_self: LuaVal, other: LuaVal) =>
      isLuaVector3(other)
        ? makeVector3(Math.min(vx, other.X), Math.min(vy, other.Y), Math.min(vz, other.Z))
        : makeVector3(vx, vy, vz),
    Max: (_self: LuaVal, other: LuaVal) =>
      isLuaVector3(other)
        ? makeVector3(Math.max(vx, other.X), Math.max(vy, other.Y), Math.max(vz, other.Z))
        : makeVector3(vx, vy, vz),
    FuzzyEq: (_self: LuaVal, other: LuaVal, eps = 1e-5) => {
      if (!isLuaVector3(other)) return false;
      const e = Math.abs(Number(eps) || 1e-5);
      return Math.abs(vx - other.X) <= e && Math.abs(vy - other.Y) <= e && Math.abs(vz - other.Z) <= e;
    },
  };
}

function makeColor3(r = 0, g = 0, b = 0) {
  const cr = Number(r) || 0;
  const cg = Number(g) || 0;
  const cb = Number(b) || 0;
  const toByte = (v: number) => Math.max(0, Math.min(255, Math.round(v * 255)));
  return {
    __luaType: 'Color3' as const,
    R: cr,
    G: cg,
    B: cb,
    Lerp: (_self: LuaVal, goal: LuaVal, alpha: LuaVal) => {
      if (!goal || typeof goal !== 'object' || (goal as Record<string, unknown>).__luaType !== 'Color3') {
        return makeColor3(cr, cg, cb);
      }
      const g3 = goal as { R: number; G: number; B: number };
      const a = Number(alpha) || 0;
      return makeColor3(cr + (g3.R - cr) * a, cg + (g3.G - cg) * a, cb + (g3.B - cb) * a);
    },
    ToHex: () =>
      [toByte(cr), toByte(cg), toByte(cb)].map((n) => n.toString(16).padStart(2, '0')).join(''),
    ToHSV: () => {
      const max = Math.max(cr, cg, cb);
      const min = Math.min(cr, cg, cb);
      const d = max - min;
      let h = 0;
      if (d !== 0) {
        if (max === cr) h = ((cg - cb) / d + (cg < cb ? 6 : 0)) / 6;
        else if (max === cg) h = ((cb - cr) / d + 2) / 6;
        else h = ((cr - cg) / d + 4) / 6;
      }
      return h;
    },
  };
}

function makeCFrame(x = 0, y = 0, z = 0, rx = 0, ry = 0, rz = 0) {
  const cx = Number(x) || 0;
  const cy = Number(y) || 0;
  const cz = Number(z) || 0;
  return {
    __luaType: 'CFrame' as const,
    X: cx,
    Y: cy,
    Z: cz,
    RX: Number(rx) || 0,
    RY: Number(ry) || 0,
    RZ: Number(rz) || 0,
    get Position() {
      return makeVector3(cx, cy, cz);
    },
    Inverse: () => makeCFrame(-cx, -cy, -cz, -rx, -ry, -rz),
    PointToWorldSpace: (_self: LuaVal, v: LuaVal) =>
      isLuaVector3(v) ? makeVector3(cx + v.X, cy + v.Y, cz + v.Z) : makeVector3(cx, cy, cz),
    PointToObjectSpace: (_self: LuaVal, v: LuaVal) =>
      isLuaVector3(v) ? makeVector3(v.X - cx, v.Y - cy, v.Z - cz) : makeVector3(-cx, -cy, -cz),
    ToObjectSpace: (_self: LuaVal, other: LuaVal) =>
      isLuaCFrame(other) ? makeCFrame(other.X - cx, other.Y - cy, other.Z - cz) : makeCFrame(-cx, -cy, -cz),
    ToWorldSpace: (_self: LuaVal, other: LuaVal) =>
      isLuaCFrame(other) ? makeCFrame(cx + other.X, cy + other.Y, cz + other.Z) : makeCFrame(cx, cy, cz),
    GetComponents: () => [cx, cy, cz, 1, 0, 0, 0, 1, 0, 0, 0, 1],
    Lerp: (_self: LuaVal, goal: LuaVal, alpha: LuaVal) => {
      if (!isLuaCFrame(goal)) return makeCFrame(cx, cy, cz, rx, ry, rz);
      const a = Number(alpha) || 0;
      return makeCFrame(cx + (goal.X - cx) * a, cy + (goal.Y - cy) * a, cz + (goal.Z - cz) * a);
    },
  };
}

function luaTruthy(v: LuaVal): boolean {
  return v !== false && v !== null && v !== undefined;
}

function formatLuaVal(v: LuaVal, seen?: Set<unknown>): string {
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
    if (obj.__luaType === 'Vector2') {
      return `${obj.X}, ${obj.Y}`;
    }
    if (obj.__luaType === 'NumberRange') {
      return `${obj.Min} ${obj.Max}`;
    }
    if (obj.__luaType === 'TweenInfo') {
      return `TweenInfo(${obj.Time}, ${obj.EasingStyle}, ${obj.EasingDirection})`;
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
    if (obj.__luaType === 'UDim') {
      return `UDim(${obj.Scale}, ${obj.Offset})`;
    }
    if (obj.__luaType === 'BrickColor') {
      return String(obj.Name);
    }
    const visited = seen instanceof Set ? seen : new Set<unknown>();
    if (visited.has(v)) return 'table (cyclic)';
    visited.add(v);
    try {
      if (Array.isArray(v)) {
        return `{ ${v.map((el) => formatLuaVal(el, visited)).join(', ')} }`;
      }
      return JSON.stringify(v);
    } catch {
      return 'table';
    } finally {
      visited.delete(v);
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
      Attributes: {},
      Tags: new Set<string>(),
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

    const enumMaterial: Record<string, string> = { Air: 'Enum.Material.Air' };
    for (const m of STUDIO_MATERIALS) {
      enumMaterial[m] = `Enum.Material.${m}`;
    }
    const makeEnum = (enumName: string, items: readonly string[]) => {
      const rec: Record<string, string> = {};
      for (const it of items) rec[it] = `Enum.${enumName}.${it}`;
      return rec;
    };

    const base: Record<string, LuaVal> = {
      game,
      workspace,
      Workspace: workspace,
      _G: {},
      shared: {},
      _VERSION: 'Luau',
      print: (...args: LuaVal[]) => {
        this.out.push(args.map((a) => formatLuaVal(a)).join(' '));
        return null;
      },
      warn: (...args: LuaVal[]) => {
        this.warns.push(args.map((a) => formatLuaVal(a)).join(' '));
        return null;
      },
      error: (msg: LuaVal) => {
        throw new Error(formatLuaVal(msg));
      },
      assert: (cond: LuaVal, msg?: LuaVal) => {
        if (!luaTruthy(cond)) {
          throw new Error(msg !== undefined ? formatLuaVal(msg) : 'assertion failed!');
        }
        return cond;
      },
      pcall: (fn: LuaVal, ...args: LuaVal[]) => {
        if (typeof fn !== 'function') return false;
        try {
          (fn as (...a: LuaVal[]) => LuaVal)(...args);
          return true;
        } catch {
          return false;
        }
      },
      xpcall: (fn: LuaVal, errHandler: LuaVal, ...args: LuaVal[]) => {
        if (typeof fn !== 'function') {
          if (typeof errHandler === 'function') {
            try { (errHandler as (m: LuaVal) => LuaVal)('attempt to call a non-function value'); } catch { /* ignore */ }
          }
          return false;
        }
        try {
          (fn as (...a: LuaVal[]) => LuaVal)(...args);
          return true;
        } catch (err) {
          const msg = err instanceof Error ? err.message : formatLuaVal(err as LuaVal);
          if (typeof errHandler === 'function') {
            try { (errHandler as (m: LuaVal) => LuaVal)(msg); } catch { /* ignore */ }
          }
          return false;
        }
      },
      unpack: (t: LuaVal, i?: LuaVal, j?: LuaVal) => {
        if (!Array.isArray(t) || t.length === 0) return null;
        const start = i === undefined || i === null ? 1 : Math.floor(Number(i));
        const end = j === undefined || j === null ? t.length : Math.floor(Number(j));
        if (!Number.isFinite(start) || !Number.isFinite(end) || start > end) return null;
        const idx = start - 1;
        return idx >= 0 && idx < t.length ? t[idx] ?? null : null;
      },
      ipairs: (t: LuaVal) => ({ __luaIter: 'ipairs', target: t }),
      pairs: (t: LuaVal) => ({ __luaIter: 'pairs', target: t }),
      next: (t: LuaVal, k?: LuaVal) => {
        if (!t || typeof t !== 'object') return null;
        if (Array.isArray(t)) {
          const allKeys: Array<number | string> = [];
          for (let i = 0; i < t.length; i++) allKeys.push(i + 1);
          for (const sk of Object.keys(t)) {
            const idx = Number(sk);
            if (!(Number.isInteger(idx) && idx >= 0 && idx < t.length) && !sk.startsWith('__')) {
              allKeys.push(sk);
            }
          }
          if (k === undefined || k === null) return allKeys.length > 0 ? allKeys[0] : null;
          const pos = allKeys.findIndex((ak) => ak === k || String(ak) === String(k));
          return pos >= 0 && pos + 1 < allKeys.length ? allKeys[pos + 1] : null;
        }
        const keys = Object.keys(t as Record<string, unknown>).filter((sk) => !sk.startsWith('__'));
        if (k === undefined || k === null) return keys.length > 0 ? keys[0] : null;
        const pos = keys.indexOf(String(k));
        return pos >= 0 && pos + 1 < keys.length ? keys[pos + 1] : null;
      },
      select: (index: LuaVal, ...rest: LuaVal[]) => {
        if (index === '#') return rest.length;
        const n = Math.trunc(Number(index) || 0);
        const idx = n >= 1 ? n - 1 : n < 0 ? rest.length + n : -1;
        return idx >= 0 && idx < rest.length ? rest[idx] : null;
      },
      tick: () => Date.now() / 1000,
      wait: (sec = 0) => Math.max(0, Number(sec) || 0),
      task: {
        wait: (sec = 0) => Math.max(0, Number(sec) || 0),
        spawn: (fn: LuaVal, ...args: LuaVal[]) => {
          if (typeof fn === 'function') {
            try { (fn as (...a: LuaVal[]) => LuaVal)(...args); } catch { /* ignore */ }
          }
          return { __luaType: 'thread', cancelled: false };
        },
        defer: (fn: LuaVal, ...args: LuaVal[]) => {
          const handle = { __luaType: 'thread', cancelled: false, timer: null as ReturnType<typeof setTimeout> | null };
          if (typeof fn === 'function') {
            handle.timer = setTimeout(() => {
              if (!handle.cancelled) {
                try { (fn as (...a: LuaVal[]) => LuaVal)(...args); } catch { /* ignore */ }
              }
            }, 0);
          }
          return handle;
        },
        delay: (sec: LuaVal, fn: LuaVal, ...args: LuaVal[]) => {
          const handle = { __luaType: 'thread', cancelled: false, timer: null as ReturnType<typeof setTimeout> | null };
          const ms = Math.max(0, Math.min(3600000, Math.round((Number(sec) || 0) * 1000)));
          if (typeof fn === 'function') {
            handle.timer = setTimeout(() => {
              if (!handle.cancelled) {
                try { (fn as (...a: LuaVal[]) => LuaVal)(...args); } catch { /* ignore */ }
              }
            }, ms);
          }
          return handle;
        },
        cancel: (handle: LuaVal) => {
          if (handle && typeof handle === 'object' && (handle as Record<string, unknown>).__luaType === 'thread') {
            const h = handle as { cancelled: boolean; timer?: ReturnType<typeof setTimeout> | null };
            h.cancelled = true;
            if (h.timer) {
              clearTimeout(h.timer);
              h.timer = null;
            }
          }
          return null;
        },
      },
      os: {
        clock: () => (typeof performance !== 'undefined' ? performance.now() / 1000 : Date.now() / 1000),
        time: () => Math.floor(Date.now() / 1000),
      },
      tostring: (v: LuaVal) => formatLuaVal(v),
      tonumber: (v: LuaVal, baseRadix?: LuaVal) => {
        if (v === null || v === undefined || typeof v === 'boolean') return null;
        if (typeof v === 'string' && v.trim() === '') return null;
        if (baseRadix !== undefined && baseRadix !== null) {
          const r = Math.trunc(Number(baseRadix));
          if (!Number.isFinite(r) || r < 2 || r > 36) return null;
          const n = parseInt(String(v).trim(), r);
          return Number.isNaN(n) ? null : n;
        }
        const n = Number(v);
        return Number.isNaN(n) ? null : n;
      },
      rawequal: (a: LuaVal, b: LuaVal) => luaValuesEqual(a, b),
      rawget: (t: LuaVal, k: LuaVal) => (t && typeof t === 'object' ? this.getMember(t, String(k)) : null),
      rawset: (t: LuaVal, k: LuaVal, v: LuaVal) => {
        if (t && typeof t === 'object') this.setMember(t, String(k), v);
        return t;
      },
      rawlen: (v: LuaVal) => {
        if (typeof v === 'string' || Array.isArray(v)) return v.length;
        return 0;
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
      Vector2: {
        new: (x = 0, y = 0) => makeVector2(Number(x) || 0, Number(y) || 0),
        zero: makeVector2(0, 0),
        one: makeVector2(1, 1),
        xAxis: makeVector2(1, 0),
        yAxis: makeVector2(0, 1),
      },
      Vector3: {
        new: (x = 0, y = 0, z = 0) => makeVector3(Number(x) || 0, Number(y) || 0, Number(z) || 0),
        zero: makeVector3(0, 0, 0),
        one: makeVector3(1, 1, 1),
        xAxis: makeVector3(1, 0, 0),
        yAxis: makeVector3(0, 1, 0),
        zAxis: makeVector3(0, 0, 1),
      },
      Color3: {
        new: (r = 0, g = 0, b = 0) => makeColor3(r, g, b),
        fromRGB: (r = 0, g = 0, b = 0) => makeColor3((Number(r) || 0) / 255, (Number(g) || 0) / 255, (Number(b) || 0) / 255),
        fromHex: (hex: LuaVal) => {
          const clean = String(hex ?? '').replace(/^#/, '');
          const n = parseInt(clean.length === 3 ? clean.replace(/(.)/g, '$1$1') : clean, 16);
          const r = Number.isFinite(n) ? ((n >> 16) & 0xff) / 255 : 0;
          const g = Number.isFinite(n) ? ((n >> 8) & 0xff) / 255 : 0;
          const b = Number.isFinite(n) ? (n & 0xff) / 255 : 0;
          return makeColor3(r, g, b);
        },
        fromHSV: (h = 0, s = 0, v = 0) => {
          const hh = ((Number(h) || 0) % 1 + 1) % 1;
          const ss = Math.max(0, Math.min(1, Number(s) || 0));
          const vv = Math.max(0, Math.min(1, Number(v) || 0));
          const i = Math.floor(hh * 6);
          const f = hh * 6 - i;
          const p = vv * (1 - ss);
          const q = vv * (1 - f * ss);
          const t = vv * (1 - (1 - f) * ss);
          const [r, g, b] =
            i % 6 === 0 ? [vv, t, p] :
            i % 6 === 1 ? [q, vv, p] :
            i % 6 === 2 ? [p, vv, t] :
            i % 6 === 3 ? [p, q, vv] :
            i % 6 === 4 ? [t, p, vv] : [vv, p, q];
          return makeColor3(r, g, b);
        },
      },
      CFrame: {
        new: (x = 0, y = 0, z = 0) => makeCFrame(x, y, z),
        identity: makeCFrame(0, 0, 0),
        Angles: (rx = 0, ry = 0, rz = 0) => makeCFrame(0, 0, 0, rx, ry, rz),
        lookAt: (at: LuaVal) => (isLuaVector3(at) ? makeCFrame(at.X, at.Y, at.Z) : makeCFrame(0, 0, 0)),
      },
      UDim: {
        new: (scale = 0, offset = 0) => ({
          __luaType: 'UDim',
          Scale: Number(scale) || 0,
          Offset: Number(offset) || 0,
        }),
      },
      UDim2: {
        new: (xs = 0, xo = 0, ys = 0, yo = 0) => makeUDim2(xs, xo, ys, yo),
        fromScale: (xs = 0, ys = 0) => makeUDim2(xs, 0, ys, 0),
        fromOffset: (xo = 0, yo = 0) => makeUDim2(0, xo, 0, yo),
      },
      BrickColor: {
        new: (nameOrNum: LuaVal) => {
          const hit = STUDIO_BRICK_COLORS.find(
            (b) => b.name.toLowerCase() === String(nameOrNum).toLowerCase() || b.number === Number(nameOrNum),
          );
          return hit
            ? makeBrickColor(hit)
            : makeBrickColor({ number: 194, name: String(nameOrNum || 'Medium stone grey'), rgb: [163, 162, 165] });
        },
        palette: (index: LuaVal) => {
          const i = Math.max(0, Math.min(STUDIO_BRICK_COLORS.length - 1, Math.floor(Number(index) || 0)));
          return makeBrickColor(STUDIO_BRICK_COLORS[i]);
        },
        fromColor3: (c: LuaVal) => {
          const cr = c && typeof c === 'object' ? (Number((c as Record<string, unknown>).R) || 0) * 255 : 163;
          const cg = c && typeof c === 'object' ? (Number((c as Record<string, unknown>).G) || 0) * 255 : 162;
          const cb = c && typeof c === 'object' ? (Number((c as Record<string, unknown>).B) || 0) * 255 : 165;
          let best = STUDIO_BRICK_COLORS[0];
          let bestDist = Infinity;
          for (const entry of STUDIO_BRICK_COLORS) {
            const dr = entry.rgb[0] - cr;
            const dg = entry.rgb[1] - cg;
            const db = entry.rgb[2] - cb;
            const d = dr * dr + dg * dg + db * db;
            if (d < bestDist) {
              bestDist = d;
              best = entry;
            }
          }
          return makeBrickColor(best);
        },
        Random: () => makeBrickColor(STUDIO_BRICK_COLORS[Math.floor(Math.random() * STUDIO_BRICK_COLORS.length)]),
        White: () => makeBrickColor(STUDIO_BRICK_COLORS[0]),
        Black: () => makeBrickColor(STUDIO_BRICK_COLORS.find((b) => b.number === 26) ?? STUDIO_BRICK_COLORS[0]),
        Red: () => makeBrickColor(STUDIO_BRICK_COLORS.find((b) => b.number === 21) ?? STUDIO_BRICK_COLORS[0]),
        Blue: () => makeBrickColor(STUDIO_BRICK_COLORS.find((b) => b.number === 23) ?? STUDIO_BRICK_COLORS[0]),
        Green: () => makeBrickColor(STUDIO_BRICK_COLORS.find((b) => b.number === 37) ?? STUDIO_BRICK_COLORS[0]),
        Yellow: () => makeBrickColor(STUDIO_BRICK_COLORS.find((b) => b.number === 24) ?? STUDIO_BRICK_COLORS[0]),
      },
      NumberRange: {
        new: (min = 0, max?: number) => {
          const lo = Number(min) || 0;
          const hi = max === undefined ? lo : Number(max) || 0;
          return { __luaType: 'NumberRange', Min: lo, Max: hi };
        },
      },
      TweenInfo: {
        new: (
          time = 1,
          easingStyle = 'Enum.EasingStyle.Quad',
          easingDirection = 'Enum.EasingDirection.Out',
          repeatCount = 0,
          reverses = false,
          delayTime = 0,
        ) => ({
          __luaType: 'TweenInfo',
          Time: Number(time) || 0,
          EasingStyle: String(easingStyle),
          EasingDirection: String(easingDirection),
          RepeatCount: Number(repeatCount) || 0,
          Reverses: Boolean(reverses),
          DelayTime: Number(delayTime) || 0,
        }),
      },
      DateTime: {
        now: () => {
          const ms = Date.now();
          return {
            __luaType: 'DateTime',
            UnixTimestamp: Math.floor(ms / 1000),
            UnixTimestampMillis: ms,
            ToIsoDate: () => new Date(ms).toISOString(),
          };
        },
        fromUnixTimestamp: (sec = 0) => {
          const ms = Math.trunc((Number(sec) || 0) * 1000);
          return {
            __luaType: 'DateTime',
            UnixTimestamp: Math.floor(ms / 1000),
            UnixTimestampMillis: ms,
            ToIsoDate: () => new Date(ms).toISOString(),
          };
        },
        fromUnixTimestampMillis: (msVal = 0) => {
          const ms = Math.trunc(Number(msVal) || 0);
          return {
            __luaType: 'DateTime',
            UnixTimestamp: Math.floor(ms / 1000),
            UnixTimestampMillis: ms,
            ToIsoDate: () => new Date(ms).toISOString(),
          };
        },
      },
      Random: {
        new: (seed?: number) => {
          let state = (seed !== undefined ? Math.trunc(Number(seed)) : Math.floor(Math.random() * 0x7fffffff)) >>> 0;
          if (state === 0) state = 0x6d2b79f5;
          const nextFloat = () => {
            state = (state + 0x6d2b79f5) >>> 0;
            let t = Math.imul(state ^ (state >>> 15), 1 | state);
            t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
            return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
          };
          return {
            __luaType: 'Random',
            NextNumber: (_self: LuaVal, min = 0, max = 1) => {
              const lo = Number(min) || 0;
              const hi = Number(max) || 0;
              return lo + nextFloat() * (hi - lo);
            },
            NextInteger: (_self: LuaVal, min = 0, max = 1) => {
              const lo = Math.ceil(Number(min) || 0);
              const hi = Math.floor(Number(max) || 0);
              return hi <= lo ? lo : lo + Math.floor(nextFloat() * (hi - lo + 1));
            },
          };
        },
      },
      bit32: {
        band: (...args: LuaVal[]) => args.reduce<number>((acc, v) => (acc & (Number(v) >>> 0)) >>> 0, 0xffffffff),
        bor: (...args: LuaVal[]) => args.reduce<number>((acc, v) => (acc | (Number(v) >>> 0)) >>> 0, 0),
        bxor: (...args: LuaVal[]) => args.reduce<number>((acc, v) => (acc ^ (Number(v) >>> 0)) >>> 0, 0),
        bnot: (x: LuaVal) => (~(Number(x) >>> 0)) >>> 0,
        lshift: (x: LuaVal, disp: LuaVal) => {
          const d = Math.trunc(Number(disp) || 0);
          return d >= 32 || d <= -32 ? 0 : d >= 0 ? ((Number(x) >>> 0) << d) >>> 0 : ((Number(x) >>> 0) >>> -d) >>> 0;
        },
        rshift: (x: LuaVal, disp: LuaVal) => {
          const d = Math.trunc(Number(disp) || 0);
          return d >= 32 || d <= -32 ? 0 : d >= 0 ? ((Number(x) >>> 0) >>> d) >>> 0 : ((Number(x) >>> 0) << -d) >>> 0;
        },
        arshift: (x: LuaVal, disp: LuaVal) => {
          const d = Math.trunc(Number(disp) || 0);
          if (d >= 32) return (Number(x) | 0) < 0 ? 0xffffffff : 0;
          if (d <= -32) return 0;
          return d >= 0 ? ((Number(x) | 0) >> d) >>> 0 : ((Number(x) >>> 0) << -d) >>> 0;
        },
        btest: (...args: LuaVal[]) => args.reduce<number>((acc, v) => (acc & (Number(v) >>> 0)) >>> 0, 0xffffffff) !== 0,
        lrotate: (x: LuaVal, disp: LuaVal) => {
          const u = Number(x) >>> 0;
          const d = ((Math.trunc(Number(disp) || 0) % 32) + 32) % 32;
          return d === 0 ? u : ((u << d) | (u >>> (32 - d))) >>> 0;
        },
        rrotate: (x: LuaVal, disp: LuaVal) => {
          const u = Number(x) >>> 0;
          const d = ((Math.trunc(Number(disp) || 0) % 32) + 32) % 32;
          return d === 0 ? u : ((u >>> d) | (u << (32 - d))) >>> 0;
        },
        extract: (n: LuaVal, field: LuaVal, width: LuaVal = 1) => {
          const f = Math.max(0, Math.min(31, Math.trunc(Number(field) || 0)));
          const w = Math.max(1, Math.min(32 - f, Math.trunc(Number(width) || 1)));
          const mask = w === 32 ? 0xffffffff : ((1 << w) - 1) >>> 0;
          return ((Number(n) >>> 0) >>> f) & mask;
        },
        replace: (n: LuaVal, v: LuaVal, field: LuaVal, width: LuaVal = 1) => {
          const f = Math.max(0, Math.min(31, Math.trunc(Number(field) || 0)));
          const w = Math.max(1, Math.min(32 - f, Math.trunc(Number(width) || 1)));
          const mask = w === 32 ? 0xffffffff : ((1 << w) - 1) >>> 0;
          const shifted = (mask << f) >>> 0;
          return (((Number(n) >>> 0) & ~shifted) | (((Number(v) >>> 0) & mask) << f)) >>> 0;
        },
        countlz: (x: LuaVal) => Math.clz32(Number(x) >>> 0),
        countrz: (x: LuaVal) => {
          const u = Number(x) >>> 0;
          if (u === 0) return 32;
          let c = 0;
          while (((u >>> c) & 1) === 0) c++;
          return c;
        },
        byteswap: (x: LuaVal) => {
          const u = Number(x) >>> 0;
          return (
            ((u & 0x000000ff) << 24) |
            ((u & 0x0000ff00) << 8) |
            ((u & 0x00ff0000) >>> 8) |
            ((u & 0xff000000) >>> 24)
          ) >>> 0;
        },
      },
      Enum: {
        Material: enumMaterial,
        PartType: makeEnum('PartType', ['Ball', 'Block', 'Cylinder', 'Wedge', 'CornerWedge', 'Capsule']),
        NormalId: makeEnum('NormalId', ['Right', 'Top', 'Back', 'Left', 'Bottom', 'Front']),
        Technology: makeEnum('Technology', ['Legacy', 'Voxel', 'Compatibility', 'ShadowMap', 'Future', 'Unified']),
        LightingStyle: makeEnum('LightingStyle', ['Soft', 'Realistic']),
        TonemapperPreset: makeEnum('TonemapperPreset', ['Default', 'Retro']),
        Axis: makeEnum('Axis', ['X', 'Y', 'Z']),
        EasingStyle: makeEnum('EasingStyle', ['Linear', 'Sine', 'Back', 'Quad', 'Quart', 'Quint', 'Bounce', 'Elastic', 'Exponential', 'Circular', 'Cubic', 'Bezier', 'Spring']),
        EasingDirection: makeEnum('EasingDirection', ['In', 'Out', 'InOut']),
        Font: makeEnum('Font', ['BuilderSans', 'SourceSans', 'SourceSansBold', 'SourceSansSemibold', 'Gotham', 'GothamMedium', 'GothamBold', 'Code', 'Roboto', 'RobotoMono', 'Legacy', 'Arial']),
        FillDirection: makeEnum('FillDirection', ['Horizontal', 'Vertical']),
        HorizontalAlignment: makeEnum('HorizontalAlignment', ['Center', 'Left', 'Right']),
        VerticalAlignment: makeEnum('VerticalAlignment', ['Center', 'Top', 'Bottom']),
        SortOrder: makeEnum('SortOrder', ['Name', 'Custom', 'LayoutOrder']),
        SurfaceType: makeEnum('SurfaceType', ['Smooth', 'Glue', 'Weld', 'Studs', 'Inlet', 'Universal', 'Hinge', 'Motor', 'SteppingMotor', 'SmoothNoOutlines']),
        RunContext: makeEnum('RunContext', ['Legacy', 'Server', 'Client', 'Plugin']),
        CollisionFidelity: makeEnum('CollisionFidelity', ['Default', 'Hull', 'Box', 'PreciseConvexDecomposition', 'Tunable']),
        HumanoidRigType: makeEnum('HumanoidRigType', ['R6', 'R15']),
        JointCreationMode: makeEnum('JointCreationMode', ['All', 'Surface', 'None']),
        ModifierKey: makeEnum('ModifierKey', ['Shift', 'Ctrl', 'Alt', 'Meta']),
        UserInputType: makeEnum('UserInputType', [
          'MouseButton1', 'MouseButton2', 'MouseButton3', 'MouseWheel', 'MouseMovement', 'Touch', 'Keyboard', 'Focus',
          'Accelerometer', 'Gyro',
          'Gamepad1', 'Gamepad2', 'Gamepad3', 'Gamepad4', 'Gamepad5', 'Gamepad6', 'Gamepad7', 'Gamepad8',
          'TextInput', 'InputMethod', 'None',
        ]),
        KeyCode: makeEnum('KeyCode', [
          'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M',
          'N', 'O', 'P', 'Q', 'R', 'S', 'T', 'U', 'V', 'W', 'X', 'Y', 'Z',
          'Zero', 'One', 'Two', 'Three', 'Four', 'Five', 'Six', 'Seven', 'Eight', 'Nine',
          'Space', 'Return', 'Escape', 'Tab', 'Backspace', 'Delete',
          'LeftShift', 'RightShift', 'LeftControl', 'RightControl', 'LeftAlt', 'RightAlt',
          'Up', 'Down', 'Left', 'Right',
          'F1', 'F2', 'F3', 'F4', 'F5', 'F6', 'F7', 'F8', 'F9', 'F10', 'F11', 'F12',
        ]),
      },
      math: {
        abs: Math.abs,
        floor: Math.floor,
        ceil: Math.ceil,
        round: Math.round,
        sqrt: Math.sqrt,
        sin: Math.sin,
        cos: Math.cos,
        tan: Math.tan,
        asin: Math.asin,
        acos: Math.acos,
        atan: Math.atan,
        atan2: Math.atan2,
        pow: Math.pow,
        log: (x: number, base?: number) => {
          const nx = Number(x);
          if (base === undefined || base === null) return Math.log(nx);
          const nb = Number(base);
          if (nb === 2) return Math.log2(nx);
          if (nb === 10) return Math.log10(nx);
          return Math.log(nx) / Math.log(nb);
        },
        log10: Math.log10,
        exp: Math.exp,
        fmod: (x: number, y: number) => Number(x) % Number(y),
        sign: Math.sign,
        rad: (deg: number) => (Number(deg) * Math.PI) / 180,
        deg: (rad: number) => (Number(rad) * 180) / Math.PI,
        clamp: (x: number, lo: number, hi: number) => {
          const nx = Number(x);
          const nlo = Number(lo);
          const nhi = Number(hi);
          if (nlo > nhi) throw new Error("bad argument #3 to 'clamp' (max must be greater than or equal to min)");
          if (Number.isNaN(nx)) return NaN;
          return Math.max(nlo, Math.min(nhi, nx));
        },
        lerp: (a: number, b: number, t: number) => {
          const na = Number(a);
          const nb = Number(b);
          const nt = Number(t);
          return na + (nb - na) * nt;
        },
        map: (x: number, inMin: number, inMax: number, outMin: number, outMax: number) => {
          const denom = Number(inMax) - Number(inMin);
          if (denom === 0) return Number(outMin);
          return Number(outMin) + ((Number(x) - Number(inMin)) / denom) * (Number(outMax) - Number(outMin));
        },
        noise: (x = 0, y = 0, z = 0) => {
          const nx = Number(x) || 0;
          const ny = Number(y) || 0;
          const nz = Number(z) || 0;
          const s = Math.sin(nx * 12.9898 + ny * 78.233 + nz * 37.719) * 43758.5453;
          return (s - Math.floor(s)) * 2 - 1;
        },
        min: Math.min,
        max: Math.max,
        pi: Math.PI,
        huge: Infinity,
        random: (a?: number, b?: number) => {
          if (a === undefined || a === null) return Math.random();
          const na = Math.trunc(Number(a));
          if (!Number.isFinite(na)) throw new Error("bad argument #1 to 'random' (number expected)");
          if (b === undefined || b === null) {
            if (na < 1) throw new Error("bad argument #1 to 'random' (interval is empty)");
            return Math.floor(Math.random() * na) + 1;
          }
          const nb = Math.trunc(Number(b));
          if (!Number.isFinite(nb) || nb < na) {
            throw new Error("bad argument #2 to 'random' (interval is empty)");
          }
          return Math.floor(Math.random() * (nb - na + 1)) + na;
        },
      },
      string: {
        len: (s: LuaVal) => String(s ?? '').length,
        upper: (s: LuaVal) => String(s ?? '').toUpperCase(),
        lower: (s: LuaVal) => String(s ?? '').toLowerCase(),
        rep: (s: LuaVal, n: number, sep = '') => {
          const count = Math.max(0, Math.floor(Number(n) || 0));
          if (count === 0) return '';
          const part = String(s ?? '');
          const joiner = String(sep ?? '');
          if (!joiner) return part.repeat(count);
          return Array.from({ length: count }, () => part).join(joiner);
        },
        reverse: (s: LuaVal) => Array.from(String(s ?? '')).reverse().join(''),
        byte: (s: LuaVal, i = 1) => {
          const str = String(s ?? '');
          const ni = Math.trunc(Number(i));
          if (!Number.isFinite(ni) || ni === 0) return null;
          const idx = ni >= 1 ? ni - 1 : str.length + ni;
          return idx >= 0 && idx < str.length ? str.charCodeAt(idx) : null;
        },
        char: (...codes: LuaVal[]) => String.fromCharCode(...codes.map((c) => Number(c) & 0xff)),
        gsub: (s: LuaVal, pat: LuaVal, repl: LuaVal, maxReps?: LuaVal) => {
          const str = String(s ?? '');
          const needle = String(pat ?? '');
          if (!needle) return str;
          const replacement = String(repl ?? '');
          if (maxReps === undefined || maxReps === null) {
            return str.split(needle).join(replacement);
          }
          const limit = Math.max(0, Math.floor(Number(maxReps) || 0));
          if (limit === 0) return str;
          let out = '';
          let idx = 0;
          let count = 0;
          while (count < limit) {
            const hit = str.indexOf(needle, idx);
            if (hit < 0) break;
            out += str.slice(idx, hit) + replacement;
            idx = hit + needle.length;
            count++;
          }
          return out + str.slice(idx);
        },
        split: (s: LuaVal, sep = ',') => String(s ?? '').split(String(sep)),
        find: (s: LuaVal, needle: LuaVal, init = 1) => {
          const str = String(s ?? '');
          const pat = String(needle ?? '');
          const nInit = Math.trunc(Number(init) || 1);
          const start = nInit >= 1 ? Math.min(str.length, nInit - 1) : Math.max(0, str.length + nInit);
          const idx = str.indexOf(pat, start);
          return idx >= 0 ? idx + 1 : null;
        },
        format: (fmt: LuaVal, ...args: LuaVal[]) => {
          let argIdx = 0;
          return String(fmt ?? '').replace(/%([0-9.-]*[diuoxXeEcfgsq%])/g, (_m, spec: string) => {
            if (spec === '%') return '%';
            const v = args[argIdx++];
            const code = spec[spec.length - 1];
            const widthMatch = /^(0?)(\d+)/.exec(spec);
            const padChar = widthMatch?.[1] === '0' ? '0' : ' ';
            const width = widthMatch ? Number(widthMatch[2]) : 0;
            const pad = (out: string) => (width > out.length ? padChar.repeat(width - out.length) + out : out);
            if (code === 'd' || code === 'i') return pad(String(Math.trunc(Number(v) || 0)));
            if (code === 'u') return pad(String((Math.trunc(Number(v) || 0)) >>> 0));
            if (code === 'o') return pad(((Math.trunc(Number(v) || 0)) >>> 0).toString(8));
            if (code === 'x') return pad(((Math.trunc(Number(v) || 0)) >>> 0).toString(16));
            if (code === 'X') return pad(((Math.trunc(Number(v) || 0)) >>> 0).toString(16).toUpperCase());
            if (code === 'c') return String.fromCharCode((Math.trunc(Number(v) || 0)) & 0xff);
            if (code === 'f' || code === 'e' || code === 'E') {
              const precMatch = /\.(\d+)/.exec(spec);
              const prec = precMatch ? Math.min(20, Number(precMatch[1])) : 6;
              const num = Number(v) || 0;
              if (code === 'f') return pad(num.toFixed(prec));
              const exp = num.toExponential(prec);
              return pad(code === 'E' ? exp.toUpperCase() : exp);
            }
            if (code === 'g') return String(Number(v) || 0);
            if (code === 'q') return JSON.stringify(formatLuaVal(v));
            return formatLuaVal(v);
          });
        },
        sub: (s: LuaVal, i: number, j?: number) => {
          const str = String(s ?? '');
          const ni = Math.trunc(Number(i) || 1);
          const start = ni >= 1 ? ni - 1 : ni === 0 ? 0 : Math.max(0, str.length + ni);
          const nj = j === undefined || j === null ? str.length : Math.trunc(Number(j));
          const end = nj >= 0 ? nj : str.length + nj + 1;
          if (end <= start) return '';
          return str.slice(start, end);
        },
      },
      table: {
        insert: (t: LuaVal, posOrVal: LuaVal, maybeVal?: LuaVal) => {
          if (Array.isArray(t)) {
            if (maybeVal !== undefined) {
              const idx = Math.max(0, Math.min(t.length, Math.floor(Number(posOrVal) || 1) - 1));
              t.splice(idx, 0, maybeVal);
            } else {
              t.push(posOrVal);
            }
          }
          return null;
        },
        remove: (t: LuaVal, pos?: LuaVal) => {
          if (!Array.isArray(t) || t.length === 0) return null;
          if (pos === undefined || pos === null) return t.pop() ?? null;
          const idx = Math.floor(Number(pos)) - 1;
          if (idx < 0 || idx >= t.length) return null;
          return t.splice(idx, 1)[0] ?? null;
        },
        find: (t: LuaVal, val: LuaVal, init = 1) => {
          if (!Array.isArray(t)) return null;
          const start = Math.max(0, Math.floor(Number(init) || 1) - 1);
          const idx = t.indexOf(val, start);
          return idx >= 0 ? idx + 1 : null;
        },
        sort: (t: LuaVal, comp?: LuaVal) => {
          if (!Array.isArray(t)) return null;
          if (typeof comp === 'function') {
            const cmpFn = comp as (a: LuaVal, b: LuaVal) => LuaVal;
            t.sort((a, b) => (luaTruthy(cmpFn(a, b)) ? -1 : luaTruthy(cmpFn(b, a)) ? 1 : 0));
          } else {
            t.sort((a, b) => {
              if (typeof a === 'string' && typeof b === 'string') {
                return a < b ? -1 : a > b ? 1 : 0;
              }
              const na = Number(a);
              const nb = Number(b);
              return na < nb ? -1 : na > nb ? 1 : 0;
            });
          }
          return null;
        },
        clone: (t: LuaVal) => {
          if (Array.isArray(t)) return t.slice();
          if (t && typeof t === 'object') return { ...(t as Record<string, LuaVal>) };
          return t;
        },
        clear: (t: LuaVal) => {
          if (Array.isArray(t)) t.length = 0;
          else if (t && typeof t === 'object') {
            for (const k of Object.keys(t as Record<string, LuaVal>)) delete (t as Record<string, LuaVal>)[k];
          }
          return null;
        },
        pack: (...args: LuaVal[]) => args.slice(),
        create: (count: LuaVal, val?: LuaVal) => {
          const n = Math.max(0, Math.min(10000, Math.floor(Number(count) || 0)));
          const out: LuaVal[] = [];
          if (val !== undefined && val !== null) {
            for (let i = 0; i < n; i++) out.push(val);
          }
          return out;
        },
        freeze: (t: LuaVal) => (t && typeof t === 'object' ? Object.freeze(t) : t),
        isfrozen: (t: LuaVal) => Boolean(t && typeof t === 'object' && Object.isFrozen(t)),
        move: (src: LuaVal, a: LuaVal, b: LuaVal, t: LuaVal, dst?: LuaVal) => {
          const target = dst ?? src;
          if (!Array.isArray(src) || !Array.isArray(target)) return target;
          const start = Math.floor(Number(a) || 1);
          const end = Math.floor(Number(b) || 0);
          const dest = Math.floor(Number(t) || 1);
          const slice: LuaVal[] = [];
          for (let i = start; i <= end; i++) slice.push(src[i - 1] ?? null);
          for (let i = 0; i < slice.length; i++) target[dest - 1 + i] = slice[i];
          return target;
        },
        unpack: (t: LuaVal, i?: LuaVal, j?: LuaVal) => {
          if (!Array.isArray(t) || t.length === 0) return null;
          const start = i === undefined || i === null ? 1 : Math.floor(Number(i));
          const end = j === undefined || j === null ? t.length : Math.floor(Number(j));
          if (!Number.isFinite(start) || !Number.isFinite(end) || start > end) return null;
          const idx = start - 1;
          return idx >= 0 && idx < t.length ? t[idx] ?? null : null;
        },
        concat: (t: LuaVal, sep = '', i?: LuaVal, j?: LuaVal) => {
          if (!Array.isArray(t)) return '';
          const start = i === undefined || i === null ? 1 : Math.floor(Number(i));
          const end = j === undefined || j === null ? t.length : Math.floor(Number(j));
          if (!Number.isFinite(start) || !Number.isFinite(end) || start > end) return '';
          const lo = Math.max(0, start - 1);
          const hi = Math.min(t.length, end);
          return t.slice(lo, hi).map((a) => formatLuaVal(a)).join(String(sep));
        },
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
    if (inst.ClassName === 'DataModel' && method === 'FindService') {
      const svcName = String(args[0] || '');
      return svcName ? (this.services.get(svcName) ?? null) : null;
    }
    if (inst.ClassName === 'CollectionService') {
      if (method === 'GetTagged') {
        const tag = String(args[0] || '');
        const found: LuaInstanceObj[] = [];
        const seen = new Set<LuaInstanceObj>();
        const walk = (node: LuaInstanceObj) => {
          if (seen.has(node)) return;
          seen.add(node);
          if (node.Tags.has(tag)) found.push(node);
          for (const c of node.Children) walk(c);
        };
        for (const svc of this.services.values()) walk(svc);
        return found;
      }
      const target = args[0];
      if (target && typeof target === 'object' && (target as LuaInstanceObj).__isInstance) {
        const tInst = target as LuaInstanceObj;
        if (method === 'AddTag') {
          const tag = String(args[1] || '');
          if (tag) tInst.Tags.add(tag);
          return null;
        }
        if (method === 'RemoveTag') {
          tInst.Tags.delete(String(args[1] || ''));
          return null;
        }
        if (method === 'HasTag') return tInst.Tags.has(String(args[1] || ''));
        if (method === 'GetTags') return Array.from(tInst.Tags);
      }
      if (method === 'GetInstanceAddedSignal' || method === 'GetInstanceRemovedSignal') {
        return {
          Connect: (_self: LuaVal, _fn: LuaVal) => ({ Connected: true, Disconnect: () => {} }),
          Once: (_self: LuaVal, _fn: LuaVal) => ({ Connected: true, Disconnect: () => {} }),
          Wait: () => null,
        };
      }
    }
    if (inst.ClassName === 'TweenService' && method === 'Create') {
      const target = args[0];
      const goal = args[2];
      const listeners: Array<(state: string) => void> = [];
      const tweenObj = {
        __luaType: 'Tween',
        PlaybackState: 'Enum.PlaybackState.Begin',
        Instance: target,
        Completed: {
          Connect: (_self: LuaVal, fn: LuaVal) => {
            if (typeof fn === 'function') listeners.push(fn as (s: string) => void);
            return {
              Connected: true,
              Disconnect: () => {
                const idx = listeners.indexOf(fn as (s: string) => void);
                if (idx >= 0) listeners.splice(idx, 1);
              },
            };
          },
          Once: (_self: LuaVal, fn: LuaVal) => {
            const wrap = (s: string) => {
              const idx = listeners.indexOf(wrap);
              if (idx >= 0) listeners.splice(idx, 1);
              if (typeof fn === 'function') (fn as (st: string) => void)(s);
            };
            listeners.push(wrap);
            return { Connected: true, Disconnect: () => {} };
          },
          Wait: () => 'Enum.PlaybackState.Completed',
        },
        Play: () => {
          tweenObj.PlaybackState = 'Enum.PlaybackState.Playing';
          if (target && typeof target === 'object' && (target as Record<string, unknown>).__isInstance && goal && typeof goal === 'object' && !Array.isArray(goal)) {
            for (const [k, v] of Object.entries(goal as Record<string, LuaVal>)) {
              if (!k.startsWith('__')) this.setMember(target as LuaInstanceObj, k, v);
            }
          }
          tweenObj.PlaybackState = 'Enum.PlaybackState.Completed';
          for (const fn of listeners.slice()) {
            try { fn('Enum.PlaybackState.Completed'); } catch { /* ignore */ }
          }
          return null;
        },
        Pause: () => {
          tweenObj.PlaybackState = 'Enum.PlaybackState.Paused';
          return null;
        },
        Cancel: () => {
          tweenObj.PlaybackState = 'Enum.PlaybackState.Cancelled';
          for (const fn of listeners.slice()) {
            try { fn('Enum.PlaybackState.Cancelled'); } catch { /* ignore */ }
          }
          return null;
        },
      };
      return tweenObj;
    }
    if (inst.ClassName === 'Lighting') {
      if (method === 'GetMinutesAfterMidnight') {
        const ct = typeof inst.Props.ClockTime === 'number' ? inst.Props.ClockTime : 14;
        return ct * 60;
      }
      if (method === 'SetMinutesAfterMidnight') {
        const mins = ((Number(args[0]) || 0) % 1440 + 1440) % 1440;
        const ct = mins / 60;
        inst.Props.ClockTime = ct;
        this.api.runCommand('setPropertyAction', {
          id: inst.id,
          name: inst.Name,
          className: inst.ClassName,
          property: 'ClockTime',
          value: String(ct),
          source: 'commandBar',
        });
        return null;
      }
    }
    if (inst.ClassName === 'RunService') {
      if (method === 'IsStudio') return true;
      if (method === 'IsRunning') return Boolean(this.api.state?.running || this.api.state?.playMode);
      if (method === 'IsClient') return Boolean(this.api.state?.playMode === 'client');
      if (method === 'IsServer') return true;
      if (method === 'IsEdit') return !Boolean(this.api.state?.running || this.api.state?.playMode);
    }
    if (luaClassIsA(inst.ClassName, 'Humanoid')) {
      if (method === 'TakeDamage') {
        const amt = Number(args[0]) || 0;
        const cur = Number(inst.Props.Health ?? 100);
        const max = Number(inst.Props.MaxHealth ?? 100);
        const next = amt > 0 ? Math.max(0, Math.min(max, cur - amt)) : Math.min(max, cur);
        this.setMember(inst, 'Health', next);
        return null;
      }
      if (method === 'ChangeState') {
        inst.Props._humanoidState = String(args[0] ?? 'Enum.HumanoidStateType.None');
        return null;
      }
      if (method === 'GetState') {
        return inst.Props._humanoidState ?? 'Enum.HumanoidStateType.Running';
      }
      if (method === 'MoveTo') {
        if (isLuaVector3(args[0])) inst.Props.WalkToPoint = args[0];
        return null;
      }
    }
    if (inst.ClassName === 'Workspace') {
      if (method === 'GetPartBoundsInBox' || method === 'GetPartBoundsInRadius' || method === 'GetPartsInPart') {
        const parts: LuaInstanceObj[] = [];
        const walk = (node: LuaInstanceObj) => {
          for (const c of node.Children) {
            if (luaClassIsA(c.ClassName, 'BasePart')) parts.push(c);
            walk(c);
          }
        };
        walk(inst);
        if (method === 'GetPartBoundsInRadius' && isLuaVector3(args[0])) {
          const center = args[0];
          const r = Math.max(0, Number(args[1]) || 0);
          return parts.filter((p) => {
            const pos = isLuaVector3(p.Props.Position) ? p.Props.Position : makeVector3(0, 0, 0);
            const dx = pos.X - center.X;
            const dy = pos.Y - center.Y;
            const dz = pos.Z - center.Z;
            return Math.sqrt(dx * dx + dy * dy + dz * dz) <= r;
          });
        }
        return parts;
      }
    }
    if (inst.ClassName === 'Selection' && method === 'Get') {
      return this.api.getSelection().map((s) => this.makeInstance(s.className, s.name, null));
    }
    if (inst.ClassName === 'Selection' && method === 'Set') {
      const list = Array.isArray(args[0]) ? args[0] : [];
      const ids = list
        .filter((x): x is LuaInstanceObj => Boolean(x && typeof x === 'object' && (x as Record<string, unknown>).__isInstance))
        .map((x) => x.id)
        .filter((id): id is number => typeof id === 'number');
      if (ids.length === 0) {
        this.api.runCommand('clearSelectionAction', { source: 'commandBar' });
      } else {
        this.api.runCommand('selectAllAction', { ids, source: 'commandBar' });
      }
      return null;
    }
    if (inst.ClassName === 'Teams' && method === 'GetTeams') {
      return inst.Children.filter((c) => luaClassIsA(c.ClassName, 'Team'));
    }
    if (inst.ClassName === 'Players') {
      if (method === 'GetPlayers') {
        return inst.Children.filter((c) => luaClassIsA(c.ClassName, 'Player'));
      }
      if (method === 'GetPlayerByUserId') {
        const uid = Math.trunc(Number(args[0]) || 0);
        return inst.Children.find((c) => luaClassIsA(c.ClassName, 'Player') && Math.trunc(Number(c.Props.UserId) || 0) === uid) ?? null;
      }
    }
    if (luaClassIsA(inst.ClassName, 'Sound')) {
      if (method === 'Play' || method === 'Resume') {
        inst.Props.IsPlaying = true;
        inst.Props.Playing = true;
        return null;
      }
      if (method === 'Stop' || method === 'Pause') {
        inst.Props.IsPlaying = false;
        inst.Props.Playing = false;
        return null;
      }
    }
    if (luaClassIsA(inst.ClassName, 'RemoteEvent') && (method === 'FireServer' || method === 'FireClient' || method === 'FireAllClients')) {
      return null;
    }
    if (luaClassIsA(inst.ClassName, 'RemoteFunction') && (method === 'InvokeServer' || method === 'InvokeClient')) {
      return null;
    }
    if (luaClassIsA(inst.ClassName, 'Tool') && (method === 'Activate' || method === 'Deactivate')) {
      return null;
    }
    if (inst.ClassName === 'BadgeService') {
      if (method === 'UserHasBadgeAsync') return false;
      if (method === 'AwardBadge') return true;
      if (method === 'GetBadgeInfoAsync') {
        return { Name: `Badge_${String(args[0] ?? 0)}`, Description: '', IsEnabled: true };
      }
    }
    if (inst.ClassName === 'MarketplaceService') {
      if (method === 'UserOwnsGamePassAsync' || method === 'PlayerOwnsAsset') return false;
      if (method === 'GetProductInfo') {
        const assetId = Math.trunc(Number(args[0]) || 0);
        return { AssetId: assetId, Name: `Asset_${assetId}`, Description: '', PriceInRobux: 0, IsForSale: false };
      }
    }
    if (inst.ClassName === 'DataStoreService' && (method === 'GetDataStore' || method === 'GetGlobalDataStore')) {
      const dsKey = `ds:${String(args[0] ?? 'global')}:${String(args[1] ?? '')}`;
      if (!inst.Props[dsKey]) inst.Props[dsKey] = {};
      const store = inst.Props[dsKey] as Record<string, LuaVal>;
      return {
        GetAsync: (_self: LuaVal, key: LuaVal) => store[String(key)] ?? null,
        SetAsync: (_self: LuaVal, key: LuaVal, val: LuaVal) => {
          store[String(key)] = val;
          return null;
        },
        RemoveAsync: (_self: LuaVal, key: LuaVal) => {
          const prev = store[String(key)] ?? null;
          delete store[String(key)];
          return prev;
        },
        IncrementAsync: (_self: LuaVal, key: LuaVal, delta: LuaVal = 1) => {
          const next = (Number(store[String(key)]) || 0) + (Number(delta) || 0);
          store[String(key)] = next;
          return next;
        },
        UpdateAsync: (_self: LuaVal, key: LuaVal, fn: LuaVal) => {
          const k = String(key);
          if (typeof fn !== 'function') return store[k] ?? null;
          const next = (fn as (old: LuaVal) => LuaVal)(store[k] ?? null);
          if (next !== null && next !== undefined) store[k] = next;
          return next ?? null;
        },
      };
    }
    if (inst.ClassName === 'HttpService') {
      if (method === 'JSONEncode') {
        const val = args[0];
        const toPlain = (v: LuaVal, seen: Set<unknown>): unknown => {
          if (v === null || v === undefined || typeof v === 'boolean' || typeof v === 'number' || typeof v === 'string') {
            return v ?? null;
          }
          if (typeof v !== 'object') return null;
          if (seen.has(v)) throw new Error('tables cannot be cyclic');
          seen.add(v);
          try {
            if (Array.isArray(v)) return v.map((item) => toPlain(item, seen));
            const out: Record<string, unknown> = {};
            for (const [k, item] of Object.entries(v as Record<string, LuaVal>)) {
              if (!k.startsWith('__')) out[k] = toPlain(item, seen);
            }
            return out;
          } finally {
            seen.delete(v);
          }
        };
        return JSON.stringify(toPlain(val, new Set()));
      }
      if (method === 'JSONDecode') {
        return JSON.parse(String(args[0] ?? 'null')) as LuaVal;
      }
      if (method === 'GenerateGUID') {
        const wrap = args[0] === undefined ? true : luaTruthy(args[0]);
        const hex = () => Math.floor(Math.random() * 16).toString(16).toUpperCase();
        const seg = (n: number) => Array.from({ length: n }, hex).join('');
        const raw = `${seg(8)}-${seg(4)}-4${seg(3)}-${['8', '9', 'A', 'B'][Math.floor(Math.random() * 4)]}${seg(3)}-${seg(12)}`;
        return wrap ? `{${raw}}` : raw;
      }
    }
    if (inst.ClassName === 'Debris' && method === 'AddItem') {
      const target = args[0];
      const lifetime = args[1] === undefined ? 10 : Number(args[1]);
      if (target && typeof target === 'object' && (target as Record<string, unknown>).__isInstance) {
        const tInst = target as LuaInstanceObj;
        if (!Number.isFinite(lifetime) || lifetime <= 0) {
          this.callInstanceMethod(tInst, 'Destroy', []);
        } else {
          setTimeout(() => {
            try { this.callInstanceMethod(tInst, 'Destroy', []); } catch { /* ignore */ }
          }, Math.min(3600000, Math.round(lifetime * 1000)));
        }
      }
      return null;
    }
    if (method === 'GetChildren') {
      return inst.Children.slice();
    }
    if (method === 'GetDescendants') {
      const all: LuaInstanceObj[] = [];
      const walk = (node: LuaInstanceObj) => {
        for (const c of node.Children) {
          all.push(c);
          walk(c);
        }
      };
      walk(inst);
      return all;
    }
    if (method === 'FindFirstChild' || method === 'WaitForChild') {
      const target = String(args[0] || '');
      const recursive = method === 'FindFirstChild' && luaTruthy(args[1]);
      if (!recursive) {
        return inst.Children.find((c) => c.Name === target) ?? null;
      }
      const stack = inst.Children.slice();
      while (stack.length > 0) {
        const cur = stack.shift()!;
        if (cur.Name === target) return cur;
        stack.push(...cur.Children);
      }
      return null;
    }
    if (method === 'FindFirstChildOfClass') {
      const cls = String(args[0] || '');
      return inst.Children.find((c) => c.ClassName === cls) ?? null;
    }
    if (method === 'FindFirstChildWhichIsA') {
      const cls = String(args[0] || '');
      const recursive = luaTruthy(args[1]);
      if (!recursive) {
        return inst.Children.find((c) => luaClassIsA(c.ClassName, cls)) ?? null;
      }
      const stack = inst.Children.slice();
      while (stack.length > 0) {
        const cur = stack.shift()!;
        if (luaClassIsA(cur.ClassName, cls)) return cur;
        stack.push(...cur.Children);
      }
      return null;
    }
    if (method === 'FindFirstAncestor') {
      const target = String(args[0] || '');
      let cur = inst.Parent;
      while (cur) {
        if (cur.Name === target) return cur;
        cur = cur.Parent;
      }
      return null;
    }
    if (method === 'FindFirstAncestorOfClass') {
      const cls = String(args[0] || '');
      let cur = inst.Parent;
      while (cur) {
        if (cur.ClassName === cls) return cur;
        cur = cur.Parent;
      }
      return null;
    }
    if (method === 'FindFirstAncestorWhichIsA') {
      const cls = String(args[0] || '');
      let cur = inst.Parent;
      while (cur) {
        if (luaClassIsA(cur.ClassName, cls)) return cur;
        cur = cur.Parent;
      }
      return null;
    }
    if (method === 'GetFullName') {
      const parts: string[] = [];
      let cur: LuaInstanceObj | null = inst;
      while (cur && cur.ClassName !== 'DataModel') {
        parts.unshift(cur.Name);
        cur = cur.Parent;
      }
      return parts.join('.');
    }
    if (method === 'ClearAllChildren') {
      for (const c of inst.Children) c.Parent = null;
      inst.Children = [];
      return null;
    }
    if (method === 'SetAttribute') {
      const attrName = String(args[0] || '');
      if (attrName) {
        if (args[1] === null || args[1] === undefined) delete inst.Attributes[attrName];
        else inst.Attributes[attrName] = args[1];
      }
      return null;
    }
    if (method === 'GetAttribute') {
      const attrName = String(args[0] || '');
      return Object.prototype.hasOwnProperty.call(inst.Attributes, attrName) ? inst.Attributes[attrName] : null;
    }
    if (method === 'GetAttributes') {
      return { ...inst.Attributes };
    }
    if (method === 'GetAttributeChangedSignal') {
      return {
        Connect: (_self: LuaVal, _fn: LuaVal) => ({ Connected: true, Disconnect: () => {} }),
        Once: (_self: LuaVal, _fn: LuaVal) => ({ Connected: true, Disconnect: () => {} }),
        Wait: () => null,
      };
    }
    if (method === 'GetTouchingParts' && luaClassIsA(inst.ClassName, 'BasePart')) {
      return [];
    }
    if ((method === 'ApplyImpulse' || method === 'ApplyAngularImpulse') && luaClassIsA(inst.ClassName, 'BasePart')) {
      if (isLuaVector3(args[0])) {
        const prop = method === 'ApplyImpulse' ? 'AssemblyLinearVelocity' : 'AssemblyAngularVelocity';
        const cur = isLuaVector3(inst.Props[prop]) ? inst.Props[prop] : makeVector3(0, 0, 0);
        inst.Props[prop] = makeVector3(cur.X + args[0].X, cur.Y + args[0].Y, cur.Z + args[0].Z);
      }
      return null;
    }
    if (method === 'GetBoundingBox' && luaClassIsA(inst.ClassName, 'Model')) {
      let minX = Infinity;
      let minY = Infinity;
      let minZ = Infinity;
      let maxX = -Infinity;
      let maxY = -Infinity;
      let maxZ = -Infinity;
      const walk = (node: LuaInstanceObj) => {
        for (const c of node.Children) {
          if (luaClassIsA(c.ClassName, 'BasePart')) {
            const pos = isLuaVector3(c.Props.Position) ? c.Props.Position : makeVector3(0, 0, 0);
            const sz = isLuaVector3(c.Props.Size) ? c.Props.Size : makeVector3(4, 1, 2);
            minX = Math.min(minX, pos.X - sz.X / 2);
            minY = Math.min(minY, pos.Y - sz.Y / 2);
            minZ = Math.min(minZ, pos.Z - sz.Z / 2);
            maxX = Math.max(maxX, pos.X + sz.X / 2);
            maxY = Math.max(maxY, pos.Y + sz.Y / 2);
            maxZ = Math.max(maxZ, pos.Z + sz.Z / 2);
          }
          walk(c);
        }
      };
      walk(inst);
      if (!Number.isFinite(minX)) return makeCFrame(0, 0, 0);
      return makeCFrame((minX + maxX) / 2, (minY + maxY) / 2, (minZ + maxZ) / 2);
    }
    if (method === 'AddTag') {
      const tag = String(args[0] || '');
      if (tag) inst.Tags.add(tag);
      return null;
    }
    if (method === 'HasTag') {
      return inst.Tags.has(String(args[0] || ''));
    }
    if (method === 'RemoveTag') {
      inst.Tags.delete(String(args[0] || ''));
      return null;
    }
    if (method === 'GetTags') {
      return Array.from(inst.Tags);
    }
    if (method === 'IsA') {
      const cls = String(args[0] || '');
      return luaClassIsA(inst.ClassName, cls);
    }
    if (method === 'IsDescendantOf') {
      const ancestor = args[0];
      if (!ancestor || typeof ancestor !== 'object' || !(ancestor as LuaInstanceObj).__isInstance) return false;
      let cur = inst.Parent;
      while (cur) {
        if (cur === ancestor) return true;
        cur = cur.Parent;
      }
      return false;
    }
    if (method === 'IsAncestorOf') {
      const desc = args[0];
      if (!desc || typeof desc !== 'object' || !(desc as LuaInstanceObj).__isInstance) return false;
      let cur = (desc as LuaInstanceObj).Parent;
      while (cur) {
        if (cur === inst) return true;
        cur = cur.Parent;
      }
      return false;
    }
    if (method === 'GetPivot' && (luaClassIsA(inst.ClassName, 'BasePart') || luaClassIsA(inst.ClassName, 'Model'))) {
      if (isLuaCFrame(inst.Props.CFrame)) return inst.Props.CFrame;
      if (isLuaVector3(inst.Props.Position)) {
        return makeCFrame(inst.Props.Position.X, inst.Props.Position.Y, inst.Props.Position.Z);
      }
      const firstPart = inst.Children.find((c) => luaClassIsA(c.ClassName, 'BasePart'));
      if (firstPart && isLuaCFrame(firstPart.Props.CFrame)) return firstPart.Props.CFrame;
      if (firstPart && isLuaVector3(firstPart.Props.Position)) {
        return makeCFrame(firstPart.Props.Position.X, firstPart.Props.Position.Y, firstPart.Props.Position.Z);
      }
      return makeCFrame(0, 0, 0);
    }
    if (method === 'PivotTo' && (luaClassIsA(inst.ClassName, 'BasePart') || luaClassIsA(inst.ClassName, 'Model'))) {
      const cf = args[0];
      if (!isLuaCFrame(cf)) throw new Error("bad argument #1 to 'PivotTo' (CFrame expected)");
      this.setMember(inst, 'CFrame', cf);
      if (luaClassIsA(inst.ClassName, 'BasePart')) {
        this.setMember(inst, 'Position', makeVector3(cf.X, cf.Y, cf.Z));
      }
      return null;
    }
    if (method === 'Destroy') {
      const detachTree = (node: LuaInstanceObj) => {
        for (const c of node.Children) detachTree(c);
        node.Children = [];
        node.Parent = null;
      };
      if (inst.Parent) {
        inst.Parent.Children = inst.Parent.Children.filter((c) => c !== inst);
      }
      detachTree(inst);
      this.api.runCommand('deleteSelectedAction', { id: inst.id, name: inst.Name, source: 'commandBar' });
      return null;
    }
    if (method === 'Clone') {
      const cloneTree = (node: LuaInstanceObj, newParent: LuaInstanceObj | null, depth: number): LuaInstanceObj => {
        const copy = this.makeInstance(node.ClassName, node.Name, newParent);
        copy.Props = { ...node.Props };
        copy.Attributes = { ...node.Attributes };
        copy.Tags = new Set(node.Tags);
        if (depth < 64) {
          for (const child of node.Children) {
            cloneTree(child, copy, depth + 1);
          }
        }
        return copy;
      };
      const copy = cloneTree(inst, null, 0);
      this.api.runCommand('duplicateSelectionAction', { id: inst.id, className: inst.ClassName, source: 'commandBar' });
      return copy;
    }
    throw new Error(`${method} is not a valid member of ${inst.ClassName} "${inst.Name}"`);
  }

  public getMember(obj: LuaVal, key: string): LuaVal {
    if (obj === null || obj === undefined) {
      throw new Error(`attempt to index nil with '${key}'`);
    }
    if (typeof obj === 'string') {
      const strLib = this.env.string as Record<string, LuaVal> | undefined;
      if (strLib && Object.prototype.hasOwnProperty.call(strLib, key)) {
        return strLib[key];
      }
      return null;
    }
    if (typeof obj === 'object') {
      if (Array.isArray(obj)) {
        const numKey = Number(key);
        if (Number.isInteger(numKey) && numKey >= 1) {
          return numKey <= obj.length ? (obj[numKey - 1] ?? null) : null;
        }
        if (Object.prototype.hasOwnProperty.call(obj, key)) {
          return (obj as unknown as Record<string, LuaVal>)[key] ?? null;
        }
        return null;
      }
      const rec = obj as Record<string, LuaVal>;
      if (rec.__isInstance) {
        const inst = obj as LuaInstanceObj;
        if (key === 'Name') return inst.Name;
        if (key === 'ClassName') return inst.ClassName;
        if (key === 'Parent') return inst.Parent;
        if (inst.ClassName === 'DataModel' && LUA_DATAMODEL_SERVICES.has(key)) {
          return this.getService(key);
        }
        if (Object.prototype.hasOwnProperty.call(inst.Props, key)) {
          return inst.Props[key];
        }
        const child = inst.Children.find((c) => c.Name === key);
        if (child) return child;
        return null;
      }
      return Object.prototype.hasOwnProperty.call(rec, key) ? (rec[key] ?? null) : null;
    }
    throw new Error(`attempt to index ${typeof obj} with '${key}'`);
  }

  public setMember(obj: LuaVal, key: string, val: LuaVal): void {
    if (obj === null || obj === undefined) {
      throw new Error(`attempt to index nil with '${key}'`);
    }
    if (typeof obj === 'object') {
      if (Array.isArray(obj)) {
        const numKey = Number(key);
        if (Number.isInteger(numKey) && numKey >= 1) {
          obj[numKey - 1] = val;
          return;
        }
      }
      const rec = obj as Record<string, LuaVal>;
      if (rec.__isInstance) {
        const inst = obj as LuaInstanceObj;
        if (key === 'Name') {
          inst.Name = formatLuaVal(val);
        } else if (key === 'Parent') {
          const nextParent =
            val && typeof val === 'object' && (val as LuaInstanceObj).__isInstance
              ? (val as LuaInstanceObj)
              : null;
          if (nextParent) {
            let ancestor: LuaInstanceObj | null = nextParent;
            while (ancestor) {
              if (ancestor === inst) {
                throw new Error(
                  `Attempt to set parent of ${inst.Name} to ${nextParent.Name} would result in circular reference`,
                );
              }
              ancestor = ancestor.Parent;
            }
          }
          if (inst.Parent) {
            inst.Parent.Children = inst.Parent.Children.filter((c) => c !== inst);
          }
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

function luaValuesEqual(a: LuaVal, b: LuaVal): boolean {
  if (a === b) return true;
  if ((a === null || a === undefined) && (b === null || b === undefined)) return true;
  if (a && b && typeof a === 'object' && typeof b === 'object') {
    const ra = a as Record<string, unknown>;
    const rb = b as Record<string, unknown>;
    if (ra.__luaType && ra.__luaType === rb.__luaType) {
      if (ra.__luaType === 'Vector3' || ra.__luaType === 'CFrame') {
        return ra.X === rb.X && ra.Y === rb.Y && ra.Z === rb.Z;
      }
      if (ra.__luaType === 'Vector2') {
        return ra.X === rb.X && ra.Y === rb.Y;
      }
      if (ra.__luaType === 'NumberRange') {
        return ra.Min === rb.Min && ra.Max === rb.Max;
      }
      if (ra.__luaType === 'Color3') {
        return ra.R === rb.R && ra.G === rb.G && ra.B === rb.B;
      }
      if (ra.__luaType === 'UDim') {
        return ra.Scale === rb.Scale && ra.Offset === rb.Offset;
      }
      if (ra.__luaType === 'UDim2') {
        return ra.XS === rb.XS && ra.XO === rb.XO && ra.YS === rb.YS && ra.YO === rb.YO;
      }
      if (ra.__luaType === 'BrickColor') {
        return ra.Number === rb.Number && ra.Name === rb.Name;
      }
    }
  }
  return false;
}

const LUA_EXPR_LEAD_OPS = new Set([
  '=', '+=', '-=', '*=', '/=', '//=', '%=', '^=', '..=',
  '+', '-', '*', '/', '//', '%', '^', '..', '==', '~=', '<', '<=', '>', '>=', '#',
]);
const LUA_EXPR_LEAD_PUNC = new Set(['(', '[', '{', ',']);
const LUA_EXPR_LEAD_KWS = new Set(['return', 'and', 'or', 'not']);

class LuaExecParser {
  private toks: LuaToken[];
  private idx = 0;
  private rt: StudioLuaRuntime;
  private scopes: Record<string, LuaVal>[];
  private stepCount = 0;
  private callDepth = 0;
  private suppressEval = 0;
  private readonly maxSteps = 5000;
  private readonly maxCallDepth = 128;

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

  private execBlock(stopKeywords: string[]): { returned: boolean; broke?: boolean; continued?: boolean; value?: LuaVal } {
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
        if (res.returned || res.broke || res.continued) return res;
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
        if (t.value === 'if') {
          const prev = this.idx > 0 ? this.toks[this.idx - 1] : null;
          const isIfExpr =
            prev !== null &&
            ((prev.kind === 'op' && LUA_EXPR_LEAD_OPS.has(prev.value)) ||
              (prev.kind === 'punc' && LUA_EXPR_LEAD_PUNC.has(prev.value)) ||
              (prev.kind === 'id' && LUA_EXPR_LEAD_KWS.has(prev.value)));
          if (!isIfExpr) depth++;
        } else if (t.value === 'do' || t.value === 'function' || t.value === 'repeat') {
          // `for ... do ... end`, `while ... do ... end`, and standalone `do ... end` each open one block at `do`.
          depth++;
        } else if (t.value === 'end' || t.value === 'until') {
          if (depth === 0) return;
          depth--;
        }
      }
      this.next();
    }
  }

  private parseFunctionBody(injectSelf = false): (...args: LuaVal[]) => LuaVal {
    this.expect('punc', '(');
    const params: string[] = injectSelf ? ['self'] : [];
    if (!(this.peek().kind === 'punc' && this.peek().value === ')')) {
      while (true) {
        if (this.peek().kind === 'punc' && this.peek().value === '.') {
          // Skip varargs `...`
          while (this.peek().kind === 'punc' && this.peek().value === '.') this.next();
          break;
        }
        params.push(this.expect('id').value);
        if (this.peek().kind === 'punc' && this.peek().value === ',') {
          this.next();
        } else {
          break;
        }
      }
    }
    this.expect('punc', ')');
    const bodyStart = this.idx;
    this.skipBlock(['end']);
    this.expect('id', 'end');
    const capturedScopes = this.scopes.slice();
    return (...callArgs: LuaVal[]) => {
      if (this.callDepth === 0) {
        this.stepCount = 0;
      }
      if (this.callDepth >= this.maxCallDepth) {
        throw new Error('Command Bar stack overflow');
      }
      const savedIdx = this.idx;
      const savedScopes = this.scopes;
      const localScope: Record<string, LuaVal> = {};
      for (let i = 0; i < params.length; i++) {
        localScope[params[i]] = i < callArgs.length ? callArgs[i] : null;
      }
      this.callDepth++;
      this.scopes = [...capturedScopes, localScope];
      this.idx = bodyStart;
      try {
        const res = this.execBlock(['end']);
        return res.returned ? (res.value ?? null) : null;
      } finally {
        this.callDepth--;
        this.idx = savedIdx;
        this.scopes = savedScopes;
      }
    };
  }

  private applyCompoundOp(op: string, cur: LuaVal, rhs: LuaVal): LuaVal {
    if (op === '..=') return formatLuaVal(cur) + formatLuaVal(rhs);
    if (op === '+=') {
      if (isLuaVector3(cur) && isLuaVector3(rhs)) return makeVector3(cur.X + rhs.X, cur.Y + rhs.Y, cur.Z + rhs.Z);
      if (isLuaVector2(cur) && isLuaVector2(rhs)) return makeVector2(cur.X + rhs.X, cur.Y + rhs.Y);
      if (isLuaCFrame(cur) && isLuaVector3(rhs)) return makeCFrame(cur.X + rhs.X, cur.Y + rhs.Y, cur.Z + rhs.Z);
      return Number(cur) + Number(rhs);
    }
    if (op === '-=') {
      if (isLuaVector3(cur) && isLuaVector3(rhs)) return makeVector3(cur.X - rhs.X, cur.Y - rhs.Y, cur.Z - rhs.Z);
      if (isLuaVector2(cur) && isLuaVector2(rhs)) return makeVector2(cur.X - rhs.X, cur.Y - rhs.Y);
      if (isLuaCFrame(cur) && isLuaVector3(rhs)) return makeCFrame(cur.X - rhs.X, cur.Y - rhs.Y, cur.Z - rhs.Z);
      return Number(cur) - Number(rhs);
    }
    if (op === '*=') {
      if (isLuaVector3(cur) && typeof rhs === 'number') return makeVector3(cur.X * rhs, cur.Y * rhs, cur.Z * rhs);
      if (isLuaVector2(cur) && typeof rhs === 'number') return makeVector2(cur.X * rhs, cur.Y * rhs);
      if (isLuaCFrame(cur) && isLuaCFrame(rhs)) return makeCFrame(cur.X + rhs.X, cur.Y + rhs.Y, cur.Z + rhs.Z);
      return Number(cur) * Number(rhs);
    }
    if (op === '/=') {
      if (isLuaVector3(cur) && typeof rhs === 'number') return makeVector3(cur.X / rhs, cur.Y / rhs, cur.Z / rhs);
      if (isLuaVector2(cur) && typeof rhs === 'number') return makeVector2(cur.X / rhs, cur.Y / rhs);
      return Number(cur) / Number(rhs);
    }
    if (op === '//=') return Math.floor(Number(cur) / Number(rhs));
    if (op === '%=') return Number(cur) % Number(rhs);
    if (op === '^=') return Math.pow(Number(cur), Number(rhs));
    return rhs;
  }

  private execStmt(): { returned: boolean; broke?: boolean; continued?: boolean; value?: LuaVal } {
    this.tick();
    if (this.isKw('return')) {
      this.next();
      if (this.peek().kind === 'eof' || this.isKw('end') || this.isKw('else') || this.isKw('elseif') || this.isKw('until')) {
        return { returned: true, value: null };
      }
      return { returned: true, value: this.evalExpr() };
    }
    if (this.isKw('break')) {
      this.next();
      return { returned: false, broke: true };
    }
    if (this.isKw('continue')) {
      this.next();
      return { returned: false, continued: true };
    }

    if (this.isKw('do')) {
      this.next();
      const r = this.execBlock(['end']);
      if (r.returned || r.broke || r.continued) return r;
      this.expect('id', 'end');
      return { returned: false };
    }

    if (this.isKw('function')) {
      this.next();
      const first = this.expect('id').value;
      const chain: string[] = [];
      let isMethod = false;
      while (this.peek().kind === 'punc' && (this.peek().value === '.' || this.peek().value === ':')) {
        const sep = this.next().value;
        chain.push(this.expect('id').value);
        if (sep === ':') {
          isMethod = true;
          break;
        }
      }
      const fn = this.parseFunctionBody(isMethod);
      if (chain.length === 0) {
        this.assignVar(first, fn, false);
      } else {
        let obj = this.lookup(first);
        for (let i = 0; i < chain.length - 1; i++) {
          obj = this.rt.getMember(obj, chain[i]);
        }
        this.rt.setMember(obj, chain[chain.length - 1], fn);
      }
      return { returned: false };
    }

    if (this.isKw('local')) {
      this.next();
      if (this.isKw('function')) {
        this.next();
        const fnName = this.expect('id').value;
        // Reserve binding in current scope before capturing closure for recursion
        this.assignVar(fnName, null, true);
        const fn = this.parseFunctionBody();
        this.assignVar(fnName, fn, true);
        return { returned: false };
      }
      const names: string[] = [this.expect('id').value];
      while (this.peek().kind === 'punc' && this.peek().value === ',') {
        this.next();
        names.push(this.expect('id').value);
      }
      const vals: LuaVal[] = [];
      if (this.peek().kind === 'op' && this.peek().value === '=') {
        this.next();
        vals.push(this.evalExpr());
        while (this.peek().kind === 'punc' && this.peek().value === ',') {
          this.next();
          vals.push(this.evalExpr());
        }
      }
      for (let i = 0; i < names.length; i++) {
        this.assignVar(names[i], i < vals.length ? vals[i] : null, true);
      }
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
        if (r.returned || r.broke || r.continued) return r;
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
            if (r.returned || r.broke || r.continued) return r;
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
          if (r.returned || r.broke || r.continued) return r;
        } else {
          this.skipBlock(['end']);
        }
      }
      this.expect('id', 'end');
      return { returned: false };
    }

    if (this.isKw('for')) {
      this.next();
      const firstName = this.expect('id').value;
      if (this.peek().kind === 'op' && this.peek().value === '=') {
        this.next();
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
        if (!Number.isFinite(startVal) || !Number.isFinite(endVal) || !Number.isFinite(stepVal)) {
          throw new Error("bad 'for' limit (number expected)");
        }
        if (stepVal === 0) throw new Error('for loop step cannot be 0');
        for (let v = startVal; stepVal > 0 ? v <= endVal : v >= endVal; v += stepVal) {
          this.tick();
          this.idx = bodyStart;
          this.scopes.push({ [firstName]: v });
          try {
            const r = this.execBlock(['end']);
            if (r.returned) return r;
            if (r.broke) break;
          } finally {
            this.scopes.pop();
          }
        }
        this.idx = bodyStart;
        this.skipBlock(['end']);
        this.expect('id', 'end');
        return { returned: false };
      }

      // Generic for: `for k, v in ipairs(t) do ... end` / `for k, v in pairs(t) do ... end` / `for k, v in t do ... end`
      const loopVars: string[] = [firstName];
      while (this.peek().kind === 'punc' && this.peek().value === ',') {
        this.next();
        loopVars.push(this.expect('id').value);
      }
      this.expect('id', 'in');
      const iterExpr = this.evalExpr();
      this.expect('id', 'do');
      const bodyStart = this.idx;

      const entries: Array<[LuaVal, LuaVal]> = [];
      let target: LuaVal = iterExpr;
      let mode: 'ipairs' | 'pairs' = 'pairs';
      if (iterExpr && typeof iterExpr === 'object' && '__luaIter' in (iterExpr as Record<string, unknown>)) {
        const rec = iterExpr as { __luaIter: 'ipairs' | 'pairs'; target: LuaVal };
        mode = rec.__luaIter;
        target = rec.target;
      }
      if (Array.isArray(target)) {
        for (let i = 0; i < target.length; i++) {
          entries.push([i + 1, target[i]]);
        }
        if (mode === 'pairs') {
          for (const [k, v] of Object.entries(target as unknown as Record<string, LuaVal>)) {
            const idx = Number(k);
            if ((Number.isInteger(idx) && idx >= 0 && idx < target.length) || k.startsWith('__')) continue;
            entries.push([k, v]);
          }
        }
      } else if (target && typeof target === 'object' && mode === 'pairs') {
        for (const [k, v] of Object.entries(target as Record<string, LuaVal>)) {
          if (k.startsWith('__')) continue;
          entries.push([k, v]);
        }
      }

      for (const [k, v] of entries) {
        this.tick();
        this.idx = bodyStart;
        const scope: Record<string, LuaVal> = {};
        if (loopVars.length >= 1) scope[loopVars[0]] = k;
        if (loopVars.length >= 2) scope[loopVars[1]] = v;
        this.scopes.push(scope);
        try {
          const r = this.execBlock(['end']);
          if (r.returned) return r;
          if (r.broke) break;
        } finally {
          this.scopes.pop();
        }
      }
      this.idx = bodyStart;
      this.skipBlock(['end']);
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
        const bodyStart = this.idx;
        if (!c) {
          this.skipBlock(['end']);
          this.expect('id', 'end');
          break;
        }
        const r = this.execBlock(['end']);
        if (r.returned) return r;
        if (r.broke) {
          this.idx = bodyStart;
          this.skipBlock(['end']);
          this.expect('id', 'end');
          break;
        }
        if (r.continued) {
          this.idx = bodyStart;
          this.skipBlock(['end']);
        }
        this.expect('id', 'end');
      }
      return { returned: false };
    }

    if (this.isKw('repeat')) {
      this.next();
      const bodyStart = this.idx;
      while (true) {
        this.tick();
        this.idx = bodyStart;
        const r = this.execBlock(['until']);
        if (r.returned) return r;
        if (r.broke) {
          this.idx = bodyStart;
          this.skipBlock(['until']);
          this.expect('id', 'until');
          this.suppressEval++;
          try {
            this.evalExpr();
          } finally {
            this.suppressEval--;
          }
          break;
        }
        if (r.continued) {
          this.idx = bodyStart;
          this.skipBlock(['until']);
        }
        this.expect('id', 'until');
        if (luaTruthy(this.evalExpr())) break;
      }
      return { returned: false };
    }

    // Assignment, parallel multi-assignment (`a, b = b, a`), compound assignment, or expression statement
    const target = this.evalPrefix(true);
    if (this.peek().kind === 'punc' && this.peek().value === ',') {
      const targets = [target];
      while (this.peek().kind === 'punc' && this.peek().value === ',') {
        this.next();
        targets.push(this.evalPrefix(true));
      }
      this.expect('op', '=');
      const values: LuaVal[] = [this.evalExpr()];
      while (this.peek().kind === 'punc' && this.peek().value === ',') {
        this.next();
        values.push(this.evalExpr());
      }
      for (let i = 0; i < targets.length; i++) {
        const t = targets[i];
        const v = i < values.length ? values[i] : null;
        if (t.kind === 'var') {
          this.assignVar(t.name, v, false);
        } else if (t.kind === 'member') {
          this.rt.setMember(t.obj, t.key, v);
        } else {
          throw new Error('Lua syntax error: invalid assignment target');
        }
      }
      return { returned: false };
    }
    const nextTok = this.peek();
    if (
      nextTok.kind === 'op' &&
      ['=', '+=', '-=', '*=', '/=', '//=', '%=', '^=', '..='].includes(nextTok.value)
    ) {
      const op = this.next().value;
      const rhs = this.evalExpr();
      const nextVal =
        op === '='
          ? rhs
          : this.applyCompoundOp(
              op,
              target.kind === 'var'
                ? this.lookup(target.name)
                : target.kind === 'member'
                  ? this.rt.getMember(target.obj, target.key)
                  : target.value,
              rhs,
            );
      if (target.kind === 'var') {
        this.assignVar(target.name, nextVal, false);
      } else if (target.kind === 'member') {
        this.rt.setMember(target.obj, target.key, nextVal);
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
      if (luaTruthy(left)) {
        this.suppressEval++;
        try {
          this.evalAnd();
        } finally {
          this.suppressEval--;
        }
      } else {
        left = this.evalAnd();
      }
    }
    return left;
  }

  private evalAnd(): LuaVal {
    let left = this.evalCompare();
    while (this.isKw('and')) {
      this.next();
      if (!luaTruthy(left)) {
        this.suppressEval++;
        try {
          this.evalCompare();
        } finally {
          this.suppressEval--;
        }
      } else {
        left = this.evalCompare();
      }
    }
    return left;
  }

  private evalCompare(): LuaVal {
    let left = this.evalConcat();
    while (this.peek().kind === 'op' && ['==', '~=', '<', '<=', '>', '>='].includes(this.peek().value)) {
      const op = this.next().value;
      const right = this.evalConcat();
      if (this.suppressEval > 0) continue;
      if (op === '==') left = luaValuesEqual(left, right);
      else if (op === '~=') left = !luaValuesEqual(left, right);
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
      if (this.suppressEval > 0) continue;
      left = formatLuaVal(left) + formatLuaVal(right);
    }
    return left;
  }

  private evalAdd(): LuaVal {
    let left = this.evalMul();
    while (this.peek().kind === 'op' && (this.peek().value === '+' || this.peek().value === '-')) {
      const op = this.next().value;
      const right = this.evalMul();
      if (this.suppressEval > 0) continue;
      if (isLuaVector3(left) && isLuaVector3(right)) {
        left =
          op === '+'
            ? makeVector3(left.X + right.X, left.Y + right.Y, left.Z + right.Z)
            : makeVector3(left.X - right.X, left.Y - right.Y, left.Z - right.Z);
      } else if (isLuaVector2(left) && isLuaVector2(right)) {
        left =
          op === '+'
            ? makeVector2(left.X + right.X, left.Y + right.Y)
            : makeVector2(left.X - right.X, left.Y - right.Y);
      } else if (isLuaCFrame(left) && isLuaVector3(right)) {
        left =
          op === '+'
            ? makeCFrame(left.X + right.X, left.Y + right.Y, left.Z + right.Z)
            : makeCFrame(left.X - right.X, left.Y - right.Y, left.Z - right.Z);
      } else if (isLuaUDim2(left) && isLuaUDim2(right)) {
        left =
          op === '+'
            ? makeUDim2(left.XS + right.XS, left.XO + right.XO, left.YS + right.YS, left.YO + right.YO)
            : makeUDim2(left.XS - right.XS, left.XO - right.XO, left.YS - right.YS, left.YO - right.YO);
      } else {
        left = op === '+' ? Number(left) + Number(right) : Number(left) - Number(right);
      }
    }
    return left;
  }

  private evalMul(): LuaVal {
    let left = this.evalUnary();
    while (
      this.peek().kind === 'op' &&
      (this.peek().value === '*' || this.peek().value === '/' || this.peek().value === '//' || this.peek().value === '%')
    ) {
      const op = this.next().value;
      const right = this.evalUnary();
      if (this.suppressEval > 0) continue;
      if (op === '*') {
        if (isLuaVector3(left) && typeof right === 'number') {
          left = makeVector3(left.X * right, left.Y * right, left.Z * right);
        } else if (typeof left === 'number' && isLuaVector3(right)) {
          left = makeVector3(left * right.X, left * right.Y, left * right.Z);
        } else if (isLuaVector3(left) && isLuaVector3(right)) {
          left = makeVector3(left.X * right.X, left.Y * right.Y, left.Z * right.Z);
        } else if (isLuaVector2(left) && typeof right === 'number') {
          left = makeVector2(left.X * right, left.Y * right);
        } else if (typeof left === 'number' && isLuaVector2(right)) {
          left = makeVector2(left * right.X, left * right.Y);
        } else if (isLuaVector2(left) && isLuaVector2(right)) {
          left = makeVector2(left.X * right.X, left.Y * right.Y);
        } else if (isLuaCFrame(left) && isLuaCFrame(right)) {
          left = makeCFrame(left.X + right.X, left.Y + right.Y, left.Z + right.Z);
        } else if (isLuaCFrame(left) && isLuaVector3(right)) {
          left = makeVector3(left.X + right.X, left.Y + right.Y, left.Z + right.Z);
        } else {
          left = Number(left) * Number(right);
        }
      } else if (op === '/') {
        if (isLuaVector3(left) && typeof right === 'number') {
          left = makeVector3(left.X / right, left.Y / right, left.Z / right);
        } else if (isLuaVector2(left) && typeof right === 'number') {
          left = makeVector2(left.X / right, left.Y / right);
        } else {
          left = Number(left) / Number(right);
        }
      } else if (op === '//') {
        left = Math.floor(Number(left) / Number(right));
      } else {
        left = Number(left) % Number(right);
      }
    }
    return left;
  }

  private evalUnary(): LuaVal {
    if (this.isKw('not')) {
      this.next();
      const v = this.evalUnary();
      return this.suppressEval > 0 ? null : !luaTruthy(v);
    }
    if (this.peek().kind === 'op' && this.peek().value === '-') {
      this.next();
      const v = this.evalUnary();
      if (this.suppressEval > 0) return null;
      if (isLuaVector3(v)) return makeVector3(-v.X, -v.Y, -v.Z);
      if (isLuaVector2(v)) return makeVector2(-v.X, -v.Y);
      return -Number(v);
    }
    if (this.peek().kind === 'op' && this.peek().value === '#') {
      this.next();
      const v = this.evalUnary();
      if (this.suppressEval > 0) return null;
      if (typeof v === 'string') return v.length;
      if (Array.isArray(v)) return v.length;
      if (v && typeof v === 'object') {
        const rec = v as Record<string, unknown>;
        if (rec.__isInstance || rec.__luaType) return 0;
        return Object.keys(rec).length;
      }
      return 0;
    }
    return this.evalPow();
  }

  private evalPow(): LuaVal {
    let left = this.evalPrefix(false).value;
    if (this.peek().kind === 'op' && this.peek().value === '^') {
      this.next();
      const right = this.evalUnary();
      if (this.suppressEval > 0) return null;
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
      cur = t.value.startsWith('0b') || t.value.startsWith('0B') ? parseInt(t.value.slice(2), 2) : Number(t.value);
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
    } else if (t.kind === 'id' && t.value === 'function') {
      this.next();
      cur = this.parseFunctionBody();
    } else if (t.kind === 'id' && t.value === 'if') {
      // Luau if-expression: `if cond then a elseif cond2 then b else c`
      this.next();
      let matched = false;
      let result: LuaVal = null;
      const cond1 = luaTruthy(this.evalExpr());
      this.expect('id', 'then');
      if (cond1 && this.suppressEval === 0) {
        matched = true;
        result = this.evalExpr();
      } else {
        this.suppressEval++;
        try {
          this.evalExpr();
        } finally {
          this.suppressEval--;
        }
      }
      while (this.isKw('elseif')) {
        this.next();
        if (!matched && this.suppressEval === 0) {
          const c2 = luaTruthy(this.evalExpr());
          this.expect('id', 'then');
          if (c2) {
            matched = true;
            result = this.evalExpr();
          } else {
            this.suppressEval++;
            try {
              this.evalExpr();
            } finally {
              this.suppressEval--;
            }
          }
        } else {
          this.suppressEval++;
          try {
            this.evalExpr();
            this.expect('id', 'then');
            this.evalExpr();
          } finally {
            this.suppressEval--;
          }
        }
      }
      this.expect('id', 'else');
      if (!matched && this.suppressEval === 0) {
        result = this.evalExpr();
      } else {
        this.suppressEval++;
        try {
          this.evalExpr();
        } finally {
          this.suppressEval--;
        }
      }
      cur = result;
    } else if (t.kind === 'id' && !LUA_KEYWORDS.has(t.value)) {
      this.next();
      varName = t.value;
      kind = 'var';
      cur = this.suppressEval > 0 ? null : this.lookup(varName);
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
        if (
          allowLValue &&
          ((this.peek().kind === 'op' &&
            ['=', '+=', '-=', '*=', '/=', '//=', '%=', '^=', '..='].includes(this.peek().value)) ||
            (this.peek().kind === 'punc' && this.peek().value === ','))
        ) {
          cur = null;
          break;
        }
        cur = this.suppressEval > 0 ? null : this.rt.getMember(owner, key);
      } else if (p.kind === 'punc' && p.value === '[') {
        this.next();
        const keyVal = this.evalExpr();
        this.expect('punc', ']');
        owner = cur;
        memberKey = String(keyVal);
        kind = 'member';
        if (
          allowLValue &&
          ((this.peek().kind === 'op' &&
            ['=', '+=', '-=', '*=', '/=', '//=', '%=', '^=', '..='].includes(this.peek().value)) ||
            (this.peek().kind === 'punc' && this.peek().value === ','))
        ) {
          cur = null;
          break;
        }
        cur = this.suppressEval > 0 ? null : this.rt.getMember(owner, memberKey);
      } else if (p.kind === 'punc' && p.value === ':') {
        this.next();
        const method = this.expect('id').value;
        const args = this.evalCallArgs();
        if (this.suppressEval > 0) {
          cur = null;
        } else if (cur && typeof cur === 'object' && (cur as LuaInstanceObj).__isInstance) {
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
        if (this.suppressEval > 0) {
          cur = null;
        } else {
          if (typeof cur !== 'function') {
            throw new Error(`attempt to call a ${cur === null ? 'nil' : typeof cur} value`);
          }
          cur = (cur as (...a: LuaVal[]) => LuaVal)(...args);
        }
        kind = 'val';
      } else if (p.kind === 'str') {
        const arg = this.next().value;
        if (this.suppressEval > 0) {
          cur = null;
        } else {
          if (typeof cur !== 'function') {
            throw new Error(`attempt to call a ${cur === null ? 'nil' : typeof cur} value`);
          }
          cur = (cur as (...a: LuaVal[]) => LuaVal)(arg);
        }
        kind = 'val';
      } else if (p.kind === 'punc' && p.value === '{') {
        const arg = this.evalTableLiteral();
        if (this.suppressEval > 0) {
          cur = null;
        } else {
          if (typeof cur !== 'function') {
            throw new Error(`attempt to call a ${cur === null ? 'nil' : typeof cur} value`);
          }
          cur = (cur as (...a: LuaVal[]) => LuaVal)(arg);
        }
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
      if (this.peek().kind === 'punc' && this.peek().value === '[') {
        isArray = false;
        this.next();
        const k = formatLuaVal(this.evalExpr());
        this.expect('punc', ']');
        this.expect('op', '=');
        obj[k] = this.evalExpr();
      } else if (this.peek().kind === 'id' && this.peek(1).kind === 'op' && this.peek(1).value === '=') {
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
        { label: 'TimeOfDay', key: 'TimeOfDay', type: 'text', read: (s) => readNested(s, 'lighting', 'TimeOfDay') },
        { label: 'OutdoorAmbient', key: 'OutdoorAmbient', type: 'text', read: (s) => readNested(s, 'lighting', 'OutdoorAmbient') },
        { label: 'ExposureCompensation', key: 'ExposureCompensation', type: 'number', read: (s) => readNested(s, 'lighting', 'ExposureCompensation') },
        { label: 'GlobalShadows', key: 'GlobalShadows', type: 'boolean', read: (s) => readNested(s, 'lighting', 'GlobalShadows') },
        { label: 'GeographicLatitude', key: 'GeographicLatitude', type: 'number', read: (s) => readNested(s, 'lighting', 'GeographicLatitude') },
        { label: 'Technology', key: 'Technology', type: 'select', options: ['Voxel', 'ShadowMap', 'Future', 'Compatibility', 'Unified'], read: (s) => readNested(s, 'lighting', 'Technology') },
        { label: 'LightingStyle', key: 'LightingStyle', type: 'select', options: ['Soft', 'Realistic'], read: (s) => readNested(s, 'lighting', 'LightingStyle') },
        { label: 'PrioritizeLightingQuality', key: 'PrioritizeLightingQuality', type: 'boolean', read: (s) => readNested(s, 'lighting', 'PrioritizeLightingQuality') },
      ];
    case 'Materials':
      return [
        {
          label: 'Use2022Materials',
          key: 'Use2022Materials',
          type: 'boolean',
          read: (s) => readNested(s, 'materialService', 'Use2022Materials') ?? readNested(s, 'materialService', 'Use2022MaterialsXml'),
        },
        { label: 'AsphaltName', key: 'AsphaltName', type: 'text', read: (s) => readNested(s, 'materialService', 'AsphaltName') },
        { label: 'BrickName', key: 'BrickName', type: 'text', read: (s) => readNested(s, 'materialService', 'BrickName') },
        { label: 'ConcreteName', key: 'ConcreteName', type: 'text', read: (s) => readNested(s, 'materialService', 'ConcreteName') },
        { label: 'GrassName', key: 'GrassName', type: 'text', read: (s) => readNested(s, 'materialService', 'GrassName') },
        { label: 'MetalName', key: 'MetalName', type: 'text', read: (s) => readNested(s, 'materialService', 'MetalName') },
        { label: 'RockName', key: 'RockName', type: 'text', read: (s) => readNested(s, 'materialService', 'RockName') },
        { label: 'SandName', key: 'SandName', type: 'text', read: (s) => readNested(s, 'materialService', 'SandName') },
        { label: 'SlateName', key: 'SlateName', type: 'text', read: (s) => readNested(s, 'materialService', 'SlateName') },
        { label: 'WoodName', key: 'WoodName', type: 'text', read: (s) => readNested(s, 'materialService', 'WoodName') },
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
        { label: 'Team Create', key: 'teamCreateEnabled', type: 'boolean', read: (s) => readNested(s, 'gameSettings', 'teamCreateEnabled') },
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
        { label: 'Allow HTTP Requests', key: 'httpEnabled', type: 'boolean', read: (s) => readNested(s, 'gameSettings', 'httpEnabled') ?? readNested(s, 'gameSettings', 'allowHttpRequests') },
        { label: 'Enable Studio Access to API Services', key: 'apiAccess', type: 'boolean', read: (s) => readNested(s, 'gameSettings', 'apiAccess') ?? readNested(s, 'gameSettings', 'enableStudioAccessToApiServices') },
        { label: 'Allow Third Party Sales', key: 'thirdPartySales', type: 'boolean', read: (s) => readNested(s, 'gameSettings', 'thirdPartySales') ?? readNested(s, 'gameSettings', 'allowThirdPartySales') },
        { label: 'Allow Third Party Teleports', key: 'thirdPartyTeleports', type: 'boolean', read: (s) => readNested(s, 'gameSettings', 'thirdPartyTeleports') ?? readNested(s, 'gameSettings', 'allowThirdPartyTeleports') },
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
        { label: 'Allow Private Servers', key: 'privateServersEnabled', type: 'boolean', read: (s) => readNested(s, 'gameSettings', 'privateServersEnabled') },
        { label: 'Private Servers Price', key: 'privateServersPrice', type: 'number', read: (s) => readNested(s, 'gameSettings', 'privateServersPrice') },
      ];
    case 'Advanced':
      return [];
  }
}

// ============================================================================
// Main Mount Entrypoint
// ============================================================================

export function mountStudioMenus(
  api: StudioMenusApi,
  opts?: { container?: HTMLElement },
): StudioMenusHandle {
  if (typeof document === 'undefined' || typeof window === 'undefined') {
    const headlessRuntime = new StudioLuaRuntime(api);
    const headlessHistory: string[] = [];
    const headlessLog: CommandBarLogEntry[] = [];
    const runLine = (source: string): CommandBarResult => {
      const trimmed = source.trim();
      if (!trimmed) return { ok: true, output: [], warnings: [] };
      if (headlessHistory[0] !== trimmed) headlessHistory.unshift(trimmed);
      headlessLog.push({ kind: 'input', text: `> ${trimmed}` });
      const res = headlessRuntime.evalSource(trimmed);
      for (const line of res.output) headlessLog.push({ kind: 'ok', text: line });
      for (const w of res.warnings) headlessLog.push({ kind: 'warn', text: `[warn] ${w}` });
      if (!res.ok && res.error) headlessLog.push({ kind: 'err', text: `Error: ${res.error}` });
      return res;
    };
    const noop = () => {};
    const headlessHandle: StudioMenusHandle = {
      destroy() {
        delete api.state.commandBar;
        delete api.state.toolbox;
        delete api.state.gameSettingsSurface;
        delete api.state.menusHandle;
      },
      openContextMenu: noop,
      refresh: noop,
      openCommandBar: noop,
      runCommandBarLine: runLine,
      openToolbox: noop,
      openGameSettings: noop,
      closeAll: noop,
    };
    api.state.commandBar = {
      open: noop,
      close: noop,
      toggle: noop,
      run: runLine,
      getHistory: () => headlessHistory.slice(),
      getOutput: () => headlessLog.slice(),
    };
    api.state.toolbox = { open: noop, close: noop, categories: TOOLBOX_CATEGORIES };
    api.state.gameSettingsSurface = { open: noop, close: noop, tabs: GAME_SETTINGS_TABS, advancedTabs: ADVANCED_SETTINGS_TABS };
    api.state.menusHandle = headlessHandle;
    return headlessHandle;
  }

  let destroyed = false;
  const host = opts?.container || document.body;
  const doc = host.ownerDocument || document;
  const win = doc.defaultView || window;
  const root = doc.createElement('div');
  root.className = 'stm-root';
  root.setAttribute('data-studio-menus', '1');
  root.addEventListener('contextmenu', (ev) => {
    ev.preventDefault();
  });
  host.appendChild(root);

  // Active cascading menu panels (index 0 = root menu, 1+ = submenus)
  const openMenus: HTMLElement[] = [];
  let lastContextTarget = 'explorer';

  // Command Bar state
  const luaRuntime = new StudioLuaRuntime(api);
  const cmdHistory: string[] = [];
  let cmdHistIdx = -1;
  let cmdDraft = '';
  const cmdLog: CommandBarLogEntry[] = [];
  const MAX_CMD_LOG = 500;

  // Toolbox state
  let toolboxCat: ToolboxCategoryId = 'Models';
  let toolboxQuery = '';
  let toolboxLoaded = false;
  let toolboxLoading = false;
  let allCatalogItems: ToolboxCatalogItem[] = [];
  const favSet = new Set<number>(
    (() => {
      try {
        const raw = win.localStorage.getItem(TOOLBOX_FAV_KEY);
        const arr = raw ? JSON.parse(raw) : [];
        return Array.isArray(arr) ? arr.map(Number).filter((n) => Number.isFinite(n) && n > 0) : [];
      } catch {
        return [];
      }
    })(),
  );
  let recentItems: ToolboxCatalogItem[] = (() => {
    try {
      const raw = win.localStorage.getItem(TOOLBOX_RECENT_KEY);
      const arr = raw ? JSON.parse(raw) : [];
      return Array.isArray(arr)
        ? (arr as ToolboxCatalogItem[]).filter((r) => Boolean(r && typeof r === 'object' && Number(r.assetId) > 0))
        : [];
    } catch {
      return [];
    }
  })();

  // Game Settings state
  let settingsTab: GameSettingsTabId = 'Home';
  let advancedTab: AdvancedSettingsTabId = 'Lighting';

  // ---- Build persistent surface containers ----

  // 1. Command Bar
  const cmdBarEl = doc.createElement('section');
  cmdBarEl.className = 'stm-cmdbar';
  cmdBarEl.id = 'stm-cmdbar';
  cmdBarEl.setAttribute('aria-label', 'Command Bar');
  cmdBarEl.hidden = true;

  const cmdHead = doc.createElement('div');
  cmdHead.className = 'stm-cmdbar-head';
  const cmdTitle = doc.createElement('span');
  cmdTitle.textContent = 'Command Bar (Studio Lua)';
  const cmdActions = doc.createElement('div');
  cmdActions.className = 'stm-cmdbar-actions';
  const cmdClearBtn = doc.createElement('button');
  cmdClearBtn.type = 'button';
  cmdClearBtn.className = 'stm-btn';
  cmdClearBtn.textContent = 'Clear';
  const cmdCloseBtn = doc.createElement('button');
  cmdCloseBtn.type = 'button';
  cmdCloseBtn.className = 'stm-icon-btn';
  cmdCloseBtn.textContent = 'x';
  cmdCloseBtn.title = 'Close Command Bar';
  cmdCloseBtn.setAttribute('aria-label', 'Close Command Bar');
  cmdActions.append(cmdClearBtn, cmdCloseBtn);
  cmdHead.append(cmdTitle, cmdActions);

  const cmdLogEl = doc.createElement('div');
  cmdLogEl.className = 'stm-cmdbar-log';
  cmdLogEl.id = 'stm-cmdbar-log';

  const cmdRow = doc.createElement('div');
  cmdRow.className = 'stm-cmdbar-row';
  const cmdPrompt = doc.createElement('span');
  cmdPrompt.className = 'stm-cmdbar-prompt';
  cmdPrompt.textContent = '>';
  const cmdInput = doc.createElement('input');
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
      { hasSelection, isEmpty, readOnly: cmdInput.readOnly },
      {
        onCut: () => {
          if (!hasSelection) return;
          const selected = cmdInput.value.slice(selStart, selEnd);
          void win.navigator?.clipboard?.writeText?.(selected).catch(() => {});
          cmdInput.value = cmdInput.value.slice(0, selStart) + cmdInput.value.slice(selEnd);
          cmdInput.setSelectionRange(selStart, selStart);
          cmdInput.focus();
        },
        onCopy: () => {
          if (!hasSelection) return;
          const selected = cmdInput.value.slice(selStart, selEnd);
          void win.navigator?.clipboard?.writeText?.(selected).catch(() => {});
          cmdInput.focus();
        },
        onPaste: () => {
          void win.navigator?.clipboard?.readText?.().then((clip) => {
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
  const cmdRunBtn = doc.createElement('button');
  cmdRunBtn.type = 'button';
  cmdRunBtn.className = 'stm-btn is-primary';
  cmdRunBtn.textContent = 'Run';
  cmdRow.append(cmdPrompt, cmdInput, cmdRunBtn);
  cmdBarEl.append(cmdHead, cmdLogEl, cmdRow);

  // 2. Toolbox
  const toolboxEl = doc.createElement('section');
  toolboxEl.className = 'stm-toolbox';
  toolboxEl.id = 'stm-toolbox';
  toolboxEl.setAttribute('aria-label', 'Toolbox');
  toolboxEl.hidden = true;

  const tbHead = doc.createElement('div');
  tbHead.className = 'stm-toolbox-head';
  const tbTitle = doc.createElement('span');
  tbTitle.textContent = 'Toolbox';
  const tbCloseBtn = doc.createElement('button');
  tbCloseBtn.type = 'button';
  tbCloseBtn.className = 'stm-icon-btn';
  tbCloseBtn.textContent = 'x';
  tbCloseBtn.title = 'Close Toolbox';
  tbCloseBtn.setAttribute('aria-label', 'Close Toolbox');
  tbHead.append(tbTitle, tbCloseBtn);

  const tbCatsEl = doc.createElement('div');
  tbCatsEl.className = 'stm-toolbox-cats';

  const tbToolbar = doc.createElement('div');
  tbToolbar.className = 'stm-toolbox-toolbar';
  const tbSearch = doc.createElement('input');
  tbSearch.type = 'search';
  tbSearch.className = 'stm-toolbox-search';
  tbSearch.id = 'stm-toolbox-search';
  tbSearch.placeholder = 'Search catalog...';
  tbToolbar.append(tbSearch);

  const tbStatusEl = doc.createElement('div');
  tbStatusEl.className = 'stm-toolbox-status';

  const tbGridEl = doc.createElement('div');
  tbGridEl.className = 'stm-toolbox-grid';

  toolboxEl.append(tbHead, tbCatsEl, tbToolbar, tbStatusEl, tbGridEl);

  // 3. Game Settings modal
  const settingsBackdrop = doc.createElement('div');
  settingsBackdrop.className = 'stm-settings-backdrop';
  settingsBackdrop.id = 'stm-game-settings';
  settingsBackdrop.hidden = true;

  const settingsDialog = doc.createElement('div');
  settingsDialog.className = 'stm-settings-dialog';
  settingsDialog.setAttribute('role', 'dialog');
  settingsDialog.setAttribute('aria-modal', 'true');
  settingsDialog.setAttribute('aria-label', 'Game Settings');

  const settingsHead = doc.createElement('div');
  settingsHead.className = 'stm-settings-head';
  const settingsTitle = doc.createElement('span');
  settingsTitle.textContent = 'Game Settings';
  const settingsCloseBtn = doc.createElement('button');
  settingsCloseBtn.type = 'button';
  settingsCloseBtn.className = 'stm-icon-btn';
  settingsCloseBtn.textContent = 'x';
  settingsCloseBtn.title = 'Close Game Settings';
  settingsCloseBtn.setAttribute('aria-label', 'Close Game Settings');
  settingsHead.append(settingsTitle, settingsCloseBtn);

  const settingsBody = doc.createElement('div');
  settingsBody.className = 'stm-settings-body';
  const settingsSidebar = doc.createElement('div');
  settingsSidebar.className = 'stm-settings-sidebar';
  const settingsContent = doc.createElement('div');
  settingsContent.className = 'stm-settings-content';
  settingsBody.append(settingsSidebar, settingsContent);

  const settingsFoot = doc.createElement('div');
  settingsFoot.className = 'stm-settings-foot';
  const settingsDoneBtn = doc.createElement('button');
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
    if (openMenus.length === 0 && activeMountCtxCleanup === closeMountMenus) {
      activeMountCtxCleanup = null;
    }
  }

  const closeMountMenus = () => {
    while (openMenus.length > 0) {
      const panel = openMenus.pop();
      panel?.remove();
    }
  };

  function positionMenu(panel: HTMLElement, x: number, y: number, anchorRect?: DOMRect): void {
    const pad = 8;
    const vw = win.innerWidth;
    const vh = win.innerHeight;
    panel.style.left = '0px';
    panel.style.top = '0px';
    const rect = panel.getBoundingClientRect();

    let left = Number.isFinite(x) ? x : pad;
    let top = Number.isFinite(y) ? y : pad;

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
        left = Math.max(pad, left - rect.width);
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

    const panel = doc.createElement('div');
    panel.className = 'stm-menu';
    panel.setAttribute('role', 'menu');
    panel.dataset.menuLevel = String(level);
    panel.addEventListener('contextmenu', (ev) => {
      ev.preventDefault();
      ev.stopPropagation();
    });
    panel.addEventListener('mousedown', (ev) => {
      const targetNode = ev.target as Node | null;
      const inSearch = Boolean(
        targetNode &&
          targetNode.nodeType === 1 &&
          (targetNode as Element).classList?.contains('stm-menu-search'),
      );
      if (!inSearch) ev.preventDefault();
    });
    if (opts?.searchableClasses) {
      panel.dataset.insertObjectMenu = '1';
      panel.dataset.insertClassCount = String(RECOVERED_CLASS_COUNT);
    }

    if (opts?.title) {
      const hdr = doc.createElement('div');
      hdr.className = 'stm-menu-header';
      hdr.textContent = opts.title;
      panel.append(hdr);
    }

    const listHost = doc.createElement('div');

    const populateList = (items: MenuEntry[]) => {
      listHost.innerHTML = '';
      // Collapse leading, trailing, and consecutive separators (Qt QMenu parity)
      const normalized: MenuEntry[] = [];
      for (const it of items) {
        if (it.kind === 'sep') {
          if (normalized.length === 0 || normalized[normalized.length - 1].kind === 'sep') continue;
        }
        normalized.push(it);
      }
      while (normalized.length > 0 && normalized[normalized.length - 1].kind === 'sep') {
        normalized.pop();
      }
      if (normalized.length === 0) {
        const empty = doc.createElement('div');
        empty.className = 'stm-menu-empty';
        empty.textContent = 'No matching entries';
        listHost.append(empty);
        return;
      }

      const totalItems = normalized.filter((it) => it.kind === 'item').length;
      let itemPos = 0;

      for (const entry of normalized) {
        if (entry.kind === 'sep') {
          const sep = doc.createElement('div');
          sep.className = 'stm-menu-sep';
          sep.setAttribute('role', 'separator');
          listHost.append(sep);
          continue;
        }

        itemPos++;
        const btn = doc.createElement('button');
        btn.type = 'button';
        btn.className = 'stm-menu-item';
        btn.setAttribute('role', entry.checked !== undefined ? 'menuitemcheckbox' : 'menuitem');
        btn.setAttribute('aria-posinset', String(itemPos));
        btn.setAttribute('aria-setsize', String(totalItems));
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

        const ico = doc.createElement('span');
        ico.className = 'stm-menu-icon';
        ico.setAttribute('aria-hidden', 'true');
        const iconUrl = entry.icon || (entry.checked ? '/studio-icons/ribbon_checkbox_checked_16.png' : null);
        if (entry.swatchRgb) {
          const sw = doc.createElement('span');
          sw.className = 'stm-menu-swatch';
          sw.style.backgroundColor = `rgb(${entry.swatchRgb[0]}, ${entry.swatchRgb[1]}, ${entry.swatchRgb[2]})`;
          ico.append(sw);
        } else if (iconUrl) {
          const img = doc.createElement('img');
          img.src = iconUrl;
          img.width = 16;
          img.height = 16;
          img.alt = '';
          img.draggable = false;
          ico.append(img);
        }

        const left = doc.createElement('span');
        left.className = 'stm-menu-item-left';
        const lbl = doc.createElement('span');
        lbl.className = 'stm-menu-item-label';
        lbl.textContent = entry.label || '';
        left.append(lbl);

        const right = doc.createElement('span');
        right.className = 'stm-menu-item-right';
        if (entry.badge) {
          const badge = doc.createElement('span');
          badge.className = 'stm-menu-badge';
          badge.textContent = entry.badge;
          right.append(badge);
        }
        if (entry.shortcut) {
          const sc = doc.createElement('span');
          sc.className = 'stm-menu-shortcut';
          sc.textContent = entry.shortcut;
          btn.setAttribute('aria-keyshortcuts', entry.shortcut);
          right.append(sc);
        }
        if (entry.submenu) {
          const arrow = doc.createElement('span');
          arrow.className = 'stm-menu-arrow';
          arrow.setAttribute('aria-hidden', 'true');
          right.append(arrow);
        }

        btn.append(ico, left, right);

        if (entry.submenu) {
          btn.setAttribute('aria-haspopup', 'menu');
          btn.setAttribute('aria-expanded', 'false');
          const openSub = () => {
            if (entry.disabled) return;
            panel.querySelectorAll('.stm-menu-item.is-active').forEach((el) => el.classList.remove('is-active'));
            panel.querySelectorAll('.stm-menu-item[aria-expanded="true"]').forEach((el) => el.setAttribute('aria-expanded', 'false'));
            btn.classList.add('is-active');
            btn.setAttribute('aria-expanded', 'true');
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
            panel.querySelectorAll('.stm-menu-item[aria-expanded="true"]').forEach((el) => el.setAttribute('aria-expanded', 'false'));
            if (!entry.disabled) btn.classList.add('is-active');
            closeContextMenusFrom(level + 1);
          });
          if (!entry.disabled) {
            btn.addEventListener('click', (ev) => {
              ev.stopPropagation();
              closeContextMenusFrom(0);
              if (entry.onSelect) entry.onSelect();
              if (entry.command) {
                api.runCommand(entry.command, entry.args);
              }
            });
          }
        }

        listHost.append(btn);
      }
    };

    let searchInpRef: HTMLInputElement | null = null;
    if (opts?.searchableClasses) {
      const searchWrap = doc.createElement('div');
      searchWrap.className = 'stm-menu-search-wrap';
      const searchInp = doc.createElement('input');
      searchInp.type = 'search';
      searchInp.className = 'stm-menu-search';
      searchInp.placeholder = `Filter ${RECOVERED_CLASS_COUNT} classes...`;
      searchInp.addEventListener('click', (ev) => ev.stopPropagation());
      searchInp.addEventListener('keydown', (ev) => {
        if (ev.isComposing || ev.keyCode === 229) return;
        if (ev.key === 'Enter') {
          ev.preventDefault();
          const firstBtn = listHost.querySelector<HTMLButtonElement>('.stm-menu-item:not(:disabled)');
          firstBtn?.click();
        }
      });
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
          .sort((a, b) => {
            const aIns = isClassInsertable(a) ? 0 : 1;
            const bIns = isClassInsertable(b) ? 0 : 1;
            if (aIns !== bIns) return aIns - bIns;
            const aStarts = a.toLowerCase().startsWith(q) ? 0 : 1;
            const bStarts = b.toLowerCase().startsWith(q) ? 0 : 1;
            return aStarts - bStarts || a.localeCompare(b);
          })
          .map((cls) => ({
            kind: 'item',
            id: `insert-filter-${cls}`,
            label: cls,
            command: 'insertObjectAction',
            args: { className: cls, parentId },
            insertClass: cls,
            disabled: !isClassInsertable(cls),
          }));
        populateList(filtered);
      });
      searchWrap.append(searchInp);
      panel.append(searchWrap);
      searchInpRef = searchInp;
    }

    populateList(entries);
    panel.append(listHost);
    root.append(panel);
    openMenus.push(panel);
    positionMenu(panel, x, y, opts?.anchorRect);
    if (searchInpRef) {
      searchInpRef.focus({ preventScroll: true });
    }
    return panel;
  }

  function openContextMenu(x: number, y: number, target: string): void {
    if (destroyed) return;
    closeStudioContextMenu();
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
      entries = buildOutputPanelMenu(api.state);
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
    activeMountCtxCleanup = closeMountMenus;
  }

  // ---- Command Bar Logic ----

  function renderCmdLog(): void {
    cmdLogEl.innerHTML = '';
    for (const entry of cmdLog) {
      const line = doc.createElement('div');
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
    if (cmdHistory[0] !== trimmed) {
      cmdHistory.unshift(trimmed);
      if (cmdHistory.length > 100) cmdHistory.pop();
    }
    cmdHistIdx = -1;
    cmdDraft = '';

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
    if (cmdLog.length > MAX_CMD_LOG) {
      cmdLog.splice(0, cmdLog.length - MAX_CMD_LOG);
    }
    renderCmdLog();
    return res;
  }

  function openCommandBar(): void {
    if (destroyed) return;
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
    if (ev.isComposing || ev.keyCode === 229) return;
    if (ev.key === 'Enter') {
      ev.preventDefault();
      const val = cmdInput.value;
      if (val.trim()) {
        runCommandBarLine(val);
        cmdInput.value = '';
      }
    } else if (ev.key === 'ArrowUp') {
      if (cmdHistory.length > 0) {
        if (cmdHistIdx === -1) cmdDraft = cmdInput.value;
        cmdHistIdx = Math.min(cmdHistory.length - 1, cmdHistIdx + 1);
        cmdInput.value = cmdHistory[cmdHistIdx];
        ev.preventDefault();
      }
    } else if (ev.key === 'ArrowDown') {
      if (cmdHistIdx > 0) {
        cmdHistIdx--;
        cmdInput.value = cmdHistory[cmdHistIdx];
      } else if (cmdHistIdx === 0) {
        cmdHistIdx = -1;
        cmdInput.value = cmdDraft;
      }
      ev.preventDefault();
    }
  });

  // ---- Toolbox Logic ----

  function saveFavs(): void {
    try {
      win.localStorage.setItem(TOOLBOX_FAV_KEY, JSON.stringify(Array.from(favSet)));
    } catch {
      // ignore storage quota errors
    }
  }

  function recordRecent(item: ToolboxCatalogItem): void {
    recentItems = [item, ...recentItems.filter((r) => r.assetId !== item.assetId)].slice(0, 40);
    try {
      win.localStorage.setItem(TOOLBOX_RECENT_KEY, JSON.stringify(recentItems));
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
    toolboxLoaded = results.some((r) => r !== null);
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

  function renderToolbox(focusActiveCat = false): void {
    tbCatsEl.innerHTML = '';
    tbCatsEl.setAttribute('role', 'tablist');
    tbCatsEl.setAttribute('aria-label', 'Toolbox Categories');
    let activeCatBtn: HTMLButtonElement | null = null;
    TOOLBOX_CATEGORIES.forEach((cat, idx) => {
      const btn = doc.createElement('button');
      btn.type = 'button';
      btn.className = 'stm-toolbox-cat';
      const isActive = cat === toolboxCat;
      if (isActive) {
        btn.classList.add('is-active');
        activeCatBtn = btn;
      }
      btn.setAttribute('role', 'tab');
      btn.setAttribute('aria-selected', isActive ? 'true' : 'false');
      btn.tabIndex = isActive ? 0 : -1;
      btn.textContent = cat;
      btn.dataset.toolboxCat = cat;
      btn.addEventListener('click', () => {
        toolboxCat = cat;
        renderToolbox(false);
      });
      btn.addEventListener('keydown', (ev) => {
        let nextIdx = -1;
        if (ev.key === 'ArrowRight') nextIdx = (idx + 1) % TOOLBOX_CATEGORIES.length;
        else if (ev.key === 'ArrowLeft') nextIdx = (idx - 1 + TOOLBOX_CATEGORIES.length) % TOOLBOX_CATEGORIES.length;
        else if (ev.key === 'Home') nextIdx = 0;
        else if (ev.key === 'End') nextIdx = TOOLBOX_CATEGORIES.length - 1;
        if (nextIdx >= 0) {
          ev.preventDefault();
          toolboxCat = TOOLBOX_CATEGORIES[nextIdx];
          renderToolbox(true);
        }
      });
      tbCatsEl.append(btn);
    });
    if (focusActiveCat && activeCatBtn) {
      (activeCatBtn as HTMLButtonElement).focus({ preventScroll: true });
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
    const leftStat = doc.createElement('span');
    leftStat.textContent = toolboxLoading
      ? 'Loading catalog...'
      : list.length > 80
        ? `${toolboxCat} (showing 80 of ${list.length} items)`
        : `${toolboxCat} (${list.length} items)`;
    const rightStat = doc.createElement('span');
    rightStat.textContent = toolboxLoaded ? 'Recovered catalog' : '';
    tbStatusEl.append(leftStat, rightStat);

    tbGridEl.innerHTML = '';
    if (list.length === 0) {
      const empty = doc.createElement('div');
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
      const card = doc.createElement('div');
      card.className = 'stm-tb-card';
      card.dataset.assetId = String(item.assetId);

      const thumbWrap = doc.createElement('div');
      thumbWrap.className = 'stm-tb-thumb-wrap';
      if (item.thumbnailUrl) {
        const img = doc.createElement('img');
        img.className = 'stm-tb-thumb';
        img.src = item.thumbnailUrl;
        img.alt = item.name;
        img.loading = 'lazy';
        img.addEventListener('error', () => {
          img.remove();
          const fb = doc.createElement('span');
          fb.textContent = item.className;
          thumbWrap.append(fb);
        });
        thumbWrap.append(img);
      } else {
        const fb = doc.createElement('span');
        fb.textContent = item.className;
        thumbWrap.append(fb);
      }

      const favBtn = doc.createElement('button');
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

      const nameEl = doc.createElement('div');
      nameEl.className = 'stm-tb-name';
      nameEl.textContent = item.name;
      nameEl.title = item.name;

      const metaEl = doc.createElement('div');
      metaEl.className = 'stm-tb-meta';
      const creatorLabel = item.creatorVerified ? `${item.creatorName} [Verified]` : item.creatorName;
      const statSuffix =
        typeof item.voteUp === 'number' && item.voteUp > 0
          ? ` | +${item.voteUp}`
          : typeof item.favoriteCount === 'number' && item.favoriteCount > 0
            ? ` | ${item.favoriteCount} favs`
            : '';
      metaEl.textContent = `${creatorLabel} | ${item.assetType}${statSuffix}`;

      const insertBtn = doc.createElement('button');
      insertBtn.type = 'button';
      insertBtn.className = 'stm-btn';
      insertBtn.textContent = `Insert ${item.className}`;
      insertBtn.addEventListener('click', () => {
        if (item.category !== 'ServerStorage') {
          recordRecent(item);
        }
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
          source: 'toolbox',
        });
      });

      card.append(thumbWrap, nameEl, metaEl, insertBtn);
      tbGridEl.append(card);
    }
  }

  function openToolbox(category?: ToolboxCategoryId): void {
    if (destroyed) return;
    if (category) toolboxCat = category;
    toolboxEl.hidden = false;
    void ensureToolboxLoaded();
    renderToolbox();
  }

  tbSearch.addEventListener('input', () => {
    toolboxQuery = tbSearch.value;
    renderToolbox();
  });
  tbSearch.addEventListener('keydown', (ev) => {
    if (ev.isComposing || ev.keyCode === 229) return;
    if (ev.key === 'Escape' && tbSearch.value) {
      ev.preventDefault();
      tbSearch.value = '';
      toolboxQuery = '';
      renderToolbox();
    }
  });

  tbCloseBtn.addEventListener('click', () => {
    toolboxEl.hidden = true;
  });

  // ---- Game Settings Logic ----

  function renderFieldRow(tabName: string, spec: SettingsFieldSpec): HTMLElement {
    const row = doc.createElement('div');
    row.className = 'stm-settings-row';

    const controlId = `stm-gs-${tabName}-${spec.key}`.replace(/[^a-zA-Z0-9_-]/g, '-');
    const label = doc.createElement('label');
    label.className = 'stm-settings-label';
    label.textContent = spec.label;

    const control = doc.createElement('div');
    control.className = 'stm-settings-control';

    const val = spec.read(api.state);
    if (val === undefined || val === null) {
      const badge = doc.createElement('span');
      badge.className = 'stm-not-recovered';
      badge.textContent = 'not recovered';
      control.append(badge);
    } else if (spec.type === 'boolean') {
      const chk = doc.createElement('input');
      chk.id = controlId;
      label.htmlFor = controlId;
      chk.type = 'checkbox';
      chk.checked = Boolean(val);
      chk.addEventListener('change', () => {
        api.runCommand('setGameSettingAction', { tab: tabName, key: spec.key, value: chk.checked });
      });
      control.append(chk);
    } else if (spec.type === 'select' && spec.options) {
      const sel = doc.createElement('select');
      sel.id = controlId;
      label.htmlFor = controlId;
      sel.className = 'stm-settings-select';
      const strVal = String(val);
      const optsList = spec.options.includes(strVal) ? spec.options : [strVal, ...spec.options];
      for (const opt of optsList) {
        const o = doc.createElement('option');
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
      const inp = doc.createElement('input');
      inp.id = controlId;
      label.htmlFor = controlId;
      inp.className = 'stm-settings-input';
      inp.type = spec.type === 'number' ? 'number' : 'text';
      let lastValid = String(val);
      inp.value = lastValid;
      inp.addEventListener('change', () => {
        if (spec.type === 'number') {
          const parsed = Number(inp.value);
          if (!Number.isFinite(parsed)) {
            inp.value = lastValid;
            return;
          }
          lastValid = String(parsed);
          api.runCommand('setGameSettingAction', { tab: tabName, key: spec.key, value: parsed });
        } else {
          lastValid = inp.value;
          api.runCommand('setGameSettingAction', { tab: tabName, key: spec.key, value: inp.value });
        }
      });
      control.append(inp);
    }

    row.append(label, control);
    return row;
  }

  function renderGameSettings(focusTarget?: 'tab' | 'subtab'): void {
    settingsSidebar.innerHTML = '';
    settingsSidebar.setAttribute('role', 'tablist');
    settingsSidebar.setAttribute('aria-orientation', 'vertical');
    settingsSidebar.setAttribute('aria-label', 'Game Settings Sections');
    let activeTabBtn: HTMLButtonElement | null = null;
    GAME_SETTINGS_TABS.forEach((tab, idx) => {
      const btn = doc.createElement('button');
      btn.type = 'button';
      btn.className = 'stm-settings-tab';
      const isActive = tab === settingsTab;
      if (isActive) {
        btn.classList.add('is-active');
        activeTabBtn = btn;
      }
      btn.setAttribute('role', 'tab');
      btn.setAttribute('aria-selected', isActive ? 'true' : 'false');
      btn.tabIndex = isActive ? 0 : -1;
      btn.textContent = tab;
      btn.dataset.settingsTab = tab;
      btn.addEventListener('click', () => {
        settingsTab = tab;
        renderGameSettings();
      });
      btn.addEventListener('keydown', (ev) => {
        let nextIdx = -1;
        if (ev.key === 'ArrowDown') nextIdx = (idx + 1) % GAME_SETTINGS_TABS.length;
        else if (ev.key === 'ArrowUp') nextIdx = (idx - 1 + GAME_SETTINGS_TABS.length) % GAME_SETTINGS_TABS.length;
        else if (ev.key === 'Home') nextIdx = 0;
        else if (ev.key === 'End') nextIdx = GAME_SETTINGS_TABS.length - 1;
        if (nextIdx >= 0) {
          ev.preventDefault();
          settingsTab = GAME_SETTINGS_TABS[nextIdx];
          renderGameSettings('tab');
        }
      });
      settingsSidebar.append(btn);
    });

    settingsContent.innerHTML = '';
    let activeSubBtn: HTMLButtonElement | null = null;
    if (settingsTab === 'Advanced') {
      const subBar = doc.createElement('div');
      subBar.className = 'stm-settings-subtabs';
      subBar.setAttribute('role', 'tablist');
      subBar.setAttribute('aria-label', 'Advanced Settings');
      ADVANCED_SETTINGS_TABS.forEach((sub, idx) => {
        const btn = doc.createElement('button');
        btn.type = 'button';
        btn.className = 'stm-settings-subtab';
        const isActive = sub === advancedTab;
        if (isActive) {
          btn.classList.add('is-active');
          activeSubBtn = btn;
        }
        btn.setAttribute('role', 'tab');
        btn.setAttribute('aria-selected', isActive ? 'true' : 'false');
        btn.tabIndex = isActive ? 0 : -1;
        btn.textContent = sub;
        btn.dataset.advancedTab = sub;
        btn.addEventListener('click', () => {
          advancedTab = sub;
          renderGameSettings();
        });
        btn.addEventListener('keydown', (ev) => {
          let nextIdx = -1;
          if (ev.key === 'ArrowRight') nextIdx = (idx + 1) % ADVANCED_SETTINGS_TABS.length;
          else if (ev.key === 'ArrowLeft') nextIdx = (idx - 1 + ADVANCED_SETTINGS_TABS.length) % ADVANCED_SETTINGS_TABS.length;
          else if (ev.key === 'Home') nextIdx = 0;
          else if (ev.key === 'End') nextIdx = ADVANCED_SETTINGS_TABS.length - 1;
          if (nextIdx >= 0) {
            ev.preventDefault();
            advancedTab = ADVANCED_SETTINGS_TABS[nextIdx];
            renderGameSettings('subtab');
          }
        });
        subBar.append(btn);
      });
      settingsContent.append(subBar);

      const className = ADVANCED_CLASS_MAP[advancedTab];
      const sec = doc.createElement('div');
      sec.className = 'stm-settings-section';
      const title = doc.createElement('span');
      title.textContent = `${advancedTab} (${className})`;
      const insBtn = doc.createElement('button');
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
      const sec = doc.createElement('div');
      sec.className = 'stm-settings-section';
      sec.textContent = settingsTab;
      settingsContent.append(sec);

      for (const field of getGameSettingsFields(settingsTab)) {
        settingsContent.append(renderFieldRow(settingsTab, field));
      }
    }
    if (focusTarget === 'tab' && activeTabBtn) {
      (activeTabBtn as HTMLButtonElement).focus({ preventScroll: true });
    } else if (focusTarget === 'subtab' && activeSubBtn) {
      (activeSubBtn as HTMLButtonElement).focus({ preventScroll: true });
    }
  }

  function openGameSettings(tab?: GameSettingsTabId, advancedSub?: AdvancedSettingsTabId): void {
    if (destroyed) return;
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
    if (!ev.key || ev.isComposing || ev.keyCode === 229) return;
    if (openMenus.length > 0) {
      const targetNode = ev.target as Node | null;
      const inSearch = Boolean(
        targetNode &&
          targetNode.nodeType === 1 &&
          (targetNode as Element).classList?.contains('stm-menu-search'),
      );
      if (ev.key === 'Escape') {
        ev.preventDefault();
        if (openMenus.length > 1) {
          closeContextMenusFrom(openMenus.length - 1);
          const parent = openMenus[openMenus.length - 1];
          const active = parent?.querySelector<HTMLButtonElement>('.stm-menu-item.is-active');
          if (active) {
            active.setAttribute('aria-expanded', 'false');
            active.focus({ preventScroll: true });
          }
        } else {
          closeContextMenusFrom(0);
        }
        return;
      }
      if (inSearch) return;
      const topPanel = openMenus[openMenus.length - 1];
      const enabled = Array.from(topPanel.querySelectorAll<HTMLButtonElement>('.stm-menu-item:not(:disabled)'));
      if (enabled.length === 0) return;
      const curIdx = enabled.findIndex((b) => b.classList.contains('is-active') || b === doc.activeElement);
      const setActive = (panel: HTMLElement, btn: HTMLButtonElement | null) => {
        panel.querySelectorAll('.stm-menu-item.is-active').forEach((el) => el.classList.remove('is-active'));
        if (btn) {
          btn.classList.add('is-active');
          btn.focus({ preventScroll: true });
        }
      };
      if (ev.key === 'ArrowDown') {
        ev.preventDefault();
        setActive(topPanel, enabled[(curIdx + 1) % enabled.length]);
      } else if (ev.key === 'ArrowUp') {
        ev.preventDefault();
        setActive(topPanel, enabled[curIdx <= 0 ? enabled.length - 1 : curIdx - 1]);
      } else if (ev.key === 'Home') {
        ev.preventDefault();
        setActive(topPanel, enabled[0]);
      } else if (ev.key === 'End') {
        ev.preventDefault();
        setActive(topPanel, enabled[enabled.length - 1]);
      } else if (ev.key === 'PageDown') {
        ev.preventDefault();
        const nextIdx = Math.min(enabled.length - 1, (curIdx < 0 ? 0 : curIdx) + 5);
        setActive(topPanel, enabled[nextIdx]);
      } else if (ev.key === 'PageUp') {
        ev.preventDefault();
        const prevIdx = Math.max(0, (curIdx < 0 ? enabled.length - 1 : curIdx) - 5);
        setActive(topPanel, enabled[prevIdx]);
      } else if (ev.key === 'ArrowRight') {
        const cur = curIdx >= 0 ? enabled[curIdx] : null;
        if (cur && cur.getAttribute('aria-haspopup') === 'menu') {
          ev.preventDefault();
          cur.click();
          const sub = openMenus[openMenus.length - 1];
          if (sub && sub !== topPanel) {
            const subEnabled = Array.from(sub.querySelectorAll<HTMLButtonElement>('.stm-menu-item:not(:disabled)'));
            if (subEnabled.length > 0) setActive(sub, subEnabled[0]);
          }
        }
      } else if (ev.key === 'ArrowLeft') {
        if (openMenus.length > 1) {
          ev.preventDefault();
          closeContextMenusFrom(openMenus.length - 1);
          const parent = openMenus[openMenus.length - 1];
          const active = parent?.querySelector<HTMLButtonElement>('.stm-menu-item.is-active');
          if (active) {
            active.setAttribute('aria-expanded', 'false');
            active.focus({ preventScroll: true });
          }
        }
      } else if (ev.key === 'Enter' || ev.key === ' ') {
        const cur = curIdx >= 0 ? enabled[curIdx] : null;
        if (cur) {
          ev.preventDefault();
          cur.click();
        }
      } else if (ev.key.length === 1 && !ev.ctrlKey && !ev.metaKey && !ev.altKey) {
        const ch = ev.key.toLowerCase();
        const startIdx = curIdx >= 0 ? curIdx + 1 : 0;
        for (let step = 0; step < enabled.length; step++) {
          const cand = enabled[(startIdx + step) % enabled.length];
          const labelText = (cand.querySelector('.stm-menu-item-label')?.textContent || cand.textContent || '').trim().toLowerCase();
          if (labelText.startsWith(ch)) {
            ev.preventDefault();
            setActive(topPanel, cand);
            break;
          }
        }
      }
      return;
    }
    if (ev.key === 'Escape' && !settingsBackdrop.hidden) {
      ev.preventDefault();
      settingsBackdrop.hidden = true;
    }
  };

  const onWinResizeOrBlur = () => {
    if (openMenus.length > 0) {
      closeContextMenusFrom(0);
    }
  };

  const onWinScroll = (ev: Event) => {
    if (openMenus.length === 0) return;
    const t = ev.target as Node | null;
    if (t && openMenus.some((m) => m === t || m.contains(t))) return;
    closeContextMenusFrom(0);
  };

  const onDocVisibilityChange = () => {
    if (doc.visibilityState === 'hidden' && openMenus.length > 0) {
      closeContextMenusFrom(0);
    }
  };

  doc.addEventListener('mousedown', onDocMouseDown, true);
  doc.addEventListener('keydown', onDocKeyDown);
  doc.addEventListener('visibilitychange', onDocVisibilityChange);
  win.addEventListener('resize', onWinResizeOrBlur);
  win.addEventListener('blur', onWinResizeOrBlur);
  win.addEventListener('scroll', onWinScroll, true);

  function closeAll(): void {
    closeContextMenusFrom(0);
    closeStudioContextMenu();
    cmdBarEl.hidden = true;
    toolboxEl.hidden = true;
    settingsBackdrop.hidden = true;
  }

  function refresh(): void {
    if (destroyed) return;
    if (!toolboxEl.hidden) renderToolbox();
    if (!settingsBackdrop.hidden) renderGameSettings();
    if (openMenus.length > 0) {
      const rect = openMenus[0].getBoundingClientRect();
      openContextMenu(rect.left, rect.top, lastContextTarget);
    }
  }

  const handle: StudioMenusHandle = {
    destroy() {
      if (destroyed) return;
      destroyed = true;
      doc.removeEventListener('mousedown', onDocMouseDown, true);
      doc.removeEventListener('keydown', onDocKeyDown);
      doc.removeEventListener('visibilitychange', onDocVisibilityChange);
      win.removeEventListener('resize', onWinResizeOrBlur);
      win.removeEventListener('blur', onWinResizeOrBlur);
      win.removeEventListener('scroll', onWinScroll, true);
      closeContextMenusFrom(0);
      closeStudioContextMenu();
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
