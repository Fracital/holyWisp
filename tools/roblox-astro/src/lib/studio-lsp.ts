/* Pure Luau LSP, diagnostics, autocomplete, hover docs, and multi-script find/replace.
 * API members, services, creatable classes, and enums are verified against
 * Roblox-Client-Tracker Full-API-Dump.json (0.751).
 */

export type LuauDiagnosticSeverity = 'error' | 'warning' | 'info';

export interface LuauDiagnostic {
  line: number;
  col: number;
  endLine: number;
  endCol: number;
  start: number;
  end: number;
  severity: LuauDiagnosticSeverity;
  code: string;
  message: string;
}

export interface LuauDiagnosticSpan {
  start: number;
  end: number;
  line: number;
  col: number;
  endLine: number;
  endCol: number;
  severity: LuauDiagnosticSeverity;
  code: string;
  message: string;
}

export const LUAU_WARNING_CODES = {
  IMPLICIT_GLOBAL: 'W001',
  DEPRECATED_API: 'W002',
  UNUSED_LOCAL: 'W003',
  SHADOWED_LOCAL: 'W004',
} as const;

export function toLuauDiagnosticSpans(
  diagnostics: readonly LuauDiagnostic[],
): LuauDiagnosticSpan[] {
  return diagnostics.map((d) => ({
    start: d.start,
    end: d.end,
    line: d.line,
    col: d.col,
    endLine: d.endLine,
    endCol: d.endCol,
    severity: d.severity,
    code: d.code,
    message: d.message,
  }));
}

export interface AnalyzeLuauOptions {
  /** Check bare identifiers against scopes and the Roblox/Luau globals allowlist. Default: true. */
  checkUndefinedGlobals?: boolean;
  /** Warn on deprecated Roblox/Luau APIs (wait, spawn, delay, :connect, :remove, LoadLibrary). Default: true. */
  checkDeprecated?: boolean;
  /** Warn on local variables declared and never read (skips `_`-prefixed names). Default: true. */
  checkUnusedLocals?: boolean;
  /** Warn on local variables that shadow an enclosing declaration (skips `_`-prefixed names). Default: true. */
  checkShadowedLocals?: boolean;
  /** Additional global names to allow without emitting undefined-global warnings. */
  extraGlobals?: readonly string[];
}

export type LspCompletionKind =
  | 'service'
  | 'class'
  | 'enum'
  | 'method'
  | 'function'
  | 'property'
  | 'local'
  | 'keyword'
  | 'global'
  | 'snippet';

export interface LspCompletionItem {
  label: string;
  kind: LspCompletionKind;
  detail?: string;
  documentation?: string;
  insertText?: string;
  signature?: string;
}

export interface HoverDoc {
  symbol: string;
  kind: LspCompletionKind;
  signature: string;
  documentation: string;
  deprecated?: boolean;
  replacement?: string;
}

export interface SignatureHelp {
  label: string;
  activeParameter: number;
  parameters: string[];
  documentation: string;
}

export interface FindReplaceOptions {
  caseSensitive?: boolean;
  wholeWord?: boolean;
  regex?: boolean;
}

export interface FindReplaceResult {
  sources: Record<string, string>;
  totalMatches: number;
  filesChanged: number;
  matchesByFile: Record<string, number>;
}

const LUAU_KEYWORDS: ReadonlySet<string> = new Set([
  'and',
  'break',
  'continue',
  'do',
  'else',
  'elseif',
  'end',
  'false',
  'for',
  'function',
  'if',
  'in',
  'local',
  'nil',
  'not',
  'or',
  'repeat',
  'return',
  'then',
  'true',
  'until',
  'while',
]);

const LUAU_SNIPPETS: readonly LspCompletionItem[] = [
  {
    label: 'fori',
    kind: 'snippet',
    detail: 'for i = 1, n do ... end',
    documentation: 'Numeric Luau for loop snippet.',
    insertText: 'for i = 1, 10 do\n    \nend',
  },
  {
    label: 'forp',
    kind: 'snippet',
    detail: 'for k, v in pairs(t) do ... end',
    documentation: 'Generic table iteration snippet.',
    insertText: 'for k, v in pairs(t) do\n    \nend',
  },
  {
    label: 'forip',
    kind: 'snippet',
    detail: 'for i, v in ipairs(t) do ... end',
    documentation: 'Array iteration snippet.',
    insertText: 'for i, v in ipairs(t) do\n    \nend',
  },
  {
    label: 'lfn',
    kind: 'snippet',
    detail: 'local function name(...) ... end',
    documentation: 'Local function declaration snippet.',
    insertText: 'local function name()\n    \nend',
  },
  {
    label: 'getservice',
    kind: 'snippet',
    detail: 'local Service = game:GetService("...")',
    documentation: 'Fetch a Roblox service via game:GetService.',
    insertText: 'local Service = game:GetService("ReplicatedStorage")',
  },
  {
    label: 'pcall_wrap',
    kind: 'snippet',
    detail: 'local ok, err = pcall(function() ... end)',
    documentation: 'Protected call error-handling snippet.',
    insertText: 'local ok, err = pcall(function()\n    \nend)\nif not ok then\n    warn(err)\nend',
  },
  {
    label: 'typefn',
    kind: 'snippet',
    detail: 'type function Name(t) ... end',
    documentation: 'Luau 0.751 compile-time type function snippet.',
    insertText: 'type function Name(t)\n    return t\nend',
  },
  {
    label: 'module',
    kind: 'snippet',
    detail: 'local Module = {} ... return Module',
    documentation: 'Standard Roblox ModuleScript boilerplate snippet.',
    insertText: 'local Module = {}\n\nreturn Module',
  },
];

/** Modern Luau + Roblox globals allowlist for undefined-global checks. */
export const LUAU_GLOBALS: ReadonlySet<string> = new Set([
  // Core Roblox globals
  'game',
  'workspace',
  'Workspace',
  'script',
  'plugin',
  'shared',
  '_G',
  '_VERSION',
  'self',
  'stats',
  'Stats',
  'settings',
  'UserSettings',
  'version',
  'tick',
  'time',
  'elapsedTime',
  // Roblox datatypes
  'Instance',
  'Vector3',
  'Vector2',
  'Vector3int16',
  'Vector2int16',
  'CFrame',
  'Color3',
  'BrickColor',
  'UDim2',
  'UDim',
  'Enum',
  'Axes',
  'ColorSequence',
  'ColorSequenceKeypoint',
  'DateTime',
  'Faces',
  'Font',
  'NumberRange',
  'NumberSequence',
  'NumberSequenceKeypoint',
  'OverlapParams',
  'PathWaypoint',
  'PhysicalProperties',
  'Random',
  'Ray',
  'RaycastParams',
  'Rect',
  'Region3',
  'Region3int16',
  'SharedTable',
  'TweenInfo',
  'Content',
  'SecurityCapabilities',
  'Secret',
  'DockWidgetPluginGuiInfo',
  'CatalogSearchParams',
  'FloatCurveKey',
  'RotationCurveKey',
  'Path2DControlPoint',
  // Luau standard libraries
  'task',
  'buffer',
  'vector',
  'bit32',
  'utf8',
  'table',
  'string',
  'math',
  'coroutine',
  'os',
  'debug',
  'types',
  // Luau builtins
  'typeof',
  'type',
  'warn',
  'print',
  'error',
  'assert',
  'pcall',
  'xpcall',
  'require',
  'ipairs',
  'pairs',
  'next',
  'select',
  'tonumber',
  'tostring',
  'setmetatable',
  'getmetatable',
  'rawget',
  'rawset',
  'rawequal',
  'rawlen',
  'unpack',
  'loadstring',
  'newproxy',
  'collectgarbage',
  'gcinfo',
  // Deprecated globals (handled by deprecated-api warnings instead)
  'wait',
  'spawn',
  'delay',
  'LoadLibrary',
]);

/** Standard Roblox services verified against Full-API-Dump.json (0.751). */
export const ROBLOX_SERVICES: readonly string[] = [
  'Workspace',
  'Players',
  'Lighting',
  'ReplicatedFirst',
  'ReplicatedStorage',
  'ServerScriptService',
  'ServerStorage',
  'StarterGui',
  'StarterPack',
  'StarterPlayer',
  'SoundService',
  'TweenService',
  'UserInputService',
  'RunService',
  'HttpService',
  'DataStoreService',
  'MessagingService',
  'MemoryStoreService',
  'MarketplaceService',
  'BadgeService',
  'Chat',
  'TextChatService',
  'CollectionService',
  'PhysicsService',
  'PathfindingService',
  'ProximityPromptService',
  'ContextActionService',
  'GuiService',
  'HapticService',
  'VRService',
  'LocalizationService',
  'PolicyService',
  'TeleportService',
  'InsertService',
  'AssetService',
  'ContentProvider',
  'Debris',
  'Teams',
  'GroupService',
  'SocialService',
  'VoiceChatService',
  'MaterialService',
  'CaptureService',
  'AvatarEditorService',
  'KeyframeSequenceProvider',
  'Selection',
  'ChangeHistoryService',
  'DraggerService',
  'StudioService',
  'ScriptEditorService',
  'LogService',
  'Stats',
  'NetworkClient',
  'NetworkServer',
  'CoreGui',
  'TestService',
  'TextService',
  'GeometryService',
  'GamePassService',
  'AdService',
  'AnalyticsService',
];

/** Common creatable Roblox classes verified against Full-API-Dump.json (0.751). */
export const ROBLOX_CREATABLE_CLASSES: readonly string[] = [
  'Part',
  'WedgePart',
  'CornerWedgePart',
  'TrussPart',
  'MeshPart',
  'UnionOperation',
  'Seat',
  'VehicleSeat',
  'SpawnLocation',
  'Model',
  'Folder',
  'Configuration',
  'Tool',
  'Accessory',
  'Humanoid',
  'Animator',
  'Animation',
  'AnimationController',
  'Camera',
  'PointLight',
  'SpotLight',
  'SurfaceLight',
  'Fire',
  'Smoke',
  'Sparkles',
  'ParticleEmitter',
  'Beam',
  'Trail',
  'Highlight',
  'Decal',
  'Texture',
  'SurfaceAppearance',
  'SpecialMesh',
  'BlockMesh',
  'FileMesh',
  'Sky',
  'Atmosphere',
  'Clouds',
  'BloomEffect',
  'BlurEffect',
  'ColorCorrectionEffect',
  'ColorGradingEffect',
  'DepthOfFieldEffect',
  'SunRaysEffect',
  'Script',
  'LocalScript',
  'ModuleScript',
  'RemoteEvent',
  'RemoteFunction',
  'UnreliableRemoteEvent',
  'BindableEvent',
  'BindableFunction',
  'BoolValue',
  'IntValue',
  'NumberValue',
  'StringValue',
  'ObjectValue',
  'Vector3Value',
  'CFrameValue',
  'Color3Value',
  'BrickColorValue',
  'RayValue',
  'Sound',
  'SoundGroup',
  'EqualizerSoundEffect',
  'ReverbSoundEffect',
  'Attachment',
  'Weld',
  'WeldConstraint',
  'Motor6D',
  'HingeConstraint',
  'SpringConstraint',
  'AlignPosition',
  'AlignOrientation',
  'LinearVelocity',
  'AngularVelocity',
  'VectorForce',
  'LineForce',
  'Torque',
  'NoCollisionConstraint',
  'RopeConstraint',
  'RodConstraint',
  'PrismaticConstraint',
  'BallSocketConstraint',
  'ScreenGui',
  'BillboardGui',
  'SurfaceGui',
  'Frame',
  'ScrollingFrame',
  'CanvasGroup',
  'TextLabel',
  'TextButton',
  'TextBox',
  'ImageLabel',
  'ImageButton',
  'ViewportFrame',
  'VideoFrame',
  'UIListLayout',
  'UIGridLayout',
  'UITableLayout',
  'UIPageLayout',
  'UICorner',
  'UIStroke',
  'UIPadding',
  'UIGradient',
  'UIAspectRatioConstraint',
  'UISizeConstraint',
  'UITextSizeConstraint',
  'UIScale',
  'UIFlexItem',
  'ProximityPrompt',
  'ClickDetector',
  'DragDetector',
  'PathfindingLink',
  'PathfindingModifier',
  'Team',
  'Shirt',
  'Pants',
  'BodyColors',
  'CharacterMesh',
  'ForceField',
  'Explosion',
  'Dialog',
  'DialogChoice',
  'SelectionBox',
  'SelectionSphere',
  'LineHandleAdornment',
  'BoxHandleAdornment',
  'SphereHandleAdornment',
  'CylinderHandleAdornment',
  'AccessoryDescription',
  'HumanoidDescription',
  'SurfaceSelection',
  'StyleSheet',
  'StyleRule',
  'StyleDerive',
  'StyleLink',
  'StyleQuery',
  'Wire',
  'AudioPlayer',
  'AudioEmitter',
  'AudioListener',
  'AudioDeviceInput',
  'AudioDeviceOutput',
  'AudioFader',
  'AudioAnalyzer',
  'AudioChorus',
  'AudioCompressor',
  'AudioDistortion',
  'AudioEcho',
  'AudioEqualizer',
  'AudioFilter',
  'AudioFlanger',
  'AudioGate',
  'AudioLimiter',
  'AudioPitchShifter',
  'AudioReverb',
  'AudioTremolo',
  'AudioChannelMixer',
  'AudioChannelSplitter',
  'AudioFDNReverb',
  'AudioTextToSpeech',
  'AudioRecorder',
  'AudioSpeechToText',
  'Path2D',
  'UIDragDetector',
  'Actor',
  'NegateOperation',
  'CylinderMesh',
  'WorldModel',
  'ShirtGraphic',
  'MaterialVariant',
  'Bone',
  'WrapLayer',
  'WrapTarget',
  'WrapDeformer',
  'IKControl',
  'PlaneConstraint',
  'CylindricalConstraint',
  'TorsionSpringConstraint',
  'UniversalConstraint',
  'RigidConstraint',
  'TextChatCommand',
  'TextChannel',
  'ControllerManager',
  'GroundController',
  'AirController',
  'ClimbController',
  'SwimController',
  'BuoyancySensor',
  'FluidForceSensor',
];

/** Common Roblox Enum names verified against Full-API-Dump.json (0.751). */
export const ROBLOX_ENUMS: readonly string[] = [
  'KeyCode',
  'UserInputType',
  'Material',
  'PartType',
  'Font',
  'EasingStyle',
  'EasingDirection',
  'NormalId',
  'Axis',
  'FillDirection',
  'HorizontalAlignment',
  'VerticalAlignment',
  'SortOrder',
  'ScaleType',
  'HumanoidStateType',
  'RigType',
  'CollisionFidelity',
  'RenderFidelity',
  'CameraType',
  'RaycastFilterType',
  'HttpContentType',
  'CreatorType',
  'ThumbnailType',
  'ThumbnailSize',
  'TextXAlignment',
  'TextYAlignment',
  'AutomaticSize',
  'ZIndexBehavior',
  'ScreenInsets',
  'AspectType',
  'DominantAxis',
  'Technology',
  'PromptCreateAvatarResult',
  'SurfaceType',
  'FormFactor',
  'ButtonStyle',
  'MouseBehavior',
  'ConnectionError',
  'Platform',
  'RunContext',
  'RollOffMode',
  'PlaybackState',
  'AnimationPriority',
  'MeshType',
  'BinType',
  'GearType',
  'Genre',
  'AccessModifierType',
  'HighlightDepthMode',
  'ActuatorType',
  'ProximityPromptStyle',
  'ProximityPromptExclusivity',
  'DragDetectorPermissionPolicy',
  'MaterialPattern',
  'AudioFilterType',
  'AudioWindowSize',
  'FontWeight',
  'FontStyle',
  'UserInputState',
  'ContextActionResult',
  'InitialDockState',
  'ReverbType',
  'RibbonTool',
  'FinishRecordingOperation',
  'PathStatus',
  'MessageType',
  'ImageCombineType',
  'ModifierKey',
  'LightingStyle',
  'HumanoidRigType',
  'JointCreationMode',
  'PreferredInput',
  'DisplaySize',
  'PreferredTextSize',
  'AudioChannelLayout',
  'DraggerCoordinateSpace',
  'DraggerMovementMode',
  'AssetFetchStatus',
  'TextFilterContext',
  'AudioApiRollout',
  'CoreGuiType',
  'AnalyticsEconomyFlowType',
  'DragDetectorDragStyle',
  'DragDetectorResponseStyle',
  'TonemapperPreset',
  'ParticleOrientation',
  'AlphaMode',
  'ApplyStrokeMode',
  'LineJoinMode',
  'UIFlexMode',
  'IKControlType',
];

interface MemberEntry {
  label: string;
  kind: 'function' | 'property' | 'method';
  signature: string;
  documentation: string;
}

const LIBRARY_MEMBERS: Readonly<Record<string, readonly MemberEntry[]>> = {
  task: [
    { label: 'wait', kind: 'function', signature: 'task.wait(duration?: number): number', documentation: 'Yields the current thread until the next Heartbeat after duration seconds.' },
    { label: 'spawn', kind: 'function', signature: 'task.spawn(f: function | thread, ...): thread', documentation: 'Calls or resumes a function or thread immediately through the engine scheduler.' },
    { label: 'defer', kind: 'function', signature: 'task.defer(f: function | thread, ...): thread', documentation: 'Defers a function or thread until the next resumption cycle.' },
    { label: 'delay', kind: 'function', signature: 'task.delay(duration: number, f: function | thread, ...): thread', documentation: 'Schedules a function or thread to run after duration seconds.' },
    { label: 'cancel', kind: 'function', signature: 'task.cancel(thread: thread): ()', documentation: 'Cancels a scheduled thread created by task.spawn, task.defer, or task.delay.' },
    { label: 'synchronize', kind: 'function', signature: 'task.synchronize(): ()', documentation: 'Moves execution from parallel back to serial phase.' },
    { label: 'desynchronize', kind: 'function', signature: 'task.desynchronize(): ()', documentation: 'Moves execution into the parallel phase inside an Actor.' },
  ],
  buffer: [
    { label: 'create', kind: 'function', signature: 'buffer.create(size: number): buffer', documentation: 'Allocates a zero-initialized buffer of size bytes.' },
    { label: 'fromstring', kind: 'function', signature: 'buffer.fromstring(str: string): buffer', documentation: 'Creates a buffer initialized with the bytes of str.' },
    { label: 'tostring', kind: 'function', signature: 'buffer.tostring(b: buffer): string', documentation: 'Converts the contents of buffer b into a string.' },
    { label: 'len', kind: 'function', signature: 'buffer.len(b: buffer): number', documentation: 'Returns the length of buffer b in bytes.' },
    { label: 'readi8', kind: 'function', signature: 'buffer.readi8(b: buffer, offset: number): number', documentation: 'Reads a signed 8-bit integer at offset.' },
    { label: 'readu8', kind: 'function', signature: 'buffer.readu8(b: buffer, offset: number): number', documentation: 'Reads an unsigned 8-bit integer at offset.' },
    { label: 'readi16', kind: 'function', signature: 'buffer.readi16(b: buffer, offset: number): number', documentation: 'Reads a signed 16-bit little-endian integer at offset.' },
    { label: 'readu16', kind: 'function', signature: 'buffer.readu16(b: buffer, offset: number): number', documentation: 'Reads an unsigned 16-bit little-endian integer at offset.' },
    { label: 'readi32', kind: 'function', signature: 'buffer.readi32(b: buffer, offset: number): number', documentation: 'Reads a signed 32-bit little-endian integer at offset.' },
    { label: 'readu32', kind: 'function', signature: 'buffer.readu32(b: buffer, offset: number): number', documentation: 'Reads an unsigned 32-bit little-endian integer at offset.' },
    { label: 'readf32', kind: 'function', signature: 'buffer.readf32(b: buffer, offset: number): number', documentation: 'Reads a 32-bit IEEE 754 float at offset.' },
    { label: 'readf64', kind: 'function', signature: 'buffer.readf64(b: buffer, offset: number): number', documentation: 'Reads a 64-bit IEEE 754 double at offset.' },
    { label: 'writei8', kind: 'function', signature: 'buffer.writei8(b: buffer, offset: number, value: number): ()', documentation: 'Writes a signed 8-bit integer at offset.' },
    { label: 'writeu8', kind: 'function', signature: 'buffer.writeu8(b: buffer, offset: number, value: number): ()', documentation: 'Writes an unsigned 8-bit integer at offset.' },
    { label: 'writei16', kind: 'function', signature: 'buffer.writei16(b: buffer, offset: number, value: number): ()', documentation: 'Writes a signed 16-bit little-endian integer at offset.' },
    { label: 'writeu16', kind: 'function', signature: 'buffer.writeu16(b: buffer, offset: number, value: number): ()', documentation: 'Writes an unsigned 16-bit little-endian integer at offset.' },
    { label: 'writei32', kind: 'function', signature: 'buffer.writei32(b: buffer, offset: number, value: number): ()', documentation: 'Writes a signed 32-bit little-endian integer at offset.' },
    { label: 'writeu32', kind: 'function', signature: 'buffer.writeu32(b: buffer, offset: number, value: number): ()', documentation: 'Writes an unsigned 32-bit little-endian integer at offset.' },
    { label: 'writef32', kind: 'function', signature: 'buffer.writef32(b: buffer, offset: number, value: number): ()', documentation: 'Writes a 32-bit IEEE 754 float at offset.' },
    { label: 'writef64', kind: 'function', signature: 'buffer.writef64(b: buffer, offset: number, value: number): ()', documentation: 'Writes a 64-bit IEEE 754 double at offset.' },
    { label: 'readstring', kind: 'function', signature: 'buffer.readstring(b: buffer, offset: number, count: number): string', documentation: 'Reads count bytes starting at offset as a string.' },
    { label: 'writestring', kind: 'function', signature: 'buffer.writestring(b: buffer, offset: number, value: string, count?: number): ()', documentation: 'Writes bytes from string value into buffer b at offset.' },
    { label: 'copy', kind: 'function', signature: 'buffer.copy(target: buffer, targetOffset: number, source: buffer, sourceOffset?: number, count?: number): ()', documentation: 'Copies bytes from source to target buffer.' },
    { label: 'fill', kind: 'function', signature: 'buffer.fill(b: buffer, offset: number, value: number, count?: number): ()', documentation: 'Fills a region of buffer b with the byte value.' },
    { label: 'readbits', kind: 'function', signature: 'buffer.readbits(b: buffer, bitOffset: number, bitCount: number): number', documentation: 'Reads an unsigned integer of bitCount bits starting at bitOffset.' },
    { label: 'writebits', kind: 'function', signature: 'buffer.writebits(b: buffer, bitOffset: number, bitCount: number, value: number): ()', documentation: 'Writes bitCount bits of value starting at bitOffset.' },
  ],
  vector: [
    { label: 'create', kind: 'function', signature: 'vector.create(x: number, y: number, z?: number): vector', documentation: 'Creates a native Luau vector value.' },
    { label: 'magnitude', kind: 'function', signature: 'vector.magnitude(v: vector): number', documentation: 'Returns the Euclidean length of vector v.' },
    { label: 'normalize', kind: 'function', signature: 'vector.normalize(v: vector): vector', documentation: 'Returns a unit-length vector pointing in the same direction.' },
    { label: 'cross', kind: 'function', signature: 'vector.cross(a: vector, b: vector): vector', documentation: 'Returns the cross product of vectors a and b.' },
    { label: 'dot', kind: 'function', signature: 'vector.dot(a: vector, b: vector): number', documentation: 'Returns the dot product of vectors a and b.' },
    { label: 'angle', kind: 'function', signature: 'vector.angle(a: vector, b: vector, axis?: vector): number', documentation: 'Returns the angle between vectors a and b in radians.' },
    { label: 'floor', kind: 'function', signature: 'vector.floor(v: vector): vector', documentation: 'Applies math.floor component-wise.' },
    { label: 'ceil', kind: 'function', signature: 'vector.ceil(v: vector): vector', documentation: 'Applies math.ceil component-wise.' },
    { label: 'abs', kind: 'function', signature: 'vector.abs(v: vector): vector', documentation: 'Applies math.abs component-wise.' },
    { label: 'sign', kind: 'function', signature: 'vector.sign(v: vector): vector', documentation: 'Applies math.sign component-wise.' },
    { label: 'clamp', kind: 'function', signature: 'vector.clamp(v: vector, min: vector, max: vector): vector', documentation: 'Clamps each component between min and max.' },
    { label: 'lerp', kind: 'function', signature: 'vector.lerp(a: vector, b: vector, t: number): vector', documentation: 'Linearly interpolates between vectors a and b by t.' },
    { label: 'min', kind: 'function', signature: 'vector.min(...: vector): vector', documentation: 'Returns component-wise minimum.' },
    { label: 'max', kind: 'function', signature: 'vector.max(...: vector): vector', documentation: 'Returns component-wise maximum.' },
    { label: 'zero', kind: 'property', signature: 'vector.zero: vector', documentation: 'Constant zero vector (0, 0, 0).' },
    { label: 'one', kind: 'property', signature: 'vector.one: vector', documentation: 'Constant unit vector (1, 1, 1).' },
  ],
  math: [
    { label: 'abs', kind: 'function', signature: 'math.abs(x: number): number', documentation: 'Returns the absolute value of x.' },
    { label: 'acos', kind: 'function', signature: 'math.acos(x: number): number', documentation: 'Returns the arc cosine of x in radians.' },
    { label: 'asin', kind: 'function', signature: 'math.asin(x: number): number', documentation: 'Returns the arc sine of x in radians.' },
    { label: 'atan', kind: 'function', signature: 'math.atan(x: number): number', documentation: 'Returns the arc tangent of x in radians.' },
    { label: 'atan2', kind: 'function', signature: 'math.atan2(y: number, x: number): number', documentation: 'Returns the arc tangent of y/x using signs to determine quadrant.' },
    { label: 'ceil', kind: 'function', signature: 'math.ceil(x: number): number', documentation: 'Returns the smallest integer greater than or equal to x.' },
    { label: 'clamp', kind: 'function', signature: 'math.clamp(x: number, min: number, max: number): number', documentation: 'Returns x clamped to the inclusive range [min, max].' },
    { label: 'cos', kind: 'function', signature: 'math.cos(x: number): number', documentation: 'Returns the cosine of x (in radians).' },
    { label: 'deg', kind: 'function', signature: 'math.deg(x: number): number', documentation: 'Converts radians to degrees.' },
    { label: 'exp', kind: 'function', signature: 'math.exp(x: number): number', documentation: 'Returns e raised to the power x.' },
    { label: 'floor', kind: 'function', signature: 'math.floor(x: number): number', documentation: 'Returns the largest integer less than or equal to x.' },
    { label: 'fmod', kind: 'function', signature: 'math.fmod(x: number, y: number): number', documentation: 'Returns the remainder of x/y rounded toward zero.' },
    { label: 'huge', kind: 'property', signature: 'math.huge: number', documentation: 'Positive infinity constant.' },
    { label: 'lerp', kind: 'function', signature: 'math.lerp(a: number, b: number, t: number): number', documentation: 'Linearly interpolates between a and b by t.' },
    { label: 'log', kind: 'function', signature: 'math.log(x: number, base?: number): number', documentation: 'Returns the logarithm of x in the given base (default e).' },
    { label: 'map', kind: 'function', signature: 'math.map(x: number, inMin: number, inMax: number, outMin: number, outMax: number): number', documentation: 'Remaps x from one range to another.' },
    { label: 'max', kind: 'function', signature: 'math.max(x: number, ...: number): number', documentation: 'Returns the maximum value among its arguments.' },
    { label: 'min', kind: 'function', signature: 'math.min(x: number, ...: number): number', documentation: 'Returns the minimum value among its arguments.' },
    { label: 'noise', kind: 'function', signature: 'math.noise(x: number, y?: number, z?: number): number', documentation: 'Returns Perlin noise value in approximately [-0.5, 0.5].' },
    { label: 'pi', kind: 'property', signature: 'math.pi: number', documentation: 'The mathematical constant pi.' },
    { label: 'pow', kind: 'function', signature: 'math.pow(x: number, y: number): number', documentation: 'Returns x raised to the power y.' },
    { label: 'rad', kind: 'function', signature: 'math.rad(x: number): number', documentation: 'Converts degrees to radians.' },
    { label: 'random', kind: 'function', signature: 'math.random(m?: number, n?: number): number', documentation: 'Returns a pseudo-random number.' },
    { label: 'round', kind: 'function', signature: 'math.round(x: number): number', documentation: 'Rounds x to the nearest integer.' },
    { label: 'sign', kind: 'function', signature: 'math.sign(x: number): number', documentation: 'Returns -1, 0, or 1 based on the sign of x.' },
    { label: 'sin', kind: 'function', signature: 'math.sin(x: number): number', documentation: 'Returns the sine of x (in radians).' },
    { label: 'sqrt', kind: 'function', signature: 'math.sqrt(x: number): number', documentation: 'Returns the square root of x.' },
    { label: 'tan', kind: 'function', signature: 'math.tan(x: number): number', documentation: 'Returns the tangent of x (in radians).' },
    { label: 'sinh', kind: 'function', signature: 'math.sinh(x: number): number', documentation: 'Returns the hyperbolic sine of x.' },
    { label: 'cosh', kind: 'function', signature: 'math.cosh(x: number): number', documentation: 'Returns the hyperbolic cosine of x.' },
    { label: 'tanh', kind: 'function', signature: 'math.tanh(x: number): number', documentation: 'Returns the hyperbolic tangent of x.' },
    { label: 'frexp', kind: 'function', signature: 'math.frexp(x: number): (number, number)', documentation: 'Returns m and e such that x = m * 2^e.' },
    { label: 'ldexp', kind: 'function', signature: 'math.ldexp(m: number, e: number): number', documentation: 'Returns m * 2^e.' },
    { label: 'modf', kind: 'function', signature: 'math.modf(x: number): (number, number)', documentation: 'Returns the integral and fractional parts of x.' },
    { label: 'randomseed', kind: 'function', signature: 'math.randomseed(seed: number): ()', documentation: 'Sets the seed for math.random.' },
    { label: 'isfinite', kind: 'function', signature: 'math.isfinite(x: number): boolean', documentation: 'Returns true if x is neither infinite nor NaN.' },
    { label: 'isinf', kind: 'function', signature: 'math.isinf(x: number): boolean', documentation: 'Returns true if x is positive or negative infinity.' },
    { label: 'isnan', kind: 'function', signature: 'math.isnan(x: number): boolean', documentation: 'Returns true if x is NaN.' },
  ],
  table: [
    { label: 'insert', kind: 'function', signature: 'table.insert(t: {T}, valueOrPos: any, value?: T): ()', documentation: 'Inserts a value into array t at pos (default end).' },
    { label: 'remove', kind: 'function', signature: 'table.remove(t: {T}, pos?: number): T?', documentation: 'Removes and returns the element at pos (default end).' },
    { label: 'sort', kind: 'function', signature: 'table.sort(t: {T}, comp?: (T, T) -> boolean): ()', documentation: 'Sorts array elements in place.' },
    { label: 'concat', kind: 'function', signature: 'table.concat(t: {string | number}, sep?: string, i?: number, j?: number): string', documentation: 'Concatenates array elements with separator sep.' },
    { label: 'find', kind: 'function', signature: 'table.find(t: {T}, value: T, init?: number): number?', documentation: 'Returns the index of the first occurrence of value in t.' },
    { label: 'clear', kind: 'function', signature: 'table.clear(t: table): ()', documentation: 'Sets all keys in t to nil while preserving capacity.' },
    { label: 'clone', kind: 'function', signature: 'table.clone(t: T): T', documentation: 'Returns a shallow copy of table t.' },
    { label: 'create', kind: 'function', signature: 'table.create(count: number, value?: T): {T}', documentation: 'Creates a pre-allocated array of count elements.' },
    { label: 'freeze', kind: 'function', signature: 'table.freeze(t: T): T', documentation: 'Makes table t read-only in place and returns it.' },
    { label: 'isfrozen', kind: 'function', signature: 'table.isfrozen(t: table): boolean', documentation: 'Returns true if table t is frozen.' },
    { label: 'move', kind: 'function', signature: 'table.move(a1: table, f: number, e: number, t: number, a2?: table): table', documentation: 'Moves elements [f..e] from a1 to a2 starting at t.' },
    { label: 'pack', kind: 'function', signature: 'table.pack(...): {n: number, [number]: any}', documentation: 'Packs arguments into a table with field n.' },
    { label: 'unpack', kind: 'function', signature: 'table.unpack(t: {T}, i?: number, j?: number): ...T', documentation: 'Returns elements from t[i] through t[j].' },
  ],
  string: [
    { label: 'byte', kind: 'function', signature: 'string.byte(s: string, i?: number, j?: number): ...number', documentation: 'Returns numeric byte codes of characters in s.' },
    { label: 'char', kind: 'function', signature: 'string.char(...: number): string', documentation: 'Returns a string built from numeric byte codes.' },
    { label: 'find', kind: 'function', signature: 'string.find(s: string, pattern: string, init?: number, plain?: boolean): (number?, number?, ...)', documentation: 'Looks for the first match of pattern in s.' },
    { label: 'format', kind: 'function', signature: 'string.format(fmt: string, ...): string', documentation: 'Returns a formatted version of its arguments.' },
    { label: 'gmatch', kind: 'function', signature: 'string.gmatch(s: string, pattern: string): () -> ...string', documentation: 'Returns an iterator over pattern matches in s.' },
    { label: 'gsub', kind: 'function', signature: 'string.gsub(s: string, pattern: string, repl: any, n?: number): (string, number)', documentation: 'Replaces occurrences of pattern in s with repl.' },
    { label: 'len', kind: 'function', signature: 'string.len(s: string): number', documentation: 'Returns the length of string s in bytes.' },
    { label: 'lower', kind: 'function', signature: 'string.lower(s: string): string', documentation: 'Returns a copy of s with uppercase letters converted to lowercase.' },
    { label: 'match', kind: 'function', signature: 'string.match(s: string, pattern: string, init?: number): ...string?', documentation: 'Returns the captures from the first match of pattern in s.' },
    { label: 'rep', kind: 'function', signature: 'string.rep(s: string, n: number): string', documentation: 'Returns s concatenated n times.' },
    { label: 'reverse', kind: 'function', signature: 'string.reverse(s: string): string', documentation: 'Returns s reversed.' },
    { label: 'split', kind: 'function', signature: 'string.split(s: string, separator?: string): {string}', documentation: 'Splits s into substrings around separator.' },
    { label: 'sub', kind: 'function', signature: 'string.sub(s: string, i: number, j?: number): string', documentation: 'Returns the substring of s from i to j.' },
    { label: 'upper', kind: 'function', signature: 'string.upper(s: string): string', documentation: 'Returns a copy of s with lowercase letters converted to uppercase.' },
    { label: 'pack', kind: 'function', signature: 'string.pack(fmt: string, ...): string', documentation: 'Returns a binary string containing values packed per fmt.' },
    { label: 'packsize', kind: 'function', signature: 'string.packsize(fmt: string): number', documentation: 'Returns the byte size of a string packed with fmt.' },
    { label: 'unpack', kind: 'function', signature: 'string.unpack(fmt: string, s: string, pos?: number): ...', documentation: 'Extracts values packed in binary string s per fmt.' },
  ],
  CFrame: [
    { label: 'new', kind: 'function', signature: 'CFrame.new(x?: number, y?: number, z?: number): CFrame', documentation: 'Creates a CFrame at position (x, y, z) or from position and lookAt.' },
    { label: 'Angles', kind: 'function', signature: 'CFrame.Angles(rx: number, ry: number, rz: number): CFrame', documentation: 'Creates a rotated CFrame using Euler angles in radians (XYZ order).' },
    { label: 'fromEulerAnglesXYZ', kind: 'function', signature: 'CFrame.fromEulerAnglesXYZ(rx: number, ry: number, rz: number): CFrame', documentation: 'Creates a rotated CFrame using XYZ Euler angles.' },
    { label: 'fromEulerAnglesYXZ', kind: 'function', signature: 'CFrame.fromEulerAnglesYXZ(rx: number, ry: number, rz: number): CFrame', documentation: 'Creates a rotated CFrame using YXZ Euler angles.' },
    { label: 'fromOrientation', kind: 'function', signature: 'CFrame.fromOrientation(rx: number, ry: number, rz: number): CFrame', documentation: 'Creates a rotated CFrame matching BasePart.Orientation order.' },
    { label: 'fromAxisAngle', kind: 'function', signature: 'CFrame.fromAxisAngle(v: Vector3, r: number): CFrame', documentation: 'Creates a CFrame rotated r radians around axis v.' },
    { label: 'lookAt', kind: 'function', signature: 'CFrame.lookAt(at: Vector3, lookAt: Vector3, up?: Vector3): CFrame', documentation: 'Creates a CFrame at position `at` facing `lookAt`.' },
    { label: 'lookAlong', kind: 'function', signature: 'CFrame.lookAlong(at: Vector3, direction: Vector3, up?: Vector3): CFrame', documentation: 'Creates a CFrame at `at` oriented along `direction`.' },
    { label: 'fromMatrix', kind: 'function', signature: 'CFrame.fromMatrix(pos: Vector3, vX: Vector3, vY: Vector3, vZ?: Vector3): CFrame', documentation: 'Creates a CFrame from position and basis vectors.' },
    { label: 'identity', kind: 'property', signature: 'CFrame.identity: CFrame', documentation: 'Identity CFrame at origin with no rotation.' },
  ],
  Vector3: [
    { label: 'new', kind: 'function', signature: 'Vector3.new(x?: number, y?: number, z?: number): Vector3', documentation: 'Creates a Vector3 from x, y, and z components.' },
    { label: 'zero', kind: 'property', signature: 'Vector3.zero: Vector3', documentation: 'Vector3(0, 0, 0).' },
    { label: 'one', kind: 'property', signature: 'Vector3.one: Vector3', documentation: 'Vector3(1, 1, 1).' },
    { label: 'xAxis', kind: 'property', signature: 'Vector3.xAxis: Vector3', documentation: 'Vector3(1, 0, 0).' },
    { label: 'yAxis', kind: 'property', signature: 'Vector3.yAxis: Vector3', documentation: 'Vector3(0, 1, 0).' },
    { label: 'zAxis', kind: 'property', signature: 'Vector3.zAxis: Vector3', documentation: 'Vector3(0, 0, 1).' },
    { label: 'FromNormalId', kind: 'function', signature: 'Vector3.FromNormalId(normal: Enum.NormalId): Vector3', documentation: 'Returns a unit Vector3 for the given face normal.' },
    { label: 'FromAxis', kind: 'function', signature: 'Vector3.FromAxis(axis: Enum.Axis): Vector3', documentation: 'Returns a unit Vector3 for the given axis enum.' },
  ],
  Color3: [
    { label: 'new', kind: 'function', signature: 'Color3.new(r?: number, g?: number, b?: number): Color3', documentation: 'Creates a Color3 with components in [0, 1].' },
    { label: 'fromRGB', kind: 'function', signature: 'Color3.fromRGB(r: number, g: number, b: number): Color3', documentation: 'Creates a Color3 from integer RGB components in [0, 255].' },
    { label: 'fromHSV', kind: 'function', signature: 'Color3.fromHSV(h: number, s: number, v: number): Color3', documentation: 'Creates a Color3 from hue, saturation, and value in [0, 1].' },
    { label: 'fromHex', kind: 'function', signature: 'Color3.fromHex(hex: string): Color3', documentation: 'Creates a Color3 from a hex string such as "#ff5500".' },
  ],
  UDim2: [
    { label: 'new', kind: 'function', signature: 'UDim2.new(xScale: number, xOffset: number, yScale: number, yOffset: number): UDim2', documentation: 'Creates a UDim2 from X and Y scale and offset components.' },
    { label: 'fromScale', kind: 'function', signature: 'UDim2.fromScale(xScale: number, yScale: number): UDim2', documentation: 'Creates a UDim2 using only scale components.' },
    { label: 'fromOffset', kind: 'function', signature: 'UDim2.fromOffset(xOffset: number, yOffset: number): UDim2', documentation: 'Creates a UDim2 using only pixel offset components.' },
  ],
  Instance: [
    { label: 'new', kind: 'function', signature: 'Instance.new(className: string, parent?: Instance): Instance', documentation: 'Creates a new Roblox Instance of the given className.' },
    { label: 'fromExisting', kind: 'function', signature: 'Instance.fromExisting(instance: Instance): Instance', documentation: 'Creates a copy of an existing Instance.' },
  ],
  bit32: [
    { label: 'band', kind: 'function', signature: 'bit32.band(...: number): number', documentation: 'Returns the bitwise AND of its operands.' },
    { label: 'bor', kind: 'function', signature: 'bit32.bor(...: number): number', documentation: 'Returns the bitwise OR of its operands.' },
    { label: 'bxor', kind: 'function', signature: 'bit32.bxor(...: number): number', documentation: 'Returns the bitwise XOR of its operands.' },
    { label: 'bnot', kind: 'function', signature: 'bit32.bnot(x: number): number', documentation: 'Returns the bitwise negation of x.' },
    { label: 'btest', kind: 'function', signature: 'bit32.btest(...: number): boolean', documentation: 'Returns true if the bitwise AND of its operands is non-zero.' },
    { label: 'lshift', kind: 'function', signature: 'bit32.lshift(x: number, disp: number): number', documentation: 'Shifts x left by disp bits.' },
    { label: 'rshift', kind: 'function', signature: 'bit32.rshift(x: number, disp: number): number', documentation: 'Logically shifts x right by disp bits.' },
    { label: 'arshift', kind: 'function', signature: 'bit32.arshift(x: number, disp: number): number', documentation: 'Arithmetically shifts x right by disp bits.' },
    { label: 'lrotate', kind: 'function', signature: 'bit32.lrotate(x: number, disp: number): number', documentation: 'Rotates x left by disp bits.' },
    { label: 'rrotate', kind: 'function', signature: 'bit32.rrotate(x: number, disp: number): number', documentation: 'Rotates x right by disp bits.' },
    { label: 'extract', kind: 'function', signature: 'bit32.extract(n: number, field: number, width?: number): number', documentation: 'Extracts width bits from n starting at bit field.' },
    { label: 'replace', kind: 'function', signature: 'bit32.replace(n: number, v: number, field: number, width?: number): number', documentation: 'Replaces width bits of n starting at field with v.' },
    { label: 'countlz', kind: 'function', signature: 'bit32.countlz(n: number): number', documentation: 'Returns the number of leading zero bits in 32-bit integer n.' },
    { label: 'countrz', kind: 'function', signature: 'bit32.countrz(n: number): number', documentation: 'Returns the number of trailing zero bits in 32-bit integer n.' },
    { label: 'byteswap', kind: 'function', signature: 'bit32.byteswap(n: number): number', documentation: 'Reverses the byte order of 32-bit integer n.' },
  ],
  utf8: [
    { label: 'char', kind: 'function', signature: 'utf8.char(...: number): string', documentation: 'Converts Unicode codepoints to a UTF-8 string.' },
    { label: 'charpattern', kind: 'property', signature: 'utf8.charpattern: string', documentation: 'Pattern matching a single UTF-8 byte sequence.' },
    { label: 'codepoint', kind: 'function', signature: 'utf8.codepoint(s: string, i?: number, j?: number): ...number', documentation: 'Returns codepoints of UTF-8 characters in s[i..j].' },
    { label: 'codes', kind: 'function', signature: 'utf8.codes(s: string): () -> (number, number)', documentation: 'Iterates over byte positions and codepoints in s.' },
    { label: 'len', kind: 'function', signature: 'utf8.len(s: string, i?: number, j?: number): (number?, number?)', documentation: 'Returns the number of UTF-8 characters in s[i..j].' },
    { label: 'offset', kind: 'function', signature: 'utf8.offset(s: string, n: number, i?: number): number?', documentation: 'Returns the byte index where the n-th character starts.' },
    { label: 'graphemes', kind: 'function', signature: 'utf8.graphemes(s: string, i?: number, j?: number): () -> (number, number)', documentation: 'Iterates over grapheme cluster byte ranges in s.' },
    { label: 'nfcnormalize', kind: 'function', signature: 'utf8.nfcnormalize(s: string): string', documentation: 'Normalizes a UTF-8 string to Unicode NFC form.' },
    { label: 'nfdnormalize', kind: 'function', signature: 'utf8.nfdnormalize(s: string): string', documentation: 'Normalizes a UTF-8 string to Unicode NFD form.' },
  ],
  os: [
    { label: 'clock', kind: 'function', signature: 'os.clock(): number', documentation: 'Returns high-resolution monotonic time in seconds.' },
    { label: 'date', kind: 'function', signature: 'os.date(format?: string, time?: number): string | table', documentation: 'Formats a Unix timestamp as a date string or table.' },
    { label: 'difftime', kind: 'function', signature: 'os.difftime(t2: number, t1: number): number', documentation: 'Returns the difference in seconds from t1 to t2.' },
    { label: 'time', kind: 'function', signature: 'os.time(table?: table): number', documentation: 'Returns the current Unix timestamp in seconds.' },
  ],
  coroutine: [
    { label: 'create', kind: 'function', signature: 'coroutine.create(f: function): thread', documentation: 'Creates a new suspended coroutine with body f.' },
    { label: 'resume', kind: 'function', signature: 'coroutine.resume(co: thread, ...): (boolean, ...)', documentation: 'Starts or continues execution of coroutine co.' },
    { label: 'running', kind: 'function', signature: 'coroutine.running(): thread', documentation: 'Returns the currently running coroutine.' },
    { label: 'status', kind: 'function', signature: 'coroutine.status(co: thread): string', documentation: 'Returns the status of co ("running", "suspended", "normal", "dead").' },
    { label: 'wrap', kind: 'function', signature: 'coroutine.wrap(f: function): function', documentation: 'Creates a coroutine and returns a function that resumes it.' },
    { label: 'yield', kind: 'function', signature: 'coroutine.yield(...): ...', documentation: 'Suspends execution of the calling coroutine.' },
    { label: 'isyieldable', kind: 'function', signature: 'coroutine.isyieldable(): boolean', documentation: 'Returns true if the running coroutine can yield.' },
    { label: 'close', kind: 'function', signature: 'coroutine.close(co: thread): (boolean, any)', documentation: 'Closes a suspended or dead coroutine.' },
  ],
  debug: [
    { label: 'info', kind: 'function', signature: 'debug.info(levelOrFn: number | function, options: string): ...any', documentation: 'Inspects call stack frame or function metadata.' },
    { label: 'traceback', kind: 'function', signature: 'debug.traceback(message?: string, level?: number): string', documentation: 'Returns a string traceback of the call stack.' },
    { label: 'profilebegin', kind: 'function', signature: 'debug.profilebegin(label: string): ()', documentation: 'Opens a MicroProfiler scope with the given label.' },
    { label: 'profileend', kind: 'function', signature: 'debug.profileend(): ()', documentation: 'Closes the most recent MicroProfiler scope.' },
    { label: 'setmemorycategory', kind: 'function', signature: 'debug.setmemorycategory(tag: string): ()', documentation: 'Assigns a memory profiler category tag to the current thread.' },
    { label: 'resetmemorycategory', kind: 'function', signature: 'debug.resetmemorycategory(): ()', documentation: 'Resets the current thread memory category tag.' },
    { label: 'getmemorycategory', kind: 'function', signature: 'debug.getmemorycategory(): string', documentation: 'Returns the current thread memory category tag.' },
  ],
  Vector2: [
    { label: 'new', kind: 'function', signature: 'Vector2.new(x?: number, y?: number): Vector2', documentation: 'Creates a Vector2 from x and y components.' },
    { label: 'zero', kind: 'property', signature: 'Vector2.zero: Vector2', documentation: 'Vector2(0, 0).' },
    { label: 'one', kind: 'property', signature: 'Vector2.one: Vector2', documentation: 'Vector2(1, 1).' },
    { label: 'xAxis', kind: 'property', signature: 'Vector2.xAxis: Vector2', documentation: 'Vector2(1, 0).' },
    { label: 'yAxis', kind: 'property', signature: 'Vector2.yAxis: Vector2', documentation: 'Vector2(0, 1).' },
  ],
  UDim: [
    { label: 'new', kind: 'function', signature: 'UDim.new(scale: number, offset: number): UDim', documentation: 'Creates a UDim from scale and pixel offset.' },
  ],
  BrickColor: [
    { label: 'new', kind: 'function', signature: 'BrickColor.new(val: string | number | Color3): BrickColor', documentation: 'Creates a BrickColor from a name, palette index, or Color3.' },
    { label: 'random', kind: 'function', signature: 'BrickColor.random(): BrickColor', documentation: 'Returns a random BrickColor.' },
    { label: 'palette', kind: 'function', signature: 'BrickColor.palette(index: number): BrickColor', documentation: 'Returns the BrickColor at the given palette index (0..127).' },
    { label: 'White', kind: 'function', signature: 'BrickColor.White(): BrickColor', documentation: 'Returns the White BrickColor.' },
    { label: 'Black', kind: 'function', signature: 'BrickColor.Black(): BrickColor', documentation: 'Returns the Black BrickColor.' },
    { label: 'Red', kind: 'function', signature: 'BrickColor.Red(): BrickColor', documentation: 'Returns the Bright red BrickColor.' },
    { label: 'Green', kind: 'function', signature: 'BrickColor.Green(): BrickColor', documentation: 'Returns the Bright green BrickColor.' },
    { label: 'Blue', kind: 'function', signature: 'BrickColor.Blue(): BrickColor', documentation: 'Returns the Bright blue BrickColor.' },
    { label: 'Yellow', kind: 'function', signature: 'BrickColor.Yellow(): BrickColor', documentation: 'Returns the Bright yellow BrickColor.' },
  ],
  TweenInfo: [
    { label: 'new', kind: 'function', signature: 'TweenInfo.new(time?: number, easingStyle?: Enum.EasingStyle, easingDirection?: Enum.EasingDirection, repeatCount?: number, reverses?: boolean, delayTime?: number): TweenInfo', documentation: 'Creates a TweenInfo describing animation timing and easing.' },
  ],
  DateTime: [
    { label: 'now', kind: 'function', signature: 'DateTime.now(): DateTime', documentation: 'Returns a DateTime representing the current UTC time.' },
    { label: 'fromUnixTimestamp', kind: 'function', signature: 'DateTime.fromUnixTimestamp(unixTimestamp: number): DateTime', documentation: 'Creates a DateTime from a Unix timestamp in seconds.' },
    { label: 'fromUnixTimestampMillis', kind: 'function', signature: 'DateTime.fromUnixTimestampMillis(unixTimestampMillis: number): DateTime', documentation: 'Creates a DateTime from a Unix timestamp in milliseconds.' },
    { label: 'fromUniversalTime', kind: 'function', signature: 'DateTime.fromUniversalTime(year?: number, month?: number, day?: number, hour?: number, minute?: number, second?: number, millisecond?: number): DateTime', documentation: 'Creates a DateTime from UTC calendar components.' },
    { label: 'fromLocalTime', kind: 'function', signature: 'DateTime.fromLocalTime(year?: number, month?: number, day?: number, hour?: number, minute?: number, second?: number, millisecond?: number): DateTime', documentation: 'Creates a DateTime from local calendar components.' },
    { label: 'fromIsoDate', kind: 'function', signature: 'DateTime.fromIsoDate(isoDate: string): DateTime?', documentation: 'Parses an ISO-8601 date string into a DateTime.' },
  ],
  Random: [
    { label: 'new', kind: 'function', signature: 'Random.new(seed?: number): Random', documentation: 'Creates a new pseudorandom number generator.' },
  ],
  Font: [
    { label: 'new', kind: 'function', signature: 'Font.new(family: string, weight?: Enum.FontWeight, style?: Enum.FontStyle): Font', documentation: 'Creates a Font from an asset URI, weight, and style.' },
    { label: 'fromEnum', kind: 'function', signature: 'Font.fromEnum(font: Enum.Font): Font', documentation: 'Converts a legacy Enum.Font value into a Font.' },
    { label: 'fromName', kind: 'function', signature: 'Font.fromName(name: string, weight?: Enum.FontWeight, style?: Enum.FontStyle): Font', documentation: 'Creates a Font by built-in font family name.' },
    { label: 'fromId', kind: 'function', signature: 'Font.fromId(id: number, weight?: Enum.FontWeight, style?: Enum.FontStyle): Font', documentation: 'Creates a Font from a Roblox font asset ID.' },
  ],
  RaycastParams: [
    { label: 'new', kind: 'function', signature: 'RaycastParams.new(): RaycastParams', documentation: 'Creates a new RaycastParams configuration object.' },
  ],
  OverlapParams: [
    { label: 'new', kind: 'function', signature: 'OverlapParams.new(): OverlapParams', documentation: 'Creates a new OverlapParams spatial query configuration.' },
  ],
  NumberRange: [
    { label: 'new', kind: 'function', signature: 'NumberRange.new(minimum: number, maximum?: number): NumberRange', documentation: 'Creates a NumberRange with minimum and maximum bounds.' },
  ],
  NumberSequence: [
    { label: 'new', kind: 'function', signature: 'NumberSequence.new(n: number | {NumberSequenceKeypoint}, n1?: number): NumberSequence', documentation: 'Creates a NumberSequence from constant, endpoints, or keypoints.' },
  ],
  NumberSequenceKeypoint: [
    { label: 'new', kind: 'function', signature: 'NumberSequenceKeypoint.new(time: number, value: number, envelope?: number): NumberSequenceKeypoint', documentation: 'Creates a keypoint for a NumberSequence.' },
  ],
  ColorSequence: [
    { label: 'new', kind: 'function', signature: 'ColorSequence.new(c0: Color3 | {ColorSequenceKeypoint}, c1?: Color3): ColorSequence', documentation: 'Creates a ColorSequence from Color3 values or keypoints.' },
  ],
  ColorSequenceKeypoint: [
    { label: 'new', kind: 'function', signature: 'ColorSequenceKeypoint.new(time: number, color: Color3): ColorSequenceKeypoint', documentation: 'Creates a keypoint for a ColorSequence.' },
  ],
  PhysicalProperties: [
    { label: 'new', kind: 'function', signature: 'PhysicalProperties.new(density: number | Enum.Material, friction?: number, elasticity?: number, frictionWeight?: number, elasticityWeight?: number): PhysicalProperties', documentation: 'Creates custom PhysicalProperties for a BasePart.' },
  ],
  Rect: [
    { label: 'new', kind: 'function', signature: 'Rect.new(minX: number, minY: number, maxX: number, maxY: number): Rect', documentation: 'Creates a 2D Rect from minimum and maximum coordinates.' },
  ],
  Ray: [
    { label: 'new', kind: 'function', signature: 'Ray.new(origin: Vector3, direction: Vector3): Ray', documentation: 'Creates a Ray from an origin and direction Vector3.' },
  ],
  Region3: [
    { label: 'new', kind: 'function', signature: 'Region3.new(min: Vector3, max: Vector3): Region3', documentation: 'Creates an axis-aligned Region3 bounding box.' },
  ],
  SharedTable: [
    { label: 'new', kind: 'function', signature: 'SharedTable.new(t?: table): SharedTable', documentation: 'Creates a SharedTable for parallel Luau Actors.' },
    { label: 'clone', kind: 'function', signature: 'SharedTable.clone(st: SharedTable, deep?: boolean): SharedTable', documentation: 'Clones a SharedTable.' },
    { label: 'cloneAndFreeze', kind: 'function', signature: 'SharedTable.cloneAndFreeze(st: SharedTable, deep?: boolean): SharedTable', documentation: 'Clones and freezes a SharedTable.' },
    { label: 'clear', kind: 'function', signature: 'SharedTable.clear(st: SharedTable): ()', documentation: 'Removes all entries from a SharedTable.' },
    { label: 'increment', kind: 'function', signature: 'SharedTable.increment(st: SharedTable, key: string | number, delta: number): number', documentation: 'Atomically increments a numeric value in a SharedTable.' },
    { label: 'isFrozen', kind: 'function', signature: 'SharedTable.isFrozen(st: SharedTable): boolean', documentation: 'Returns true if the SharedTable is frozen.' },
    { label: 'size', kind: 'function', signature: 'SharedTable.size(st: SharedTable): number', documentation: 'Returns the number of entries in a SharedTable.' },
    { label: 'update', kind: 'function', signature: 'SharedTable.update(st: SharedTable, key: string | number, fn: (any) -> any): ()', documentation: 'Atomically updates a key in a SharedTable.' },
  ],
  Content: [
    { label: 'fromUri', kind: 'function', signature: 'Content.fromUri(uri: string): Content', documentation: 'Creates a Content value referencing an asset URI.' },
    { label: 'fromObject', kind: 'function', signature: 'Content.fromObject(object: Object): Content', documentation: 'Creates a Content value wrapping an editable asset object.' },
    { label: 'none', kind: 'property', signature: 'Content.none: Content', documentation: 'Empty Content value.' },
  ],
  DockWidgetPluginGuiInfo: [
    { label: 'new', kind: 'function', signature: 'DockWidgetPluginGuiInfo.new(initDockState?: Enum.InitialDockState, initEnabled?: boolean, overrideEnabledRestore?: boolean, floatXSize?: number, floatYSize?: number, minWidth?: number, minHeight?: number): DockWidgetPluginGuiInfo', documentation: 'Creates configuration info for Plugin:CreateDockWidgetPluginGui.' },
  ],
  types: [
    { label: 'newtable', kind: 'function', signature: 'types.newtable(props?: {[type]: any}, indexer?: {index: type, readresult: type, writeresult: type}, metatable?: type): type', documentation: 'Creates a new Luau table type inside a `type function`.' },
    { label: 'newfunction', kind: 'function', signature: 'types.newfunction(params?: {head: {type}?, tail: type?}, returns?: {head: {type}?, tail: type?}, generics?: {type}): type', documentation: 'Creates a new Luau function type inside a `type function`.' },
    { label: 'unionof', kind: 'function', signature: 'types.unionof(...: type): type', documentation: 'Returns the union type of its argument types inside a `type function`.' },
    { label: 'intersectionof', kind: 'function', signature: 'types.intersectionof(...: type): type', documentation: 'Returns the intersection type of its argument types inside a `type function`.' },
    { label: 'singleton', kind: 'function', signature: 'types.singleton(value: string | boolean | nil): type', documentation: 'Creates a singleton literal type inside a `type function`.' },
    { label: 'optional', kind: 'function', signature: 'types.optional(t: type): type', documentation: 'Returns `t | nil` inside a `type function`.' },
    { label: 'negationof', kind: 'function', signature: 'types.negationof(t: type): type', documentation: 'Returns the negation type `~t` inside a `type function`.' },
    { label: 'copy', kind: 'function', signature: 'types.copy(t: type): type', documentation: 'Returns a shallow clone of a Luau type object.' },
    { label: 'generic', kind: 'function', signature: 'types.generic(name?: string, ispack?: boolean): type', documentation: 'Creates a generic type parameter or pack inside a `type function`.' },
    { label: 'any', kind: 'property', signature: 'types.any: type', documentation: 'Built-in `any` type object for Luau type functions.' },
    { label: 'unknown', kind: 'property', signature: 'types.unknown: type', documentation: 'Built-in `unknown` type object for Luau type functions.' },
    { label: 'never', kind: 'property', signature: 'types.never: type', documentation: 'Built-in `never` type object for Luau type functions.' },
    { label: 'number', kind: 'property', signature: 'types.number: type', documentation: 'Built-in `number` type object for Luau type functions.' },
    { label: 'string', kind: 'property', signature: 'types.string: type', documentation: 'Built-in `string` type object for Luau type functions.' },
    { label: 'boolean', kind: 'property', signature: 'types.boolean: type', documentation: 'Built-in `boolean` type object for Luau type functions.' },
    { label: 'buffer', kind: 'property', signature: 'types.buffer: type', documentation: 'Built-in `buffer` type object for Luau type functions.' },
    { label: 'thread', kind: 'property', signature: 'types.thread: type', documentation: 'Built-in `thread` type object for Luau type functions.' },
  ],
};

const INSTANCE_METHODS: readonly MemberEntry[] = [
  { label: 'GetService', kind: 'method', signature: 'DataModel:GetService(className: string): Service', documentation: 'Returns the singleton service matching className.' },
  { label: 'FindFirstChild', kind: 'method', signature: 'Instance:FindFirstChild(name: string, recursive?: boolean): Instance?', documentation: 'Returns the first child with the given name, or nil.' },
  { label: 'FindFirstChildOfClass', kind: 'method', signature: 'Instance:FindFirstChildOfClass(className: string): Instance?', documentation: 'Returns the first child whose ClassName equals className.' },
  { label: 'FindFirstChildWhichIsA', kind: 'method', signature: 'Instance:FindFirstChildWhichIsA(className: string, recursive?: boolean): Instance?', documentation: 'Returns the first child matching IsA(className).' },
  { label: 'FindFirstAncestor', kind: 'method', signature: 'Instance:FindFirstAncestor(name: string): Instance?', documentation: 'Returns the first ancestor with the given name.' },
  { label: 'FindFirstAncestorOfClass', kind: 'method', signature: 'Instance:FindFirstAncestorOfClass(className: string): Instance?', documentation: 'Returns the first ancestor with the given ClassName.' },
  { label: 'FindFirstAncestorWhichIsA', kind: 'method', signature: 'Instance:FindFirstAncestorWhichIsA(className: string): Instance?', documentation: 'Returns the first ancestor matching IsA(className).' },
  { label: 'WaitForChild', kind: 'method', signature: 'Instance:WaitForChild(childName: string, timeOut?: number): Instance', documentation: 'Yields until a child with childName exists or timeOut elapses.' },
  { label: 'GetChildren', kind: 'method', signature: 'Instance:GetChildren(): {Instance}', documentation: 'Returns an array of all immediate children of this Instance.' },
  { label: 'GetDescendants', kind: 'method', signature: 'Instance:GetDescendants(): {Instance}', documentation: 'Returns an array of all descendants of this Instance.' },
  { label: 'Clone', kind: 'method', signature: 'Instance:Clone(): Instance?', documentation: 'Creates a deep copy of this Instance if Archivable is true.' },
  { label: 'Destroy', kind: 'method', signature: 'Instance:Destroy(): ()', documentation: 'Sets Parent to nil, locks Parent, disconnects connections, and destroys children.' },
  { label: 'ClearAllChildren', kind: 'method', signature: 'Instance:ClearAllChildren(): ()', documentation: 'Calls Destroy() on all children of this Instance.' },
  { label: 'IsA', kind: 'method', signature: 'Instance:IsA(className: string): boolean', documentation: 'Returns true if this Instance is of className or inherits from it.' },
  { label: 'IsDescendantOf', kind: 'method', signature: 'Instance:IsDescendantOf(ancestor: Instance): boolean', documentation: 'Returns true if this Instance is a descendant of ancestor.' },
  { label: 'IsAncestorOf', kind: 'method', signature: 'Instance:IsAncestorOf(descendant: Instance): boolean', documentation: 'Returns true if this Instance is an ancestor of descendant.' },
  { label: 'GetFullName', kind: 'method', signature: 'Instance:GetFullName(): string', documentation: 'Returns the dot-delimited hierarchy path of this Instance.' },
  { label: 'GetAttribute', kind: 'method', signature: 'Instance:GetAttribute(attribute: string): any', documentation: 'Returns the value assigned to the given attribute, or nil.' },
  { label: 'SetAttribute', kind: 'method', signature: 'Instance:SetAttribute(attribute: string, value: any): ()', documentation: 'Sets or clears (when nil) an attribute on this Instance.' },
  { label: 'GetAttributes', kind: 'method', signature: 'Instance:GetAttributes(): {[string]: any}', documentation: 'Returns a dictionary of all attributes on this Instance.' },
  { label: 'GetAttributeChangedSignal', kind: 'method', signature: 'Instance:GetAttributeChangedSignal(attribute: string): RBXScriptSignal', documentation: 'Returns a signal that fires when the named attribute changes.' },
  { label: 'GetPropertyChangedSignal', kind: 'method', signature: 'Instance:GetPropertyChangedSignal(property: string): RBXScriptSignal', documentation: 'Returns a signal that fires when the named property changes.' },
  { label: 'AddTag', kind: 'method', signature: 'Instance:AddTag(tag: string): ()', documentation: 'Applies a CollectionService tag to this Instance.' },
  { label: 'RemoveTag', kind: 'method', signature: 'Instance:RemoveTag(tag: string): ()', documentation: 'Removes a CollectionService tag from this Instance.' },
  { label: 'HasTag', kind: 'method', signature: 'Instance:HasTag(tag: string): boolean', documentation: 'Returns true if this Instance has the given tag.' },
  { label: 'GetTags', kind: 'method', signature: 'Instance:GetTags(): {string}', documentation: 'Returns an array of all CollectionService tags on this Instance.' },
  { label: 'Connect', kind: 'method', signature: 'RBXScriptSignal:Connect(func: (...any) -> ()): RBXScriptConnection', documentation: 'Connects a callback function to fire whenever the signal fires.' },
  { label: 'ConnectParallel', kind: 'method', signature: 'RBXScriptSignal:ConnectParallel(func: (...any) -> ()): RBXScriptConnection', documentation: 'Connects a callback to run in parallel inside an Actor.' },
  { label: 'Once', kind: 'method', signature: 'RBXScriptSignal:Once(func: (...any) -> ()): RBXScriptConnection', documentation: 'Connects a callback that automatically disconnects after firing once.' },
  { label: 'Wait', kind: 'method', signature: 'RBXScriptSignal:Wait(): ...any', documentation: 'Yields the current thread until the signal fires and returns its arguments.' },
  { label: 'Disconnect', kind: 'method', signature: 'RBXScriptConnection:Disconnect(): ()', documentation: 'Disconnects the listener from its RBXScriptSignal.' },
  { label: 'FireServer', kind: 'method', signature: 'RemoteEvent:FireServer(...: any): ()', documentation: 'Fires the RemoteEvent from client to server.' },
  { label: 'FireClient', kind: 'method', signature: 'RemoteEvent:FireClient(player: Player, ...: any): ()', documentation: 'Fires the RemoteEvent from server to a single client.' },
  { label: 'FireAllClients', kind: 'method', signature: 'RemoteEvent:FireAllClients(...: any): ()', documentation: 'Fires the RemoteEvent from server to all connected clients.' },
  { label: 'InvokeServer', kind: 'method', signature: 'RemoteFunction:InvokeServer(...: any): ...any', documentation: 'Invokes the server callback and yields for its return values.' },
  { label: 'Create', kind: 'method', signature: 'TweenService:Create(instance: Instance, tweenInfo: TweenInfo, propertyTable: {[string]: any}): Tween', documentation: 'Creates a Tween interpolating properties on instance.' },
  { label: 'Play', kind: 'method', signature: 'Tween:Play(): ()', documentation: 'Starts playback of a Tween, Sound, or AnimationTrack.' },
  { label: 'Cancel', kind: 'method', signature: 'Tween:Cancel(): ()', documentation: 'Stops playback and resets Tween state.' },
  { label: 'Raycast', kind: 'method', signature: 'WorldRoot:Raycast(origin: Vector3, direction: Vector3, raycastParams?: RaycastParams): RaycastResult?', documentation: 'Casts a ray and returns the first hit RaycastResult, or nil.' },
  { label: 'PivotTo', kind: 'method', signature: 'PVInstance:PivotTo(targetCFrame: CFrame): ()', documentation: 'Moves a Model or BasePart so its pivot aligns with targetCFrame.' },
  { label: 'GetPivot', kind: 'method', signature: 'PVInstance:GetPivot(): CFrame', documentation: 'Returns the current world-space pivot CFrame.' },
  { label: 'GetBoundingBox', kind: 'method', signature: 'Model:GetBoundingBox(): (CFrame, Vector3)', documentation: 'Returns the orientation CFrame and size of the Model bounding box.' },
  { label: 'ScaleTo', kind: 'method', signature: 'Model:ScaleTo(newScaleFactor: number): ()', documentation: 'Uniformly scales a Model and its descendants to newScaleFactor.' },
  { label: 'GetScale', kind: 'method', signature: 'Model:GetScale(): number', documentation: 'Returns the current uniform scale factor of the Model.' },
  { label: 'ApplyImpulse', kind: 'method', signature: 'BasePart:ApplyImpulse(impulse: Vector3): ()', documentation: 'Applies an instantaneous linear impulse to the assembly at its center of mass.' },
  { label: 'ApplyImpulseAtPosition', kind: 'method', signature: 'BasePart:ApplyImpulseAtPosition(impulse: Vector3, position: Vector3): ()', documentation: 'Applies an instantaneous impulse at world position, inducing linear and angular motion.' },
  { label: 'ApplyAngularImpulse', kind: 'method', signature: 'BasePart:ApplyAngularImpulse(impulse: Vector3): ()', documentation: 'Applies an instantaneous angular impulse to the assembly.' },
  { label: 'GetMass', kind: 'method', signature: 'BasePart:GetMass(): number', documentation: 'Returns the mass of this BasePart in Roblox mass units.' },
  { label: 'SetNetworkOwner', kind: 'method', signature: 'BasePart:SetNetworkOwner(player: Player?): ()', documentation: 'Assigns physics network ownership of the assembly to player (or server when nil).' },
  { label: 'GetNetworkOwner', kind: 'method', signature: 'BasePart:GetNetworkOwner(): Player?', documentation: 'Returns the Player currently owning physics simulation for this assembly, or nil for server.' },
];

const INSTANCE_PROPERTIES: readonly MemberEntry[] = [
  { label: 'Name', kind: 'property', signature: 'Instance.Name: string', documentation: 'Non-unique identifier of the Instance.' },
  { label: 'Parent', kind: 'property', signature: 'Instance.Parent: Instance?', documentation: 'Hierarchical parent of the Instance.' },
  { label: 'ClassName', kind: 'property', signature: 'Instance.ClassName: string', documentation: 'Read-only Roblox class name of the Instance.' },
  { label: 'Archivable', kind: 'property', signature: 'Instance.Archivable: boolean', documentation: 'Whether this Instance is included when saving or cloning.' },
  { label: 'Position', kind: 'property', signature: 'BasePart.Position: Vector3', documentation: 'World-space position of the BasePart center.' },
  { label: 'Orientation', kind: 'property', signature: 'BasePart.Orientation: Vector3', documentation: 'Euler rotation angles in degrees (YXZ order).' },
  { label: 'Size', kind: 'property', signature: 'BasePart.Size: Vector3', documentation: 'Dimensions of the BasePart in studs.' },
  { label: 'CFrame', kind: 'property', signature: 'BasePart.CFrame: CFrame', documentation: 'World-space coordinate frame (position and orientation).' },
  { label: 'Color', kind: 'property', signature: 'BasePart.Color: Color3', documentation: 'Surface Color3 of the BasePart.' },
  { label: 'BrickColor', kind: 'property', signature: 'BasePart.BrickColor: BrickColor', documentation: 'Legacy palette color of the BasePart.' },
  { label: 'Material', kind: 'property', signature: 'BasePart.Material: Enum.Material', documentation: 'Surface material of the BasePart.' },
  { label: 'MaterialVariant', kind: 'property', signature: 'BasePart.MaterialVariant: string', documentation: 'Name of a custom MaterialVariant applied to this BasePart.' },
  { label: 'Transparency', kind: 'property', signature: 'BasePart.Transparency: number', documentation: 'Opacity of the BasePart in [0, 1].' },
  { label: 'Reflectance', kind: 'property', signature: 'BasePart.Reflectance: number', documentation: 'Skybox reflectance of the BasePart in [0, 1].' },
  { label: 'Anchored', kind: 'property', signature: 'BasePart.Anchored: boolean', documentation: 'Whether physics simulation is disabled for this BasePart.' },
  { label: 'CanCollide', kind: 'property', signature: 'BasePart.CanCollide: boolean', documentation: 'Whether this BasePart collides with other BaseParts.' },
  { label: 'CanTouch', kind: 'property', signature: 'BasePart.CanTouch: boolean', documentation: 'Whether this BasePart triggers Touched/TouchEnded events.' },
  { label: 'CanQuery', kind: 'property', signature: 'BasePart.CanQuery: boolean', documentation: 'Whether spatial queries (Raycast, Overlap) consider this BasePart.' },
  { label: 'CastShadow', kind: 'property', signature: 'BasePart.CastShadow: boolean', documentation: 'Whether this BasePart casts shadows.' },
  { label: 'Massless', kind: 'property', signature: 'BasePart.Massless: boolean', documentation: 'Whether this BasePart contributes mass to its assembly.' },
  { label: 'Locked', kind: 'property', signature: 'BasePart.Locked: boolean', documentation: 'Whether the BasePart is locked from Studio viewport selection.' },
  { label: 'PivotOffset', kind: 'property', signature: 'BasePart.PivotOffset: CFrame', documentation: 'Local CFrame offset of the part pivot relative to its center.' },
  { label: 'Mass', kind: 'property', signature: 'BasePart.Mass: number', documentation: 'Read-only mass of the BasePart computed from volume and material density.' },
  { label: 'Shape', kind: 'property', signature: 'Part.Shape: Enum.PartType', documentation: 'Geometric shape of a Part (Block, Ball, Cylinder, Wedge, CornerWedge).' },
  { label: 'CollisionGroup', kind: 'property', signature: 'BasePart.CollisionGroup: string', documentation: 'Collision group name used by PhysicsService.' },
  { label: 'RootPriority', kind: 'property', signature: 'BasePart.RootPriority: number', documentation: 'Assembly root selection priority in [-127, 127].' },
  { label: 'TopSurface', kind: 'property', signature: 'BasePart.TopSurface: Enum.SurfaceType', documentation: 'Legacy surface type on the top face of the BasePart.' },
  { label: 'BottomSurface', kind: 'property', signature: 'BasePart.BottomSurface: Enum.SurfaceType', documentation: 'Legacy surface type on the bottom face of the BasePart.' },
  { label: 'FrontSurface', kind: 'property', signature: 'BasePart.FrontSurface: Enum.SurfaceType', documentation: 'Legacy surface type on the front face of the BasePart.' },
  { label: 'BackSurface', kind: 'property', signature: 'BasePart.BackSurface: Enum.SurfaceType', documentation: 'Legacy surface type on the back face of the BasePart.' },
  { label: 'LeftSurface', kind: 'property', signature: 'BasePart.LeftSurface: Enum.SurfaceType', documentation: 'Legacy surface type on the left face of the BasePart.' },
  { label: 'RightSurface', kind: 'property', signature: 'BasePart.RightSurface: Enum.SurfaceType', documentation: 'Legacy surface type on the right face of the BasePart.' },
  { label: 'AssemblyLinearVelocity', kind: 'property', signature: 'BasePart.AssemblyLinearVelocity: Vector3', documentation: 'Linear velocity of the BasePart assembly in studs/s.' },
  { label: 'AssemblyAngularVelocity', kind: 'property', signature: 'BasePart.AssemblyAngularVelocity: Vector3', documentation: 'Angular velocity of the BasePart assembly in rad/s.' },
  { label: 'PrimaryPart', kind: 'property', signature: 'Model.PrimaryPart: BasePart?', documentation: 'Reference BasePart used as the Model pivot.' },
  { label: 'Visible', kind: 'property', signature: 'GuiObject.Visible: boolean', documentation: 'Whether the GuiObject and its descendants are rendered.' },
  { label: 'Text', kind: 'property', signature: 'TextLabel.Text: string', documentation: 'Displayed string content of a text GUI object.' },
  { label: 'BackgroundColor3', kind: 'property', signature: 'GuiObject.BackgroundColor3: Color3', documentation: 'Background fill color of a GuiObject.' },
  { label: 'BackgroundTransparency', kind: 'property', signature: 'GuiObject.BackgroundTransparency: number', documentation: 'Background transparency of a GuiObject in [0, 1].' },
  { label: 'TextColor3', kind: 'property', signature: 'TextLabel.TextColor3: Color3', documentation: 'Color of rendered text.' },
  { label: 'Value', kind: 'property', signature: 'ValueBase.Value: any', documentation: 'Stored value of a ValueBase instance.' },
  { label: 'Enabled', kind: 'property', signature: 'Script.Enabled: boolean', documentation: 'Whether the script, GUI, or effect is active.' },
  { label: 'LocalPlayer', kind: 'property', signature: 'Players.LocalPlayer: Player?', documentation: 'The Player running this LocalScript.' },
  { label: 'CurrentCamera', kind: 'property', signature: 'Workspace.CurrentCamera: Camera?', documentation: 'The active Camera rendering Workspace.' },
  { label: 'Changed', kind: 'property', signature: 'Instance.Changed: RBXScriptSignal', documentation: 'Fires whenever a property of the Instance changes.' },
  { label: 'ChildAdded', kind: 'property', signature: 'Instance.ChildAdded: RBXScriptSignal', documentation: 'Fires when a child is parented to this Instance.' },
  { label: 'ChildRemoved', kind: 'property', signature: 'Instance.ChildRemoved: RBXScriptSignal', documentation: 'Fires when a child is removed from this Instance.' },
  { label: 'Destroying', kind: 'property', signature: 'Instance.Destroying: RBXScriptSignal', documentation: 'Fires immediately before this Instance is destroyed.' },
  { label: 'Touched', kind: 'property', signature: 'BasePart.Touched: RBXScriptSignal', documentation: 'Fires when another BasePart touches this BasePart.' },
  { label: 'TouchEnded', kind: 'property', signature: 'BasePart.TouchEnded: RBXScriptSignal', documentation: 'Fires when another BasePart stops touching this BasePart.' },
  { label: 'Heartbeat', kind: 'property', signature: 'RunService.Heartbeat: RBXScriptSignal', documentation: 'Fires every frame after physics simulation.' },
  { label: 'RenderStepped', kind: 'property', signature: 'RunService.RenderStepped: RBXScriptSignal', documentation: 'Fires every frame prior to rendering (client only).' },
  { label: 'Stepped', kind: 'property', signature: 'RunService.Stepped: RBXScriptSignal', documentation: 'Fires every frame prior to physics simulation.' },
  { label: 'PlayerAdded', kind: 'property', signature: 'Players.PlayerAdded: RBXScriptSignal', documentation: 'Fires when a Player joins the experience.' },
  { label: 'PlayerRemoving', kind: 'property', signature: 'Players.PlayerRemoving: RBXScriptSignal', documentation: 'Fires immediately before a Player leaves the experience.' },
  { label: 'CharacterAdded', kind: 'property', signature: 'Player.CharacterAdded: RBXScriptSignal', documentation: 'Fires when the Player character model spawns.' },
  { label: 'OnServerEvent', kind: 'property', signature: 'RemoteEvent.OnServerEvent: RBXScriptSignal', documentation: 'Fires on the server when a client calls FireServer.' },
  { label: 'OnClientEvent', kind: 'property', signature: 'RemoteEvent.OnClientEvent: RBXScriptSignal', documentation: 'Fires on the client when the server calls FireClient/FireAllClients.' },
  { label: 'Activated', kind: 'property', signature: 'GuiButton.Activated: RBXScriptSignal', documentation: 'Fires when the user activates the button.' },
  { label: 'MouseButton1Click', kind: 'property', signature: 'GuiButton.MouseButton1Click: RBXScriptSignal', documentation: 'Fires when the user clicks the button with the primary mouse button.' },
  { label: 'Volume', kind: 'property', signature: 'AudioPlayer.Volume: number', documentation: 'Linear gain multiplier applied to audio output.' },
  { label: 'Looping', kind: 'property', signature: 'AudioPlayer.Looping: boolean', documentation: 'Whether audio playback repeats automatically upon reaching the end.' },
  { label: 'TimePosition', kind: 'property', signature: 'AudioPlayer.TimePosition: number', documentation: 'Current playback cursor position in seconds.' },
  { label: 'TimeLength', kind: 'property', signature: 'AudioPlayer.TimeLength: number', documentation: 'Total duration of the loaded audio asset in seconds.' },
  { label: 'Selector', kind: 'property', signature: 'StyleRule.Selector: string', documentation: 'CSS-like selector matching GuiObjects for this StyleRule.' },
  { label: 'Priority', kind: 'property', signature: 'StyleRule.Priority: number', documentation: 'Precedence order applied when multiple StyleRules match.' },
  { label: 'SourceInstance', kind: 'property', signature: 'Wire.SourceInstance: Instance?', documentation: 'Audio graph producer instance connected to this Wire.' },
  { label: 'TargetInstance', kind: 'property', signature: 'Wire.TargetInstance: Instance?', documentation: 'Audio graph consumer instance connected to this Wire.' },
  { label: 'BaseMaterial', kind: 'property', signature: 'MaterialVariant.BaseMaterial: Enum.Material', documentation: 'Built-in Enum.Material overridden or extended by this MaterialVariant.' },
  { label: 'StudsPerTile', kind: 'property', signature: 'MaterialVariant.StudsPerTile: number', documentation: 'Texture tiling size in studs for this MaterialVariant.' },
  { label: 'Ended', kind: 'property', signature: 'AudioPlayer.Ended: RBXScriptSignal', documentation: 'Fires when playback reaches the end of the audio asset.' },
  { label: 'WiringChanged', kind: 'property', signature: 'AudioPlayer.WiringChanged: RBXScriptSignal', documentation: 'Fires when a Wire is connected to or disconnected from this audio node.' },
];

const ENUM_ITEMS: Readonly<Record<string, readonly string[]>> = {
  Material: [
    'Plastic', 'SmoothPlastic', 'Neon', 'Wood', 'WoodPlanks', 'Marble', 'Slate', 'Concrete',
    'Granite', 'Brick', 'Pebble', 'Cobblestone', 'Rock', 'Sandstone', 'Basalt', 'CrackedLava',
    'Limestone', 'Pavement', 'Metal', 'CorrodedMetal', 'DiamondPlate', 'Foil', 'Glass', 'Ice',
    'Glacier', 'Snow', 'Sand', 'Mud', 'Ground', 'Grass', 'LeafyGrass', 'Salt', 'Asphalt',
    'Fabric', 'ForceField', 'Water', 'Air', 'Cardboard', 'Carpet', 'CeramicTiles', 'ClayRoofTiles',
    'Leather', 'Plaster', 'RoofShingles', 'Rubber',
  ],
  PartType: ['Ball', 'Block', 'Cylinder', 'Wedge', 'CornerWedge', 'Capsule'],
  EasingStyle: ['Linear', 'Sine', 'Back', 'Quad', 'Quart', 'Quint', 'Bounce', 'Elastic', 'Exponential', 'Circular', 'Cubic'],
  EasingDirection: ['In', 'Out', 'InOut'],
  NormalId: ['Right', 'Top', 'Back', 'Left', 'Bottom', 'Front'],
  Axis: ['X', 'Y', 'Z'],
  UserInputType: [
    'MouseButton1', 'MouseButton2', 'MouseButton3', 'MouseWheel', 'MouseMovement',
    'Touch', 'Keyboard', 'Focus', 'Accelerometer', 'Gyro', 'Gamepad1', 'Gamepad2', 'TextInput', 'None',
  ],
  KeyCode: [
    'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M',
    'N', 'O', 'P', 'Q', 'R', 'S', 'T', 'U', 'V', 'W', 'X', 'Y', 'Z',
    'Zero', 'One', 'Two', 'Three', 'Four', 'Five', 'Six', 'Seven', 'Eight', 'Nine',
    'Space', 'Return', 'Escape', 'Tab', 'Backspace', 'Delete',
    'LeftShift', 'RightShift', 'LeftControl', 'RightControl', 'LeftAlt', 'RightAlt',
    'Up', 'Down', 'Left', 'Right', 'F1', 'F2', 'F3', 'F4', 'F5', 'F6', 'F7', 'F8', 'F9', 'F10', 'F11', 'F12',
    'ButtonA', 'ButtonB', 'ButtonX', 'ButtonY', 'ButtonL1', 'ButtonR1', 'ButtonL2', 'ButtonR2',
  ],
  Font: [
    'Legacy', 'Arial', 'ArialBold', 'SourceSans', 'SourceSansBold', 'SourceSansLight', 'SourceSansItalic',
    'SourceSansSemibold', 'Gotham', 'GothamMedium', 'GothamBold', 'GothamBlack', 'BuilderSans',
    'BuilderSansMedium', 'BuilderSansBold', 'BuilderSansExtraBold', 'Code', 'Roboto', 'RobotoMono',
    'FredokaOne', 'Merriweather', 'Montserrat', 'Nunito', 'Oswald', 'Ubuntu',
  ],
  HumanoidStateType: [
    'FallingDown', 'Ragdoll', 'GettingUp', 'Jumping', 'Swimming', 'Freefall', 'Flying',
    'Landed', 'Running', 'RunningNoPhysics', 'StrafingNoPhysics', 'Climbing', 'Seated',
    'PlatformStanding', 'Dead', 'Physics', 'None',
  ],
  RaycastFilterType: ['Exclude', 'Include'],
  SortOrder: ['Name', 'Custom', 'LayoutOrder'],
  FillDirection: ['Horizontal', 'Vertical'],
  HorizontalAlignment: ['Center', 'Left', 'Right'],
  VerticalAlignment: ['Center', 'Top', 'Bottom'],
  ScaleType: ['Stretch', 'Slice', 'Tile', 'Fit', 'Crop'],
  TextXAlignment: ['Left', 'Right', 'Center'],
  TextYAlignment: ['Top', 'Center', 'Bottom'],
  AutomaticSize: ['None', 'X', 'Y', 'XY'],
  ZIndexBehavior: ['Global', 'Sibling'],
  CameraType: ['Fixed', 'Attach', 'Watch', 'Track', 'Follow', 'Custom', 'Scriptable', 'Orbital'],
  CollisionFidelity: ['Default', 'Hull', 'Box', 'PreciseConvexDecomposition'],
  RenderFidelity: ['Automatic', 'Precise', 'Performance'],
  RunContext: ['Legacy', 'Server', 'Client', 'Plugin'],
  Technology: ['Legacy', 'Voxel', 'Compatibility', 'ShadowMap', 'Future', 'Unified'],
  HighlightDepthMode: ['AlwaysOnTop', 'Occluded'],
  PlaybackState: ['Begin', 'Delayed', 'Playing', 'Paused', 'Completed', 'Cancelled'],
  AnimationPriority: ['Core', 'Idle', 'Movement', 'Action', 'Action2', 'Action3', 'Action4'],
  SurfaceType: ['Smooth', 'Glue', 'Weld', 'Studs', 'Inlet', 'Universal', 'Hinge', 'Motor', 'SteppingMotor', 'SmoothNoOutlines'],
  MaterialPattern: ['Regular', 'Organic'],
  AudioFilterType: [
    'Peak', 'LowShelf', 'HighShelf', 'Lowpass12dB', 'Lowpass24dB', 'Lowpass48dB',
    'Highpass12dB', 'Highpass24dB', 'Highpass48dB', 'Bandpass', 'Notch', 'Lowpass6dB',
  ],
  AudioWindowSize: ['Small', 'Medium', 'Large'],
  FontWeight: ['Thin', 'ExtraLight', 'Light', 'Regular', 'Medium', 'SemiBold', 'Bold', 'ExtraBold', 'Heavy'],
  FontStyle: ['Normal', 'Italic'],
  UserInputState: ['Begin', 'Change', 'End', 'Cancel', 'None'],
  ContextActionResult: ['Sink', 'Pass'],
  InitialDockState: ['Right', 'Left', 'Bottom', 'Top', 'Float'],
  ReverbType: [
    'NoReverb', 'GenericReverb', 'PaddedCell', 'Room', 'Bathroom', 'LivingRoom',
    'StoneRoom', 'Auditorium', 'ConcertHall', 'Cave', 'Arena', 'Hangar',
    'Hallway', 'Forest', 'City', 'Mountains', 'Plain', 'SewerPipe', 'UnderWater',
  ],
  RibbonTool: ['Select', 'Move', 'Rotate', 'Scale', 'ColorPicker', 'MaterialPicker', 'None'],
  FinishRecordingOperation: ['Cancel', 'Commit', 'Append'],
  PathStatus: ['Success', 'NoPath', 'ClosestNoPath', 'ClosestOutOfRange', 'FailStartNotEmpty', 'FailFinishNotEmpty'],
  MessageType: ['MessageOutput', 'MessageInfo', 'MessageWarning', 'MessageError'],
  ImageCombineType: ['BlendSourceOver', 'Overwrite', 'Add', 'Multiply', 'AlphaBlend'],
  ModifierKey: ['Shift', 'Ctrl', 'Alt', 'Meta'],
  LightingStyle: ['Realistic', 'Soft'],
  HumanoidRigType: ['R6', 'R15'],
  JointCreationMode: ['All', 'Surface', 'None'],
  PreferredInput: ['KeyboardAndMouse', 'Gamepad', 'Touch'],
  DisplaySize: ['Small', 'Medium', 'Large'],
  PreferredTextSize: ['Medium', 'Large', 'Larger', 'Largest'],
  AudioChannelLayout: ['Mono', 'Stereo', 'Quad', 'Surround_5', 'Surround_5_1', 'Surround_7_1', 'Surround_7_1_4'],
  DraggerCoordinateSpace: ['Object', 'World'],
  DraggerMovementMode: ['Geometric', 'Physical'],
  AssetFetchStatus: ['Success', 'Failure', 'None', 'Loading', 'TimedOut'],
  TextFilterContext: ['PublicChat', 'PrivateChat'],
  AudioApiRollout: ['Automatic', 'Disabled', 'Enabled'],
  CoreGuiType: ['PlayerList', 'Health', 'Backpack', 'Chat', 'EmotesMenu', 'SelfView', 'Captures', 'All'],
  AnalyticsEconomyFlowType: ['Sink', 'Source'],
  DragDetectorDragStyle: [
    'TranslateLine', 'TranslatePlane', 'TranslatePlaneOrLine', 'TranslateLineOrPlane',
    'TranslateViewPlane', 'RotateAxis', 'RotateTrackball', 'Scriptable', 'BestForDevice',
  ],
  DragDetectorResponseStyle: ['Geometric', 'Physical', 'Custom'],
  TonemapperPreset: ['Default', 'Retro'],
  ParticleOrientation: ['FacingCamera', 'FacingCameraWorldUp', 'VelocityParallel', 'VelocityPerpendicular'],
  AlphaMode: ['Overlay', 'Transparency', 'TintMask'],
  ApplyStrokeMode: ['Contextual', 'Border'],
  LineJoinMode: ['Round', 'Bevel', 'Miter'],
  UIFlexMode: ['None', 'Grow', 'Shrink', 'Fill', 'Custom'],
  IKControlType: ['Transform', 'Position', 'Rotation', 'LookAt'],
  ActuatorType: ['None', 'Motor', 'Servo'],
  RigType: ['R6', 'R15'],
  HttpContentType: ['ApplicationJson', 'ApplicationXml', 'ApplicationUrlEncoded', 'TextPlain', 'TextXml'],
  CreatorType: ['User', 'Group'],
  ThumbnailType: ['HeadShot', 'AvatarBust', 'AvatarThumbnail'],
  ThumbnailSize: ['Size48x48', 'Size60x60', 'Size100x100', 'Size150x150', 'Size180x180', 'Size352x352', 'Size420x420'],
  ScreenInsets: ['None', 'DeviceSafeInsets', 'CoreUISafeInsets', 'TopbarSafeInsets'],
  AspectType: ['FitWithinMaxSize', 'ScaleWithParentSize'],
  DominantAxis: ['Width', 'Height'],
  PromptCreateAvatarResult: ['Success', 'PermissionDenied', 'Timeout', 'UploadFailed', 'InvalidUser', 'PurchaseFailure', 'UnknownFailure'],
  FormFactor: ['Symmetric', 'Brick', 'Plate', 'Custom'],
  ButtonStyle: ['Custom', 'RobloxButtonDefault', 'RobloxButton', 'RobloxRoundButton', 'RobloxRoundDefaultButton', 'RobloxRoundDropdownButton'],
  MouseBehavior: ['Default', 'LockCenter', 'LockCurrentPosition'],
  ConnectionError: ['OK', 'Unknown', 'DisconnectErrors', 'DisconnectConnectionLost', 'DisconnectDuplicateTicket', 'DisconnectLuaKick', 'DisconnectTimeout'],
  Platform: ['Windows', 'OSX', 'IOS', 'Android', 'XBoxOne', 'PS4', 'Linux', 'UWP', 'None'],
  RollOffMode: ['Inverse', 'Linear', 'LinearSquare', 'InverseTapered'],
  MeshType: ['Head', 'Torso', 'Wedge', 'Sphere', 'Cylinder', 'FileMesh', 'Brick'],
  BinType: ['Script', 'GameTool', 'Grab', 'Clone', 'Hammer'],
  GearType: ['MeleeWeapons', 'RangedWeapons', 'Explosives', 'PowerUps', 'NavigationEnhancers', 'MusicalInstruments', 'SocialItems', 'BuildingTools', 'Transport'],
  Genre: ['All', 'TownAndCity', 'Fantasy', 'SciFi', 'Ninja', 'Scary', 'Pirate', 'Adventure', 'Sports', 'Funny', 'WildWest', 'War', 'SkatePark', 'Tutorial'],
  AccessModifierType: ['Allow', 'Deny'],
  ProximityPromptStyle: ['Default', 'Custom'],
  ProximityPromptExclusivity: ['OnePerButton', 'OneGlobally', 'AlwaysShow'],
  DragDetectorPermissionPolicy: ['Nobody', 'Everybody', 'Scriptable'],
};

const SERVICE_MEMBERS: Readonly<Record<string, readonly MemberEntry[]>> = {
  DataModel: [
    { label: 'GetService', kind: 'method', signature: 'DataModel:GetService(className: string): Service', documentation: 'Returns the singleton service matching className, creating it if needed.' },
    { label: 'FindService', kind: 'method', signature: 'DataModel:FindService(className: string): Service?', documentation: 'Returns the singleton service matching className if it already exists, or nil.' },
    { label: 'BindToClose', kind: 'method', signature: 'DataModel:BindToClose(callback: () -> ()): ()', documentation: 'Registers a callback to run on the server before shutdown (up to 30s).' },
    { label: 'IsLoaded', kind: 'method', signature: 'DataModel:IsLoaded(): boolean', documentation: 'Returns true if the initial place snapshot has finished replicating to the client.' },
    { label: 'PlaceId', kind: 'property', signature: 'DataModel.PlaceId: number', documentation: 'Asset ID of the current place.' },
    { label: 'GameId', kind: 'property', signature: 'DataModel.GameId: number', documentation: 'Universe ID of the current experience.' },
    { label: 'JobId', kind: 'property', signature: 'DataModel.JobId: string', documentation: 'Unique GUID identifying the running server instance.' },
    { label: 'CreatorId', kind: 'property', signature: 'DataModel.CreatorId: number', documentation: 'UserId or GroupId of the experience creator.' },
    { label: 'CreatorType', kind: 'property', signature: 'DataModel.CreatorType: Enum.CreatorType', documentation: 'Whether the experience is owned by a User or a Group.' },
    { label: 'PlaceVersion', kind: 'property', signature: 'DataModel.PlaceVersion: number', documentation: 'Version number of the published place.' },
    { label: 'Loaded', kind: 'property', signature: 'DataModel.Loaded: RBXScriptSignal', documentation: 'Fires on the client once the initial place snapshot has finished loading.' },
  ],
  Players: [
    { label: 'GetPlayers', kind: 'method', signature: 'Players:GetPlayers(): {Player}', documentation: 'Returns an array of all currently connected Player instances.' },
    { label: 'GetPlayerFromCharacter', kind: 'method', signature: 'Players:GetPlayerFromCharacter(character: Model): Player?', documentation: 'Returns the Player associated with the given character Model, or nil.' },
    { label: 'GetPlayerByUserId', kind: 'method', signature: 'Players:GetPlayerByUserId(userId: number): Player?', documentation: 'Returns the Player with the given UserId if present in the server.' },
    { label: 'GetUserIdFromNameAsync', kind: 'method', signature: 'Players:GetUserIdFromNameAsync(userName: string): number', documentation: 'Queries the UserId for a Roblox username.' },
    { label: 'GetNameFromUserIdAsync', kind: 'method', signature: 'Players:GetNameFromUserIdAsync(userId: number): string', documentation: 'Queries the username for a Roblox UserId.' },
    { label: 'GetUserThumbnailAsync', kind: 'method', signature: 'Players:GetUserThumbnailAsync(userId: number, thumbnailType: Enum.ThumbnailType, thumbnailSize: Enum.ThumbnailSize): (string, boolean)', documentation: 'Returns a content URL and readiness flag for a player avatar thumbnail.' },
    { label: 'LocalPlayer', kind: 'property', signature: 'Players.LocalPlayer: Player?', documentation: 'The Player running this LocalScript (nil on server).' },
    { label: 'MaxPlayers', kind: 'property', signature: 'Players.MaxPlayers: number', documentation: 'Maximum number of players allowed in the server.' },
    { label: 'PlayerAdded', kind: 'property', signature: 'Players.PlayerAdded: RBXScriptSignal', documentation: 'Fires when a Player joins the experience.' },
    { label: 'PlayerRemoving', kind: 'property', signature: 'Players.PlayerRemoving: RBXScriptSignal', documentation: 'Fires immediately before a Player leaves the experience.' },
  ],
  Workspace: [
    { label: 'Raycast', kind: 'method', signature: 'Workspace:Raycast(origin: Vector3, direction: Vector3, raycastParams?: RaycastParams): RaycastResult?', documentation: 'Casts a ray and returns the first hit RaycastResult, or nil.' },
    { label: 'Blockcast', kind: 'method', signature: 'Workspace:Blockcast(cframe: CFrame, size: Vector3, direction: Vector3, params?: RaycastParams): RaycastResult?', documentation: 'Casts an oriented box along direction and returns the first hit.' },
    { label: 'Spherecast', kind: 'method', signature: 'Workspace:Spherecast(position: Vector3, radius: number, direction: Vector3, params?: RaycastParams): RaycastResult?', documentation: 'Casts a sphere along direction and returns the first hit.' },
    { label: 'GetPartBoundsInBox', kind: 'method', signature: 'Workspace:GetPartBoundsInBox(cframe: CFrame, size: Vector3, overlapParams?: OverlapParams): {BasePart}', documentation: 'Returns all BaseParts overlapping the oriented bounding box.' },
    { label: 'GetPartBoundsInRadius', kind: 'method', signature: 'Workspace:GetPartBoundsInRadius(position: Vector3, radius: number, overlapParams?: OverlapParams): {BasePart}', documentation: 'Returns all BaseParts overlapping the sphere at position.' },
    { label: 'GetPartsInPart', kind: 'method', signature: 'Workspace:GetPartsInPart(part: BasePart, overlapParams?: OverlapParams): {BasePart}', documentation: 'Returns all BaseParts intersecting the geometry of part.' },
    { label: 'GetServerTimeNow', kind: 'method', signature: 'Workspace:GetServerTimeNow(): number', documentation: 'Returns synchronized server Unix timestamp in seconds.' },
    { label: 'CurrentCamera', kind: 'property', signature: 'Workspace.CurrentCamera: Camera?', documentation: 'The active Camera rendering Workspace.' },
    { label: 'Gravity', kind: 'property', signature: 'Workspace.Gravity: number', documentation: 'Gravitational acceleration in studs/s^2 (default 196.2).' },
    { label: 'Terrain', kind: 'property', signature: 'Workspace.Terrain: Terrain', documentation: 'Voxel Terrain object in Workspace.' },
    { label: 'DistributedGameTime', kind: 'property', signature: 'Workspace.DistributedGameTime: number', documentation: 'Elapsed simulation time in seconds.' },
    { label: 'FallenPartsDestroyHeight', kind: 'property', signature: 'Workspace.FallenPartsDestroyHeight: number', documentation: 'Y-coordinate threshold below which falling BaseParts are destroyed (default -500).' },
    { label: 'GlobalWind', kind: 'property', signature: 'Workspace.GlobalWind: Vector3', documentation: 'Global wind velocity vector in studs/s affecting particles, grass, and clouds.' },
  ],
  RunService: [
    { label: 'IsServer', kind: 'method', signature: 'RunService:IsServer(): boolean', documentation: 'Returns true if the current environment is the server.' },
    { label: 'IsClient', kind: 'method', signature: 'RunService:IsClient(): boolean', documentation: 'Returns true if the current environment is a client.' },
    { label: 'IsStudio', kind: 'method', signature: 'RunService:IsStudio(): boolean', documentation: 'Returns true if running inside Roblox Studio.' },
    { label: 'IsRunning', kind: 'method', signature: 'RunService:IsRunning(): boolean', documentation: 'Returns true if the simulation is actively running.' },
    { label: 'BindToRenderStep', kind: 'method', signature: 'RunService:BindToRenderStep(name: string, priority: number, fn: (deltaTime: number) -> ()): ()', documentation: 'Binds a callback to run every frame before rendering at the given priority.' },
    { label: 'UnbindFromRenderStep', kind: 'method', signature: 'RunService:UnbindFromRenderStep(name: string): ()', documentation: 'Removes a callback previously bound with BindToRenderStep.' },
    { label: 'Heartbeat', kind: 'property', signature: 'RunService.Heartbeat: RBXScriptSignal', documentation: 'Fires every frame after physics simulation with deltaTime.' },
    { label: 'RenderStepped', kind: 'property', signature: 'RunService.RenderStepped: RBXScriptSignal', documentation: 'Fires every frame prior to rendering (client only).' },
    { label: 'PreRender', kind: 'property', signature: 'RunService.PreRender: RBXScriptSignal', documentation: 'Fires every frame before rendering (client only).' },
    { label: 'PreAnimation', kind: 'property', signature: 'RunService.PreAnimation: RBXScriptSignal', documentation: 'Fires every frame before animation stepping.' },
    { label: 'PreSimulation', kind: 'property', signature: 'RunService.PreSimulation: RBXScriptSignal', documentation: 'Fires every frame before physics simulation.' },
    { label: 'PostSimulation', kind: 'property', signature: 'RunService.PostSimulation: RBXScriptSignal', documentation: 'Fires every frame after physics simulation.' },
    { label: 'Stepped', kind: 'property', signature: 'RunService.Stepped: RBXScriptSignal', documentation: 'Fires every frame prior to physics simulation.' },
  ],
  UserInputService: [
    { label: 'IsKeyDown', kind: 'method', signature: 'UserInputService:IsKeyDown(keyCode: Enum.KeyCode): boolean', documentation: 'Returns true if the specified keyboard key is currently held.' },
    { label: 'IsMouseButtonPressed', kind: 'method', signature: 'UserInputService:IsMouseButtonPressed(mouseButton: Enum.UserInputType): boolean', documentation: 'Returns true if the specified mouse button is currently pressed.' },
    { label: 'GetMouseLocation', kind: 'method', signature: 'UserInputService:GetMouseLocation(): Vector2', documentation: 'Returns the current 2D viewport pixel coordinates of the mouse.' },
    { label: 'GetMouseDelta', kind: 'method', signature: 'UserInputService:GetMouseDelta(): Vector2', documentation: 'Returns the mouse movement delta since the previous frame.' },
    { label: 'GetKeysPressed', kind: 'method', signature: 'UserInputService:GetKeysPressed(): {InputObject}', documentation: 'Returns an array of InputObjects for all keys currently held.' },
    { label: 'InputBegan', kind: 'property', signature: 'UserInputService.InputBegan: RBXScriptSignal', documentation: 'Fires when the user starts interacting with an input device.' },
    { label: 'InputChanged', kind: 'property', signature: 'UserInputService.InputChanged: RBXScriptSignal', documentation: 'Fires when an active input changes (e.g. mouse move, thumbstick).' },
    { label: 'InputEnded', kind: 'property', signature: 'UserInputService.InputEnded: RBXScriptSignal', documentation: 'Fires when the user stops interacting with an input device.' },
    { label: 'MouseBehavior', kind: 'property', signature: 'UserInputService.MouseBehavior: Enum.MouseBehavior', documentation: 'Controls whether the mouse is free, locked to center, or locked to position.' },
    { label: 'MouseIconEnabled', kind: 'property', signature: 'UserInputService.MouseIconEnabled: boolean', documentation: 'Controls visibility of the mouse cursor.' },
  ],
  TweenService: [
    { label: 'Create', kind: 'method', signature: 'TweenService:Create(instance: Instance, tweenInfo: TweenInfo, propertyTable: {[string]: any}): Tween', documentation: 'Creates a Tween interpolating properties on instance.' },
    { label: 'GetValue', kind: 'method', signature: 'TweenService:GetValue(alpha: number, easingStyle: Enum.EasingStyle, easingDirection: Enum.EasingDirection): number', documentation: 'Evaluates an easing curve at alpha in [0, 1].' },
  ],
  HttpService: [
    { label: 'JSONEncode', kind: 'method', signature: 'HttpService:JSONEncode(input: any): string', documentation: 'Serializes a Luau table or primitive into a JSON string.' },
    { label: 'JSONDecode', kind: 'method', signature: 'HttpService:JSONDecode(input: string): any', documentation: 'Deserializes a JSON string into a Luau value.' },
    { label: 'GenerateGUID', kind: 'method', signature: 'HttpService:GenerateGUID(wrapInCurlyBraces?: boolean): string', documentation: 'Generates a random UUID v4 string.' },
    { label: 'UrlEncode', kind: 'method', signature: 'HttpService:UrlEncode(input: string): string', documentation: 'Percent-encodes a string for safe inclusion in a URL.' },
    { label: 'GetAsync', kind: 'method', signature: 'HttpService:GetAsync(url: string, nocache?: boolean, headers?: {[string]: string}): string', documentation: 'Sends an HTTP GET request and returns the response body.' },
    { label: 'PostAsync', kind: 'method', signature: 'HttpService:PostAsync(url: string, data: string, contentType?: Enum.HttpContentType, compress?: boolean, headers?: {[string]: string}): string', documentation: 'Sends an HTTP POST request and returns the response body.' },
    { label: 'RequestAsync', kind: 'method', signature: 'HttpService:RequestAsync(requestOptions: {[string]: any}): {[string]: any}', documentation: 'Sends a custom HTTP request and returns the full response table.' },
    { label: 'HttpEnabled', kind: 'property', signature: 'HttpService.HttpEnabled: boolean', documentation: 'Whether outgoing HTTP requests are enabled for the experience.' },
  ],
  DataStoreService: [
    { label: 'GetDataStore', kind: 'method', signature: 'DataStoreService:GetDataStore(name: string, scope?: string, options?: DataStoreOptions): DataStore', documentation: 'Returns a DataStore instance for persistent key-value storage.' },
    { label: 'GetOrderedDataStore', kind: 'method', signature: 'DataStoreService:GetOrderedDataStore(name: string, scope?: string): OrderedDataStore', documentation: 'Returns an OrderedDataStore for sorted numeric leaderboards.' },
    { label: 'GetGlobalDataStore', kind: 'method', signature: 'DataStoreService:GetGlobalDataStore(): GlobalDataStore', documentation: 'Returns the default GlobalDataStore for the experience.' },
    { label: 'ListDataStoresAsync', kind: 'method', signature: 'DataStoreService:ListDataStoresAsync(prefix?: string, pageSize?: number, cursor?: string): DataStoreListingPages', documentation: 'Lists DataStores in the experience.' },
  ],
  CollectionService: [
    { label: 'AddTag', kind: 'method', signature: 'CollectionService:AddTag(instance: Instance, tag: string): ()', documentation: 'Applies a tag to an Instance.' },
    { label: 'RemoveTag', kind: 'method', signature: 'CollectionService:RemoveTag(instance: Instance, tag: string): ()', documentation: 'Removes a tag from an Instance.' },
    { label: 'HasTag', kind: 'method', signature: 'CollectionService:HasTag(instance: Instance, tag: string): boolean', documentation: 'Returns true if instance has the specified tag.' },
    { label: 'GetTagged', kind: 'method', signature: 'CollectionService:GetTagged(tag: string): {Instance}', documentation: 'Returns all Instances currently tagged with tag.' },
    { label: 'GetTags', kind: 'method', signature: 'CollectionService:GetTags(instance: Instance): {string}', documentation: 'Returns all tags applied to instance.' },
    { label: 'GetInstanceAddedSignal', kind: 'method', signature: 'CollectionService:GetInstanceAddedSignal(tag: string): RBXScriptSignal', documentation: 'Returns a signal that fires when an Instance gains tag.' },
    { label: 'GetInstanceRemovedSignal', kind: 'method', signature: 'CollectionService:GetInstanceRemovedSignal(tag: string): RBXScriptSignal', documentation: 'Returns a signal that fires when an Instance loses tag.' },
  ],
  Debris: [
    { label: 'AddItem', kind: 'method', signature: 'Debris:AddItem(item: Instance, lifetime?: number): ()', documentation: 'Schedules item to be destroyed after lifetime seconds (default 10) without yielding.' },
  ],
  Lighting: [
    { label: 'GetMinutesAfterMidnight', kind: 'method', signature: 'Lighting:GetMinutesAfterMidnight(): number', documentation: 'Returns the time of day in minutes since midnight.' },
    { label: 'SetMinutesAfterMidnight', kind: 'method', signature: 'Lighting:SetMinutesAfterMidnight(minutes: number): ()', documentation: 'Sets the time of day in minutes since midnight.' },
    { label: 'ClockTime', kind: 'property', signature: 'Lighting.ClockTime: number', documentation: 'Time of day in hours [0, 24].' },
    { label: 'TimeOfDay', kind: 'property', signature: 'Lighting.TimeOfDay: string', documentation: 'Time of day formatted as "HH:MM:SS".' },
    { label: 'GeographicLatitude', kind: 'property', signature: 'Lighting.GeographicLatitude: number', documentation: 'Sun inclination latitude in degrees [-90, 90].' },
    { label: 'ShadowSoftness', kind: 'property', signature: 'Lighting.ShadowSoftness: number', documentation: 'Blur softness of directional shadows in [0, 1].' },
    { label: 'LightingStyle', kind: 'property', signature: 'Lighting.LightingStyle: Enum.LightingStyle', documentation: 'Unified lighting style preset (Realistic or Soft).' },
    { label: 'PrioritizeLightingQuality', kind: 'property', signature: 'Lighting.PrioritizeLightingQuality: boolean', documentation: 'Whether Unified lighting prioritizes higher shadow/voxel quality.' },
    { label: 'Brightness', kind: 'property', signature: 'Lighting.Brightness: number', documentation: 'Intensity of sunlight/moonlight illumination.' },
    { label: 'Ambient', kind: 'property', signature: 'Lighting.Ambient: Color3', documentation: 'Ambient lighting color applied indoors.' },
    { label: 'OutdoorAmbient', kind: 'property', signature: 'Lighting.OutdoorAmbient: Color3', documentation: 'Ambient lighting color applied outdoors.' },
    { label: 'FogStart', kind: 'property', signature: 'Lighting.FogStart: number', documentation: 'Distance in studs at which fog begins.' },
    { label: 'FogEnd', kind: 'property', signature: 'Lighting.FogEnd: number', documentation: 'Distance in studs at which fog becomes opaque.' },
    { label: 'FogColor', kind: 'property', signature: 'Lighting.FogColor: Color3', documentation: 'Color of distance fog.' },
    { label: 'Technology', kind: 'property', signature: 'Lighting.Technology: Enum.Technology', documentation: 'Lighting rendering pipeline (Voxel, ShadowMap, Future, Unified).' },
    { label: 'GlobalShadows', kind: 'property', signature: 'Lighting.GlobalShadows: boolean', documentation: 'Whether directional shadows are enabled.' },
  ],
  ContextActionService: [
    { label: 'BindAction', kind: 'method', signature: 'ContextActionService:BindAction(actionName: string, fn: (string, Enum.UserInputState, InputObject) -> Enum.ContextActionResult?, createTouchButton: boolean, ...: Enum.KeyCode | Enum.UserInputType): ()', documentation: 'Binds a named action callback to one or more input types.' },
    { label: 'BindActionAtPriority', kind: 'method', signature: 'ContextActionService:BindActionAtPriority(actionName: string, fn: function, createTouchButton: boolean, priorityLevel: number, ...): ()', documentation: 'Binds an action callback at an explicit priority level.' },
    { label: 'UnbindAction', kind: 'method', signature: 'ContextActionService:UnbindAction(actionName: string): ()', documentation: 'Unbinds a previously bound action by name.' },
  ],
  MarketplaceService: [
    { label: 'UserOwnsGamePassAsync', kind: 'method', signature: 'MarketplaceService:UserOwnsGamePassAsync(userId: number, gamePassId: number): boolean', documentation: 'Returns true if the user owns the specified Game Pass.' },
    { label: 'GetProductInfo', kind: 'method', signature: 'MarketplaceService:GetProductInfo(assetId: number, infoType?: Enum.InfoType): {[string]: any}', documentation: 'Fetches metadata for an asset, Game Pass, or Developer Product.' },
    { label: 'PromptGamePassPurchase', kind: 'method', signature: 'MarketplaceService:PromptGamePassPurchase(player: Player, gamePassId: number): ()', documentation: 'Displays the Game Pass purchase prompt to player.' },
    { label: 'PromptProductPurchase', kind: 'method', signature: 'MarketplaceService:PromptProductPurchase(player: Player, productId: number): ()', documentation: 'Displays a Developer Product purchase prompt to player.' },
    { label: 'ProcessReceipt', kind: 'property', signature: 'MarketplaceService.ProcessReceipt: (receiptInfo: {[string]: any}) -> Enum.ProductPurchaseDecision', documentation: 'Server callback handling Developer Product receipts.' },
  ],
  PathfindingService: [
    { label: 'CreatePath', kind: 'method', signature: 'PathfindingService:CreatePath(agentParameters?: {[string]: any}): Path', documentation: 'Creates a Path object configured with optional agent parameters.' },
  ],
  TeleportService: [
    { label: 'TeleportAsync', kind: 'method', signature: 'TeleportService:TeleportAsync(placeId: number, players: {Player}, teleportOptions?: TeleportOptions): TeleportAsyncResult', documentation: 'Teleports players to another place with optional TeleportOptions.' },
    { label: 'ReserveServer', kind: 'method', signature: 'TeleportService:ReserveServer(placeId: number): (string, string)', documentation: 'Reserves a private server access code for placeId.' },
  ],
  SoundService: [
    { label: 'PlayLocalSound', kind: 'method', signature: 'SoundService:PlayLocalSound(sound: Sound): ()', documentation: 'Plays a Sound locally on the client without affecting other players.' },
    { label: 'AmbientReverb', kind: 'property', signature: 'SoundService.AmbientReverb: Enum.ReverbType', documentation: 'Global reverb preset applied to playing sounds.' },
  ],
  TextChatService: [
    { label: 'DisplayBubble', kind: 'method', signature: 'TextChatService:DisplayBubble(partOrCharacter: Instance, message: string): ()', documentation: 'Displays a chat bubble above a BasePart or character Model.' },
    { label: 'ChatVersion', kind: 'property', signature: 'TextChatService.ChatVersion: Enum.ChatVersion', documentation: 'Active chat system version.' },
    { label: 'MessageReceived', kind: 'property', signature: 'TextChatService.MessageReceived: RBXScriptSignal', documentation: 'Fires on the client when a TextChatMessage is received.' },
  ],
  MaterialService: [
    { label: 'GetMaterialVariant', kind: 'method', signature: 'MaterialService:GetMaterialVariant(material: Enum.Material, name: string): MaterialVariant?', documentation: 'Returns the named MaterialVariant for the given base Enum.Material, or nil.' },
    { label: 'GetBaseMaterialOverride', kind: 'method', signature: 'MaterialService:GetBaseMaterialOverride(material: Enum.Material): string', documentation: 'Returns the name of the MaterialVariant overriding material, or empty string.' },
    { label: 'SetBaseMaterialOverride', kind: 'method', signature: 'MaterialService:SetBaseMaterialOverride(material: Enum.Material, name: string): ()', documentation: 'Overrides a built-in Enum.Material globally with the named MaterialVariant.' },
    { label: 'Use2022Materials', kind: 'property', signature: 'MaterialService.Use2022Materials: boolean', documentation: 'Whether the 2022 PBR material pack is enabled.' },
    { label: 'OverrideStatusChanged', kind: 'property', signature: 'MaterialService.OverrideStatusChanged: RBXScriptSignal', documentation: 'Fires when a base material override status changes.' },
  ],
  AudioPlayer: [
    { label: 'Play', kind: 'method', signature: 'AudioPlayer:Play(): ()', documentation: 'Starts or resumes playback of the loaded audio asset.' },
    { label: 'Stop', kind: 'method', signature: 'AudioPlayer:Stop(): ()', documentation: 'Stops playback and resets TimePosition.' },
    { label: 'GetConnectedWires', kind: 'method', signature: 'AudioPlayer:GetConnectedWires(pin: string): {Wire}', documentation: 'Returns all Wires connected to the named audio pin.' },
    { label: 'GetInputPins', kind: 'method', signature: 'AudioPlayer:GetInputPins(): {string}', documentation: 'Returns the list of available input pin names.' },
    { label: 'GetOutputPins', kind: 'method', signature: 'AudioPlayer:GetOutputPins(): {string}', documentation: 'Returns the list of available output pin names.' },
    { label: 'Asset', kind: 'property', signature: 'AudioPlayer.Asset: string', documentation: 'Asset URI (`rbxassetid://...`) of the audio stream.' },
    { label: 'AssetId', kind: 'property', signature: 'AudioPlayer.AssetId: string', documentation: 'Legacy asset ID URI of the audio stream.' },
    { label: 'AutoLoad', kind: 'property', signature: 'AudioPlayer.AutoLoad: boolean', documentation: 'Whether the asset loads automatically when Asset is set.' },
    { label: 'AutoPlay', kind: 'property', signature: 'AudioPlayer.AutoPlay: boolean', documentation: 'Whether playback starts automatically once loaded.' },
    { label: 'IsPlaying', kind: 'property', signature: 'AudioPlayer.IsPlaying: boolean', documentation: 'Read-only flag indicating whether the player is currently playing.' },
    { label: 'IsReady', kind: 'property', signature: 'AudioPlayer.IsReady: boolean', documentation: 'Read-only flag indicating whether the audio asset is loaded and ready.' },
    { label: 'Looping', kind: 'property', signature: 'AudioPlayer.Looping: boolean', documentation: 'Whether playback loops continuously.' },
    { label: 'LoopRegion', kind: 'property', signature: 'AudioPlayer.LoopRegion: NumberRange', documentation: 'Start and end timestamps (in seconds) for looped playback.' },
    { label: 'PlaybackRegion', kind: 'property', signature: 'AudioPlayer.PlaybackRegion: NumberRange', documentation: 'Active start and end playback window in seconds.' },
    { label: 'PlaybackSpeed', kind: 'property', signature: 'AudioPlayer.PlaybackSpeed: number', documentation: 'Playback speed and pitch multiplier.' },
    { label: 'TimeLength', kind: 'property', signature: 'AudioPlayer.TimeLength: number', documentation: 'Total duration of the loaded audio asset in seconds.' },
    { label: 'TimePosition', kind: 'property', signature: 'AudioPlayer.TimePosition: number', documentation: 'Current playback cursor position in seconds.' },
    { label: 'Volume', kind: 'property', signature: 'AudioPlayer.Volume: number', documentation: 'Output gain multiplier in [0, 3].' },
    { label: 'Ended', kind: 'property', signature: 'AudioPlayer.Ended: RBXScriptSignal', documentation: 'Fires when playback reaches the end of PlaybackRegion.' },
    { label: 'Looped', kind: 'property', signature: 'AudioPlayer.Looped: RBXScriptSignal', documentation: 'Fires each time playback wraps around LoopRegion.' },
    { label: 'WiringChanged', kind: 'property', signature: 'AudioPlayer.WiringChanged: RBXScriptSignal', documentation: 'Fires when a Wire connects or disconnects on this AudioPlayer.' },
  ],
  AudioEmitter: [
    { label: 'GetAudibilityFor', kind: 'method', signature: 'AudioEmitter:GetAudibilityFor(listener: AudioListener): number', documentation: 'Returns the attenuation gain factor heard by listener.' },
    { label: 'GetConnectedWires', kind: 'method', signature: 'AudioEmitter:GetConnectedWires(pin: string): {Wire}', documentation: 'Returns all Wires connected to the named audio pin.' },
    { label: 'GetInteractingListeners', kind: 'method', signature: 'AudioEmitter:GetInteractingListeners(): {AudioListener}', documentation: 'Returns all AudioListeners currently able to hear this emitter.' },
    { label: 'SetDistanceAttenuation', kind: 'method', signature: 'AudioEmitter:SetDistanceAttenuation(curve: {[number]: number}): ()', documentation: 'Sets a custom distance-to-volume attenuation curve.' },
    { label: 'GetDistanceAttenuation', kind: 'method', signature: 'AudioEmitter:GetDistanceAttenuation(): {[number]: number}', documentation: 'Returns the current distance attenuation curve table.' },
    { label: 'AudioInteractionGroup', kind: 'property', signature: 'AudioEmitter.AudioInteractionGroup: string', documentation: 'Interaction group filtering which AudioListeners can hear this emitter.' },
    { label: 'AcousticSimulationEnabled', kind: 'property', signature: 'AudioEmitter.AcousticSimulationEnabled: boolean', documentation: 'Whether 3D acoustic occlusion and diffraction are simulated.' },
    { label: 'WiringChanged', kind: 'property', signature: 'AudioEmitter.WiringChanged: RBXScriptSignal', documentation: 'Fires when a Wire connects or disconnects on this AudioEmitter.' },
  ],
  AudioListener: [
    { label: 'GetAudibilityFor', kind: 'method', signature: 'AudioListener:GetAudibilityFor(emitter: AudioEmitter): number', documentation: 'Returns the attenuation gain factor for the given AudioEmitter.' },
    { label: 'GetConnectedWires', kind: 'method', signature: 'AudioListener:GetConnectedWires(pin: string): {Wire}', documentation: 'Returns all Wires connected to the named audio pin.' },
    { label: 'GetInteractingEmitters', kind: 'method', signature: 'AudioListener:GetInteractingEmitters(): {AudioEmitter}', documentation: 'Returns all AudioEmitters currently heard by this listener.' },
    { label: 'AudioInteractionGroup', kind: 'property', signature: 'AudioListener.AudioInteractionGroup: string', documentation: 'Interaction group filtering which AudioEmitters this listener hears.' },
    { label: 'WiringChanged', kind: 'property', signature: 'AudioListener.WiringChanged: RBXScriptSignal', documentation: 'Fires when a Wire connects or disconnects on this AudioListener.' },
  ],
  AudioFader: [
    { label: 'GetConnectedWires', kind: 'method', signature: 'AudioFader:GetConnectedWires(pin: string): {Wire}', documentation: 'Returns all Wires connected to the named audio pin.' },
    { label: 'Volume', kind: 'property', signature: 'AudioFader.Volume: number', documentation: 'Linear gain multiplier applied to audio passing through this fader.' },
    { label: 'Bypass', kind: 'property', signature: 'AudioFader.Bypass: boolean', documentation: 'Whether audio passes through unmodified.' },
    { label: 'WiringChanged', kind: 'property', signature: 'AudioFader.WiringChanged: RBXScriptSignal', documentation: 'Fires when a Wire connects or disconnects on this AudioFader.' },
  ],
  Wire: [
    { label: 'SourceInstance', kind: 'property', signature: 'Wire.SourceInstance: Instance?', documentation: 'Audio node providing the output signal.' },
    { label: 'SourceName', kind: 'property', signature: 'Wire.SourceName: string', documentation: 'Output pin name on SourceInstance (default "Output").' },
    { label: 'TargetInstance', kind: 'property', signature: 'Wire.TargetInstance: Instance?', documentation: 'Audio node receiving the input signal.' },
    { label: 'TargetName', kind: 'property', signature: 'Wire.TargetName: string', documentation: 'Input pin name on TargetInstance (default "Input").' },
    { label: 'Connected', kind: 'property', signature: 'Wire.Connected: boolean', documentation: 'Read-only flag indicating whether the Wire forms a valid connection.' },
  ],
  StyleRule: [
    { label: 'SetProperty', kind: 'method', signature: 'StyleRule:SetProperty(name: string, value: any): ()', documentation: 'Sets a styled property value on this StyleRule.' },
    { label: 'SetProperties', kind: 'method', signature: 'StyleRule:SetProperties(props: {[string]: any}): ()', documentation: 'Batch-sets multiple styled properties on this StyleRule.' },
    { label: 'GetProperty', kind: 'method', signature: 'StyleRule:GetProperty(name: string): any', documentation: 'Returns the styled value for property name, or nil.' },
    { label: 'GetProperties', kind: 'method', signature: 'StyleRule:GetProperties(): {[string]: any}', documentation: 'Returns a dictionary of all styled properties on this StyleRule.' },
    { label: 'Selector', kind: 'property', signature: 'StyleRule.Selector: string', documentation: 'CSS-like selector expression (e.g. ".Primary:Hover", "Frame > TextButton").' },
    { label: 'Priority', kind: 'property', signature: 'StyleRule.Priority: number', documentation: 'Numeric priority resolving conflicting StyleRules.' },
    { label: 'SelectorError', kind: 'property', signature: 'StyleRule.SelectorError: string', documentation: 'Read-only parse error message if Selector is invalid.' },
    { label: 'Index', kind: 'property', signature: 'StyleRule.Index: number', documentation: 'Order index of this StyleRule within its parent StyleSheet.' },
  ],
  StyleSheet: [
    { label: 'GetDerives', kind: 'method', signature: 'StyleSheet:GetDerives(): {StyleSheet}', documentation: 'Returns all StyleSheets derived by this StyleSheet.' },
    { label: 'SetDerives', kind: 'method', signature: 'StyleSheet:SetDerives(derives: {StyleSheet}): ()', documentation: 'Replaces the list of derived StyleSheets.' },
    { label: 'GetStyleRules', kind: 'method', signature: 'StyleSheet:GetStyleRules(): {StyleRule}', documentation: 'Returns all child StyleRules belonging to this StyleSheet.' },
  ],
  StyleDerive: [
    { label: 'StyleSheet', kind: 'property', signature: 'StyleDerive.StyleSheet: StyleSheet?', documentation: 'Target StyleSheet whose rules and tokens are inherited.' },
    { label: 'Priority', kind: 'property', signature: 'StyleDerive.Priority: number', documentation: 'Priority order of this derivation.' },
    { label: 'Index', kind: 'property', signature: 'StyleDerive.Index: number', documentation: 'Order index of this StyleDerive.' },
  ],
  StyleLink: [
    { label: 'StyleSheet', kind: 'property', signature: 'StyleLink.StyleSheet: StyleSheet?', documentation: 'StyleSheet applied to the parent GuiBase2d subtree.' },
  ],
  StyleQuery: [
    { label: 'Condition', kind: 'property', signature: 'StyleQuery.Condition: string', documentation: 'Responsive query expression (e.g. "MinSize(800, 600) and PreferredInput(Touch)").' },
    { label: 'IsActive', kind: 'property', signature: 'StyleQuery.IsActive: boolean', documentation: 'Read-only flag indicating whether the StyleQuery condition currently evaluates true.' },
  ],
  SoundGroup: [
    { label: 'Volume', kind: 'property', signature: 'SoundGroup.Volume: number', documentation: 'Multiplier applied to the volume of all Sounds assigned to this SoundGroup.' },
  ],
  PointLight: [
    { label: 'Brightness', kind: 'property', signature: 'PointLight.Brightness: number', documentation: 'Intensity of emitted light in [0, 40].' },
    { label: 'Color', kind: 'property', signature: 'PointLight.Color: Color3', documentation: 'Color3 tint of emitted light.' },
    { label: 'Enabled', kind: 'property', signature: 'PointLight.Enabled: boolean', documentation: 'Whether this light source emits illumination.' },
    { label: 'Range', kind: 'property', signature: 'PointLight.Range: number', documentation: 'Illumination radius in studs (up to 120 in Unified Lighting).' },
    { label: 'Shadows', kind: 'property', signature: 'PointLight.Shadows: boolean', documentation: 'Whether this light casts shadows.' },
  ],
  SpotLight: [
    { label: 'Angle', kind: 'property', signature: 'SpotLight.Angle: number', documentation: 'Cone spread angle in degrees [0, 180].' },
    { label: 'Face', kind: 'property', signature: 'SpotLight.Face: Enum.NormalId', documentation: 'Part face along which the spotlight cone points.' },
    { label: 'Brightness', kind: 'property', signature: 'SpotLight.Brightness: number', documentation: 'Intensity of emitted light in [0, 40].' },
    { label: 'Color', kind: 'property', signature: 'SpotLight.Color: Color3', documentation: 'Color3 tint of emitted light.' },
    { label: 'Enabled', kind: 'property', signature: 'SpotLight.Enabled: boolean', documentation: 'Whether this light source emits illumination.' },
    { label: 'Range', kind: 'property', signature: 'SpotLight.Range: number', documentation: 'Illumination reach in studs (up to 120 in Unified Lighting).' },
    { label: 'Shadows', kind: 'property', signature: 'SpotLight.Shadows: boolean', documentation: 'Whether this light casts shadows.' },
  ],
  SurfaceLight: [
    { label: 'Angle', kind: 'property', signature: 'SurfaceLight.Angle: number', documentation: 'Emission spread angle in degrees [0, 180].' },
    { label: 'Face', kind: 'property', signature: 'SurfaceLight.Face: Enum.NormalId', documentation: 'Part face emitting surface light.' },
    { label: 'Brightness', kind: 'property', signature: 'SurfaceLight.Brightness: number', documentation: 'Intensity of emitted light in [0, 40].' },
    { label: 'Color', kind: 'property', signature: 'SurfaceLight.Color: Color3', documentation: 'Color3 tint of emitted light.' },
    { label: 'Enabled', kind: 'property', signature: 'SurfaceLight.Enabled: boolean', documentation: 'Whether this light source emits illumination.' },
    { label: 'Range', kind: 'property', signature: 'SurfaceLight.Range: number', documentation: 'Illumination reach in studs (up to 120 in Unified Lighting).' },
    { label: 'Shadows', kind: 'property', signature: 'SurfaceLight.Shadows: boolean', documentation: 'Whether this light casts shadows.' },
  ],
  MaterialVariant: [
    { label: 'BaseMaterial', kind: 'property', signature: 'MaterialVariant.BaseMaterial: Enum.Material', documentation: 'Built-in Enum.Material that this MaterialVariant extends.' },
    { label: 'ColorMap', kind: 'property', signature: 'MaterialVariant.ColorMap: string', documentation: 'Albedo/color texture asset URI.' },
    { label: 'MetalnessMap', kind: 'property', signature: 'MaterialVariant.MetalnessMap: string', documentation: 'Metalness PBR texture asset URI.' },
    { label: 'NormalMap', kind: 'property', signature: 'MaterialVariant.NormalMap: string', documentation: 'Tangent-space normal map texture asset URI.' },
    { label: 'RoughnessMap', kind: 'property', signature: 'MaterialVariant.RoughnessMap: string', documentation: 'Roughness PBR texture asset URI.' },
    { label: 'StudsPerTile', kind: 'property', signature: 'MaterialVariant.StudsPerTile: number', documentation: 'World-space size of one texture tile in studs.' },
    { label: 'MaterialPattern', kind: 'property', signature: 'MaterialVariant.MaterialPattern: Enum.MaterialPattern', documentation: 'Tiling pattern mode (Regular or Organic).' },
    { label: 'CustomPhysicalProperties', kind: 'property', signature: 'MaterialVariant.CustomPhysicalProperties: PhysicalProperties?', documentation: 'Optional custom density, friction, and elasticity overrides.' },
  ],
  AssetService: [
    { label: 'CreateEditableImage', kind: 'method', signature: 'AssetService:CreateEditableImage(options?: {Size: Vector2?}): EditableImage', documentation: 'Creates a new in-memory EditableImage.' },
    { label: 'CreateEditableImageAsync', kind: 'method', signature: 'AssetService:CreateEditableImageAsync(content: Content, options?: table): EditableImage', documentation: 'Loads an image asset into an EditableImage.' },
    { label: 'CreateEditableMesh', kind: 'method', signature: 'AssetService:CreateEditableMesh(options?: {FixedSize: boolean?}): EditableMesh', documentation: 'Creates a new in-memory EditableMesh.' },
    { label: 'CreateEditableMeshAsync', kind: 'method', signature: 'AssetService:CreateEditableMeshAsync(content: Content, options?: table): EditableMesh', documentation: 'Loads a mesh asset into an EditableMesh.' },
    { label: 'CreateMeshPartAsync', kind: 'method', signature: 'AssetService:CreateMeshPartAsync(content: Content, options?: table): MeshPart', documentation: 'Creates a MeshPart backed by a Content or EditableMesh.' },
    { label: 'GetGamePlacesAsync', kind: 'method', signature: 'AssetService:GetGamePlacesAsync(): StandardPages', documentation: 'Returns pages of places belonging to the current experience.' },
  ],
  EditableImage: [
    { label: 'ReadPixelsBuffer', kind: 'method', signature: 'EditableImage:ReadPixelsBuffer(position: Vector2, size: Vector2): buffer', documentation: 'Reads RGBA8 pixel bytes into a Luau buffer.' },
    { label: 'WritePixelsBuffer', kind: 'method', signature: 'EditableImage:WritePixelsBuffer(position: Vector2, size: Vector2, pixels: buffer): ()', documentation: 'Writes RGBA8 pixel bytes from a Luau buffer into the image.' },
    { label: 'DrawCircle', kind: 'method', signature: 'EditableImage:DrawCircle(center: Vector2, radius: number, color: Color3, transparency: number, combineType: Enum.ImageCombineType): ()', documentation: 'Draws a filled circle onto the EditableImage.' },
    { label: 'DrawLine', kind: 'method', signature: 'EditableImage:DrawLine(p1: Vector2, p2: Vector2, color: Color3, transparency: number, combineType: Enum.ImageCombineType): ()', documentation: 'Draws a line segment onto the EditableImage.' },
    { label: 'DrawRectangle', kind: 'method', signature: 'EditableImage:DrawRectangle(position: Vector2, size: Vector2, color: Color3, transparency: number, combineType: Enum.ImageCombineType): ()', documentation: 'Draws a filled rectangle onto the EditableImage.' },
    { label: 'DrawImage', kind: 'method', signature: 'EditableImage:DrawImage(position: Vector2, image: EditableImage, combineType: Enum.ImageCombineType): ()', documentation: 'Composites another EditableImage at position.' },
    { label: 'Size', kind: 'property', signature: 'EditableImage.Size: Vector2', documentation: 'Width and height of the EditableImage in pixels.' },
  ],
  EditableMesh: [
    { label: 'AddVertex', kind: 'method', signature: 'EditableMesh:AddVertex(position: Vector3): number', documentation: 'Adds a vertex at position and returns its vertex ID.' },
    { label: 'SetPosition', kind: 'method', signature: 'EditableMesh:SetPosition(vertexId: number, position: Vector3): ()', documentation: 'Updates the 3D position of an existing vertex.' },
    { label: 'GetPosition', kind: 'method', signature: 'EditableMesh:GetPosition(vertexId: number): Vector3', documentation: 'Returns the 3D position of vertexId.' },
    { label: 'AddTriangle', kind: 'method', signature: 'EditableMesh:AddTriangle(v0: number, v1: number, v2: number): number', documentation: 'Adds a triangle face from three vertex IDs and returns its face ID.' },
    { label: 'GetTriangles', kind: 'method', signature: 'EditableMesh:GetTriangles(): {number}', documentation: 'Returns all triangle face IDs in the mesh.' },
    { label: 'GetVertices', kind: 'method', signature: 'EditableMesh:GetVertices(): {number}', documentation: 'Returns all vertex IDs in the mesh.' },
    { label: 'RemoveVertex', kind: 'method', signature: 'EditableMesh:RemoveVertex(vertexId: number): ()', documentation: 'Removes a vertex and its incident faces from the mesh.' },
    { label: 'RemoveFace', kind: 'method', signature: 'EditableMesh:RemoveFace(faceId: number): ()', documentation: 'Removes a face from the mesh.' },
    { label: 'AddUV', kind: 'method', signature: 'EditableMesh:AddUV(uv: Vector2): number', documentation: 'Adds a UV coordinate and returns its UV ID.' },
    { label: 'AddNormal', kind: 'method', signature: 'EditableMesh:AddNormal(normal: Vector3): number', documentation: 'Adds a surface normal and returns its normal ID.' },
    { label: 'RaycastLocal', kind: 'method', signature: 'EditableMesh:RaycastLocal(origin: Vector3, direction: Vector3): (number?, Vector3, Vector3)', documentation: 'Casts a ray in local mesh space and returns (faceId, point, barycentric).' },
    { label: 'FixedSize', kind: 'property', signature: 'EditableMesh.FixedSize: boolean', documentation: 'Read-only flag indicating whether mesh topology is fixed-size.' },
  ],
  AudioDeviceInput: [
    { label: 'GetConnectedWires', kind: 'method', signature: 'AudioDeviceInput:GetConnectedWires(pin: string): {Wire}', documentation: 'Returns all Wires connected to the named pin.' },
    { label: 'GetUserIdAccessList', kind: 'method', signature: 'AudioDeviceInput:GetUserIdAccessList(): {number}', documentation: 'Returns UserIds allowed or denied by AccessType.' },
    { label: 'SetUserIdAccessList', kind: 'method', signature: 'AudioDeviceInput:SetUserIdAccessList(userIds: {number}): ()', documentation: 'Sets the UserId access list for voice input.' },
    { label: 'Player', kind: 'property', signature: 'AudioDeviceInput.Player: Player?', documentation: 'Player whose microphone feeds this AudioDeviceInput.' },
    { label: 'Active', kind: 'property', signature: 'AudioDeviceInput.Active: boolean', documentation: 'Read-only flag indicating whether audio is actively being captured.' },
    { label: 'Muted', kind: 'property', signature: 'AudioDeviceInput.Muted: boolean', documentation: 'Whether this voice input is muted.' },
    { label: 'Volume', kind: 'property', signature: 'AudioDeviceInput.Volume: number', documentation: 'Gain multiplier applied to captured voice audio.' },
  ],
  AudioDeviceOutput: [
    { label: 'GetConnectedWires', kind: 'method', signature: 'AudioDeviceOutput:GetConnectedWires(pin: string): {Wire}', documentation: 'Returns all Wires connected to the named pin.' },
    { label: 'Player', kind: 'property', signature: 'AudioDeviceOutput.Player: Player?', documentation: 'Player whose audio device receives output.' },
  ],
  AudioAnalyzer: [
    { label: 'GetSpectrum', kind: 'method', signature: 'AudioAnalyzer:GetSpectrum(): {number}', documentation: 'Returns FFT magnitude bins for the current audio frame.' },
    { label: 'GetConnectedWires', kind: 'method', signature: 'AudioAnalyzer:GetConnectedWires(pin: string): {Wire}', documentation: 'Returns all Wires connected to the named pin.' },
    { label: 'PeakLevel', kind: 'property', signature: 'AudioAnalyzer.PeakLevel: number', documentation: 'Read-only peak amplitude level in [0, 1].' },
    { label: 'RmsLevel', kind: 'property', signature: 'AudioAnalyzer.RmsLevel: number', documentation: 'Read-only RMS amplitude level in [0, 1].' },
    { label: 'SpectrumEnabled', kind: 'property', signature: 'AudioAnalyzer.SpectrumEnabled: boolean', documentation: 'Whether FFT spectrum computation is enabled.' },
    { label: 'WindowSize', kind: 'property', signature: 'AudioAnalyzer.WindowSize: Enum.AudioWindowSize', documentation: 'FFT window size (Small, Medium, Large).' },
  ],
  AudioFilter: [
    { label: 'GetConnectedWires', kind: 'method', signature: 'AudioFilter:GetConnectedWires(pin: string): {Wire}', documentation: 'Returns all Wires connected to the named pin.' },
    { label: 'FilterType', kind: 'property', signature: 'AudioFilter.FilterType: Enum.AudioFilterType', documentation: 'Biquad filter response type (Lowpass, Highpass, Bandpass, Peak, etc.).' },
    { label: 'Frequency', kind: 'property', signature: 'AudioFilter.Frequency: number', documentation: 'Cutoff or center frequency in Hz.' },
    { label: 'Gain', kind: 'property', signature: 'AudioFilter.Gain: number', documentation: 'Boost or cut gain in dB for shelf/peak filters.' },
    { label: 'Q', kind: 'property', signature: 'AudioFilter.Q: number', documentation: 'Quality/resonance factor of the filter.' },
    { label: 'Bypass', kind: 'property', signature: 'AudioFilter.Bypass: boolean', documentation: 'Whether audio bypasses this filter.' },
  ],
  AudioEqualizer: [
    { label: 'GetConnectedWires', kind: 'method', signature: 'AudioEqualizer:GetConnectedWires(pin: string): {Wire}', documentation: 'Returns all Wires connected to the named pin.' },
    { label: 'HighGain', kind: 'property', signature: 'AudioEqualizer.HighGain: number', documentation: 'High-band gain in dB.' },
    { label: 'MidGain', kind: 'property', signature: 'AudioEqualizer.MidGain: number', documentation: 'Mid-band gain in dB.' },
    { label: 'LowGain', kind: 'property', signature: 'AudioEqualizer.LowGain: number', documentation: 'Low-band gain in dB.' },
    { label: 'MidRange', kind: 'property', signature: 'AudioEqualizer.MidRange: NumberRange', documentation: 'Frequency bounds in Hz for the mid band.' },
    { label: 'Bypass', kind: 'property', signature: 'AudioEqualizer.Bypass: boolean', documentation: 'Whether audio bypasses this equalizer.' },
  ],
  AudioReverb: [
    { label: 'GetConnectedWires', kind: 'method', signature: 'AudioReverb:GetConnectedWires(pin: string): {Wire}', documentation: 'Returns all Wires connected to the named pin.' },
    { label: 'DecayTime', kind: 'property', signature: 'AudioReverb.DecayTime: number', documentation: 'Reverberation decay time in seconds.' },
    { label: 'Density', kind: 'property', signature: 'AudioReverb.Density: number', documentation: 'Modal density of the reverb tail.' },
    { label: 'Diffusion', kind: 'property', signature: 'AudioReverb.Diffusion: number', documentation: 'Echo diffusion factor.' },
    { label: 'DryLevel', kind: 'property', signature: 'AudioReverb.DryLevel: number', documentation: 'Unprocessed dry signal level in dB.' },
    { label: 'WetLevel', kind: 'property', signature: 'AudioReverb.WetLevel: number', documentation: 'Processed wet reverb signal level in dB.' },
    { label: 'Bypass', kind: 'property', signature: 'AudioReverb.Bypass: boolean', documentation: 'Whether audio bypasses this reverb.' },
  ],
  AudioCompressor: [
    { label: 'GetConnectedWires', kind: 'method', signature: 'AudioCompressor:GetConnectedWires(pin: string): {Wire}', documentation: 'Returns all Wires connected to the named pin.' },
    { label: 'Attack', kind: 'property', signature: 'AudioCompressor.Attack: number', documentation: 'Compressor attack time in seconds.' },
    { label: 'Release', kind: 'property', signature: 'AudioCompressor.Release: number', documentation: 'Compressor release time in seconds.' },
    { label: 'Ratio', kind: 'property', signature: 'AudioCompressor.Ratio: number', documentation: 'Compression ratio above Threshold.' },
    { label: 'Threshold', kind: 'property', signature: 'AudioCompressor.Threshold: number', documentation: 'Threshold in dB above which compression engages.' },
    { label: 'MakeupGain', kind: 'property', signature: 'AudioCompressor.MakeupGain: number', documentation: 'Output makeup gain in dB.' },
    { label: 'Bypass', kind: 'property', signature: 'AudioCompressor.Bypass: boolean', documentation: 'Whether audio bypasses this compressor.' },
  ],
  AudioLimiter: [
    { label: 'GetConnectedWires', kind: 'method', signature: 'AudioLimiter:GetConnectedWires(pin: string): {Wire}', documentation: 'Returns all Wires connected to the named pin.' },
    { label: 'MaxLevel', kind: 'property', signature: 'AudioLimiter.MaxLevel: number', documentation: 'Maximum output level ceiling in dB.' },
    { label: 'Release', kind: 'property', signature: 'AudioLimiter.Release: number', documentation: 'Release time in seconds after signal drops below MaxLevel.' },
    { label: 'Bypass', kind: 'property', signature: 'AudioLimiter.Bypass: boolean', documentation: 'Whether audio bypasses this limiter.' },
  ],
  Humanoid: [
    { label: 'TakeDamage', kind: 'method', signature: 'Humanoid:TakeDamage(amount: number): ()', documentation: 'Lowers Humanoid.Health by amount unless protected by a ForceField.' },
    { label: 'MoveTo', kind: 'method', signature: 'Humanoid:MoveTo(location: Vector3, part?: BasePart): ()', documentation: 'Commands the Humanoid to walk toward location (optionally relative to part).' },
    { label: 'Move', kind: 'method', signature: 'Humanoid:Move(moveDirection: Vector3, relativeToCamera?: boolean): ()', documentation: 'Moves the Humanoid in moveDirection.' },
    { label: 'ChangeState', kind: 'method', signature: 'Humanoid:ChangeState(state: Enum.HumanoidStateType): ()', documentation: 'Transitions the Humanoid to the specified Enum.HumanoidStateType.' },
    { label: 'GetState', kind: 'method', signature: 'Humanoid:GetState(): Enum.HumanoidStateType', documentation: 'Returns the current Enum.HumanoidStateType.' },
    { label: 'EquipTool', kind: 'method', signature: 'Humanoid:EquipTool(tool: Tool): ()', documentation: 'Equips tool by parenting it to the character Model.' },
    { label: 'UnequipTools', kind: 'method', signature: 'Humanoid:UnequipTools(): ()', documentation: 'Moves any equipped Tool back to the player Backpack.' },
    { label: 'ApplyDescription', kind: 'method', signature: 'Humanoid:ApplyDescription(humanoidDescription: HumanoidDescription): ()', documentation: 'Applies avatar appearance and proportions from a HumanoidDescription.' },
    { label: 'GetAppliedDescription', kind: 'method', signature: 'Humanoid:GetAppliedDescription(): HumanoidDescription', documentation: 'Returns a copy of the currently applied HumanoidDescription.' },
    { label: 'Health', kind: 'property', signature: 'Humanoid.Health: number', documentation: 'Current health of the Humanoid (0 triggers Died).' },
    { label: 'MaxHealth', kind: 'property', signature: 'Humanoid.MaxHealth: number', documentation: 'Maximum health capacity of the Humanoid.' },
    { label: 'WalkSpeed', kind: 'property', signature: 'Humanoid.WalkSpeed: number', documentation: 'Movement speed in studs per second (default 16).' },
    { label: 'JumpPower', kind: 'property', signature: 'Humanoid.JumpPower: number', documentation: 'Upward jump velocity when UseJumpPower is true (default 50).' },
    { label: 'JumpHeight', kind: 'property', signature: 'Humanoid.JumpHeight: number', documentation: 'Peak jump height in studs when UseJumpPower is false (default 7.2).' },
    { label: 'HipHeight', kind: 'property', signature: 'Humanoid.HipHeight: number', documentation: 'Distance in studs from ground to HumanoidRootPart bottom.' },
    { label: 'UseJumpPower', kind: 'property', signature: 'Humanoid.UseJumpPower: boolean', documentation: 'Whether jumping uses JumpPower instead of JumpHeight.' },
    { label: 'AutoRotate', kind: 'property', signature: 'Humanoid.AutoRotate: boolean', documentation: 'Whether the character automatically faces its movement direction.' },
    { label: 'MoveDirection', kind: 'property', signature: 'Humanoid.MoveDirection: Vector3', documentation: 'Read-only unit vector of current desired movement direction.' },
    { label: 'FloorMaterial', kind: 'property', signature: 'Humanoid.FloorMaterial: Enum.Material', documentation: 'Read-only Enum.Material the Humanoid is currently standing on.' },
    { label: 'RigType', kind: 'property', signature: 'Humanoid.RigType: Enum.HumanoidRigType', documentation: 'Avatar rig type (R6 or R15).' },
    { label: 'Died', kind: 'property', signature: 'Humanoid.Died: RBXScriptSignal', documentation: 'Fires when Humanoid.Health reaches 0.' },
    { label: 'HealthChanged', kind: 'property', signature: 'Humanoid.HealthChanged: RBXScriptSignal', documentation: 'Fires with the new health value whenever Health changes.' },
    { label: 'Running', kind: 'property', signature: 'Humanoid.Running: RBXScriptSignal', documentation: 'Fires with speed when the Humanoid starts or changes running speed.' },
    { label: 'Jumping', kind: 'property', signature: 'Humanoid.Jumping: RBXScriptSignal', documentation: 'Fires when the Humanoid enters or leaves the Jumping state.' },
    { label: 'StateChanged', kind: 'property', signature: 'Humanoid.StateChanged: RBXScriptSignal', documentation: 'Fires with (oldState, newState) when the Humanoid state transitions.' },
    { label: 'MoveToFinished', kind: 'property', signature: 'Humanoid.MoveToFinished: RBXScriptSignal', documentation: 'Fires with reached: boolean when MoveTo completes or times out.' },
  ],
  Camera: [
    { label: 'WorldToViewportPoint', kind: 'method', signature: 'Camera:WorldToViewportPoint(worldPoint: Vector3): (Vector3, boolean)', documentation: 'Projects a 3D world position to viewport pixel coordinates and on-screen flag.' },
    { label: 'WorldToScreenPoint', kind: 'method', signature: 'Camera:WorldToScreenPoint(worldPoint: Vector3): (Vector3, boolean)', documentation: 'Projects a 3D world position to GUI-inset screen coordinates.' },
    { label: 'ViewportPointToRay', kind: 'method', signature: 'Camera:ViewportPointToRay(x: number, y: number, depth?: number): Ray', documentation: 'Creates a unit world-space Ray through viewport pixel (x, y).' },
    { label: 'ScreenPointToRay', kind: 'method', signature: 'Camera:ScreenPointToRay(x: number, y: number, depth?: number): Ray', documentation: 'Creates a unit world-space Ray through GUI-inset screen pixel (x, y).' },
    { label: 'CFrame', kind: 'property', signature: 'Camera.CFrame: CFrame', documentation: 'World-space position and orientation of the Camera.' },
    { label: 'Focus', kind: 'property', signature: 'Camera.Focus: CFrame', documentation: 'World-space focus point used for streaming, LOD, and lighting.' },
    { label: 'FieldOfView', kind: 'property', signature: 'Camera.FieldOfView: number', documentation: 'Vertical field of view in degrees (default 70).' },
    { label: 'CameraType', kind: 'property', signature: 'Camera.CameraType: Enum.CameraType', documentation: 'Behavior mode of the Camera (Custom, Scriptable, Fixed, etc.).' },
    { label: 'CameraSubject', kind: 'property', signature: 'Camera.CameraSubject: Instance?', documentation: 'Instance (Humanoid or BasePart) tracked by the Camera.' },
    { label: 'ViewportSize', kind: 'property', signature: 'Camera.ViewportSize: Vector2', documentation: 'Read-only width and height of the viewport in pixels.' },
    { label: 'NearPlaneZ', kind: 'property', signature: 'Camera.NearPlaneZ: number', documentation: 'Read-only Z distance of the near clipping plane.' },
  ],
  Sound: [
    { label: 'Play', kind: 'method', signature: 'Sound:Play(): ()', documentation: 'Starts playing the Sound from the beginning.' },
    { label: 'Stop', kind: 'method', signature: 'Sound:Stop(): ()', documentation: 'Stops playback and resets TimePosition to 0.' },
    { label: 'Pause', kind: 'method', signature: 'Sound:Pause(): ()', documentation: 'Pauses playback without resetting TimePosition.' },
    { label: 'Resume', kind: 'method', signature: 'Sound:Resume(): ()', documentation: 'Resumes paused playback from the current TimePosition.' },
    { label: 'SoundId', kind: 'property', signature: 'Sound.SoundId: string', documentation: 'Asset URI (`rbxassetid://...`) of the audio file.' },
    { label: 'Volume', kind: 'property', signature: 'Sound.Volume: number', documentation: 'Playback volume in [0, 10] (default 0.5).' },
    { label: 'PlaybackSpeed', kind: 'property', signature: 'Sound.PlaybackSpeed: number', documentation: 'Playback speed and pitch multiplier.' },
    { label: 'Looped', kind: 'property', signature: 'Sound.Looped: boolean', documentation: 'Whether the Sound repeats automatically.' },
    { label: 'Playing', kind: 'property', signature: 'Sound.Playing: boolean', documentation: 'Whether the Sound is set to play.' },
    { label: 'IsPlaying', kind: 'property', signature: 'Sound.IsPlaying: boolean', documentation: 'Read-only flag indicating whether audio is currently playing.' },
    { label: 'IsLoaded', kind: 'property', signature: 'Sound.IsLoaded: boolean', documentation: 'Read-only flag indicating whether the audio asset is loaded.' },
    { label: 'TimePosition', kind: 'property', signature: 'Sound.TimePosition: number', documentation: 'Current playback position in seconds.' },
    { label: 'TimeLength', kind: 'property', signature: 'Sound.TimeLength: number', documentation: 'Read-only total length of the audio in seconds.' },
    { label: 'RollOffMode', kind: 'property', signature: 'Sound.RollOffMode: Enum.RollOffMode', documentation: '3D distance attenuation curve mode.' },
    { label: 'Ended', kind: 'property', signature: 'Sound.Ended: RBXScriptSignal', documentation: 'Fires when the Sound finishes playing.' },
    { label: 'DidLoop', kind: 'property', signature: 'Sound.DidLoop: RBXScriptSignal', documentation: 'Fires when a looped Sound wraps back to the start.' },
  ],
  ProximityPrompt: [
    { label: 'ActionText', kind: 'property', signature: 'ProximityPrompt.ActionText: string', documentation: 'Action verb displayed on the prompt UI (e.g. "Open").' },
    { label: 'ObjectText', kind: 'property', signature: 'ProximityPrompt.ObjectText: string', documentation: 'Object name displayed above ActionText.' },
    { label: 'HoldDuration', kind: 'property', signature: 'ProximityPrompt.HoldDuration: number', documentation: 'Seconds the player must hold the input to trigger (0 for instant).' },
    { label: 'KeyboardKeyCode', kind: 'property', signature: 'ProximityPrompt.KeyboardKeyCode: Enum.KeyCode', documentation: 'Keyboard key that activates the prompt (default E).' },
    { label: 'MaxActivationDistance', kind: 'property', signature: 'ProximityPrompt.MaxActivationDistance: number', documentation: 'Maximum distance in studs at which the prompt is usable.' },
    { label: 'RequiresLineOfSight', kind: 'property', signature: 'ProximityPrompt.RequiresLineOfSight: boolean', documentation: 'Whether unobstructed line of sight from the camera is required.' },
    { label: 'Enabled', kind: 'property', signature: 'ProximityPrompt.Enabled: boolean', documentation: 'Whether the ProximityPrompt is active.' },
    { label: 'Triggered', kind: 'property', signature: 'ProximityPrompt.Triggered: RBXScriptSignal', documentation: 'Fires with (playerWhoTriggered) when the prompt is triggered.' },
    { label: 'TriggerEnded', kind: 'property', signature: 'ProximityPrompt.TriggerEnded: RBXScriptSignal', documentation: 'Fires when the player releases input after triggering.' },
    { label: 'PromptShown', kind: 'property', signature: 'ProximityPrompt.PromptShown: RBXScriptSignal', documentation: 'Fires on the client when the prompt becomes visible.' },
    { label: 'PromptHidden', kind: 'property', signature: 'ProximityPrompt.PromptHidden: RBXScriptSignal', documentation: 'Fires on the client when the prompt hides.' },
  ],
  Animator: [
    { label: 'LoadAnimation', kind: 'method', signature: 'Animator:LoadAnimation(animation: Animation): AnimationTrack', documentation: 'Loads an Animation onto the rig and returns an AnimationTrack.' },
    { label: 'GetPlayingAnimationTracks', kind: 'method', signature: 'Animator:GetPlayingAnimationTracks(): {AnimationTrack}', documentation: 'Returns all currently playing AnimationTracks.' },
    { label: 'AnimationPlayed', kind: 'property', signature: 'Animator.AnimationPlayed: RBXScriptSignal', documentation: 'Fires when an AnimationTrack begins playing.' },
  ],
  Tween: [
    { label: 'Play', kind: 'method', signature: 'Tween:Play(): ()', documentation: 'Starts or resumes playback of the Tween.' },
    { label: 'Pause', kind: 'method', signature: 'Tween:Pause(): ()', documentation: 'Pauses playback without resetting target properties.' },
    { label: 'Cancel', kind: 'method', signature: 'Tween:Cancel(): ()', documentation: 'Stops playback and resets Tween state.' },
    { label: 'PlaybackState', kind: 'property', signature: 'Tween.PlaybackState: Enum.PlaybackState', documentation: 'Current Enum.PlaybackState of the Tween.' },
    { label: 'TweenInfo', kind: 'property', signature: 'Tween.TweenInfo: TweenInfo', documentation: 'Read-only TweenInfo configuration for this Tween.' },
    { label: 'Instance', kind: 'property', signature: 'Tween.Instance: Instance?', documentation: 'Read-only target Instance animated by this Tween.' },
    { label: 'Completed', kind: 'property', signature: 'Tween.Completed: RBXScriptSignal', documentation: 'Fires with Enum.PlaybackState when the Tween finishes or is cancelled.' },
  ],
  Player: [
    { label: 'Kick', kind: 'method', signature: 'Player:Kick(message?: string): ()', documentation: 'Disconnects the Player from the server with an optional reason message.' },
    { label: 'LoadCharacter', kind: 'method', signature: 'Player:LoadCharacter(): ()', documentation: 'Spawns or respawns the Player character model on the server.' },
    { label: 'GetMouse', kind: 'method', signature: 'Player:GetMouse(): Mouse', documentation: 'Returns the client PlayerMouse object (prefer UserInputService).' },
    { label: 'GetRankInGroup', kind: 'method', signature: 'Player:GetRankInGroup(groupId: number): number', documentation: 'Returns the numeric rank (0..255) of the Player in groupId.' },
    { label: 'GetRoleInGroup', kind: 'method', signature: 'Player:GetRoleInGroup(groupId: number): string', documentation: 'Returns the role name of the Player in groupId.' },
    { label: 'IsInGroup', kind: 'method', signature: 'Player:IsInGroup(groupId: number): boolean', documentation: 'Returns true if the Player is a member of groupId.' },
    { label: 'DistanceFromCharacter', kind: 'method', signature: 'Player:DistanceFromCharacter(point: Vector3): number', documentation: 'Returns distance in studs between the Player head and point.' },
    { label: 'UserId', kind: 'property', signature: 'Player.UserId: number', documentation: 'Unique numeric Roblox UserId of the Player.' },
    { label: 'DisplayName', kind: 'property', signature: 'Player.DisplayName: string', documentation: 'Localized display name chosen by the Player.' },
    { label: 'Character', kind: 'property', signature: 'Player.Character: Model?', documentation: 'The active character Model controlled by the Player.' },
    { label: 'Team', kind: 'property', signature: 'Player.Team: Team?', documentation: 'The Team instance assigned to the Player, or nil.' },
    { label: 'CharacterAdded', kind: 'property', signature: 'Player.CharacterAdded: RBXScriptSignal', documentation: 'Fires with (character: Model) when the character spawns.' },
    { label: 'CharacterRemoving', kind: 'property', signature: 'Player.CharacterRemoving: RBXScriptSignal', documentation: 'Fires immediately before the character is destroyed.' },
    { label: 'Chatted', kind: 'property', signature: 'Player.Chatted: RBXScriptSignal', documentation: 'Fires with (message: string) when the Player sends a chat message.' },
  ],
  Selection: [
    { label: 'Get', kind: 'method', signature: 'Selection:Get(): {Instance}', documentation: 'Returns an array of currently selected Instances in Studio.' },
    { label: 'Set', kind: 'method', signature: 'Selection:Set(selection: {Instance}): ()', documentation: 'Replaces the current Studio selection with the given array.' },
    { label: 'Add', kind: 'method', signature: 'Selection:Add(instances: {Instance}): ()', documentation: 'Adds instances to the current Studio selection.' },
    { label: 'Remove', kind: 'method', signature: 'Selection:Remove(instances: {Instance}): ()', documentation: 'Removes instances from the current Studio selection.' },
    { label: 'SelectionChanged', kind: 'property', signature: 'Selection.SelectionChanged: RBXScriptSignal', documentation: 'Fires whenever the Studio selection changes.' },
  ],
  ChangeHistoryService: [
    { label: 'TryBeginRecording', kind: 'method', signature: 'ChangeHistoryService:TryBeginRecording(name: string, displayName?: string): string?', documentation: 'Starts an undo/redo recording session and returns its identifier, or nil.' },
    { label: 'FinishRecording', kind: 'method', signature: 'ChangeHistoryService:FinishRecording(identifier: string, operation: Enum.FinishRecordingOperation): ()', documentation: 'Commits or cancels an active ChangeHistoryService recording.' },
    { label: 'SetWaypoint', kind: 'method', signature: 'ChangeHistoryService:SetWaypoint(name: string): ()', documentation: 'Legacy waypoint marker for undo/redo (prefer TryBeginRecording/FinishRecording).' },
    { label: 'Undo', kind: 'method', signature: 'ChangeHistoryService:Undo(): ()', documentation: 'Reverts the most recent undoable action.' },
    { label: 'Redo', kind: 'method', signature: 'ChangeHistoryService:Redo(): ()', documentation: 'Reapplies the most recently undone action.' },
    { label: 'GetCanUndo', kind: 'method', signature: 'ChangeHistoryService:GetCanUndo(): (boolean, string?)', documentation: 'Returns whether an undo step is available and its waypoint name.' },
    { label: 'GetCanRedo', kind: 'method', signature: 'ChangeHistoryService:GetCanRedo(): (boolean, string?)', documentation: 'Returns whether a redo step is available and its waypoint name.' },
    { label: 'IsRecordingInProgress', kind: 'method', signature: 'ChangeHistoryService:IsRecordingInProgress(identifier?: string): boolean', documentation: 'Returns true if a ChangeHistoryService recording is currently active.' },
    { label: 'ResetWaypoints', kind: 'method', signature: 'ChangeHistoryService:ResetWaypoints(): ()', documentation: 'Clears the undo and redo history stack.' },
    { label: 'OnUndo', kind: 'property', signature: 'ChangeHistoryService.OnUndo: RBXScriptSignal', documentation: 'Fires after an undo operation completes.' },
    { label: 'OnRedo', kind: 'property', signature: 'ChangeHistoryService.OnRedo: RBXScriptSignal', documentation: 'Fires after a redo operation completes.' },
  ],
  DraggerService: [
    { label: 'AlignDraggedObjects', kind: 'property', signature: 'DraggerService.AlignDraggedObjects: boolean', documentation: 'Whether dragged parts automatically align to target surface normals.' },
    { label: 'AngleSnapEnabled', kind: 'property', signature: 'DraggerService.AngleSnapEnabled: boolean', documentation: 'Whether Rotate dragger snapping is enabled.' },
    { label: 'AngleSnapIncrement', kind: 'property', signature: 'DraggerService.AngleSnapIncrement: number', documentation: 'Rotation snap increment in degrees.' },
    { label: 'CollisionsEnabled', kind: 'property', signature: 'DraggerService.CollisionsEnabled: boolean', documentation: 'Whether draggers prevent overlapping collisions with other parts.' },
    { label: 'DraggerCoordinateSpace', kind: 'property', signature: 'DraggerService.DraggerCoordinateSpace: Enum.DraggerCoordinateSpace', documentation: 'Whether draggers operate in Object or World coordinate space.' },
    { label: 'DraggerMovementMode', kind: 'property', signature: 'DraggerService.DraggerMovementMode: Enum.DraggerMovementMode', documentation: 'Geometric or Physical dragger movement mode.' },
    { label: 'GeometrySnapColor', kind: 'property', signature: 'DraggerService.GeometrySnapColor: Color3', documentation: 'Highlight color for geometric snap indicators.' },
    { label: 'JointsEnabled', kind: 'property', signature: 'DraggerService.JointsEnabled: boolean', documentation: 'Whether dragging parts automatically creates surface joints.' },
    { label: 'LinearSnapEnabled', kind: 'property', signature: 'DraggerService.LinearSnapEnabled: boolean', documentation: 'Whether Move/Scale dragger grid snapping is enabled.' },
    { label: 'LinearSnapIncrement', kind: 'property', signature: 'DraggerService.LinearSnapIncrement: number', documentation: 'Linear snap increment in studs.' },
    { label: 'ShowHover', kind: 'property', signature: 'DraggerService.ShowHover: boolean', documentation: 'Whether hovered parts display a selection highlight box.' },
    { label: 'ShowPivotIndicator', kind: 'property', signature: 'DraggerService.ShowPivotIndicator: boolean', documentation: 'Whether the pivot indicator is drawn on selected parts/models.' },
  ],
  ScriptEditorService: [
    { label: 'OpenScriptDocumentAsync', kind: 'method', signature: 'ScriptEditorService:OpenScriptDocumentAsync(script: LuaSourceContainer, options?: table): (boolean, string?)', documentation: 'Opens a script in the Studio Script Editor.' },
    { label: 'FindScriptDocument', kind: 'method', signature: 'ScriptEditorService:FindScriptDocument(script: LuaSourceContainer): ScriptDocument?', documentation: 'Returns the open ScriptDocument for script, or nil.' },
    { label: 'GetScriptDocuments', kind: 'method', signature: 'ScriptEditorService:GetScriptDocuments(): {ScriptDocument}', documentation: 'Returns all currently open ScriptDocuments.' },
    { label: 'UpdateSourceAsync', kind: 'method', signature: 'ScriptEditorService:UpdateSourceAsync(script: LuaSourceContainer, callback: (string) -> string): ()', documentation: 'Atomically updates a script source whether or not it is open in the editor.' },
    { label: 'GetEditorSource', kind: 'method', signature: 'ScriptEditorService:GetEditorSource(script: LuaSourceContainer): string', documentation: 'Returns the current source text including unsaved editor edits.' },
    { label: 'RegisterAutocompleteCallback', kind: 'method', signature: 'ScriptEditorService:RegisterAutocompleteCallback(name: string, priority: number, callback: function): ()', documentation: 'Registers a plugin autocomplete provider for the Script Editor.' },
    { label: 'DeregisterAutocompleteCallback', kind: 'method', signature: 'ScriptEditorService:DeregisterAutocompleteCallback(name: string): ()', documentation: 'Unregisters a previously registered autocomplete callback.' },
    { label: 'TextDocumentDidOpen', kind: 'property', signature: 'ScriptEditorService.TextDocumentDidOpen: RBXScriptSignal', documentation: 'Fires when a ScriptDocument is opened in Studio.' },
    { label: 'TextDocumentDidClose', kind: 'property', signature: 'ScriptEditorService.TextDocumentDidClose: RBXScriptSignal', documentation: 'Fires when a ScriptDocument is closed in Studio.' },
    { label: 'TextDocumentDidChange', kind: 'property', signature: 'ScriptEditorService.TextDocumentDidChange: RBXScriptSignal', documentation: 'Fires when text changes inside an open ScriptDocument.' },
  ],
  StudioService: [
    { label: 'PromptImportFileAsync', kind: 'method', signature: 'StudioService:PromptImportFileAsync(fileTypeFilter: {string}): File?', documentation: 'Prompts the user to pick a single local file.' },
    { label: 'PromptImportFilesAsync', kind: 'method', signature: 'StudioService:PromptImportFilesAsync(fileTypeFilter: {string}): {File}?', documentation: 'Prompts the user to pick one or more local files.' },
    { label: 'GetUserId', kind: 'method', signature: 'StudioService:GetUserId(): number', documentation: 'Returns the UserId of the logged-in Studio user, or 0.' },
    { label: 'GetClassIcon', kind: 'method', signature: 'StudioService:GetClassIcon(className: string): {Image: string, ImageRectOffset: Vector2, ImageRectSize: Vector2}', documentation: 'Returns Explorer icon sprite metadata for className.' },
    { label: 'ActiveScript', kind: 'property', signature: 'StudioService.ActiveScript: Instance?', documentation: 'The LuaSourceContainer currently focused in the Script Editor.' },
    { label: 'GridSize', kind: 'property', signature: 'StudioService.GridSize: number', documentation: 'Current Move snap increment in studs.' },
    { label: 'RotateIncrement', kind: 'property', signature: 'StudioService.RotateIncrement: number', documentation: 'Current Rotate snap increment in degrees.' },
    { label: 'UseLocalSpace', kind: 'property', signature: 'StudioService.UseLocalSpace: boolean', documentation: 'Whether transform draggers operate in local object space.' },
  ],
  MessagingService: [
    { label: 'PublishAsync', kind: 'method', signature: 'MessagingService:PublishAsync(topic: string, message: any): ()', documentation: 'Publishes a cross-server message to all subscribers on topic.' },
    { label: 'SubscribeAsync', kind: 'method', signature: 'MessagingService:SubscribeAsync(topic: string, callback: ({Data: any, Sent: number}) -> ()): RBXScriptConnection', documentation: 'Subscribes to cross-server messages published on topic.' },
  ],
  MemoryStoreService: [
    { label: 'GetSortedMap', kind: 'method', signature: 'MemoryStoreService:GetSortedMap(name: string): MemoryStoreSortedMap', documentation: 'Returns a named ephemeral sorted key-value map.' },
    { label: 'GetQueue', kind: 'method', signature: 'MemoryStoreService:GetQueue(name: string, invisibilityTimeout?: number): MemoryStoreQueue', documentation: 'Returns a named ephemeral FIFO/priority queue.' },
    { label: 'GetHashMap', kind: 'method', signature: 'MemoryStoreService:GetHashMap(name: string): MemoryStoreHashMap', documentation: 'Returns a named ephemeral hash map.' },
  ],
  BadgeService: [
    { label: 'AwardBadge', kind: 'method', signature: 'BadgeService:AwardBadge(userId: number, badgeId: number): boolean', documentation: 'Awards a badge to the player with userId.' },
    { label: 'UserHasBadgeAsync', kind: 'method', signature: 'BadgeService:UserHasBadgeAsync(userId: number, badgeId: number): boolean', documentation: 'Returns true if userId owns badgeId.' },
    { label: 'GetBadgeInfoAsync', kind: 'method', signature: 'BadgeService:GetBadgeInfoAsync(badgeId: number): {Name: string, Description: string, IconImageId: number, IsEnabled: boolean}', documentation: 'Fetches metadata for badgeId.' },
  ],
  GroupService: [
    { label: 'GetGroupInfoAsync', kind: 'method', signature: 'GroupService:GetGroupInfoAsync(groupId: number): {[string]: any}', documentation: 'Fetches group name, owner, emblem, and roles.' },
    { label: 'GetGroupsAsync', kind: 'method', signature: 'GroupService:GetGroupsAsync(userId: number): {{[string]: any}}', documentation: 'Returns all groups that userId belongs to.' },
  ],
  ProximityPromptService: [
    { label: 'Enabled', kind: 'property', signature: 'ProximityPromptService.Enabled: boolean', documentation: 'Whether ProximityPrompts are globally enabled.' },
    { label: 'MaxPromptsVisible', kind: 'property', signature: 'ProximityPromptService.MaxPromptsVisible: number', documentation: 'Maximum number of ProximityPrompts shown simultaneously.' },
    { label: 'PromptTriggered', kind: 'property', signature: 'ProximityPromptService.PromptTriggered: RBXScriptSignal', documentation: 'Fires when a player triggers any ProximityPrompt.' },
    { label: 'PromptButtonHoldBegan', kind: 'property', signature: 'ProximityPromptService.PromptButtonHoldBegan: RBXScriptSignal', documentation: 'Fires when a player starts holding a ProximityPrompt input.' },
    { label: 'PromptButtonHoldEnded', kind: 'property', signature: 'ProximityPromptService.PromptButtonHoldEnded: RBXScriptSignal', documentation: 'Fires when a player releases a ProximityPrompt input.' },
  ],
  GuiService: [
    { label: 'GetGuiInset', kind: 'method', signature: 'GuiService:GetGuiInset(): (Vector2, Vector2)', documentation: 'Returns top-left and bottom-right safe-area inset offsets in pixels.' },
    { label: 'IsTenFootInterface', kind: 'method', signature: 'GuiService:IsTenFootInterface(): boolean', documentation: 'Returns true when running on a console 10-foot UI.' },
    { label: 'SelectedObject', kind: 'property', signature: 'GuiService.SelectedObject: GuiObject?', documentation: 'Currently gamepad-focused GuiObject.' },
    { label: 'MenuOpened', kind: 'property', signature: 'GuiService.MenuOpened: RBXScriptSignal', documentation: 'Fires when the Roblox Escape menu opens.' },
    { label: 'MenuClosed', kind: 'property', signature: 'GuiService.MenuClosed: RBXScriptSignal', documentation: 'Fires when the Roblox Escape menu closes.' },
  ],
  LogService: [
    { label: 'GetLogHistory', kind: 'method', signature: 'LogService:GetLogHistory(): {{message: string, messageType: Enum.MessageType, timestamp: number}}', documentation: 'Returns recent Output log entries.' },
    { label: 'MessageOut', kind: 'property', signature: 'LogService.MessageOut: RBXScriptSignal', documentation: 'Fires whenever a message is printed to Output.' },
  ],
  PhysicsService: [
    { label: 'RegisterCollisionGroup', kind: 'method', signature: 'PhysicsService:RegisterCollisionGroup(name: string): ()', documentation: 'Registers a new named collision group (up to 32 groups).' },
    { label: 'UnregisterCollisionGroup', kind: 'method', signature: 'PhysicsService:UnregisterCollisionGroup(name: string): ()', documentation: 'Unregisters an existing custom collision group.' },
    { label: 'RenameCollisionGroup', kind: 'method', signature: 'PhysicsService:RenameCollisionGroup(from: string, to: string): ()', documentation: 'Renames an existing collision group.' },
    { label: 'CollisionGroupSetCollidable', kind: 'method', signature: 'PhysicsService:CollisionGroupSetCollidable(name1: string, name2: string, collidable: boolean): ()', documentation: 'Sets whether parts in name1 and name2 collide with each other.' },
    { label: 'CollisionGroupsAreCollidable', kind: 'method', signature: 'PhysicsService:CollisionGroupsAreCollidable(name1: string, name2: string): boolean', documentation: 'Returns true if parts in name1 and name2 collide.' },
    { label: 'IsCollisionGroupRegistered', kind: 'method', signature: 'PhysicsService:IsCollisionGroupRegistered(name: string): boolean', documentation: 'Returns true if a collision group with name exists.' },
    { label: 'GetRegisteredCollisionGroups', kind: 'method', signature: 'PhysicsService:GetRegisteredCollisionGroups(): {{name: string, mask: number}}', documentation: 'Returns metadata for all registered collision groups.' },
    { label: 'GetMaxCollisionGroups', kind: 'method', signature: 'PhysicsService:GetMaxCollisionGroups(): number', documentation: 'Returns the maximum number of collision groups supported (32).' },
  ],
  TextService: [
    { label: 'GetTextBoundsAsync', kind: 'method', signature: 'TextService:GetTextBoundsAsync(params: GetTextBoundsParams): Vector2', documentation: 'Computes the rendered pixel dimensions of text for a Font and size.' },
    { label: 'GetTextSize', kind: 'method', signature: 'TextService:GetTextSize(string: string, fontSize: number, font: Enum.Font, frameSize: Vector2): Vector2', documentation: 'Legacy synchronous text measurement (prefer GetTextBoundsAsync).' },
    { label: 'FilterStringAsync', kind: 'method', signature: 'TextService:FilterStringAsync(stringToFilter: string, fromUserId: number, textContext?: Enum.TextFilterContext): TextFilterResult', documentation: 'Filters user-generated text for safety and compliance.' },
  ],
  ContentProvider: [
    { label: 'PreloadAsync', kind: 'method', signature: 'ContentProvider:PreloadAsync(contentIdList: {Instance | string}, callbackFunction?: (string, Enum.AssetFetchStatus) -> ()): ()', documentation: 'Yields until all listed assets or Instances have finished loading.' },
    { label: 'GetAssetFetchStatus', kind: 'method', signature: 'ContentProvider:GetAssetFetchStatus(contentId: string): Enum.AssetFetchStatus', documentation: 'Returns the current fetch status of contentId.' },
    { label: 'GetAssetFetchStatusChangedSignal', kind: 'method', signature: 'ContentProvider:GetAssetFetchStatusChangedSignal(contentId: string): RBXScriptSignal', documentation: 'Returns a signal that fires when the fetch status of contentId changes.' },
    { label: 'RequestQueueSize', kind: 'property', signature: 'ContentProvider.RequestQueueSize: number', documentation: 'Number of pending asset download requests.' },
  ],
  LocalizationService: [
    { label: 'GetTranslatorForPlayerAsync', kind: 'method', signature: 'LocalizationService:GetTranslatorForPlayerAsync(player: Player): Translator', documentation: 'Returns a Translator configured for the player locale.' },
    { label: 'GetCountryRegionForPlayerAsync', kind: 'method', signature: 'LocalizationService:GetCountryRegionForPlayerAsync(player: Player): string', documentation: 'Returns the ISO 3166-1 alpha-2 country/region code for player.' },
    { label: 'RobloxLocaleId', kind: 'property', signature: 'LocalizationService.RobloxLocaleId: string', documentation: 'Active Roblox client locale identifier (e.g. "en-us").' },
    { label: 'SystemLocaleId', kind: 'property', signature: 'LocalizationService.SystemLocaleId: string', documentation: 'Operating system locale identifier.' },
  ],
  PolicyService: [
    { label: 'GetPolicyInfoForPlayerAsync', kind: 'method', signature: 'PolicyService:GetPolicyInfoForPlayerAsync(player: Player): {[string]: any}', documentation: 'Returns regional compliance policy flags for player.' },
  ],
  VoiceChatService: [
    { label: 'IsVoiceEnabledForUserIdAsync', kind: 'method', signature: 'VoiceChatService:IsVoiceEnabledForUserIdAsync(userId: number): boolean', documentation: 'Returns true if spatial voice chat is enabled for userId.' },
    { label: 'UseAudioApi', kind: 'property', signature: 'VoiceChatService.UseAudioApi: Enum.AudioApiRollout', documentation: 'Controls whether VoiceChat uses the new AudioDeviceInput/AudioEmitter graph.' },
    { label: 'EnableDefaultVoice', kind: 'property', signature: 'VoiceChatService.EnableDefaultVoice: boolean', documentation: 'Whether default proximity voice wiring is enabled.' },
  ],
  CaptureService: [
    { label: 'CaptureScreenshot', kind: 'method', signature: 'CaptureService:CaptureScreenshot(onCaptureReady: (string) -> ()): ()', documentation: 'Captures a screenshot of the 3D viewport and invokes onCaptureReady with its content ID.' },
    { label: 'PromptSaveCapturesToGallery', kind: 'method', signature: 'CaptureService:PromptSaveCapturesToGallery(contentIds: {string}, resultCallback: ({[string]: boolean}) -> ()): ()', documentation: 'Prompts the user to save captured screenshots to their gallery.' },
  ],
  StarterGui: [
    { label: 'SetCoreGuiEnabled', kind: 'method', signature: 'StarterGui:SetCoreGuiEnabled(coreGuiType: Enum.CoreGuiType, enabled: boolean): ()', documentation: 'Enables or disables a built-in CoreGui element on the client.' },
    { label: 'GetCoreGuiEnabled', kind: 'method', signature: 'StarterGui:GetCoreGuiEnabled(coreGuiType: Enum.CoreGuiType): boolean', documentation: 'Returns true if the specified CoreGui element is currently enabled.' },
    { label: 'SetCore', kind: 'method', signature: 'StarterGui:SetCore(parameterName: string, value: any): ()', documentation: 'Invokes a CoreGui command (e.g. "SendNotification", "ResetButtonCallback").' },
    { label: 'GetCore', kind: 'method', signature: 'StarterGui:GetCore(parameterName: string): any', documentation: 'Reads a CoreGui state value (e.g. "ChatActive").' },
  ],
  StarterPlayer: [
    { label: 'CharacterWalkSpeed', kind: 'property', signature: 'StarterPlayer.CharacterWalkSpeed: number', documentation: 'Default Humanoid.WalkSpeed for newly spawned player characters.' },
    { label: 'CharacterJumpPower', kind: 'property', signature: 'StarterPlayer.CharacterJumpPower: number', documentation: 'Default Humanoid.JumpPower when CharacterUseJumpPower is true.' },
    { label: 'CharacterJumpHeight', kind: 'property', signature: 'StarterPlayer.CharacterJumpHeight: number', documentation: 'Default Humanoid.JumpHeight when CharacterUseJumpPower is false.' },
    { label: 'CharacterUseJumpPower', kind: 'property', signature: 'StarterPlayer.CharacterUseJumpPower: boolean', documentation: 'Whether characters jump using JumpPower instead of JumpHeight.' },
    { label: 'CameraMaxZoomDistance', kind: 'property', signature: 'StarterPlayer.CameraMaxZoomDistance: number', documentation: 'Maximum distance in studs the player camera can zoom out.' },
    { label: 'CameraMinZoomDistance', kind: 'property', signature: 'StarterPlayer.CameraMinZoomDistance: number', documentation: 'Minimum distance in studs the player camera can zoom in.' },
    { label: 'EnableMouseLockOption', kind: 'property', signature: 'StarterPlayer.EnableMouseLockOption: boolean', documentation: 'Whether Shift-Lock camera mode is available to players.' },
    { label: 'LoadCharacterAppearance', kind: 'property', signature: 'StarterPlayer.LoadCharacterAppearance: boolean', documentation: 'Whether player avatars automatically load their Roblox appearance.' },
  ],
  Teams: [
    { label: 'GetTeams', kind: 'method', signature: 'Teams:GetTeams(): {Team}', documentation: 'Returns an array of all Team instances inside Teams.' },
  ],
  GeometryService: [
    { label: 'UnionAsync', kind: 'method', signature: 'GeometryService:UnionAsync(part: BasePart, parts: {BasePart}, options?: table): {BasePart}', documentation: 'Computes the CSG boolean union of part with parts.' },
    { label: 'SubtractAsync', kind: 'method', signature: 'GeometryService:SubtractAsync(part: BasePart, parts: {BasePart}, options?: table): {BasePart}', documentation: 'Computes the CSG boolean difference subtracting parts from part.' },
    { label: 'IntersectAsync', kind: 'method', signature: 'GeometryService:IntersectAsync(part: BasePart, parts: {BasePart}, options?: table): {BasePart}', documentation: 'Computes the CSG boolean intersection of part with parts.' },
  ],
  InsertService: [
    { label: 'LoadAsset', kind: 'method', signature: 'InsertService:LoadAsset(assetId: number): Model', documentation: 'Loads an authorized Roblox model asset into a Model container on the server.' },
    { label: 'CreateMeshPartAsync', kind: 'method', signature: 'InsertService:CreateMeshPartAsync(meshId: string, collisionFidelity: Enum.CollisionFidelity, renderFidelity: Enum.RenderFidelity): MeshPart', documentation: 'Creates a MeshPart with the given meshId and fidelity settings.' },
  ],
  AnalyticsService: [
    { label: 'LogOnboardingFunnelStepEvent', kind: 'method', signature: 'AnalyticsService:LogOnboardingFunnelStepEvent(player: Player, step: number, stepName?: string, customFields?: {[string]: any}): ()', documentation: 'Logs a step in the player onboarding funnel.' },
    { label: 'LogFunnelStepEvent', kind: 'method', signature: 'AnalyticsService:LogFunnelStepEvent(player: Player, funnelName: string, funnelSessionId?: string, step?: number, stepName?: string, customFields?: {[string]: any}): ()', documentation: 'Logs a custom conversion funnel step event.' },
    { label: 'LogEconomyEvent', kind: 'method', signature: 'AnalyticsService:LogEconomyEvent(player: Player, flowType: Enum.AnalyticsEconomyFlowType, currencyType: string, amount: number, endingBalance: number, transactionType: string, itemSku?: string, customFields?: {[string]: any}): ()', documentation: 'Logs an in-experience economy source or sink event.' },
    { label: 'LogCustomEvent', kind: 'method', signature: 'AnalyticsService:LogCustomEvent(player: Player, eventName: string, value?: number, customFields?: {[string]: any}): ()', documentation: 'Logs a custom telemetry metric event.' },
  ],
  ReplicatedStorage: [],
  ServerScriptService: [],
  ServerStorage: [],
  ReplicatedFirst: [
    { label: 'RemoveDefaultLoadingScreen', kind: 'method', signature: 'ReplicatedFirst:RemoveDefaultLoadingScreen(): ()', documentation: 'Immediately dismisses the default Roblox place loading screen.' },
  ],
  DragDetector: [
    { label: 'SetDragStyleFunction', kind: 'method', signature: 'DragDetector:SetDragStyleFunction(fn: (Ray) -> CFrame): RBXScriptConnection', documentation: 'Registers a custom Scriptable drag style function.' },
    { label: 'AddConstraintFunction', kind: 'method', signature: 'DragDetector:AddConstraintFunction(priority: number, fn: (CFrame) -> CFrame?): RBXScriptConnection', documentation: 'Adds a prioritized constraint callback to modify proposed drag CFrames.' },
    { label: 'GetReferenceFrame', kind: 'method', signature: 'DragDetector:GetReferenceFrame(): CFrame', documentation: 'Returns the active reference CFrame for drag axes.' },
    { label: 'DragStyle', kind: 'property', signature: 'DragDetector.DragStyle: Enum.DragDetectorDragStyle', documentation: 'Constraint mode used to map cursor rays to drag motion.' },
    { label: 'ResponseStyle', kind: 'property', signature: 'DragDetector.ResponseStyle: Enum.DragDetectorResponseStyle', documentation: 'How drag motion is applied (Geometric, Physical, Custom).' },
    { label: 'PermissionPolicy', kind: 'property', signature: 'DragDetector.PermissionPolicy: Enum.DragDetectorPermissionPolicy', documentation: 'Controls which players are permitted to drag this object.' },
    { label: 'DragFrame', kind: 'property', signature: 'DragDetector.DragFrame: CFrame', documentation: 'Cumulative CFrame offset from the initial drag origin.' },
    { label: 'Enabled', kind: 'property', signature: 'DragDetector.Enabled: boolean', documentation: 'Whether the DragDetector responds to player input.' },
    { label: 'DragStart', kind: 'property', signature: 'DragDetector.DragStart: RBXScriptSignal', documentation: 'Fires when a player begins dragging.' },
    { label: 'DragContinue', kind: 'property', signature: 'DragDetector.DragContinue: RBXScriptSignal', documentation: 'Fires continuously while a player drags.' },
    { label: 'DragEnd', kind: 'property', signature: 'DragDetector.DragEnd: RBXScriptSignal', documentation: 'Fires when a player finishes dragging.' },
  ],
  Highlight: [
    { label: 'Adornee', kind: 'property', signature: 'Highlight.Adornee: Instance?', documentation: 'Target Model or BasePart highlighted (defaults to Parent).' },
    { label: 'DepthMode', kind: 'property', signature: 'Highlight.DepthMode: Enum.HighlightDepthMode', documentation: 'Whether the highlight renders AlwaysOnTop or Occluded.' },
    { label: 'Enabled', kind: 'property', signature: 'Highlight.Enabled: boolean', documentation: 'Whether the Highlight effect is visible.' },
    { label: 'FillColor', kind: 'property', signature: 'Highlight.FillColor: Color3', documentation: 'Interior fill color of the highlight.' },
    { label: 'FillTransparency', kind: 'property', signature: 'Highlight.FillTransparency: number', documentation: 'Interior fill transparency in [0, 1].' },
    { label: 'OutlineColor', kind: 'property', signature: 'Highlight.OutlineColor: Color3', documentation: 'Silhouette outline color of the highlight.' },
    { label: 'OutlineTransparency', kind: 'property', signature: 'Highlight.OutlineTransparency: number', documentation: 'Silhouette outline transparency in [0, 1].' },
  ],
  SelectionBox: [
    { label: 'Adornee', kind: 'property', signature: 'SelectionBox.Adornee: Instance?', documentation: 'Target BasePart or Model framed by the SelectionBox.' },
    { label: 'Color3', kind: 'property', signature: 'SelectionBox.Color3: Color3', documentation: 'Edge line color of the SelectionBox.' },
    { label: 'LineThickness', kind: 'property', signature: 'SelectionBox.LineThickness: number', documentation: 'Edge stroke thickness in studs.' },
    { label: 'SurfaceColor3', kind: 'property', signature: 'SelectionBox.SurfaceColor3: Color3', documentation: 'Face fill tint color of the SelectionBox.' },
    { label: 'SurfaceTransparency', kind: 'property', signature: 'SelectionBox.SurfaceTransparency: number', documentation: 'Face fill transparency in [0, 1].' },
    { label: 'StudioSelectionBox', kind: 'property', signature: 'SelectionBox.StudioSelectionBox: boolean', documentation: 'Whether to render with screen-space Studio selection box styling.' },
  ],
  ColorGradingEffect: [
    { label: 'Enabled', kind: 'property', signature: 'ColorGradingEffect.Enabled: boolean', documentation: 'Whether this ColorGradingEffect is active.' },
    { label: 'TonemapperPreset', kind: 'property', signature: 'ColorGradingEffect.TonemapperPreset: Enum.TonemapperPreset', documentation: 'Tonemapping preset curve (Default or Retro).' },
  ],
  BloomEffect: [
    { label: 'Enabled', kind: 'property', signature: 'BloomEffect.Enabled: boolean', documentation: 'Whether the bloom glow effect is active.' },
    { label: 'Intensity', kind: 'property', signature: 'BloomEffect.Intensity: number', documentation: 'Overall bloom glow intensity.' },
    { label: 'Size', kind: 'property', signature: 'BloomEffect.Size: number', documentation: 'Spread radius of the bloom glow in pixels.' },
    { label: 'Threshold', kind: 'property', signature: 'BloomEffect.Threshold: number', documentation: 'Minimum brightness required for pixels to bloom.' },
  ],
  BlurEffect: [
    { label: 'Enabled', kind: 'property', signature: 'BlurEffect.Enabled: boolean', documentation: 'Whether the fullscreen Gaussian blur is active.' },
    { label: 'Size', kind: 'property', signature: 'BlurEffect.Size: number', documentation: 'Blur kernel radius in pixels [0, 56].' },
  ],
  ColorCorrectionEffect: [
    { label: 'Enabled', kind: 'property', signature: 'ColorCorrectionEffect.Enabled: boolean', documentation: 'Whether color correction is active.' },
    { label: 'Brightness', kind: 'property', signature: 'ColorCorrectionEffect.Brightness: number', documentation: 'Brightness offset in [-1, 1].' },
    { label: 'Contrast', kind: 'property', signature: 'ColorCorrectionEffect.Contrast: number', documentation: 'Contrast adjustment in [-1, 1].' },
    { label: 'Saturation', kind: 'property', signature: 'ColorCorrectionEffect.Saturation: number', documentation: 'Color saturation adjustment in [-1, 1].' },
    { label: 'TintColor', kind: 'property', signature: 'ColorCorrectionEffect.TintColor: Color3', documentation: 'Multiplicative tint color applied to the frame.' },
  ],
  DepthOfFieldEffect: [
    { label: 'Enabled', kind: 'property', signature: 'DepthOfFieldEffect.Enabled: boolean', documentation: 'Whether depth of field blur is active.' },
    { label: 'FarIntensity', kind: 'property', signature: 'DepthOfFieldEffect.FarIntensity: number', documentation: 'Blur intensity beyond the focus zone [0, 1].' },
    { label: 'FocusDistance', kind: 'property', signature: 'DepthOfFieldEffect.FocusDistance: number', documentation: 'Distance in studs to the focal plane.' },
    { label: 'InFocusRadius', kind: 'property', signature: 'DepthOfFieldEffect.InFocusRadius: number', documentation: 'Sharp depth range in studs around FocusDistance.' },
    { label: 'NearIntensity', kind: 'property', signature: 'DepthOfFieldEffect.NearIntensity: number', documentation: 'Blur intensity closer than the focus zone [0, 1].' },
  ],
  SunRaysEffect: [
    { label: 'Enabled', kind: 'property', signature: 'SunRaysEffect.Enabled: boolean', documentation: 'Whether volumetric sun rays are active.' },
    { label: 'Intensity', kind: 'property', signature: 'SunRaysEffect.Intensity: number', documentation: 'Opacity of sun rays [0, 1].' },
    { label: 'Spread', kind: 'property', signature: 'SunRaysEffect.Spread: number', documentation: 'Width/dispersion of sun rays [0, 1].' },
  ],
  HumanoidDescription: [
    { label: 'BodyTypeScale', kind: 'property', signature: 'HumanoidDescription.BodyTypeScale: number', documentation: 'Rthro body type scale factor [0, 1].' },
    { label: 'DepthScale', kind: 'property', signature: 'HumanoidDescription.DepthScale: number', documentation: 'Character front-to-back depth scale multiplier.' },
    { label: 'HeadScale', kind: 'property', signature: 'HumanoidDescription.HeadScale: number', documentation: 'Character head scale multiplier.' },
    { label: 'HeightScale', kind: 'property', signature: 'HumanoidDescription.HeightScale: number', documentation: 'Character height scale multiplier.' },
    { label: 'ProportionScale', kind: 'property', signature: 'HumanoidDescription.ProportionScale: number', documentation: 'Rthro proportion scale factor [0, 1].' },
    { label: 'WidthScale', kind: 'property', signature: 'HumanoidDescription.WidthScale: number', documentation: 'Character width scale multiplier.' },
    { label: 'Shirt', kind: 'property', signature: 'HumanoidDescription.Shirt: number', documentation: 'Asset ID for the classic Shirt.' },
    { label: 'Pants', kind: 'property', signature: 'HumanoidDescription.Pants: number', documentation: 'Asset ID for the classic Pants.' },
    { label: 'Face', kind: 'property', signature: 'HumanoidDescription.Face: number', documentation: 'Asset ID for the classic Face decal.' },
    { label: 'HeadColor', kind: 'property', signature: 'HumanoidDescription.HeadColor: Color3', documentation: 'Skin tone color of the head.' },
    { label: 'TorsoColor', kind: 'property', signature: 'HumanoidDescription.TorsoColor: Color3', documentation: 'Skin tone color of the torso.' },
  ],
  Fire: [
    { label: 'Color', kind: 'property', signature: 'Fire.Color: Color3', documentation: 'Outer flame color.' },
    { label: 'SecondaryColor', kind: 'property', signature: 'Fire.SecondaryColor: Color3', documentation: 'Inner core flame color.' },
    { label: 'Heat', kind: 'property', signature: 'Fire.Heat: number', documentation: 'Flame velocity/height factor [-25, 25].' },
    { label: 'Size', kind: 'property', signature: 'Fire.Size: number', documentation: 'Flame radius in studs [2, 30].' },
    { label: 'TimeScale', kind: 'property', signature: 'Fire.TimeScale: number', documentation: 'Playback speed multiplier [0, 1].' },
    { label: 'Enabled', kind: 'property', signature: 'Fire.Enabled: boolean', documentation: 'Whether fire particles emit.' },
  ],
  Smoke: [
    { label: 'Color', kind: 'property', signature: 'Smoke.Color: Color3', documentation: 'Tint color of smoke puffs.' },
    { label: 'Opacity', kind: 'property', signature: 'Smoke.Opacity: number', documentation: 'Smoke puff opacity [0, 1].' },
    { label: 'RiseVelocity', kind: 'property', signature: 'Smoke.RiseVelocity: number', documentation: 'Upward drift speed in studs/s [-25, 25].' },
    { label: 'Size', kind: 'property', signature: 'Smoke.Size: number', documentation: 'Smoke puff radius in studs [0.1, 100].' },
    { label: 'TimeScale', kind: 'property', signature: 'Smoke.TimeScale: number', documentation: 'Playback speed multiplier [0, 1].' },
    { label: 'Enabled', kind: 'property', signature: 'Smoke.Enabled: boolean', documentation: 'Whether smoke particles emit.' },
  ],
  Sparkles: [
    { label: 'SparkleColor', kind: 'property', signature: 'Sparkles.SparkleColor: Color3', documentation: 'Color of emitted sparkle particles.' },
    { label: 'TimeScale', kind: 'property', signature: 'Sparkles.TimeScale: number', documentation: 'Playback speed multiplier [0, 1].' },
    { label: 'Enabled', kind: 'property', signature: 'Sparkles.Enabled: boolean', documentation: 'Whether sparkle particles emit.' },
  ],
  Explosion: [
    { label: 'Position', kind: 'property', signature: 'Explosion.Position: Vector3', documentation: 'World-space origin of the explosion.' },
    { label: 'BlastRadius', kind: 'property', signature: 'Explosion.BlastRadius: number', documentation: 'Radius in studs affected by the blast.' },
    { label: 'BlastPressure', kind: 'property', signature: 'Explosion.BlastPressure: number', documentation: 'Physics impulse magnitude applied to unanchored parts.' },
    { label: 'DestroyJointRadiusPercent', kind: 'property', signature: 'Explosion.DestroyJointRadiusPercent: number', documentation: 'Fraction of BlastRadius inside which joints break [0, 1].' },
    { label: 'Visible', kind: 'property', signature: 'Explosion.Visible: boolean', documentation: 'Whether the explosion fireball renders.' },
    { label: 'Hit', kind: 'property', signature: 'Explosion.Hit: RBXScriptSignal', documentation: 'Fires with (part, distance) for each BasePart hit by the blast.' },
  ],
  ForceField: [
    { label: 'Visible', kind: 'property', signature: 'ForceField.Visible: boolean', documentation: 'Whether the protective ForceField shimmer renders.' },
  ],
  Team: [
    { label: 'GetPlayers', kind: 'method', signature: 'Team:GetPlayers(): {Player}', documentation: 'Returns all Players currently assigned to this Team.' },
    { label: 'TeamColor', kind: 'property', signature: 'Team.TeamColor: BrickColor', documentation: 'Color identifying this Team.' },
    { label: 'AutoAssignable', kind: 'property', signature: 'Team.AutoAssignable: boolean', documentation: 'Whether joining players may be automatically placed on this Team.' },
    { label: 'PlayerAdded', kind: 'property', signature: 'Team.PlayerAdded: RBXScriptSignal', documentation: 'Fires with (player) when a Player joins this Team.' },
    { label: 'PlayerRemoved', kind: 'property', signature: 'Team.PlayerRemoved: RBXScriptSignal', documentation: 'Fires with (player) when a Player leaves this Team.' },
  ],
  Animation: [
    { label: 'AnimationId', kind: 'property', signature: 'Animation.AnimationId: string', documentation: 'Asset URI (`rbxassetid://...`) of the KeyframeSequence/CurveAnimation.' },
  ],
  UnionOperation: [
    { label: 'CollisionFidelity', kind: 'property', signature: 'TriangleMeshPart.CollisionFidelity: Enum.CollisionFidelity', documentation: 'Physics collision hull approximation mode.' },
    { label: 'RenderFidelity', kind: 'property', signature: 'TriangleMeshPart.RenderFidelity: Enum.RenderFidelity', documentation: 'LOD rendering fidelity mode.' },
    { label: 'UsePartColor', kind: 'property', signature: 'PartOperation.UsePartColor: boolean', documentation: 'Whether to override component part colors with the UnionOperation Color.' },
    { label: 'SmoothingAngle', kind: 'property', signature: 'PartOperation.SmoothingAngle: number', documentation: 'Max face-normal angle in degrees for smooth shading.' },
  ],
  NegateOperation: [
    { label: 'UsePartColor', kind: 'property', signature: 'PartOperation.UsePartColor: boolean', documentation: 'Whether to override component part colors with this PartOperation Color.' },
    { label: 'CollisionFidelity', kind: 'property', signature: 'TriangleMeshPart.CollisionFidelity: Enum.CollisionFidelity', documentation: 'Physics collision hull approximation mode.' },
  ],
  IntersectOperation: [
    { label: 'UsePartColor', kind: 'property', signature: 'PartOperation.UsePartColor: boolean', documentation: 'Whether to override component part colors with this PartOperation Color.' },
    { label: 'CollisionFidelity', kind: 'property', signature: 'TriangleMeshPart.CollisionFidelity: Enum.CollisionFidelity', documentation: 'Physics collision hull approximation mode.' },
  ],
  ControllerManager: [
    { label: 'RootPart', kind: 'property', signature: 'ControllerManager.RootPart: BasePart?', documentation: 'Root BasePart driven by this ControllerManager.' },
    { label: 'ActiveController', kind: 'property', signature: 'ControllerManager.ActiveController: ControllerBase?', documentation: 'Currently active movement controller instance.' },
    { label: 'GroundSensor', kind: 'property', signature: 'ControllerManager.GroundSensor: ControllerPartSensor?', documentation: 'Sensor detecting ground contact below the character.' },
    { label: 'BaseMoveSpeed', kind: 'property', signature: 'ControllerManager.BaseMoveSpeed: number', documentation: 'Default maximum movement speed in studs/s.' },
    { label: 'MovingDirection', kind: 'property', signature: 'ControllerManager.MovingDirection: Vector3', documentation: 'Desired world-space movement direction vector.' },
    { label: 'FacingDirection', kind: 'property', signature: 'ControllerManager.FacingDirection: Vector3', documentation: 'Desired forward facing direction vector.' },
  ],
  GroundController: [
    { label: 'GroundOffset', kind: 'property', signature: 'GroundController.GroundOffset: number', documentation: 'Desired height in studs above the sensed ground plane.' },
    { label: 'AccelerationTime', kind: 'property', signature: 'GroundController.AccelerationTime: number', documentation: 'Time in seconds to accelerate to full speed.' },
    { label: 'DecelerationTime', kind: 'property', signature: 'GroundController.DecelerationTime: number', documentation: 'Time in seconds to decelerate to a stop.' },
    { label: 'BalanceMaxTorque', kind: 'property', signature: 'GroundController.BalanceMaxTorque: number', documentation: 'Maximum torque used to keep the character upright.' },
  ],
  AirController: [
    { label: 'MoveMaxForce', kind: 'property', signature: 'AirController.MoveMaxForce: number', documentation: 'Maximum air-control horizontal force.' },
    { label: 'LinearImpulse', kind: 'property', signature: 'AirController.LinearImpulse: Vector3', documentation: 'Instantaneous impulse applied on the next step (used for jumping).' },
    { label: 'BalanceMaxTorque', kind: 'property', signature: 'AirController.BalanceMaxTorque: number', documentation: 'Maximum torque maintaining upright posture in mid-air.' },
  ],
  SwimController: [
    { label: 'AccelerationTime', kind: 'property', signature: 'SwimController.AccelerationTime: number', documentation: 'Time in seconds to reach target swim velocity.' },
    { label: 'PitchMaxTorque', kind: 'property', signature: 'SwimController.PitchMaxTorque: number', documentation: 'Maximum pitch torque while swimming.' },
  ],
  ClimbController: [
    { label: 'AccelerationTime', kind: 'property', signature: 'ClimbController.AccelerationTime: number', documentation: 'Time in seconds to reach target climb velocity.' },
    { label: 'BalanceMaxTorque', kind: 'property', signature: 'ClimbController.BalanceMaxTorque: number', documentation: 'Maximum torque aligning the character to the climbed surface.' },
  ],
  ControllerPartSensor: [
    { label: 'SensedPart', kind: 'property', signature: 'ControllerPartSensor.SensedPart: BasePart?', documentation: 'Read-only BasePart currently detected by this sensor.' },
    { label: 'HitFrame', kind: 'property', signature: 'ControllerPartSensor.HitFrame: CFrame', documentation: 'Read-only world CFrame of the sensed contact point.' },
    { label: 'HitNormal', kind: 'property', signature: 'ControllerPartSensor.HitNormal: Vector3', documentation: 'Read-only surface normal vector at the contact point.' },
    { label: 'SearchDistance', kind: 'property', signature: 'ControllerPartSensor.SearchDistance: number', documentation: 'Maximum detection distance in studs.' },
    { label: 'SensorMode', kind: 'property', signature: 'ControllerPartSensor.SensorMode: Enum.SensorMode', documentation: 'Detection mode (Floor or Ladder).' },
    { label: 'UpdateType', kind: 'property', signature: 'ControllerBase.UpdateType: Enum.SensorUpdateType', documentation: 'Whether sensor updates automatically or via Lua script.' },
  ],
  BuoyancySensor: [
    { label: 'FullySubmerged', kind: 'property', signature: 'BuoyancySensor.FullySubmerged: boolean', documentation: 'Read-only flag indicating whether the assembly is fully underwater.' },
    { label: 'TouchingSurface', kind: 'property', signature: 'BuoyancySensor.TouchingSurface: boolean', documentation: 'Read-only flag indicating whether the assembly touches a water surface.' },
  ],
  FluidForceSensor: [
    { label: 'CenterOfPressure', kind: 'property', signature: 'FluidForceSensor.CenterOfPressure: Vector3', documentation: 'Read-only world center of aerodynamic/hydrodynamic pressure.' },
    { label: 'Force', kind: 'property', signature: 'FluidForceSensor.Force: Vector3', documentation: 'Read-only net fluid force vector.' },
    { label: 'Torque', kind: 'property', signature: 'FluidForceSensor.Torque: Vector3', documentation: 'Read-only net fluid torque vector.' },
  ],
  IKControl: [
    { label: 'Type', kind: 'property', signature: 'IKControl.Type: Enum.IKControlType', documentation: 'IK solver mode (Transform, Position, Rotation, LookAt).' },
    { label: 'ChainRoot', kind: 'property', signature: 'IKControl.ChainRoot: Instance?', documentation: 'Root bone/part starting the IK chain.' },
    { label: 'EndEffector', kind: 'property', signature: 'IKControl.EndEffector: Instance?', documentation: 'Tip bone/part driven toward Target.' },
    { label: 'Target', kind: 'property', signature: 'IKControl.Target: Instance?', documentation: 'Target Instance/Attachment that EndEffector tracks.' },
    { label: 'Pole', kind: 'property', signature: 'IKControl.Pole: Instance?', documentation: 'Optional pole target biasing joint bend direction.' },
    { label: 'Weight', kind: 'property', signature: 'IKControl.Weight: number', documentation: 'Blend weight of the IK solution [0, 1].' },
    { label: 'SmoothTime', kind: 'property', signature: 'IKControl.SmoothTime: number', documentation: 'Smoothing time constant in seconds.' },
    { label: 'Enabled', kind: 'property', signature: 'IKControl.Enabled: boolean', documentation: 'Whether the IKControl solver is active.' },
  ],
  TextChatCommand: [
    { label: 'PrimaryAlias', kind: 'property', signature: 'TextChatCommand.PrimaryAlias: string', documentation: 'Primary slash command alias (e.g. "/help").' },
    { label: 'SecondaryAlias', kind: 'property', signature: 'TextChatCommand.SecondaryAlias: string', documentation: 'Optional secondary slash command alias.' },
    { label: 'Enabled', kind: 'property', signature: 'TextChatCommand.Enabled: boolean', documentation: 'Whether the command responds to player input.' },
    { label: 'Triggered', kind: 'property', signature: 'TextChatCommand.Triggered: RBXScriptSignal', documentation: 'Fires with (originTextSource, unfilteredText) when invoked.' },
  ],
  TextChannel: [
    { label: 'SendAsync', kind: 'method', signature: 'TextChannel:SendAsync(message: string, metadata?: string): TextChatMessage', documentation: 'Sends a chat message through this TextChannel.' },
    { label: 'DisplaySystemMessage', kind: 'method', signature: 'TextChannel:DisplaySystemMessage(systemMessage: string, metadata?: string): TextChatMessage', documentation: 'Displays a local system message in the chat window.' },
    { label: 'AddUserAsync', kind: 'method', signature: 'TextChannel:AddUserAsync(userId: number): (TextSource, boolean)', documentation: 'Adds a user TextSource to this TextChannel.' },
    { label: 'MessageReceived', kind: 'property', signature: 'TextChannel.MessageReceived: RBXScriptSignal', documentation: 'Fires when a TextChatMessage is received on this channel.' },
  ],
  Actor: [
    { label: 'SendMessage', kind: 'method', signature: 'Actor:SendMessage(topic: string, ...: any): ()', documentation: 'Sends a message to BindToMessage/BindToMessageParallel listeners on this Actor.' },
    { label: 'BindToMessage', kind: 'method', signature: 'Actor:BindToMessage(topic: string, callback: (...any) -> ()): RBXScriptConnection', documentation: 'Binds a serial callback to messages sent with SendMessage.' },
    { label: 'BindToMessageParallel', kind: 'method', signature: 'Actor:BindToMessageParallel(topic: string, callback: (...any) -> ()): RBXScriptConnection', documentation: 'Binds a parallel callback to run on a worker thread.' },
  ],
  Bone: [
    { label: 'Transform', kind: 'property', signature: 'Bone.Transform: CFrame', documentation: 'Local animation transform applied relative to the rest CFrame.' },
    { label: 'TransformedWorldCFrame', kind: 'property', signature: 'Bone.TransformedWorldCFrame: CFrame', documentation: 'Read-only final world-space CFrame after skinning transform.' },
  ],
  WrapLayer: [
    { label: 'Order', kind: 'property', signature: 'WrapLayer.Order: number', documentation: 'Stacking layer order for layered clothing accessories.' },
    { label: 'Puffiness', kind: 'property', signature: 'WrapLayer.Puffiness: number', documentation: 'Outward inflation offset for layered clothing [0, 1].' },
    { label: 'Enabled', kind: 'property', signature: 'WrapLayer.Enabled: boolean', documentation: 'Whether this WrapLayer deforms onto a WrapTarget.' },
  ],
  WrapTarget: [
    { label: 'Stiffness', kind: 'property', signature: 'WrapTarget.Stiffness: number', documentation: 'Resistance to deformation from outer WrapLayers [0, 1].' },
  ],
  Atmosphere: [
    { label: 'Density', kind: 'property', signature: 'Atmosphere.Density: number', documentation: 'Amount of atmospheric particles suspended in the air [0, 1].' },
    { label: 'Offset', kind: 'property', signature: 'Atmosphere.Offset: number', documentation: 'Controls how light passes between the camera and sky [0, 1].' },
    { label: 'Color', kind: 'property', signature: 'Atmosphere.Color: Color3', documentation: 'Subtle atmospheric scattering hue.' },
    { label: 'Decay', kind: 'property', signature: 'Atmosphere.Decay: Color3', documentation: 'Hue of the atmosphere away from the sun.' },
    { label: 'Glare', kind: 'property', signature: 'Atmosphere.Glare: number', documentation: 'Glow intensity around the sun disk [0, 10].' },
    { label: 'Haze', kind: 'property', signature: 'Atmosphere.Haze: number', documentation: 'Visible haziness near the horizon [0, 10].' },
  ],
  Clouds: [
    { label: 'Cover', kind: 'property', signature: 'Clouds.Cover: number', documentation: 'Fraction of the sky covered by volumetric clouds [0, 1].' },
    { label: 'Density', kind: 'property', signature: 'Clouds.Density: number', documentation: 'Thickness and opacity of cloud formations [0, 1].' },
    { label: 'Color', kind: 'property', signature: 'Clouds.Color: Color3', documentation: 'Tint color applied to volumetric clouds.' },
    { label: 'Enabled', kind: 'property', signature: 'Clouds.Enabled: boolean', documentation: 'Whether volumetric clouds are rendered.' },
  ],
  Sky: [
    { label: 'SkyboxBk', kind: 'property', signature: 'Sky.SkyboxBk: string', documentation: 'Asset URI for the back skybox face.' },
    { label: 'SkyboxDn', kind: 'property', signature: 'Sky.SkyboxDn: string', documentation: 'Asset URI for the bottom skybox face.' },
    { label: 'SkyboxFt', kind: 'property', signature: 'Sky.SkyboxFt: string', documentation: 'Asset URI for the front skybox face.' },
    { label: 'SkyboxLf', kind: 'property', signature: 'Sky.SkyboxLf: string', documentation: 'Asset URI for the left skybox face.' },
    { label: 'SkyboxRt', kind: 'property', signature: 'Sky.SkyboxRt: string', documentation: 'Asset URI for the right skybox face.' },
    { label: 'SkyboxUp', kind: 'property', signature: 'Sky.SkyboxUp: string', documentation: 'Asset URI for the top skybox face.' },
    { label: 'CelestialBodiesShown', kind: 'property', signature: 'Sky.CelestialBodiesShown: boolean', documentation: 'Whether the sun, moon, and stars are visible.' },
    { label: 'StarCount', kind: 'property', signature: 'Sky.StarCount: number', documentation: 'Number of procedural stars rendered at night.' },
    { label: 'SunAngularSize', kind: 'property', signature: 'Sky.SunAngularSize: number', documentation: 'Angular diameter of the sun disk in degrees.' },
    { label: 'MoonAngularSize', kind: 'property', signature: 'Sky.MoonAngularSize: number', documentation: 'Angular diameter of the moon disk in degrees.' },
  ],
  ParticleEmitter: [
    { label: 'Emit', kind: 'method', signature: 'ParticleEmitter:Emit(particleCount?: number): ()', documentation: 'Immediately emits particleCount particles from the emitter.' },
    { label: 'Clear', kind: 'method', signature: 'ParticleEmitter:Clear(): ()', documentation: 'Removes all currently active particles owned by this emitter.' },
    { label: 'Texture', kind: 'property', signature: 'ParticleEmitter.Texture: string', documentation: 'Asset URI for the particle sprite texture.' },
    { label: 'Color', kind: 'property', signature: 'ParticleEmitter.Color: ColorSequence', documentation: 'Color gradient over each particle lifetime.' },
    { label: 'Size', kind: 'property', signature: 'ParticleEmitter.Size: NumberSequence', documentation: 'Size curve over each particle lifetime.' },
    { label: 'Transparency', kind: 'property', signature: 'ParticleEmitter.Transparency: NumberSequence', documentation: 'Transparency curve over each particle lifetime.' },
    { label: 'Lifetime', kind: 'property', signature: 'ParticleEmitter.Lifetime: NumberRange', documentation: 'Min and max lifetime of spawned particles in seconds.' },
    { label: 'Rate', kind: 'property', signature: 'ParticleEmitter.Rate: number', documentation: 'Continuous emission rate in particles per second.' },
    { label: 'Speed', kind: 'property', signature: 'ParticleEmitter.Speed: NumberRange', documentation: 'Min and max initial particle speed in studs/s.' },
    { label: 'Orientation', kind: 'property', signature: 'ParticleEmitter.Orientation: Enum.ParticleOrientation', documentation: 'Billboard alignment mode for emitted particles.' },
    { label: 'Enabled', kind: 'property', signature: 'ParticleEmitter.Enabled: boolean', documentation: 'Whether continuous emission is active.' },
  ],
  Beam: [
    { label: 'Attachment0', kind: 'property', signature: 'Beam.Attachment0: Attachment?', documentation: 'Start Attachment defining the beam origin.' },
    { label: 'Attachment1', kind: 'property', signature: 'Beam.Attachment1: Attachment?', documentation: 'End Attachment defining the beam destination.' },
    { label: 'Texture', kind: 'property', signature: 'Beam.Texture: string', documentation: 'Asset URI for the beam texture.' },
    { label: 'Color', kind: 'property', signature: 'Beam.Color: ColorSequence', documentation: 'Color gradient along the beam length.' },
    { label: 'Transparency', kind: 'property', signature: 'Beam.Transparency: NumberSequence', documentation: 'Transparency curve along the beam length.' },
    { label: 'Width0', kind: 'property', signature: 'Beam.Width0: number', documentation: 'Beam width in studs at Attachment0.' },
    { label: 'Width1', kind: 'property', signature: 'Beam.Width1: number', documentation: 'Beam width in studs at Attachment1.' },
    { label: 'CurveSize0', kind: 'property', signature: 'Beam.CurveSize0: number', documentation: 'Bezier control distance from Attachment0.' },
    { label: 'CurveSize1', kind: 'property', signature: 'Beam.CurveSize1: number', documentation: 'Bezier control distance from Attachment1.' },
    { label: 'Enabled', kind: 'property', signature: 'Beam.Enabled: boolean', documentation: 'Whether the Beam is visible.' },
  ],
  Trail: [
    { label: 'Clear', kind: 'method', signature: 'Trail:Clear(): ()', documentation: 'Clears all currently rendered trail segments.' },
    { label: 'Attachment0', kind: 'property', signature: 'Trail.Attachment0: Attachment?', documentation: 'First Attachment edge of the moving trail.' },
    { label: 'Attachment1', kind: 'property', signature: 'Trail.Attachment1: Attachment?', documentation: 'Second Attachment edge of the moving trail.' },
    { label: 'Lifetime', kind: 'property', signature: 'Trail.Lifetime: number', documentation: 'Duration in seconds that trail segments remain visible.' },
    { label: 'Color', kind: 'property', signature: 'Trail.Color: ColorSequence', documentation: 'Color gradient over the trail lifetime.' },
    { label: 'Transparency', kind: 'property', signature: 'Trail.Transparency: NumberSequence', documentation: 'Transparency curve over the trail lifetime.' },
    { label: 'Enabled', kind: 'property', signature: 'Trail.Enabled: boolean', documentation: 'Whether the Trail emits new segments as it moves.' },
  ],
  ClickDetector: [
    { label: 'MaxActivationDistance', kind: 'property', signature: 'ClickDetector.MaxActivationDistance: number', documentation: 'Maximum click interaction distance in studs (default 32).' },
    { label: 'CursorIcon', kind: 'property', signature: 'ClickDetector.CursorIcon: string', documentation: 'Asset URI for the hover cursor icon.' },
    { label: 'MouseClick', kind: 'property', signature: 'ClickDetector.MouseClick: RBXScriptSignal', documentation: 'Fires with (playerWhoClicked) on left-click.' },
    { label: 'RightMouseClick', kind: 'property', signature: 'ClickDetector.RightMouseClick: RBXScriptSignal', documentation: 'Fires with (playerWhoClicked) on right-click.' },
    { label: 'MouseHoverEnter', kind: 'property', signature: 'ClickDetector.MouseHoverEnter: RBXScriptSignal', documentation: 'Fires when a player hovers the cursor over the parent.' },
    { label: 'MouseHoverLeave', kind: 'property', signature: 'ClickDetector.MouseHoverLeave: RBXScriptSignal', documentation: 'Fires when a player moves the cursor off the parent.' },
  ],
  SurfaceAppearance: [
    { label: 'ColorMap', kind: 'property', signature: 'SurfaceAppearance.ColorMap: string', documentation: 'PBR albedo/color map asset URI.' },
    { label: 'MetalnessMap', kind: 'property', signature: 'SurfaceAppearance.MetalnessMap: string', documentation: 'PBR metalness map asset URI.' },
    { label: 'NormalMap', kind: 'property', signature: 'SurfaceAppearance.NormalMap: string', documentation: 'Tangent-space PBR normal map asset URI.' },
    { label: 'RoughnessMap', kind: 'property', signature: 'SurfaceAppearance.RoughnessMap: string', documentation: 'PBR roughness map asset URI.' },
    { label: 'Color', kind: 'property', signature: 'SurfaceAppearance.Color: Color3', documentation: 'Tint color multiplied over ColorMap.' },
    { label: 'AlphaMode', kind: 'property', signature: 'SurfaceAppearance.AlphaMode: Enum.AlphaMode', documentation: 'How the ColorMap alpha channel is interpreted (Overlay, Transparency, TintMask).' },
  ],
  Decal: [
    { label: 'Texture', kind: 'property', signature: 'Decal.Texture: string', documentation: 'Asset URI of the decal image.' },
    { label: 'Face', kind: 'property', signature: 'Decal.Face: Enum.NormalId', documentation: 'Face of the parent BasePart where the decal is applied.' },
    { label: 'Color3', kind: 'property', signature: 'Decal.Color3: Color3', documentation: 'Color tint multiplied with the decal texture.' },
    { label: 'Transparency', kind: 'property', signature: 'Decal.Transparency: number', documentation: 'Opacity of the decal in [0, 1].' },
    { label: 'ZIndex', kind: 'property', signature: 'Decal.ZIndex: number', documentation: 'Draw order when multiple decals share the same face.' },
  ],
  Texture: [
    { label: 'Texture', kind: 'property', signature: 'Texture.Texture: string', documentation: 'Asset URI of the tiled texture image.' },
    { label: 'Face', kind: 'property', signature: 'Texture.Face: Enum.NormalId', documentation: 'Face of the parent BasePart where the texture tiles.' },
    { label: 'StudsPerTileU', kind: 'property', signature: 'Texture.StudsPerTileU: number', documentation: 'Horizontal tile size in studs.' },
    { label: 'StudsPerTileV', kind: 'property', signature: 'Texture.StudsPerTileV: number', documentation: 'Vertical tile size in studs.' },
    { label: 'OffsetStudsU', kind: 'property', signature: 'Texture.OffsetStudsU: number', documentation: 'Horizontal texture offset in studs.' },
    { label: 'OffsetStudsV', kind: 'property', signature: 'Texture.OffsetStudsV: number', documentation: 'Vertical texture offset in studs.' },
    { label: 'Color3', kind: 'property', signature: 'Texture.Color3: Color3', documentation: 'Color tint multiplied with the texture.' },
    { label: 'Transparency', kind: 'property', signature: 'Texture.Transparency: number', documentation: 'Opacity of the tiled texture in [0, 1].' },
  ],
  UIListLayout: [
    { label: 'Padding', kind: 'property', signature: 'UIListLayout.Padding: UDim', documentation: 'Spacing inserted between sibling GuiObjects.' },
    { label: 'FillDirection', kind: 'property', signature: 'UIListLayout.FillDirection: Enum.FillDirection', documentation: 'Axis along which siblings are arranged (Horizontal or Vertical).' },
    { label: 'HorizontalAlignment', kind: 'property', signature: 'UIListLayout.HorizontalAlignment: Enum.HorizontalAlignment', documentation: 'Horizontal alignment of siblings within the parent.' },
    { label: 'VerticalAlignment', kind: 'property', signature: 'UIListLayout.VerticalAlignment: Enum.VerticalAlignment', documentation: 'Vertical alignment of siblings within the parent.' },
    { label: 'SortOrder', kind: 'property', signature: 'UIListLayout.SortOrder: Enum.SortOrder', documentation: 'Sorting rule applied to siblings (LayoutOrder or Name).' },
    { label: 'Wraps', kind: 'property', signature: 'UIListLayout.Wraps: boolean', documentation: 'Whether items wrap onto a new line when exceeding parent bounds.' },
  ],
  UIGridLayout: [
    { label: 'CellSize', kind: 'property', signature: 'UIGridLayout.CellSize: UDim2', documentation: 'Size applied to each child cell.' },
    { label: 'CellPadding', kind: 'property', signature: 'UIGridLayout.CellPadding: UDim2', documentation: 'Horizontal and vertical gap between grid cells.' },
    { label: 'FillDirection', kind: 'property', signature: 'UIGridLayout.FillDirection: Enum.FillDirection', documentation: 'Primary axis along which cells fill.' },
    { label: 'SortOrder', kind: 'property', signature: 'UIGridLayout.SortOrder: Enum.SortOrder', documentation: 'Sorting rule applied to grid cells.' },
  ],
  UICorner: [
    { label: 'CornerRadius', kind: 'property', signature: 'UICorner.CornerRadius: UDim', documentation: 'Rounding radius applied to the parent GuiObject corners.' },
  ],
  UIStroke: [
    { label: 'Color', kind: 'property', signature: 'UIStroke.Color: Color3', documentation: 'Stroke color applied to the parent GuiObject or text.' },
    { label: 'Thickness', kind: 'property', signature: 'UIStroke.Thickness: number', documentation: 'Stroke thickness in pixels.' },
    { label: 'Transparency', kind: 'property', signature: 'UIStroke.Transparency: number', documentation: 'Stroke opacity in [0, 1].' },
    { label: 'ApplyStrokeMode', kind: 'property', signature: 'UIStroke.ApplyStrokeMode: Enum.ApplyStrokeMode', documentation: 'Whether the stroke outlines the text or the GuiObject border.' },
    { label: 'LineJoinMode', kind: 'property', signature: 'UIStroke.LineJoinMode: Enum.LineJoinMode', documentation: 'Corner join style (Round, Bevel, or Miter).' },
    { label: 'Enabled', kind: 'property', signature: 'UIStroke.Enabled: boolean', documentation: 'Whether the stroke is rendered.' },
  ],
  UIPadding: [
    { label: 'PaddingTop', kind: 'property', signature: 'UIPadding.PaddingTop: UDim', documentation: 'Top inner padding inset of the parent GuiObject.' },
    { label: 'PaddingBottom', kind: 'property', signature: 'UIPadding.PaddingBottom: UDim', documentation: 'Bottom inner padding inset of the parent GuiObject.' },
    { label: 'PaddingLeft', kind: 'property', signature: 'UIPadding.PaddingLeft: UDim', documentation: 'Left inner padding inset of the parent GuiObject.' },
    { label: 'PaddingRight', kind: 'property', signature: 'UIPadding.PaddingRight: UDim', documentation: 'Right inner padding inset of the parent GuiObject.' },
  ],
  UIGradient: [
    { label: 'Color', kind: 'property', signature: 'UIGradient.Color: ColorSequence', documentation: 'Color gradient applied across the parent GuiObject.' },
    { label: 'Transparency', kind: 'property', signature: 'UIGradient.Transparency: NumberSequence', documentation: 'Alpha gradient applied across the parent GuiObject.' },
    { label: 'Offset', kind: 'property', signature: 'UIGradient.Offset: Vector2', documentation: 'Normalized translation offset of the gradient.' },
    { label: 'Rotation', kind: 'property', signature: 'UIGradient.Rotation: number', documentation: 'Clockwise rotation angle of the gradient in degrees.' },
    { label: 'Enabled', kind: 'property', signature: 'UIGradient.Enabled: boolean', documentation: 'Whether the UIGradient is applied.' },
  ],
  UIAspectRatioConstraint: [
    { label: 'AspectRatio', kind: 'property', signature: 'UIAspectRatioConstraint.AspectRatio: number', documentation: 'Target width-to-height ratio of the parent GuiObject.' },
    { label: 'AspectType', kind: 'property', signature: 'UIAspectRatioConstraint.AspectType: Enum.AspectType', documentation: 'Whether sizing fits within or scales past parent bounds.' },
    { label: 'DominantAxis', kind: 'property', signature: 'UIAspectRatioConstraint.DominantAxis: Enum.DominantAxis', documentation: 'Axis (Width or Height) used as the base dimension.' },
  ],
  UISizeConstraint: [
    { label: 'MinSize', kind: 'property', signature: 'UISizeConstraint.MinSize: Vector2', documentation: 'Minimum pixel width and height for the parent GuiObject.' },
    { label: 'MaxSize', kind: 'property', signature: 'UISizeConstraint.MaxSize: Vector2', documentation: 'Maximum pixel width and height for the parent GuiObject.' },
  ],
  UITextSizeConstraint: [
    { label: 'MinTextSize', kind: 'property', signature: 'UITextSizeConstraint.MinTextSize: number', documentation: 'Minimum scaled text size in pixels.' },
    { label: 'MaxTextSize', kind: 'property', signature: 'UITextSizeConstraint.MaxTextSize: number', documentation: 'Maximum scaled text size in pixels.' },
  ],
  UIScale: [
    { label: 'Scale', kind: 'property', signature: 'UIScale.Scale: number', documentation: 'Uniform scale multiplier applied to the parent GuiObject and descendants.' },
  ],
  UIFlexItem: [
    { label: 'FlexMode', kind: 'property', signature: 'UIFlexItem.FlexMode: Enum.UIFlexMode', documentation: 'Flex sizing mode inside a UIListLayout (None, Grow, Shrink, Fill, Custom).' },
    { label: 'GrowRatio', kind: 'property', signature: 'UIFlexItem.GrowRatio: number', documentation: 'Relative proportion of extra space allocated when FlexMode is Custom.' },
    { label: 'ShrinkRatio', kind: 'property', signature: 'UIFlexItem.ShrinkRatio: number', documentation: 'Relative proportion of overflow absorbed when FlexMode is Custom.' },
  ],
  Attachment: [
    { label: 'CFrame', kind: 'property', signature: 'Attachment.CFrame: CFrame', documentation: 'Local CFrame relative to the parent BasePart.' },
    { label: 'WorldCFrame', kind: 'property', signature: 'Attachment.WorldCFrame: CFrame', documentation: 'World-space CFrame of the Attachment.' },
    { label: 'Position', kind: 'property', signature: 'Attachment.Position: Vector3', documentation: 'Local position relative to the parent BasePart.' },
    { label: 'WorldPosition', kind: 'property', signature: 'Attachment.WorldPosition: Vector3', documentation: 'World-space position of the Attachment.' },
    { label: 'Axis', kind: 'property', signature: 'Attachment.Axis: Vector3', documentation: 'Primary local axis vector (+X) of the Attachment.' },
    { label: 'SecondaryAxis', kind: 'property', signature: 'Attachment.SecondaryAxis: Vector3', documentation: 'Secondary local axis vector (+Y) of the Attachment.' },
    { label: 'Visible', kind: 'property', signature: 'Attachment.Visible: boolean', documentation: 'Whether the Attachment glyph is rendered in the viewport.' },
  ],
  WeldConstraint: [
    { label: 'Part0', kind: 'property', signature: 'WeldConstraint.Part0: BasePart?', documentation: 'First BasePart rigidly joined by this WeldConstraint.' },
    { label: 'Part1', kind: 'property', signature: 'WeldConstraint.Part1: BasePart?', documentation: 'Second BasePart rigidly joined by this WeldConstraint.' },
    { label: 'Enabled', kind: 'property', signature: 'WeldConstraint.Enabled: boolean', documentation: 'Whether the rigid weld is active.' },
    { label: 'Active', kind: 'property', signature: 'WeldConstraint.Active: boolean', documentation: 'Read-only flag indicating whether the constraint is currently active in physics.' },
  ],
  Motor6D: [
    { label: 'Part0', kind: 'property', signature: 'Motor6D.Part0: BasePart?', documentation: 'First BasePart connected by this Motor6D joint.' },
    { label: 'Part1', kind: 'property', signature: 'Motor6D.Part1: BasePart?', documentation: 'Second BasePart connected by this Motor6D joint.' },
    { label: 'C0', kind: 'property', signature: 'Motor6D.C0: CFrame', documentation: 'Joint offset CFrame relative to Part0.' },
    { label: 'C1', kind: 'property', signature: 'Motor6D.C1: CFrame', documentation: 'Joint offset CFrame relative to Part1.' },
    { label: 'Transform', kind: 'property', signature: 'Motor6D.Transform: CFrame', documentation: 'Animated joint offset applied each frame by Animator.' },
    { label: 'CurrentAngle', kind: 'property', signature: 'Motor6D.CurrentAngle: number', documentation: 'Current rotation angle around the Z axis in radians.' },
    { label: 'DesiredAngle', kind: 'property', signature: 'Motor6D.DesiredAngle: number', documentation: 'Target rotation angle in radians.' },
    { label: 'MaxVelocity', kind: 'property', signature: 'Motor6D.MaxVelocity: number', documentation: 'Maximum angular speed in radians per step.' },
  ],
  HingeConstraint: [
    { label: 'Attachment0', kind: 'property', signature: 'HingeConstraint.Attachment0: Attachment?', documentation: 'First Attachment anchor for the hinge.' },
    { label: 'Attachment1', kind: 'property', signature: 'HingeConstraint.Attachment1: Attachment?', documentation: 'Second Attachment anchor for the hinge.' },
    { label: 'ActuatorType', kind: 'property', signature: 'HingeConstraint.ActuatorType: Enum.ActuatorType', documentation: 'Actuation mode (None, Motor, or Servo).' },
    { label: 'AngularVelocity', kind: 'property', signature: 'HingeConstraint.AngularVelocity: number', documentation: 'Target angular speed when ActuatorType is Motor.' },
    { label: 'MotorMaxTorque', kind: 'property', signature: 'HingeConstraint.MotorMaxTorque: number', documentation: 'Maximum torque applied by the hinge motor.' },
    { label: 'TargetAngle', kind: 'property', signature: 'HingeConstraint.TargetAngle: number', documentation: 'Target angle in degrees when ActuatorType is Servo.' },
    { label: 'LimitsEnabled', kind: 'property', signature: 'HingeConstraint.LimitsEnabled: boolean', documentation: 'Whether lower and upper angle limits are enforced.' },
    { label: 'LowerAngle', kind: 'property', signature: 'HingeConstraint.LowerAngle: number', documentation: 'Minimum hinge angle in degrees.' },
    { label: 'UpperAngle', kind: 'property', signature: 'HingeConstraint.UpperAngle: number', documentation: 'Maximum hinge angle in degrees.' },
  ],
  SpringConstraint: [
    { label: 'Attachment0', kind: 'property', signature: 'SpringConstraint.Attachment0: Attachment?', documentation: 'First Attachment end of the spring.' },
    { label: 'Attachment1', kind: 'property', signature: 'SpringConstraint.Attachment1: Attachment?', documentation: 'Second Attachment end of the spring.' },
    { label: 'Stiffness', kind: 'property', signature: 'SpringConstraint.Stiffness: number', documentation: 'Spring constant controlling restoring force.' },
    { label: 'Damping', kind: 'property', signature: 'SpringConstraint.Damping: number', documentation: 'Velocity damping coefficient opposing oscillation.' },
    { label: 'FreeLength', kind: 'property', signature: 'SpringConstraint.FreeLength: number', documentation: 'Natural rest length of the spring in studs.' },
    { label: 'LimitsEnabled', kind: 'property', signature: 'SpringConstraint.LimitsEnabled: boolean', documentation: 'Whether MinLength and MaxLength are enforced.' },
  ],
  AlignPosition: [
    { label: 'Attachment0', kind: 'property', signature: 'AlignPosition.Attachment0: Attachment?', documentation: 'Attachment on the moved assembly.' },
    { label: 'Attachment1', kind: 'property', signature: 'AlignPosition.Attachment1: Attachment?', documentation: 'Optional target Attachment when not using OneAttachment mode.' },
    { label: 'Position', kind: 'property', signature: 'AlignPosition.Position: Vector3', documentation: 'Target world position in OneAttachment mode.' },
    { label: 'MaxForce', kind: 'property', signature: 'AlignPosition.MaxForce: number', documentation: 'Maximum force magnitude applied to reach the target.' },
    { label: 'MaxVelocity', kind: 'property', signature: 'AlignPosition.MaxVelocity: number', documentation: 'Maximum approach speed in studs/s.' },
    { label: 'Responsiveness', kind: 'property', signature: 'AlignPosition.Responsiveness: number', documentation: 'Alignment stiffness/responsiveness in [5, 200].' },
    { label: 'RigidityEnabled', kind: 'property', signature: 'AlignPosition.RigidityEnabled: boolean', documentation: 'Whether to apply maximum force instantaneously.' },
  ],
  AlignOrientation: [
    { label: 'Attachment0', kind: 'property', signature: 'AlignOrientation.Attachment0: Attachment?', documentation: 'Attachment on the rotated assembly.' },
    { label: 'Attachment1', kind: 'property', signature: 'AlignOrientation.Attachment1: Attachment?', documentation: 'Optional target Attachment when not using OneAttachment mode.' },
    { label: 'CFrame', kind: 'property', signature: 'AlignOrientation.CFrame: CFrame', documentation: 'Target orientation CFrame in OneAttachment mode.' },
    { label: 'MaxTorque', kind: 'property', signature: 'AlignOrientation.MaxTorque: number', documentation: 'Maximum torque applied to align orientation.' },
    { label: 'Responsiveness', kind: 'property', signature: 'AlignOrientation.Responsiveness: number', documentation: 'Alignment stiffness/responsiveness in [5, 200].' },
    { label: 'RigidityEnabled', kind: 'property', signature: 'AlignOrientation.RigidityEnabled: boolean', documentation: 'Whether to apply maximum torque instantaneously.' },
  ],
  LinearVelocity: [
    { label: 'Attachment0', kind: 'property', signature: 'LinearVelocity.Attachment0: Attachment?', documentation: 'Attachment where linear velocity control is applied.' },
    { label: 'VectorVelocity', kind: 'property', signature: 'LinearVelocity.VectorVelocity: Vector3', documentation: 'Target velocity vector in studs/s.' },
    { label: 'MaxForce', kind: 'property', signature: 'LinearVelocity.MaxForce: number', documentation: 'Maximum force applied to maintain target velocity.' },
    { label: 'Enabled', kind: 'property', signature: 'LinearVelocity.Enabled: boolean', documentation: 'Whether this velocity constraint is active.' },
  ],
  AngularVelocity: [
    { label: 'Attachment0', kind: 'property', signature: 'AngularVelocity.Attachment0: Attachment?', documentation: 'Attachment where angular velocity control is applied.' },
    { label: 'AngularVelocity', kind: 'property', signature: 'AngularVelocity.AngularVelocity: Vector3', documentation: 'Target angular velocity vector in rad/s.' },
    { label: 'MaxTorque', kind: 'property', signature: 'AngularVelocity.MaxTorque: number', documentation: 'Maximum torque applied to maintain angular velocity.' },
    { label: 'Enabled', kind: 'property', signature: 'AngularVelocity.Enabled: boolean', documentation: 'Whether this angular velocity constraint is active.' },
  ],
  RopeConstraint: [
    { label: 'Attachment0', kind: 'property', signature: 'RopeConstraint.Attachment0: Attachment?', documentation: 'First Attachment anchor of the rope.' },
    { label: 'Attachment1', kind: 'property', signature: 'RopeConstraint.Attachment1: Attachment?', documentation: 'Second Attachment anchor of the rope.' },
    { label: 'Length', kind: 'property', signature: 'RopeConstraint.Length: number', documentation: 'Maximum slack length of the rope in studs.' },
    { label: 'Restitution', kind: 'property', signature: 'RopeConstraint.Restitution: number', documentation: 'Bounciness when the rope snaps taut [0, 1].' },
    { label: 'Visible', kind: 'property', signature: 'RopeConstraint.Visible: boolean', documentation: 'Whether the rope cable renders in game.' },
  ],
  Tool: [
    { label: 'Activate', kind: 'method', signature: 'Tool:Activate(): ()', documentation: 'Manually triggers Tool activation as if the player clicked.' },
    { label: 'Deactivate', kind: 'method', signature: 'Tool:Deactivate(): ()', documentation: 'Manually ends Tool activation.' },
    { label: 'RequiresHandle', kind: 'property', signature: 'Tool.RequiresHandle: boolean', documentation: 'Whether the Tool requires a child BasePart named "Handle" to equip.' },
    { label: 'CanBeDropped', kind: 'property', signature: 'Tool.CanBeDropped: boolean', documentation: 'Whether the player can drop the Tool with Backspace.' },
    { label: 'ManualActivationOnly', kind: 'property', signature: 'Tool.ManualActivationOnly: boolean', documentation: 'Whether Tool:Activate() must be called from a script instead of clicking.' },
    { label: 'Enabled', kind: 'property', signature: 'Tool.Enabled: boolean', documentation: 'Whether the Tool can be activated.' },
    { label: 'ToolTip', kind: 'property', signature: 'Tool.ToolTip: string', documentation: 'Tooltip text displayed when hovering the Tool in the Backpack.' },
    { label: 'TextureId', kind: 'property', signature: 'Tool.TextureId: string', documentation: 'Asset URI for the Tool icon in the hotbar.' },
    { label: 'Grip', kind: 'property', signature: 'Tool.Grip: CFrame', documentation: 'Local grip CFrame attaching the Handle to the character hand.' },
    { label: 'Equipped', kind: 'property', signature: 'Tool.Equipped: RBXScriptSignal', documentation: 'Fires with (mouse) when a Player equips the Tool.' },
    { label: 'Unequipped', kind: 'property', signature: 'Tool.Unequipped: RBXScriptSignal', documentation: 'Fires when the Tool is unequipped back to the Backpack.' },
    { label: 'Activated', kind: 'property', signature: 'Tool.Activated: RBXScriptSignal', documentation: 'Fires when the equipped Tool is activated.' },
    { label: 'Deactivated', kind: 'property', signature: 'Tool.Deactivated: RBXScriptSignal', documentation: 'Fires when the player releases Tool activation input.' },
  ],
  SpawnLocation: [
    { label: 'AllowTeamChangeOnTouch', kind: 'property', signature: 'SpawnLocation.AllowTeamChangeOnTouch: boolean', documentation: 'Whether touching this SpawnLocation switches the Player team.' },
    { label: 'Neutral', kind: 'property', signature: 'SpawnLocation.Neutral: boolean', documentation: 'Whether players of any team may spawn here.' },
    { label: 'TeamColor', kind: 'property', signature: 'SpawnLocation.TeamColor: BrickColor', documentation: 'Team BrickColor permitted to spawn here when Neutral is false.' },
    { label: 'Duration', kind: 'property', signature: 'SpawnLocation.Duration: number', documentation: 'Seconds of spawn ForceField protection (default 10).' },
    { label: 'Enabled', kind: 'property', signature: 'SpawnLocation.Enabled: boolean', documentation: 'Whether this SpawnLocation is active for spawning.' },
  ],
  Seat: [
    { label: 'Sit', kind: 'method', signature: 'Seat:Sit(humanoid: Humanoid): ()', documentation: 'Seats the given Humanoid on this Seat with a SeatWeld.' },
    { label: 'Disabled', kind: 'property', signature: 'Seat.Disabled: boolean', documentation: 'Whether automatic touch-to-sit is disabled.' },
    { label: 'Occupant', kind: 'property', signature: 'Seat.Occupant: Humanoid?', documentation: 'Read-only Humanoid currently seated here, or nil.' },
  ],
  VehicleSeat: [
    { label: 'Sit', kind: 'method', signature: 'VehicleSeat:Sit(humanoid: Humanoid): ()', documentation: 'Seats the given Humanoid in this VehicleSeat.' },
    { label: 'Disabled', kind: 'property', signature: 'VehicleSeat.Disabled: boolean', documentation: 'Whether automatic touch-to-sit is disabled.' },
    { label: 'Occupant', kind: 'property', signature: 'VehicleSeat.Occupant: Humanoid?', documentation: 'Read-only Humanoid currently driving this VehicleSeat, or nil.' },
    { label: 'ThrottleFloat', kind: 'property', signature: 'VehicleSeat.ThrottleFloat: number', documentation: 'Forward/backward throttle input in [-1, 1].' },
    { label: 'SteerFloat', kind: 'property', signature: 'VehicleSeat.SteerFloat: number', documentation: 'Left/right steering input in [-1, 1].' },
    { label: 'MaxSpeed', kind: 'property', signature: 'VehicleSeat.MaxSpeed: number', documentation: 'Maximum vehicle wheel speed in studs/s.' },
    { label: 'Torque', kind: 'property', signature: 'VehicleSeat.Torque: number', documentation: 'Torque applied to driven wheels.' },
    { label: 'TurnSpeed', kind: 'property', signature: 'VehicleSeat.TurnSpeed: number', documentation: 'Steering angular speed.' },
    { label: 'HeadsUpDisplay', kind: 'property', signature: 'VehicleSeat.HeadsUpDisplay: boolean', documentation: 'Whether the built-in speed HUD displays while seated.' },
  ],
  MeshPart: [
    { label: 'MeshId', kind: 'property', signature: 'MeshPart.MeshId: string', documentation: 'Asset URI for the 3D mesh geometry.' },
    { label: 'TextureID', kind: 'property', signature: 'MeshPart.TextureID: string', documentation: 'Asset URI for the diffuse mesh texture.' },
    { label: 'CollisionFidelity', kind: 'property', signature: 'MeshPart.CollisionFidelity: Enum.CollisionFidelity', documentation: 'Physics collision hull approximation mode.' },
    { label: 'RenderFidelity', kind: 'property', signature: 'MeshPart.RenderFidelity: Enum.RenderFidelity', documentation: 'LOD rendering fidelity mode.' },
    { label: 'DoubleSided', kind: 'property', signature: 'MeshPart.DoubleSided: boolean', documentation: 'Whether backfaces of the mesh are rendered.' },
    { label: 'MeshSize', kind: 'property', signature: 'MeshPart.MeshSize: Vector3', documentation: 'Read-only unscaled bounding dimensions of the underlying mesh.' },
  ],
  SpecialMesh: [
    { label: 'MeshType', kind: 'property', signature: 'SpecialMesh.MeshType: Enum.MeshType', documentation: 'Built-in mesh shape (Head, Sphere, Wedge, FileMesh, etc.).' },
    { label: 'MeshId', kind: 'property', signature: 'SpecialMesh.MeshId: string', documentation: 'Asset URI when MeshType is FileMesh.' },
    { label: 'TextureId', kind: 'property', signature: 'SpecialMesh.TextureId: string', documentation: 'Asset URI for the mesh texture.' },
    { label: 'Scale', kind: 'property', signature: 'SpecialMesh.Scale: Vector3', documentation: 'Local scale multiplier applied to the mesh.' },
    { label: 'Offset', kind: 'property', signature: 'SpecialMesh.Offset: Vector3', documentation: 'Local translation offset applied to the mesh.' },
    { label: 'VertexColor', kind: 'property', signature: 'SpecialMesh.VertexColor: Vector3', documentation: 'RGB tint multiplier applied to the mesh texture.' },
  ],
  Model: [
    { label: 'MoveTo', kind: 'method', signature: 'Model:MoveTo(position: Vector3): ()', documentation: 'Moves the Model PrimaryPart (or center) to position, resolving collisions vertically.' },
    { label: 'SetPrimaryPartCFrame', kind: 'method', signature: 'Model:SetPrimaryPartCFrame(cframe: CFrame): ()', documentation: 'Deprecated: use PVInstance:PivotTo() instead.' },
    { label: 'GetPrimaryPartCFrame', kind: 'method', signature: 'Model:GetPrimaryPartCFrame(): CFrame', documentation: 'Deprecated: use PVInstance:GetPivot() instead.' },
    { label: 'PrimaryPart', kind: 'property', signature: 'Model.PrimaryPart: BasePart?', documentation: 'Reference BasePart used as the Model pivot.' },
    { label: 'WorldPivot', kind: 'property', signature: 'Model.WorldPivot: CFrame', documentation: 'World-space pivot CFrame when PrimaryPart is nil.' },
  ],
  BoolValue: [
    { label: 'Value', kind: 'property', signature: 'BoolValue.Value: boolean', documentation: 'Stored boolean value.' },
    { label: 'Changed', kind: 'property', signature: 'BoolValue.Changed: RBXScriptSignal', documentation: 'Fires with (newValue: boolean) whenever Value changes.' },
  ],
  IntValue: [
    { label: 'Value', kind: 'property', signature: 'IntValue.Value: number', documentation: 'Stored 64-bit signed integer value.' },
    { label: 'Changed', kind: 'property', signature: 'IntValue.Changed: RBXScriptSignal', documentation: 'Fires with (newValue: number) whenever Value changes.' },
  ],
  NumberValue: [
    { label: 'Value', kind: 'property', signature: 'NumberValue.Value: number', documentation: 'Stored double-precision floating-point value.' },
    { label: 'Changed', kind: 'property', signature: 'NumberValue.Changed: RBXScriptSignal', documentation: 'Fires with (newValue: number) whenever Value changes.' },
  ],
  StringValue: [
    { label: 'Value', kind: 'property', signature: 'StringValue.Value: string', documentation: 'Stored string value.' },
    { label: 'Changed', kind: 'property', signature: 'StringValue.Changed: RBXScriptSignal', documentation: 'Fires with (newValue: string) whenever Value changes.' },
  ],
  ObjectValue: [
    { label: 'Value', kind: 'property', signature: 'ObjectValue.Value: Instance?', documentation: 'Stored Instance reference, or nil.' },
    { label: 'Changed', kind: 'property', signature: 'ObjectValue.Changed: RBXScriptSignal', documentation: 'Fires with (newValue: Instance?) whenever Value changes.' },
  ],
  ScreenGui: [
    { label: 'Enabled', kind: 'property', signature: 'ScreenGui.Enabled: boolean', documentation: 'Whether this ScreenGui and its descendants render on screen.' },
    { label: 'ResetOnSpawn', kind: 'property', signature: 'ScreenGui.ResetOnSpawn: boolean', documentation: 'Whether the ScreenGui resets when the Player character respawns.' },
    { label: 'DisplayOrder', kind: 'property', signature: 'ScreenGui.DisplayOrder: number', documentation: 'Layering order relative to sibling ScreenGuis.' },
    { label: 'IgnoreGuiInset', kind: 'property', signature: 'ScreenGui.IgnoreGuiInset: boolean', documentation: 'Whether the ScreenGui ignores the topbar safe-area inset.' },
    { label: 'ScreenInsets', kind: 'property', signature: 'ScreenGui.ScreenInsets: Enum.ScreenInsets', documentation: 'Safe-area inset behavior on notched and desktop displays.' },
    { label: 'ZIndexBehavior', kind: 'property', signature: 'ScreenGui.ZIndexBehavior: Enum.ZIndexBehavior', documentation: 'Whether ZIndex sorting is Global or Sibling-scoped.' },
  ],
  BillboardGui: [
    { label: 'Adornee', kind: 'property', signature: 'BillboardGui.Adornee: Instance?', documentation: 'BasePart or Attachment where this BillboardGui anchors in 3D space.' },
    { label: 'AlwaysOnTop', kind: 'property', signature: 'BillboardGui.AlwaysOnTop: boolean', documentation: 'Whether the BillboardGui draws over 3D geometry.' },
    { label: 'Enabled', kind: 'property', signature: 'BillboardGui.Enabled: boolean', documentation: 'Whether the BillboardGui is visible.' },
    { label: 'MaxDistance', kind: 'property', signature: 'BillboardGui.MaxDistance: number', documentation: 'Maximum render distance in studs (0 for infinite).' },
    { label: 'Size', kind: 'property', signature: 'BillboardGui.Size: UDim2', documentation: 'Size in studs (Scale) and pixels (Offset).' },
    { label: 'StudsOffset', kind: 'property', signature: 'BillboardGui.StudsOffset: Vector3', documentation: 'Camera-relative offset in studs.' },
    { label: 'ExtentsOffset', kind: 'property', signature: 'BillboardGui.ExtentsOffset: Vector3', documentation: 'Half-size-relative offset from the Adornee bounding box.' },
  ],
  SurfaceGui: [
    { label: 'Adornee', kind: 'property', signature: 'SurfaceGui.Adornee: Instance?', documentation: 'BasePart whose face renders this SurfaceGui.' },
    { label: 'Face', kind: 'property', signature: 'SurfaceGui.Face: Enum.NormalId', documentation: 'Face of the Adornee BasePart displaying this SurfaceGui.' },
    { label: 'AlwaysOnTop', kind: 'property', signature: 'SurfaceGui.AlwaysOnTop: boolean', documentation: 'Whether the SurfaceGui renders through occluding geometry.' },
    { label: 'CanvasSize', kind: 'property', signature: 'SurfaceGui.CanvasSize: Vector2', documentation: 'Virtual pixel resolution of the SurfaceGui.' },
    { label: 'PixelsPerStud', kind: 'property', signature: 'SurfaceGui.PixelsPerStud: number', documentation: 'Pixel density when SizingMode is PixelsPerStud.' },
    { label: 'Enabled', kind: 'property', signature: 'SurfaceGui.Enabled: boolean', documentation: 'Whether the SurfaceGui is visible.' },
  ],
  Frame: [
    { label: 'AnchorPoint', kind: 'property', signature: 'GuiObject.AnchorPoint: Vector2', documentation: 'Normalized origin point in [0, 1] used for positioning.' },
    { label: 'Position', kind: 'property', signature: 'GuiObject.Position: UDim2', documentation: 'Position relative to the parent container.' },
    { label: 'Size', kind: 'property', signature: 'GuiObject.Size: UDim2', documentation: 'Size relative to the parent container plus pixel offset.' },
    { label: 'BackgroundColor3', kind: 'property', signature: 'GuiObject.BackgroundColor3: Color3', documentation: 'Background fill color of the Frame.' },
    { label: 'BackgroundTransparency', kind: 'property', signature: 'GuiObject.BackgroundTransparency: number', documentation: 'Background fill transparency in [0, 1].' },
    { label: 'BorderSizePixel', kind: 'property', signature: 'GuiObject.BorderSizePixel: number', documentation: 'Border thickness in pixels.' },
    { label: 'ClipsDescendants', kind: 'property', signature: 'GuiObject.ClipsDescendants: boolean', documentation: 'Whether child GuiObjects clip to this Frame bounds.' },
    { label: 'LayoutOrder', kind: 'property', signature: 'GuiObject.LayoutOrder: number', documentation: 'Sort priority used by UIListLayout/UIGridLayout.' },
    { label: 'ZIndex', kind: 'property', signature: 'GuiObject.ZIndex: number', documentation: 'Draw order within the LayerCollector or parent.' },
    { label: 'Visible', kind: 'property', signature: 'GuiObject.Visible: boolean', documentation: 'Whether this Frame and its descendants render.' },
    { label: 'AutomaticSize', kind: 'property', signature: 'GuiObject.AutomaticSize: Enum.AutomaticSize', documentation: 'Automatic sizing mode driven by child contents.' },
  ],
  ScrollingFrame: [
    { label: 'CanvasSize', kind: 'property', signature: 'ScrollingFrame.CanvasSize: UDim2', documentation: 'Total scrollable area size inside the ScrollingFrame.' },
    { label: 'CanvasPosition', kind: 'property', signature: 'ScrollingFrame.CanvasPosition: Vector2', documentation: 'Current scroll offset in pixels.' },
    { label: 'ScrollBarThickness', kind: 'property', signature: 'ScrollingFrame.ScrollBarThickness: number', documentation: 'Width/height of the scrollbar in pixels.' },
    { label: 'AutomaticCanvasSize', kind: 'property', signature: 'ScrollingFrame.AutomaticCanvasSize: Enum.AutomaticSize', documentation: 'Automatically resizes CanvasSize to fit descendants.' },
    { label: 'ScrollingEnabled', kind: 'property', signature: 'ScrollingFrame.ScrollingEnabled: boolean', documentation: 'Whether user scrolling is enabled.' },
  ],
  TextLabel: [
    { label: 'Text', kind: 'property', signature: 'TextLabel.Text: string', documentation: 'Displayed string content.' },
    { label: 'TextColor3', kind: 'property', signature: 'TextLabel.TextColor3: Color3', documentation: 'Color of rendered text.' },
    { label: 'TextSize', kind: 'property', signature: 'TextLabel.TextSize: number', documentation: 'Font size in pixels when TextScaled is false.' },
    { label: 'TextScaled', kind: 'property', signature: 'TextLabel.TextScaled: boolean', documentation: 'Whether text scales automatically to fit bounds.' },
    { label: 'TextWrapped', kind: 'property', signature: 'TextLabel.TextWrapped: boolean', documentation: 'Whether text wraps onto multiple lines.' },
    { label: 'RichText', kind: 'property', signature: 'TextLabel.RichText: boolean', documentation: 'Whether XML-like rich text markup tags are parsed.' },
    { label: 'Font', kind: 'property', signature: 'TextLabel.Font: Enum.Font', documentation: 'Legacy font enum (prefer FontFace).' },
    { label: 'FontFace', kind: 'property', signature: 'TextLabel.FontFace: Font', documentation: 'Font family, weight, and style value.' },
    { label: 'TextXAlignment', kind: 'property', signature: 'TextLabel.TextXAlignment: Enum.TextXAlignment', documentation: 'Horizontal text alignment (Left, Center, Right).' },
    { label: 'TextYAlignment', kind: 'property', signature: 'TextLabel.TextYAlignment: Enum.TextYAlignment', documentation: 'Vertical text alignment (Top, Center, Bottom).' },
    { label: 'TextTransparency', kind: 'property', signature: 'TextLabel.TextTransparency: number', documentation: 'Opacity of rendered text in [0, 1].' },
  ],
  TextButton: [
    { label: 'Text', kind: 'property', signature: 'TextButton.Text: string', documentation: 'Displayed button label text.' },
    { label: 'TextColor3', kind: 'property', signature: 'TextButton.TextColor3: Color3', documentation: 'Color of the button label text.' },
    { label: 'TextSize', kind: 'property', signature: 'TextButton.TextSize: number', documentation: 'Font size in pixels.' },
    { label: 'TextScaled', kind: 'property', signature: 'TextButton.TextScaled: boolean', documentation: 'Whether text scales to fit the button.' },
    { label: 'AutoButtonColor', kind: 'property', signature: 'TextButton.AutoButtonColor: boolean', documentation: 'Whether the button automatically darkens on hover/press.' },
    { label: 'FontFace', kind: 'property', signature: 'TextButton.FontFace: Font', documentation: 'Font family, weight, and style value.' },
    { label: 'Activated', kind: 'property', signature: 'TextButton.Activated: RBXScriptSignal', documentation: 'Fires when the button is clicked, tapped, or activated by gamepad.' },
    { label: 'MouseButton1Click', kind: 'property', signature: 'TextButton.MouseButton1Click: RBXScriptSignal', documentation: 'Fires on primary mouse click.' },
    { label: 'MouseEnter', kind: 'property', signature: 'TextButton.MouseEnter: RBXScriptSignal', documentation: 'Fires when the pointer enters the button.' },
    { label: 'MouseLeave', kind: 'property', signature: 'TextButton.MouseLeave: RBXScriptSignal', documentation: 'Fires when the pointer leaves the button.' },
  ],
  TextBox: [
    { label: 'Text', kind: 'property', signature: 'TextBox.Text: string', documentation: 'Current editable text value.' },
    { label: 'PlaceholderText', kind: 'property', signature: 'TextBox.PlaceholderText: string', documentation: 'Hint text displayed when Text is empty.' },
    { label: 'ClearTextOnFocus', kind: 'property', signature: 'TextBox.ClearTextOnFocus: boolean', documentation: 'Whether focusing the TextBox clears its existing Text.' },
    { label: 'MultiLine', kind: 'property', signature: 'TextBox.MultiLine: boolean', documentation: 'Whether Return inserts newlines instead of submitting.' },
    { label: 'CaptureFocus', kind: 'method', signature: 'TextBox:CaptureFocus(): ()', documentation: 'Programmatically focuses the TextBox for keyboard input.' },
    { label: 'ReleaseFocus', kind: 'method', signature: 'TextBox:ReleaseFocus(submitted?: boolean): ()', documentation: 'Unfocuses the TextBox and fires FocusLost.' },
    { label: 'Focused', kind: 'property', signature: 'TextBox.Focused: RBXScriptSignal', documentation: 'Fires when the TextBox gains keyboard focus.' },
    { label: 'FocusLost', kind: 'property', signature: 'TextBox.FocusLost: RBXScriptSignal', documentation: 'Fires with (enterPressed, inputThatCausedFocusLoss) on blur.' },
  ],
  ImageLabel: [
    { label: 'Image', kind: 'property', signature: 'ImageLabel.Image: string', documentation: 'Asset URI for the displayed image.' },
    { label: 'ImageColor3', kind: 'property', signature: 'ImageLabel.ImageColor3: Color3', documentation: 'Color tint multiplied over the image.' },
    { label: 'ImageTransparency', kind: 'property', signature: 'ImageLabel.ImageTransparency: number', documentation: 'Opacity of the image in [0, 1].' },
    { label: 'ScaleType', kind: 'property', signature: 'ImageLabel.ScaleType: Enum.ScaleType', documentation: 'How the image scales (Stretch, Slice, Tile, Fit, Crop).' },
    { label: 'SliceCenter', kind: 'property', signature: 'ImageLabel.SliceCenter: Rect', documentation: 'Nine-slice center rectangle when ScaleType is Slice.' },
  ],
  ImageButton: [
    { label: 'Image', kind: 'property', signature: 'ImageButton.Image: string', documentation: 'Asset URI for the button image.' },
    { label: 'HoverImage', kind: 'property', signature: 'ImageButton.HoverImage: string', documentation: 'Asset URI shown when hovered.' },
    { label: 'PressedImage', kind: 'property', signature: 'ImageButton.PressedImage: string', documentation: 'Asset URI shown while pressed.' },
    { label: 'ImageColor3', kind: 'property', signature: 'ImageButton.ImageColor3: Color3', documentation: 'Color tint multiplied over the image.' },
    { label: 'ImageTransparency', kind: 'property', signature: 'ImageButton.ImageTransparency: number', documentation: 'Opacity of the image in [0, 1].' },
    { label: 'ScaleType', kind: 'property', signature: 'ImageButton.ScaleType: Enum.ScaleType', documentation: 'How the button image scales.' },
    { label: 'Activated', kind: 'property', signature: 'ImageButton.Activated: RBXScriptSignal', documentation: 'Fires when the ImageButton is activated.' },
    { label: 'MouseButton1Click', kind: 'property', signature: 'ImageButton.MouseButton1Click: RBXScriptSignal', documentation: 'Fires on primary mouse click.' },
  ],
  CanvasGroup: [
    { label: 'GroupColor3', kind: 'property', signature: 'CanvasGroup.GroupColor3: Color3', documentation: 'Tint color applied across the composited child group.' },
    { label: 'GroupTransparency', kind: 'property', signature: 'CanvasGroup.GroupTransparency: number', documentation: 'Uniform transparency applied to the composited child group [0, 1].' },
  ],
  ViewportFrame: [
    { label: 'CurrentCamera', kind: 'property', signature: 'ViewportFrame.CurrentCamera: Camera?', documentation: 'Camera rendering the 3D scene inside this ViewportFrame.' },
    { label: 'Ambient', kind: 'property', signature: 'ViewportFrame.Ambient: Color3', documentation: 'Ambient lighting color for 3D children.' },
    { label: 'LightColor', kind: 'property', signature: 'ViewportFrame.LightColor: Color3', documentation: 'Directional key light color for 3D children.' },
    { label: 'LightDirection', kind: 'property', signature: 'ViewportFrame.LightDirection: Vector3', documentation: 'Directional key light vector.' },
    { label: 'ImageColor3', kind: 'property', signature: 'ViewportFrame.ImageColor3: Color3', documentation: 'Tint color applied to the rendered viewport output.' },
    { label: 'ImageTransparency', kind: 'property', signature: 'ViewportFrame.ImageTransparency: number', documentation: 'Transparency of the rendered viewport image [0, 1].' },
  ],
  DataStore: [
    { label: 'GetAsync', kind: 'method', signature: 'DataStore:GetAsync(key: string, options?: DataStoreGetOptions): (any, DataStoreKeyInfo)', documentation: 'Reads the stored value and metadata for key.' },
    { label: 'SetAsync', kind: 'method', signature: 'DataStore:SetAsync(key: string, value: any, userIds?: {number}, options?: DataStoreSetOptions): string', documentation: 'Overwrites the stored value for key and returns the new version ID.' },
    { label: 'UpdateAsync', kind: 'method', signature: 'DataStore:UpdateAsync(key: string, transformFunction: (any, DataStoreKeyInfo?) -> (any, {number}?, {[string]: any}?)): (any, DataStoreKeyInfo)', documentation: 'Atomically transforms the stored value for key using compare-and-swap.' },
    { label: 'RemoveAsync', kind: 'method', signature: 'DataStore:RemoveAsync(key: string): (any, DataStoreKeyInfo)', documentation: 'Removes key and returns its previous value and metadata.' },
    { label: 'IncrementAsync', kind: 'method', signature: 'DataStore:IncrementAsync(key: string, delta?: number, userIds?: {number}, options?: DataStoreIncrementOptions): number', documentation: 'Atomically increments an integer key by delta and returns the new value.' },
    { label: 'ListKeysAsync', kind: 'method', signature: 'DataStore:ListKeysAsync(prefix?: string, pageSize?: number, cursor?: string, excludeDeleted?: boolean): DataStoreKeyPages', documentation: 'Lists keys in this DataStore matching prefix.' },
  ],
  OrderedDataStore: [
    { label: 'GetSortedAsync', kind: 'method', signature: 'OrderedDataStore:GetSortedAsync(ascending: boolean, pageSize: number, minValue?: number, maxValue?: number): DataStorePages', documentation: 'Returns sorted pages of key-integer pairs for leaderboards.' },
    { label: 'GetAsync', kind: 'method', signature: 'OrderedDataStore:GetAsync(key: string): number?', documentation: 'Reads the integer value stored for key.' },
    { label: 'SetAsync', kind: 'method', signature: 'OrderedDataStore:SetAsync(key: string, value: number): number', documentation: 'Sets an integer value for key.' },
    { label: 'UpdateAsync', kind: 'method', signature: 'OrderedDataStore:UpdateAsync(key: string, transformFunction: (number?) -> number?): number?', documentation: 'Atomically updates an integer key.' },
    { label: 'RemoveAsync', kind: 'method', signature: 'OrderedDataStore:RemoveAsync(key: string): number?', documentation: 'Removes key and returns its previous integer value.' },
    { label: 'IncrementAsync', kind: 'method', signature: 'OrderedDataStore:IncrementAsync(key: string, delta?: number): number', documentation: 'Atomically increments an integer key by delta.' },
  ],
  Path: [
    { label: 'ComputeAsync', kind: 'method', signature: 'Path:ComputeAsync(start: Vector3, finish: Vector3): ()', documentation: 'Computes a navigation path from start to finish.' },
    { label: 'GetWaypoints', kind: 'method', signature: 'Path:GetWaypoints(): {PathWaypoint}', documentation: 'Returns the array of PathWaypoints computed by ComputeAsync.' },
    { label: 'CheckOcclusionAsync', kind: 'method', signature: 'Path:CheckOcclusionAsync(startWaypointIndex: number): number', documentation: 'Checks for obstacles along remaining waypoints and returns the blocked index or -1.' },
    { label: 'Status', kind: 'property', signature: 'Path.Status: Enum.PathStatus', documentation: 'Result status of the most recent ComputeAsync call.' },
    { label: 'Blocked', kind: 'property', signature: 'Path.Blocked: RBXScriptSignal', documentation: 'Fires with (blockedWaypointIdx) when an obstacle blocks the path.' },
    { label: 'Unblocked', kind: 'property', signature: 'Path.Unblocked: RBXScriptSignal', documentation: 'Fires with (unblockedWaypointIdx) when a blocked waypoint clears.' },
  ],
  RemoteEvent: [
    { label: 'FireServer', kind: 'method', signature: 'RemoteEvent:FireServer(...: any): ()', documentation: 'Fires the RemoteEvent from client to server.' },
    { label: 'FireClient', kind: 'method', signature: 'RemoteEvent:FireClient(player: Player, ...: any): ()', documentation: 'Fires the RemoteEvent from server to a single client.' },
    { label: 'FireAllClients', kind: 'method', signature: 'RemoteEvent:FireAllClients(...: any): ()', documentation: 'Fires the RemoteEvent from server to all connected clients.' },
    { label: 'OnServerEvent', kind: 'property', signature: 'RemoteEvent.OnServerEvent: RBXScriptSignal', documentation: 'Fires on the server with (player, ...) when a client calls FireServer.' },
    { label: 'OnClientEvent', kind: 'property', signature: 'RemoteEvent.OnClientEvent: RBXScriptSignal', documentation: 'Fires on the client with (...) when the server calls FireClient/FireAllClients.' },
  ],
  UnreliableRemoteEvent: [
    { label: 'FireServer', kind: 'method', signature: 'UnreliableRemoteEvent:FireServer(...: any): ()', documentation: 'Sends an unreliable unordered packet from client to server.' },
    { label: 'FireClient', kind: 'method', signature: 'UnreliableRemoteEvent:FireClient(player: Player, ...: any): ()', documentation: 'Sends an unreliable unordered packet from server to player.' },
    { label: 'FireAllClients', kind: 'method', signature: 'UnreliableRemoteEvent:FireAllClients(...: any): ()', documentation: 'Sends an unreliable unordered packet from server to all clients.' },
    { label: 'OnServerEvent', kind: 'property', signature: 'UnreliableRemoteEvent.OnServerEvent: RBXScriptSignal', documentation: 'Fires on the server with (player, ...) when a client calls FireServer.' },
    { label: 'OnClientEvent', kind: 'property', signature: 'UnreliableRemoteEvent.OnClientEvent: RBXScriptSignal', documentation: 'Fires on the client with (...) when the server fires this event.' },
  ],
  RemoteFunction: [
    { label: 'InvokeServer', kind: 'method', signature: 'RemoteFunction:InvokeServer(...: any): ...any', documentation: 'Invokes OnServerInvoke on the server and yields for its return values.' },
    { label: 'InvokeClient', kind: 'method', signature: 'RemoteFunction:InvokeClient(player: Player, ...: any): ...any', documentation: 'Invokes OnClientInvoke on player and yields for its return values.' },
    { label: 'OnServerInvoke', kind: 'property', signature: 'RemoteFunction.OnServerInvoke: ((player: Player, ...any) -> ...any)?', documentation: 'Server callback invoked by clients calling InvokeServer.' },
    { label: 'OnClientInvoke', kind: 'property', signature: 'RemoteFunction.OnClientInvoke: ((...any) -> ...any)?', documentation: 'Client callback invoked by the server calling InvokeClient.' },
  ],
  BindableEvent: [
    { label: 'Fire', kind: 'method', signature: 'BindableEvent:Fire(...: any): ()', documentation: 'Fires the BindableEvent within the same client/server boundary.' },
    { label: 'Event', kind: 'property', signature: 'BindableEvent.Event: RBXScriptSignal', documentation: 'Fires with (...) whenever Fire() is called.' },
  ],
  BindableFunction: [
    { label: 'Invoke', kind: 'method', signature: 'BindableFunction:Invoke(...: any): ...any', documentation: 'Invokes OnInvoke within the same client/server boundary.' },
    { label: 'OnInvoke', kind: 'property', signature: 'BindableFunction.OnInvoke: ((...any) -> ...any)?', documentation: 'Callback invoked when Invoke() is called.' },
  ],
  LuaSourceContainer: [
    { label: 'Source', kind: 'property', signature: 'LuaSourceContainer.Source: string', documentation: 'Luau source code string of the Script, LocalScript, or ModuleScript.' },
    { label: 'Enabled', kind: 'property', signature: 'BaseScript.Enabled: boolean', documentation: 'Whether this script is enabled to run.' },
    { label: 'Disabled', kind: 'property', signature: 'BaseScript.Disabled: boolean', documentation: 'Legacy inverse of Enabled (prefer BaseScript.Enabled).' },
    { label: 'RunContext', kind: 'property', signature: 'BaseScript.RunContext: Enum.RunContext', documentation: 'Execution context (Legacy, Server, Client, Plugin).' },
    { label: 'CurrentEditor', kind: 'property', signature: 'LuaSourceContainer.CurrentEditor: Instance?', documentation: 'Player currently editing this script in Team Create.' },
  ],
  Plugin: [
    { label: 'CreateToolbar', kind: 'method', signature: 'Plugin:CreateToolbar(name: string): PluginToolbar', documentation: 'Creates or retrieves a named toolbar on the Studio Plugins ribbon tab.' },
    { label: 'CreateDockWidgetPluginGui', kind: 'method', signature: 'Plugin:CreateDockWidgetPluginGui(pluginGuiId: string, dockWidgetPluginGuiInfo: DockWidgetPluginGuiInfo): DockWidgetPluginGui', documentation: 'Creates a dockable Studio plugin window.' },
    { label: 'CreatePluginAction', kind: 'method', signature: 'Plugin:CreatePluginAction(actionId: string, text: string, statusTip: string, iconName?: string, allowBinding?: boolean): PluginAction', documentation: 'Creates a bindable Studio keyboard-shortcut PluginAction.' },
    { label: 'CreatePluginMenu', kind: 'method', signature: 'Plugin:CreatePluginMenu(id: string, title?: string, icon?: string): PluginMenu', documentation: 'Creates a popup context menu for the plugin.' },
    { label: 'GetSetting', kind: 'method', signature: 'Plugin:GetSetting(key: string): any', documentation: 'Reads a persisted plugin setting by key.' },
    { label: 'SetSetting', kind: 'method', signature: 'Plugin:SetSetting(key: string, value: any): ()', documentation: 'Persists a JSON-serializable plugin setting under key.' },
    { label: 'Activate', kind: 'method', signature: 'Plugin:Activate(exclusiveMouse: boolean): ()', documentation: 'Activates the plugin tool in Studio, optionally taking exclusive mouse control.' },
    { label: 'Deactivate', kind: 'method', signature: 'Plugin:Deactivate(): ()', documentation: 'Deactivates the plugin tool.' },
    { label: 'IsActivated', kind: 'method', signature: 'Plugin:IsActivated(): boolean', documentation: 'Returns true if the plugin is currently active.' },
    { label: 'GetMouse', kind: 'method', signature: 'Plugin:GetMouse(): PluginMouse', documentation: 'Returns the Studio PluginMouse for viewport interaction.' },
    { label: 'GetSelectedRibbonTool', kind: 'method', signature: 'Plugin:GetSelectedRibbonTool(): Enum.RibbonTool', documentation: 'Returns the currently active Studio ribbon tool.' },
    { label: 'SelectRibbonTool', kind: 'method', signature: 'Plugin:SelectRibbonTool(tool: Enum.RibbonTool, position: UDim2): ()', documentation: 'Switches the active Studio ribbon tool.' },
    { label: 'OpenScript', kind: 'method', signature: 'Plugin:OpenScript(script: LuaSourceContainer, lineNumber?: number): ()', documentation: 'Opens script in the Studio Script Editor at lineNumber.' },
    { label: 'PromptSaveSelection', kind: 'method', signature: 'Plugin:PromptSaveSelection(suggestedFileName?: string): boolean', documentation: 'Opens a save dialog to export the current selection as `.rbxm`/`.rbxmx`.' },
    { label: 'Deactivation', kind: 'property', signature: 'Plugin.Deactivation: RBXScriptSignal', documentation: 'Fires when the plugin is deactivated by Studio or another tool.' },
    { label: 'Unloading', kind: 'property', signature: 'Plugin.Unloading: RBXScriptSignal', documentation: 'Fires immediately before the plugin is unloaded or reloaded.' },
    { label: 'CollisionEnabled', kind: 'property', signature: 'Plugin.CollisionEnabled: boolean', documentation: 'Read-only flag reflecting Studio Collisions dragger toggle.' },
    { label: 'GridSize', kind: 'property', signature: 'Plugin.GridSize: number', documentation: 'Current Move snap increment in studs.' },
  ],
  PluginToolbar: [
    { label: 'CreateButton', kind: 'method', signature: 'PluginToolbar:CreateButton(buttonId: string, tooltip: string, iconname: string, text?: string): PluginToolbarButton', documentation: 'Creates a toggleable button on this PluginToolbar.' },
  ],
  PluginToolbarButton: [
    { label: 'SetActive', kind: 'method', signature: 'PluginToolbarButton:SetActive(active: boolean): ()', documentation: 'Updates the active/highlighted state of the toolbar button.' },
    { label: 'Enabled', kind: 'property', signature: 'PluginToolbarButton.Enabled: boolean', documentation: 'Whether the toolbar button is clickable.' },
    { label: 'ClickableWhenViewportHidden', kind: 'property', signature: 'PluginToolbarButton.ClickableWhenViewportHidden: boolean', documentation: 'Whether the button stays enabled when a script tab covers the 3D viewport.' },
    { label: 'Click', kind: 'property', signature: 'PluginToolbarButton.Click: RBXScriptSignal', documentation: 'Fires when the user clicks the toolbar button.' },
  ],
  DockWidgetPluginGui: [
    { label: 'BindToClose', kind: 'method', signature: 'DockWidgetPluginGui:BindToClose(fn?: () -> ()): ()', documentation: 'Overrides the close button behavior of the DockWidgetPluginGui.' },
    { label: 'Enabled', kind: 'property', signature: 'DockWidgetPluginGui.Enabled: boolean', documentation: 'Whether the dock widget window is visible.' },
    { label: 'Title', kind: 'property', signature: 'DockWidgetPluginGui.Title: string', documentation: 'Title text shown in the dock widget titlebar and tab.' },
    { label: 'HostWidgetWasRestored', kind: 'property', signature: 'DockWidgetPluginGui.HostWidgetWasRestored: boolean', documentation: 'Read-only flag indicating whether Studio restored previous dock state.' },
    { label: 'WindowFocused', kind: 'property', signature: 'DockWidgetPluginGui.WindowFocused: RBXScriptSignal', documentation: 'Fires when the dock widget gains focus.' },
    { label: 'WindowFocusReleased', kind: 'property', signature: 'DockWidgetPluginGui.WindowFocusReleased: RBXScriptSignal', documentation: 'Fires when the dock widget loses focus.' },
  ],
  PluginAction: [
    { label: 'ActionId', kind: 'property', signature: 'PluginAction.ActionId: string', documentation: 'Unique identifier for this PluginAction.' },
    { label: 'Text', kind: 'property', signature: 'PluginAction.Text: string', documentation: 'Display label shown in Customize Shortcuts and menus.' },
    { label: 'StatusTip', kind: 'property', signature: 'PluginAction.StatusTip: string', documentation: 'Description shown in the status bar and tooltip.' },
    { label: 'AllowBinding', kind: 'property', signature: 'PluginAction.AllowBinding: boolean', documentation: 'Whether users can assign a custom keyboard shortcut.' },
    { label: 'Triggered', kind: 'property', signature: 'PluginAction.Triggered: RBXScriptSignal', documentation: 'Fires when the action is invoked via shortcut or menu.' },
  ],
  PluginMenu: [
    { label: 'AddNewAction', kind: 'method', signature: 'PluginMenu:AddNewAction(actionId: string, text: string, icon?: string): PluginAction', documentation: 'Creates and appends a new PluginAction to the menu.' },
    { label: 'AddAction', kind: 'method', signature: 'PluginMenu:AddAction(action: PluginAction): ()', documentation: 'Appends an existing PluginAction to the menu.' },
    { label: 'AddMenu', kind: 'method', signature: 'PluginMenu:AddMenu(menu: PluginMenu): ()', documentation: 'Appends a cascading submenu to this PluginMenu.' },
    { label: 'AddSeparator', kind: 'method', signature: 'PluginMenu:AddSeparator(): ()', documentation: 'Appends a horizontal divider line to the menu.' },
    { label: 'Clear', kind: 'method', signature: 'PluginMenu:Clear(): ()', documentation: 'Removes all items from the menu.' },
    { label: 'ShowAsync', kind: 'method', signature: 'PluginMenu:ShowAsync(): PluginAction?', documentation: 'Displays the menu at the cursor and yields until an action is selected or dismissed.' },
    { label: 'Title', kind: 'property', signature: 'PluginMenu.Title: string', documentation: 'Display title when shown as a submenu.' },
    { label: 'Icon', kind: 'property', signature: 'PluginMenu.Icon: string', documentation: 'Icon asset URI when shown as a submenu.' },
  ],
  ScriptDocument: [
    { label: 'GetText', kind: 'method', signature: 'ScriptDocument:GetText(startLine?: number, startChar?: number, endLine?: number, endChar?: number): string', documentation: 'Returns text from the open ScriptDocument (whole buffer or range).' },
    { label: 'GetLine', kind: 'method', signature: 'ScriptDocument:GetLine(lineIndex?: number): string', documentation: 'Returns the text of the 1-indexed line.' },
    { label: 'GetLineCount', kind: 'method', signature: 'ScriptDocument:GetLineCount(): number', documentation: 'Returns the total number of lines in the ScriptDocument.' },
    { label: 'EditTextAsync', kind: 'method', signature: 'ScriptDocument:EditTextAsync(newText: string, startLine: number, startChar: number, endLine: number, endChar: number): (boolean, string?)', documentation: 'Replaces the specified text range in the open ScriptDocument.' },
    { label: 'GetSelection', kind: 'method', signature: 'ScriptDocument:GetSelection(): (number, number, number, number)', documentation: 'Returns (startLine, startChar, endLine, endChar) of the active selection.' },
    { label: 'RequestSetSelectionAsync', kind: 'method', signature: 'ScriptDocument:RequestSetSelectionAsync(startLine: number, startChar: number, endLine?: number, endChar?: number): (boolean, string?)', documentation: 'Moves the editor caret or selection to the given line/column.' },
    { label: 'CloseAsync', kind: 'method', signature: 'ScriptDocument:CloseAsync(): (boolean, string?)', documentation: 'Closes this ScriptDocument tab in Studio.' },
    { label: 'GetScript', kind: 'method', signature: 'ScriptDocument:GetScript(): LuaSourceContainer?', documentation: 'Returns the underlying LuaSourceContainer instance, or nil for CommandBar.' },
    { label: 'IsCommandBar', kind: 'method', signature: 'ScriptDocument:IsCommandBar(): boolean', documentation: 'Returns true if this ScriptDocument represents the Command Bar.' },
    { label: 'HasSelectedText', kind: 'method', signature: 'ScriptDocument:HasSelectedText(): boolean', documentation: 'Returns true if a non-empty text range is selected.' },
  ],
  Terrain: [
    { label: 'FillBall', kind: 'method', signature: 'Terrain:FillBall(center: Vector3, radius: number, material: Enum.Material): ()', documentation: 'Fills a spherical voxel volume with material.' },
    { label: 'FillBlock', kind: 'method', signature: 'Terrain:FillBlock(cframe: CFrame, size: Vector3, material: Enum.Material): ()', documentation: 'Fills an oriented box voxel volume with material.' },
    { label: 'FillCylinder', kind: 'method', signature: 'Terrain:FillCylinder(cframe: CFrame, height: number, radius: number, material: Enum.Material): ()', documentation: 'Fills a cylindrical voxel volume with material.' },
    { label: 'FillRegion', kind: 'method', signature: 'Terrain:FillRegion(region: Region3, resolution: number, material: Enum.Material): ()', documentation: 'Fills an axis-aligned Region3 with material at 4-stud resolution.' },
    { label: 'FillWedge', kind: 'method', signature: 'Terrain:FillWedge(cframe: CFrame, size: Vector3, material: Enum.Material): ()', documentation: 'Fills a wedge voxel volume with material.' },
    { label: 'ReadVoxels', kind: 'method', signature: 'Terrain:ReadVoxels(region: Region3, resolution: number): (table, table)', documentation: 'Reads 3D material and occupancy arrays for region.' },
    { label: 'WriteVoxels', kind: 'method', signature: 'Terrain:WriteVoxels(region: Region3, resolution: number, materials: table, occupancy: table): ()', documentation: 'Writes 3D material and occupancy arrays into region.' },
    { label: 'Clear', kind: 'method', signature: 'Terrain:Clear(): ()', documentation: 'Clears all terrain voxels in Workspace.' },
    { label: 'GetMaterialColor', kind: 'method', signature: 'Terrain:GetMaterialColor(material: Enum.Material): Color3', documentation: 'Returns the custom tint Color3 for a Terrain material.' },
    { label: 'SetMaterialColor', kind: 'method', signature: 'Terrain:SetMaterialColor(material: Enum.Material, value: Color3): ()', documentation: 'Sets a custom tint Color3 for a Terrain material.' },
    { label: 'WaterColor', kind: 'property', signature: 'Terrain.WaterColor: Color3', documentation: 'Base tint color of Terrain water.' },
    { label: 'WaterReflectance', kind: 'property', signature: 'Terrain.WaterReflectance: number', documentation: 'Reflectivity of Terrain water in [0, 1].' },
    { label: 'WaterTransparency', kind: 'property', signature: 'Terrain.WaterTransparency: number', documentation: 'Transparency of Terrain water in [0, 1].' },
    { label: 'WaterWaveSize', kind: 'property', signature: 'Terrain.WaterWaveSize: number', documentation: 'Amplitude of Terrain water waves in [0, 1].' },
    { label: 'WaterWaveSpeed', kind: 'property', signature: 'Terrain.WaterWaveSpeed: number', documentation: 'Animation speed of Terrain water waves.' },
    { label: 'Decoration', kind: 'property', signature: 'Terrain.Decoration: boolean', documentation: 'Whether procedural animated grass blades render on Grass terrain.' },
  ],
  AnimationTrack: [
    { label: 'Play', kind: 'method', signature: 'AnimationTrack:Play(fadeTime?: number, weight?: number, speed?: number): ()', documentation: 'Starts playing the AnimationTrack with optional fade, weight, and speed.' },
    { label: 'Stop', kind: 'method', signature: 'AnimationTrack:Stop(fadeTime?: number): ()', documentation: 'Stops playback over fadeTime seconds.' },
    { label: 'AdjustSpeed', kind: 'method', signature: 'AnimationTrack:AdjustSpeed(speed?: number): ()', documentation: 'Changes playback speed (negative plays in reverse).' },
    { label: 'AdjustWeight', kind: 'method', signature: 'AnimationTrack:AdjustWeight(weight?: number, fadeTime?: number): ()', documentation: 'Smoothly blends the track weight over fadeTime seconds.' },
    { label: 'GetMarkerReachedSignal', kind: 'method', signature: 'AnimationTrack:GetMarkerReachedSignal(name: string): RBXScriptSignal', documentation: 'Returns a signal that fires whenever keyframe marker `name` is reached.' },
    { label: 'IsPlaying', kind: 'property', signature: 'AnimationTrack.IsPlaying: boolean', documentation: 'Read-only flag indicating whether the track is currently playing.' },
    { label: 'Length', kind: 'property', signature: 'AnimationTrack.Length: number', documentation: 'Read-only duration of the animation clip in seconds.' },
    { label: 'Looped', kind: 'property', signature: 'AnimationTrack.Looped: boolean', documentation: 'Whether the animation loops continuously.' },
    { label: 'Priority', kind: 'property', signature: 'AnimationTrack.Priority: Enum.AnimationPriority', documentation: 'Blending priority layer of the track.' },
    { label: 'Speed', kind: 'property', signature: 'AnimationTrack.Speed: number', documentation: 'Current playback speed multiplier.' },
    { label: 'TimePosition', kind: 'property', signature: 'AnimationTrack.TimePosition: number', documentation: 'Current playback timestamp in seconds.' },
    { label: 'Stopped', kind: 'property', signature: 'AnimationTrack.Stopped: RBXScriptSignal', documentation: 'Fires when the AnimationTrack stops playing.' },
    { label: 'DidLoop', kind: 'property', signature: 'AnimationTrack.DidLoop: RBXScriptSignal', documentation: 'Fires when a looped AnimationTrack restarts.' },
    { label: 'Ended', kind: 'property', signature: 'AnimationTrack.Ended: RBXScriptSignal', documentation: 'Fires after the track finishes its fade-out.' },
  ],
  InputObject: [
    { label: 'IsModifierKeyDown', kind: 'method', signature: 'InputObject:IsModifierKeyDown(modifierKey: Enum.ModifierKey): boolean', documentation: 'Returns true if the specified modifier key (Ctrl/Shift/Alt/Meta) was held.' },
    { label: 'KeyCode', kind: 'property', signature: 'InputObject.KeyCode: Enum.KeyCode', documentation: 'Keyboard or gamepad KeyCode for this input event.' },
    { label: 'UserInputType', kind: 'property', signature: 'InputObject.UserInputType: Enum.UserInputType', documentation: 'Input device category (Keyboard, MouseButton1, Touch, Gamepad1, etc.).' },
    { label: 'UserInputState', kind: 'property', signature: 'InputObject.UserInputState: Enum.UserInputState', documentation: 'Lifecycle phase of the input (Begin, Change, End, Cancel).' },
    { label: 'Position', kind: 'property', signature: 'InputObject.Position: Vector3', documentation: 'Screen pixel position (X, Y) or thumbstick/wheel value (Z).' },
    { label: 'Delta', kind: 'property', signature: 'InputObject.Delta: Vector3', documentation: 'Change in position since the previous input event.' },
  ],
};

const VALUE_MEMBERS: Readonly<Record<string, readonly MemberEntry[]>> = {
  Vector3: [
    { label: 'X', kind: 'property', signature: 'Vector3.X: number', documentation: 'X component of the Vector3.' },
    { label: 'Y', kind: 'property', signature: 'Vector3.Y: number', documentation: 'Y component of the Vector3.' },
    { label: 'Z', kind: 'property', signature: 'Vector3.Z: number', documentation: 'Z component of the Vector3.' },
    { label: 'Magnitude', kind: 'property', signature: 'Vector3.Magnitude: number', documentation: 'Euclidean length of the Vector3.' },
    { label: 'Unit', kind: 'property', signature: 'Vector3.Unit: Vector3', documentation: 'Normalized unit-length copy of the Vector3.' },
    { label: 'Dot', kind: 'method', signature: 'Vector3:Dot(other: Vector3): number', documentation: 'Returns the scalar dot product with other.' },
    { label: 'Cross', kind: 'method', signature: 'Vector3:Cross(other: Vector3): Vector3', documentation: 'Returns the 3D cross product with other.' },
    { label: 'Lerp', kind: 'method', signature: 'Vector3:Lerp(goal: Vector3, alpha: number): Vector3', documentation: 'Linearly interpolates toward goal by alpha.' },
    { label: 'FuzzyEq', kind: 'method', signature: 'Vector3:FuzzyEq(other: Vector3, epsilon?: number): boolean', documentation: 'Returns true if all components are within epsilon.' },
    { label: 'Abs', kind: 'method', signature: 'Vector3:Abs(): Vector3', documentation: 'Returns component-wise absolute value.' },
    { label: 'Min', kind: 'method', signature: 'Vector3:Min(...: Vector3): Vector3', documentation: 'Returns component-wise minimum.' },
    { label: 'Max', kind: 'method', signature: 'Vector3:Max(...: Vector3): Vector3', documentation: 'Returns component-wise maximum.' },
  ],
  CFrame: [
    { label: 'Position', kind: 'property', signature: 'CFrame.Position: Vector3', documentation: '3D translation component of the CFrame.' },
    { label: 'Rotation', kind: 'property', signature: 'CFrame.Rotation: CFrame', documentation: 'Pure rotation component with zero translation.' },
    { label: 'LookVector', kind: 'property', signature: 'CFrame.LookVector: Vector3', documentation: 'Unit forward direction (-Z axis) of the CFrame.' },
    { label: 'RightVector', kind: 'property', signature: 'CFrame.RightVector: Vector3', documentation: 'Unit right direction (+X axis) of the CFrame.' },
    { label: 'UpVector', kind: 'property', signature: 'CFrame.UpVector: Vector3', documentation: 'Unit up direction (+Y axis) of the CFrame.' },
    { label: 'Inverse', kind: 'method', signature: 'CFrame:Inverse(): CFrame', documentation: 'Returns the inverse transformation CFrame.' },
    { label: 'Lerp', kind: 'method', signature: 'CFrame:Lerp(goal: CFrame, alpha: number): CFrame', documentation: 'Interpolates position linearly and rotation spherically toward goal.' },
    { label: 'ToWorldSpace', kind: 'method', signature: 'CFrame:ToWorldSpace(cf: CFrame): CFrame', documentation: 'Transforms local CFrame cf into world space (`self * cf`).' },
    { label: 'ToObjectSpace', kind: 'method', signature: 'CFrame:ToObjectSpace(cf: CFrame): CFrame', documentation: 'Transforms world CFrame cf into local space (`self:Inverse() * cf`).' },
    { label: 'PointToWorldSpace', kind: 'method', signature: 'CFrame:PointToWorldSpace(v: Vector3): Vector3', documentation: 'Transforms a local 3D point into world space.' },
    { label: 'PointToObjectSpace', kind: 'method', signature: 'CFrame:PointToObjectSpace(v: Vector3): Vector3', documentation: 'Transforms a world 3D point into local space.' },
    { label: 'VectorToWorldSpace', kind: 'method', signature: 'CFrame:VectorToWorldSpace(v: Vector3): Vector3', documentation: 'Rotates a local direction vector into world space without translation.' },
    { label: 'VectorToObjectSpace', kind: 'method', signature: 'CFrame:VectorToObjectSpace(v: Vector3): Vector3', documentation: 'Rotates a world direction vector into local space without translation.' },
    { label: 'ToEulerAnglesXYZ', kind: 'method', signature: 'CFrame:ToEulerAnglesXYZ(): (number, number, number)', documentation: 'Returns approximate XYZ Euler angles in radians.' },
    { label: 'ToEulerAnglesYXZ', kind: 'method', signature: 'CFrame:ToEulerAnglesYXZ(): (number, number, number)', documentation: 'Returns approximate YXZ Euler angles in radians.' },
    { label: 'ToOrientation', kind: 'method', signature: 'CFrame:ToOrientation(): (number, number, number)', documentation: 'Returns approximate YXZ orientation angles in radians.' },
    { label: 'GetComponents', kind: 'method', signature: 'CFrame:GetComponents(): (number, number, number, number, number, number, number, number, number, number, number, number)', documentation: 'Returns x, y, z and the 9 rotation matrix entries.' },
  ],
  Color3: [
    { label: 'R', kind: 'property', signature: 'Color3.R: number', documentation: 'Red channel in [0, 1].' },
    { label: 'G', kind: 'property', signature: 'Color3.G: number', documentation: 'Green channel in [0, 1].' },
    { label: 'B', kind: 'property', signature: 'Color3.B: number', documentation: 'Blue channel in [0, 1].' },
    { label: 'Lerp', kind: 'method', signature: 'Color3:Lerp(color: Color3, alpha: number): Color3', documentation: 'Linearly interpolates toward color by alpha.' },
    { label: 'ToHSV', kind: 'method', signature: 'Color3:ToHSV(): (number, number, number)', documentation: 'Converts RGB to hue, saturation, value in [0, 1].' },
    { label: 'ToHex', kind: 'method', signature: 'Color3:ToHex(): string', documentation: 'Converts Color3 to a 6-character lowercase hex string.' },
  ],
  Random: [
    { label: 'NextNumber', kind: 'method', signature: 'Random:NextNumber(min?: number, max?: number): number', documentation: 'Returns a uniformly distributed float in [min, max) (default [0, 1)).' },
    { label: 'NextInteger', kind: 'method', signature: 'Random:NextInteger(min: number, max: number): number', documentation: 'Returns a uniformly distributed integer in [min, max].' },
    { label: 'NextUnitVector', kind: 'method', signature: 'Random:NextUnitVector(): Vector3', documentation: 'Returns a uniformly distributed unit Vector3 on the sphere.' },
    { label: 'Shuffle', kind: 'method', signature: 'Random:Shuffle(tb: {any}): ()', documentation: 'Randomly shuffles array elements in place using Fisher-Yates.' },
    { label: 'Clone', kind: 'method', signature: 'Random:Clone(): Random', documentation: 'Returns a copy of this Random generator with identical state.' },
  ],
  DateTime: [
    { label: 'UnixTimestamp', kind: 'property', signature: 'DateTime.UnixTimestamp: number', documentation: 'Seconds since 1970-01-01T00:00:00Z.' },
    { label: 'UnixTimestampMillis', kind: 'property', signature: 'DateTime.UnixTimestampMillis: number', documentation: 'Milliseconds since 1970-01-01T00:00:00Z.' },
    { label: 'ToIsoDate', kind: 'method', signature: 'DateTime:ToIsoDate(): string', documentation: 'Formats the DateTime as an ISO-8601 UTC string.' },
    { label: 'ToUniversalTime', kind: 'method', signature: 'DateTime:ToUniversalTime(): {Year: number, Month: number, Day: number, Hour: number, Minute: number, Second: number, Millisecond: number}', documentation: 'Returns UTC calendar fields as a table.' },
    { label: 'ToLocalTime', kind: 'method', signature: 'DateTime:ToLocalTime(): {Year: number, Month: number, Day: number, Hour: number, Minute: number, Second: number, Millisecond: number}', documentation: 'Returns local-timezone calendar fields as a table.' },
    { label: 'FormatUniversalTime', kind: 'method', signature: 'DateTime:FormatUniversalTime(format: string, locale: string): string', documentation: 'Formats UTC time using Unicode LDML tokens and locale.' },
    { label: 'FormatLocalTime', kind: 'method', signature: 'DateTime:FormatLocalTime(format: string, locale: string): string', documentation: 'Formats local time using Unicode LDML tokens and locale.' },
  ],
  Vector2: [
    { label: 'X', kind: 'property', signature: 'Vector2.X: number', documentation: 'X component of the Vector2.' },
    { label: 'Y', kind: 'property', signature: 'Vector2.Y: number', documentation: 'Y component of the Vector2.' },
    { label: 'Magnitude', kind: 'property', signature: 'Vector2.Magnitude: number', documentation: 'Euclidean length of the Vector2.' },
    { label: 'Unit', kind: 'property', signature: 'Vector2.Unit: Vector2', documentation: 'Normalized unit-length copy of the Vector2.' },
    { label: 'Dot', kind: 'method', signature: 'Vector2:Dot(other: Vector2): number', documentation: 'Returns the 2D dot product with other.' },
    { label: 'Cross', kind: 'method', signature: 'Vector2:Cross(other: Vector2): number', documentation: 'Returns the 2D scalar cross product with other.' },
    { label: 'Lerp', kind: 'method', signature: 'Vector2:Lerp(goal: Vector2, alpha: number): Vector2', documentation: 'Linearly interpolates toward goal by alpha.' },
    { label: 'Abs', kind: 'method', signature: 'Vector2:Abs(): Vector2', documentation: 'Returns component-wise absolute value.' },
    { label: 'Min', kind: 'method', signature: 'Vector2:Min(...: Vector2): Vector2', documentation: 'Returns component-wise minimum.' },
    { label: 'Max', kind: 'method', signature: 'Vector2:Max(...: Vector2): Vector2', documentation: 'Returns component-wise maximum.' },
  ],
  UDim2: [
    { label: 'X', kind: 'property', signature: 'UDim2.X: UDim', documentation: 'Horizontal UDim component (Scale and Offset).' },
    { label: 'Y', kind: 'property', signature: 'UDim2.Y: UDim', documentation: 'Vertical UDim component (Scale and Offset).' },
    { label: 'Width', kind: 'property', signature: 'UDim2.Width: UDim', documentation: 'Alias for UDim2.X.' },
    { label: 'Height', kind: 'property', signature: 'UDim2.Height: UDim', documentation: 'Alias for UDim2.Y.' },
    { label: 'Lerp', kind: 'method', signature: 'UDim2:Lerp(goal: UDim2, alpha: number): UDim2', documentation: 'Linearly interpolates toward goal by alpha.' },
  ],
  RaycastParams: [
    { label: 'AddToFilter', kind: 'method', signature: 'RaycastParams:AddToFilter(instances: Instance | {Instance}): ()', documentation: 'Appends one or more Instances to FilterDescendantsInstances.' },
    { label: 'FilterDescendantsInstances', kind: 'property', signature: 'RaycastParams.FilterDescendantsInstances: {Instance}', documentation: 'Instances (and their descendants) included or excluded from raycasts.' },
    { label: 'FilterType', kind: 'property', signature: 'RaycastParams.FilterType: Enum.RaycastFilterType', documentation: 'Whether FilterDescendantsInstances is Exclude or Include.' },
    { label: 'IgnoreWater', kind: 'property', signature: 'RaycastParams.IgnoreWater: boolean', documentation: 'Whether terrain water cells are ignored by the raycast.' },
    { label: 'CollisionGroup', kind: 'property', signature: 'RaycastParams.CollisionGroup: string', documentation: 'Collision group used for raycast filtering.' },
    { label: 'RespectCanCollide', kind: 'property', signature: 'RaycastParams.RespectCanCollide: boolean', documentation: 'Whether parts with CanCollide=false are ignored.' },
  ],
  OverlapParams: [
    { label: 'AddToFilter', kind: 'method', signature: 'OverlapParams:AddToFilter(instances: Instance | {Instance}): ()', documentation: 'Appends one or more Instances to FilterDescendantsInstances.' },
    { label: 'FilterDescendantsInstances', kind: 'property', signature: 'OverlapParams.FilterDescendantsInstances: {Instance}', documentation: 'Instances included or excluded from spatial overlap queries.' },
    { label: 'FilterType', kind: 'property', signature: 'OverlapParams.FilterType: Enum.RaycastFilterType', documentation: 'Whether FilterDescendantsInstances is Exclude or Include.' },
    { label: 'MaxParts', kind: 'property', signature: 'OverlapParams.MaxParts: number', documentation: 'Maximum number of parts returned by the overlap query (0 for unlimited).' },
    { label: 'CollisionGroup', kind: 'property', signature: 'OverlapParams.CollisionGroup: string', documentation: 'Collision group used for overlap filtering.' },
    { label: 'RespectCanCollide', kind: 'property', signature: 'OverlapParams.RespectCanCollide: boolean', documentation: 'Whether parts with CanCollide=false are ignored.' },
  ],
  RaycastResult: [
    { label: 'Instance', kind: 'property', signature: 'RaycastResult.Instance: BasePart', documentation: 'The BasePart or Terrain cell struck by the ray.' },
    { label: 'Position', kind: 'property', signature: 'RaycastResult.Position: Vector3', documentation: 'World-space intersection point.' },
    { label: 'Normal', kind: 'property', signature: 'RaycastResult.Normal: Vector3', documentation: 'Unit surface normal vector at the intersection point.' },
    { label: 'Material', kind: 'property', signature: 'RaycastResult.Material: Enum.Material', documentation: 'Surface Enum.Material at the hit point.' },
    { label: 'Distance', kind: 'property', signature: 'RaycastResult.Distance: number', documentation: 'Distance in studs from ray origin to hit Position.' },
  ],
  TweenInfo: [
    { label: 'Time', kind: 'property', signature: 'TweenInfo.Time: number', documentation: 'Duration of the tween in seconds.' },
    { label: 'EasingStyle', kind: 'property', signature: 'TweenInfo.EasingStyle: Enum.EasingStyle', documentation: 'Easing curve applied during interpolation.' },
    { label: 'EasingDirection', kind: 'property', signature: 'TweenInfo.EasingDirection: Enum.EasingDirection', documentation: 'Direction of the easing curve (In, Out, InOut).' },
    { label: 'RepeatCount', kind: 'property', signature: 'TweenInfo.RepeatCount: number', documentation: 'Number of times the tween repeats (-1 for infinite).' },
    { label: 'Reverses', kind: 'property', signature: 'TweenInfo.Reverses: boolean', documentation: 'Whether the tween plays in reverse after reaching the goal.' },
    { label: 'DelayTime', kind: 'property', signature: 'TweenInfo.DelayTime: number', documentation: 'Delay in seconds before each tween cycle begins.' },
  ],
  string: [
    { label: 'byte', kind: 'method', signature: 'string:byte(i?: number, j?: number): ...number', documentation: 'Returns numeric byte codes of characters in the string.' },
    { label: 'find', kind: 'method', signature: 'string:find(pattern: string, init?: number, plain?: boolean): (number?, number?, ...)', documentation: 'Looks for the first match of pattern in the string.' },
    { label: 'format', kind: 'method', signature: 'string:format(...: any): string', documentation: 'Formats arguments using this string as the printf-style format.' },
    { label: 'gmatch', kind: 'method', signature: 'string:gmatch(pattern: string): () -> ...string', documentation: 'Returns an iterator over pattern matches in the string.' },
    { label: 'gsub', kind: 'method', signature: 'string:gsub(pattern: string, repl: any, n?: number): (string, number)', documentation: 'Replaces occurrences of pattern in the string with repl.' },
    { label: 'len', kind: 'method', signature: 'string:len(): number', documentation: 'Returns the byte length of the string.' },
    { label: 'lower', kind: 'method', signature: 'string:lower(): string', documentation: 'Returns a lowercase copy of the string.' },
    { label: 'match', kind: 'method', signature: 'string:match(pattern: string, init?: number): ...string?', documentation: 'Returns captures from the first match of pattern.' },
    { label: 'rep', kind: 'method', signature: 'string:rep(n: number): string', documentation: 'Returns the string repeated n times.' },
    { label: 'reverse', kind: 'method', signature: 'string:reverse(): string', documentation: 'Returns the string reversed.' },
    { label: 'split', kind: 'method', signature: 'string:split(separator?: string): {string}', documentation: 'Splits the string around separator into an array of substrings.' },
    { label: 'sub', kind: 'method', signature: 'string:sub(i: number, j?: number): string', documentation: 'Returns the substring from byte index i to j.' },
    { label: 'upper', kind: 'method', signature: 'string:upper(): string', documentation: 'Returns an uppercase copy of the string.' },
  ],
  vector: [
    { label: 'x', kind: 'property', signature: 'vector.x: number', documentation: 'X component of the native Luau vector.' },
    { label: 'y', kind: 'property', signature: 'vector.y: number', documentation: 'Y component of the native Luau vector.' },
    { label: 'z', kind: 'property', signature: 'vector.z: number', documentation: 'Z component of the native Luau vector.' },
  ],
};

const HOVER_DOCS: Readonly<Record<string, HoverDoc>> = buildHoverDocs();

function buildHoverDocs(): Record<string, HoverDoc> {
  const docs: Record<string, HoverDoc> = Object.create(null);

  docs['game'] = {
    symbol: 'game',
    kind: 'global',
    signature: 'game: DataModel',
    documentation: 'Root DataModel instance containing all Roblox services and the workspace.',
  };
  docs['game:GetService'] = {
    symbol: 'game:GetService',
    kind: 'method',
    signature: 'game:GetService(className: string): Service',
    documentation: 'Returns the singleton service matching className, creating it if needed.',
  };
  docs['workspace'] = {
    symbol: 'workspace',
    kind: 'global',
    signature: 'workspace: Workspace',
    documentation: 'Shortcut to game:GetService("Workspace"), holding 3D objects in the scene.',
  };
  docs['script'] = {
    symbol: 'script',
    kind: 'global',
    signature: 'script: LuaSourceContainer',
    documentation: 'Reference to the currently running Script, LocalScript, or ModuleScript.',
  };
  docs['print'] = {
    symbol: 'print',
    kind: 'function',
    signature: 'print(...: any): ()',
    documentation: 'Prints arguments separated by tabs to the Output window.',
  };
  docs['warn'] = {
    symbol: 'warn',
    kind: 'function',
    signature: 'warn(...: any): ()',
    documentation: 'Prints a yellow warning message to the Output window.',
  };
  docs['error'] = {
    symbol: 'error',
    kind: 'function',
    signature: 'error(message: any, level?: number): never',
    documentation: 'Terminates the current protected call and raises an error.',
  };
  docs['assert'] = {
    symbol: 'assert',
    kind: 'function',
    signature: 'assert<T>(value: T, message?: string): T',
    documentation: 'Errors if value is false or nil; otherwise returns value.',
  };
  docs['pcall'] = {
    symbol: 'pcall',
    kind: 'function',
    signature: 'pcall(f: function, ...): (boolean, ...)',
    documentation: 'Calls function f in protected mode and returns (ok, resultOrError).',
  };
  docs['xpcall'] = {
    symbol: 'xpcall',
    kind: 'function',
    signature: 'xpcall(f: function, errHandler: function, ...): (boolean, ...)',
    documentation: 'Calls f in protected mode with a custom error handler.',
  };
  docs['require'] = {
    symbol: 'require',
    kind: 'function',
    signature: 'require(target: ModuleScript | number): any',
    documentation: 'Loads and caches the value returned by a ModuleScript.',
  };
  docs['typeof'] = {
    symbol: 'typeof',
    kind: 'function',
    signature: 'typeof(value: any): string',
    documentation: 'Returns the Roblox or Luau type name of value (e.g. "Vector3", "Instance"); in type position `typeof(expr)` yields the static Luau type of expr.',
  };
  docs['type function'] = {
    symbol: 'type function',
    kind: 'keyword',
    signature: 'type function Name(t: type): type ... end',
    documentation: 'Luau compile-time type function that computes a type using the `types` library.',
  };
  docs['export type'] = {
    symbol: 'export type',
    kind: 'keyword',
    signature: 'export type Name<T...> = TypeExpr',
    documentation: 'Declares a Luau type alias exported to modules that `require()` this ModuleScript.',
  };
  docs['type'] = {
    symbol: 'type',
    kind: 'function',
    signature: 'type(value: any): string',
    documentation: 'Returns the primitive Luau type name of value ("nil", "boolean", "number", "string", "table", "function", "thread", "userdata", "vector", "buffer").',
  };
  docs['pairs'] = {
    symbol: 'pairs',
    kind: 'function',
    signature: 'pairs(t: {[K]: V}): ((t: {[K]: V}, k: K?) -> (K?, V?), {[K]: V}, nil)',
    documentation: 'Returns an iterator traversing all key-value pairs of table t.',
  };
  docs['ipairs'] = {
    symbol: 'ipairs',
    kind: 'function',
    signature: 'ipairs(t: {V}): ((t: {V}, i: number) -> (number?, V?), {V}, number)',
    documentation: 'Returns an iterator traversing sequential integer indices 1..#t.',
  };
  docs['next'] = {
    symbol: 'next',
    kind: 'function',
    signature: 'next(t: {[K]: V}, lastKey?: K): (K?, V?)',
    documentation: 'Returns the next key and value after lastKey in table t, or nil at the end.',
  };
  docs['select'] = {
    symbol: 'select',
    kind: 'function',
    signature: 'select(index: number | "#", ...: any): any',
    documentation: 'Returns all arguments after index, or the count of varargs when index is "#".',
  };
  docs['tonumber'] = {
    symbol: 'tonumber',
    kind: 'function',
    signature: 'tonumber(value: any, base?: number): number?',
    documentation: 'Converts value to a number (optionally in the given base 2..36), or returns nil.',
  };
  docs['tostring'] = {
    symbol: 'tostring',
    kind: 'function',
    signature: 'tostring(value: any): string',
    documentation: 'Converts value to a string using __tostring metamethod if present.',
  };
  docs['setmetatable'] = {
    symbol: 'setmetatable',
    kind: 'function',
    signature: 'setmetatable(t: table, metatable: table?): table',
    documentation: 'Sets the metatable of table t and returns t.',
  };
  docs['getmetatable'] = {
    symbol: 'getmetatable',
    kind: 'function',
    signature: 'getmetatable(object: any): any',
    documentation: 'Returns the metatable of object, or its __metatable field if protected.',
  };
  docs['rawget'] = {
    symbol: 'rawget',
    kind: 'function',
    signature: 'rawget(t: table, index: any): any',
    documentation: 'Reads t[index] without invoking the __index metamethod.',
  };
  docs['rawset'] = {
    symbol: 'rawset',
    kind: 'function',
    signature: 'rawset(t: table, index: any, value: any): table',
    documentation: 'Sets t[index] = value without invoking the __newindex metamethod.',
  };
  docs['rawequal'] = {
    symbol: 'rawequal',
    kind: 'function',
    signature: 'rawequal(v1: any, v2: any): boolean',
    documentation: 'Checks whether v1 == v2 without invoking the __eq metamethod.',
  };
  docs['rawlen'] = {
    symbol: 'rawlen',
    kind: 'function',
    signature: 'rawlen(v: table | string): number',
    documentation: 'Returns the length of table or string v without invoking __len.',
  };
  docs['unpack'] = {
    symbol: 'unpack',
    kind: 'function',
    signature: 'unpack(list: {T}, i?: number, j?: number): ...T',
    documentation: 'Returns elements list[i] through list[j] as multiple return values.',
  };
  docs['loadstring'] = {
    symbol: 'loadstring',
    kind: 'function',
    signature: 'loadstring(contents: string, chunkName?: string): (function?, string?)',
    documentation: 'Compiles Luau source code into a callable chunk when ServerScriptService.LoadStringEnabled is true.',
  };
  docs['tick'] = {
    symbol: 'tick',
    kind: 'function',
    signature: 'tick(): number',
    documentation: 'Returns local time in seconds since the Unix epoch (prefer os.clock or workspace:GetServerTimeNow).',
  };
  docs['time'] = {
    symbol: 'time',
    kind: 'function',
    signature: 'time(): number',
    documentation: 'Returns the elapsed time in seconds since the running instance started.',
  };
  docs['elapsedTime'] = {
    symbol: 'elapsedTime',
    kind: 'function',
    signature: 'elapsedTime(): number',
    documentation: 'Returns the elapsed time in seconds since the Roblox engine process started.',
  };
  docs['Enum'] = {
    symbol: 'Enum',
    kind: 'global',
    signature: 'Enum: Enums',
    documentation: 'Root table of all Roblox Enum types (e.g. Enum.Material, Enum.KeyCode).',
  };
  docs['plugin'] = {
    symbol: 'plugin',
    kind: 'global',
    signature: 'plugin: Plugin',
    documentation: 'Studio Plugin API object available inside plugin scripts.',
  };
  docs['shared'] = {
    symbol: 'shared',
    kind: 'global',
    signature: 'shared: {[any]: any}',
    documentation: 'Shared global table across scripts of the same security context.',
  };
  docs['_G'] = {
    symbol: '_G',
    kind: 'global',
    signature: '_G: {[any]: any}',
    documentation: 'Global table shared across scripts of the same security context.',
  };
  docs['_VERSION'] = {
    symbol: '_VERSION',
    kind: 'global',
    signature: '_VERSION: string',
    documentation: 'Version string of the Luau runtime ("Luau").',
  };
  docs['settings'] = {
    symbol: 'settings',
    kind: 'function',
    signature: 'settings(): GlobalSettings',
    documentation: 'Returns the Roblox Studio GlobalSettings singleton.',
  };
  docs['UserSettings'] = {
    symbol: 'UserSettings',
    kind: 'function',
    signature: 'UserSettings(): UserSettings',
    documentation: 'Returns the client UserSettings singleton.',
  };
  docs['version'] = {
    symbol: 'version',
    kind: 'function',
    signature: 'version(): string',
    documentation: 'Returns the current Roblox engine version string.',
  };
  docs['stats'] = {
    symbol: 'stats',
    kind: 'function',
    signature: 'stats(): Stats',
    documentation: 'Deprecated shortcut to game:GetService("Stats").',
    deprecated: true,
    replacement: 'game:GetService("Stats")',
  };
  docs['Vector3int16'] = {
    symbol: 'Vector3int16',
    kind: 'class',
    signature: 'Vector3int16.new(x?: number, y?: number, z?: number): Vector3int16',
    documentation: '3D vector with signed 16-bit integer components.',
  };
  docs['Vector2int16'] = {
    symbol: 'Vector2int16',
    kind: 'class',
    signature: 'Vector2int16.new(x?: number, y?: number): Vector2int16',
    documentation: '2D vector with signed 16-bit integer components.',
  };
  docs['Axes'] = {
    symbol: 'Axes',
    kind: 'class',
    signature: 'Axes.new(...: Enum.Axis | Enum.NormalId): Axes',
    documentation: 'Bitmask describing enabled X, Y, Z axes (used by Handles).',
  };
  docs['Faces'] = {
    symbol: 'Faces',
    kind: 'class',
    signature: 'Faces.new(...: Enum.NormalId): Faces',
    documentation: 'Bitmask describing enabled cube faces (used by Handles).',
  };
  docs['PathWaypoint'] = {
    symbol: 'PathWaypoint',
    kind: 'class',
    signature: 'PathWaypoint.new(position: Vector3, action?: Enum.PathWaypointAction, label?: string): PathWaypoint',
    documentation: 'Single navigation waypoint produced by Path:GetWaypoints().',
  };
  docs['Region3int16'] = {
    symbol: 'Region3int16',
    kind: 'class',
    signature: 'Region3int16.new(min: Vector3int16, max: Vector3int16): Region3int16',
    documentation: 'Axis-aligned 3D region defined by 16-bit integer coordinates.',
  };
  docs['SecurityCapabilities'] = {
    symbol: 'SecurityCapabilities',
    kind: 'class',
    signature: 'SecurityCapabilities.new(...: Enum.SecurityCapability): SecurityCapabilities',
    documentation: 'Bitset of Luau sandbox security capabilities.',
  };
  docs['Secret'] = {
    symbol: 'Secret',
    kind: 'class',
    signature: 'Secret (Roblox Datatype)',
    documentation: 'Opaque credential returned by HttpService:GetSecret() without exposing its value to scripts.',
  };
  docs['CatalogSearchParams'] = {
    symbol: 'CatalogSearchParams',
    kind: 'class',
    signature: 'CatalogSearchParams.new(): CatalogSearchParams',
    documentation: 'Query options passed to AvatarEditorService:SearchCatalog().',
  };
  docs['FloatCurveKey'] = {
    symbol: 'FloatCurveKey',
    kind: 'class',
    signature: 'FloatCurveKey.new(time: number, value: number, interpolation?: Enum.KeyInterpolationMode): FloatCurveKey',
    documentation: 'Keyframe entry used in FloatCurve animations.',
  };
  docs['RotationCurveKey'] = {
    symbol: 'RotationCurveKey',
    kind: 'class',
    signature: 'RotationCurveKey.new(time: number, value: CFrame, interpolation?: Enum.KeyInterpolationMode): RotationCurveKey',
    documentation: 'Keyframe entry used in RotationCurve animations.',
  };
  docs['Path2DControlPoint'] = {
    symbol: 'Path2DControlPoint',
    kind: 'class',
    signature: 'Path2DControlPoint.new(position?: UDim2, leftTangent?: UDim2, rightTangent?: UDim2): Path2DControlPoint',
    documentation: 'Bezier control point with tangents used by Path2D.',
  };
  docs['newproxy'] = {
    symbol: 'newproxy',
    kind: 'function',
    signature: 'newproxy(addMetatable?: boolean): userdata',
    documentation: 'Creates a blank userdata object, optionally with an empty metatable.',
  };
  docs['collectgarbage'] = {
    symbol: 'collectgarbage',
    kind: 'function',
    signature: 'collectgarbage(opt: "count"): number',
    documentation: 'In Luau, only the "count" option is supported, returning memory usage in KiB.',
  };
  docs['gcinfo'] = {
    symbol: 'gcinfo',
    kind: 'function',
    signature: 'gcinfo(): number',
    documentation: 'Returns the total Luau heap memory currently in use in KiB.',
  };
  docs['wait'] = {
    symbol: 'wait',
    kind: 'function',
    signature: 'wait(seconds?: number): (number, number)',
    documentation: 'Legacy yield function. Use task.wait() instead.',
    deprecated: true,
    replacement: 'task.wait',
  };
  docs['spawn'] = {
    symbol: 'spawn',
    kind: 'function',
    signature: 'spawn(callback: () -> ()): ()',
    documentation: 'Legacy scheduler function. Use task.spawn() instead.',
    deprecated: true,
    replacement: 'task.spawn',
  };
  docs['delay'] = {
    symbol: 'delay',
    kind: 'function',
    signature: 'delay(delayTime: number, callback: () -> ()): ()',
    documentation: 'Legacy delayed scheduler function. Use task.delay() instead.',
    deprecated: true,
    replacement: 'task.delay',
  };
  docs['LoadLibrary'] = {
    symbol: 'LoadLibrary',
    kind: 'function',
    signature: 'LoadLibrary(libraryName: string): table',
    documentation: 'Removed legacy API. Replace with a ModuleScript loaded via require().',
    deprecated: true,
    replacement: 'require',
  };
  docs[':connect'] = {
    symbol: ':connect',
    kind: 'method',
    signature: 'RBXScriptSignal:connect(func: function): RBXScriptConnection',
    documentation: 'Deprecated lowercase alias for :Connect().',
    deprecated: true,
    replacement: ':Connect',
  };
  docs[':remove'] = {
    symbol: ':remove',
    kind: 'method',
    signature: 'Instance:remove(): ()',
    documentation: 'Deprecated method that only sets Parent to nil. Use :Destroy().',
    deprecated: true,
    replacement: ':Destroy',
  };

  for (const svc of ROBLOX_SERVICES) {
    docs[svc] = {
      symbol: svc,
      kind: 'service',
      signature: `${svc}: ${svc} (Service)`,
      documentation: `Standard Roblox service accessible via game:GetService("${svc}").`,
    };
  }

  for (const [lib, members] of Object.entries(LIBRARY_MEMBERS)) {
    if (!docs[lib]) {
      const isDatatype = lib.charCodeAt(0) >= 65 && lib.charCodeAt(0) <= 90;
      docs[lib] = {
        symbol: lib,
        kind: isDatatype ? 'class' : 'global',
        signature: isDatatype ? `${lib} (Roblox Datatype)` : `${lib} (Luau Library)`,
        documentation: isDatatype
          ? `Roblox ${lib} datatype constructor and constants.`
          : `Luau standard ${lib} library.`,
      };
    }
    for (const m of members) {
      const full = `${lib}.${m.label}`;
      docs[full] = {
        symbol: full,
        kind: m.kind,
        signature: m.signature,
        documentation: m.documentation,
      };
    }
  }

  for (const m of INSTANCE_METHODS) {
    const key = `:${m.label}`;
    if (!docs[key]) {
      docs[key] = {
        symbol: key,
        kind: 'method',
        signature: m.signature,
        documentation: m.documentation,
      };
    }
  }

  for (const p of INSTANCE_PROPERTIES) {
    const key = `.${p.label}`;
    if (!docs[key]) {
      docs[key] = {
        symbol: key,
        kind: 'property',
        signature: p.signature,
        documentation: p.documentation,
      };
    }
  }

  for (const [svc, members] of Object.entries(SERVICE_MEMBERS)) {
    for (const m of members) {
      const sep = m.kind === 'method' ? ':' : '.';
      const full = `${svc}${sep}${m.label}`;
      docs[full] = {
        symbol: full,
        kind: m.kind,
        signature: m.signature,
        documentation: m.documentation,
      };
      if (m.kind === 'method' && !docs[`:${m.label}`]) {
        docs[`:${m.label}`] = {
          symbol: `:${m.label}`,
          kind: 'method',
          signature: m.signature,
          documentation: m.documentation,
        };
      } else if (m.kind === 'property' && !docs[`.${m.label}`]) {
        docs[`.${m.label}`] = {
          symbol: `.${m.label}`,
          kind: 'property',
          signature: m.signature,
          documentation: m.documentation,
        };
      }
    }
  }

  for (const [dtype, members] of Object.entries(VALUE_MEMBERS)) {
    for (const m of members) {
      const sep = m.kind === 'method' ? ':' : '.';
      const full = `${dtype}${sep}${m.label}`;
      if (!docs[full]) {
        docs[full] = {
          symbol: full,
          kind: m.kind,
          signature: m.signature,
          documentation: m.documentation,
        };
      }
      if (m.kind === 'method' && !docs[`:${m.label}`]) {
        docs[`:${m.label}`] = {
          symbol: `:${m.label}`,
          kind: 'method',
          signature: m.signature,
          documentation: m.documentation,
        };
      }
    }
  }

  return docs;
}

const DEPRECATED_GLOBALS: Readonly<Record<string, string>> = {
  wait: 'task.wait(',
  spawn: 'task.spawn(',
  delay: 'task.delay(',
  LoadLibrary: 'require(',
};

const DEPRECATED_METHODS: Readonly<Record<string, string>> = {
  connect: ':Connect(',
  remove: ':Destroy(',
};

// Internal lexer token types
type LexKind = 'word' | 'string' | 'number' | 'comment' | 'op' | 'ws' | 'nl';

interface LexToken {
  kind: LexKind;
  value: string;
  start: number;
  end: number;
  line: number;
  col: number;
  endLine: number;
  endCol: number;
  isInterp?: boolean;
}

function isIdentStartCode(c: number): boolean {
  return (c >= 65 && c <= 90) || (c >= 97 && c <= 122) || c === 95;
}

function isIdentPartCode(c: number): boolean {
  return isIdentStartCode(c) || (c >= 48 && c <= 57);
}

function matchLongOpenAt(code: string, pos: number): number {
  if (pos >= code.length || code.charCodeAt(pos) !== 91) return -1;
  let i = pos + 1;
  while (i < code.length && code.charCodeAt(i) === 61) i++;
  if (i < code.length && code.charCodeAt(i) === 91) {
    return i - (pos + 1);
  }
  return -1;
}

function makeDiag(
  severity: LuauDiagnosticSeverity,
  code: string,
  message: string,
  start: number,
  end: number,
  line: number,
  col: number,
  endLine: number,
  endCol: number,
): LuauDiagnostic {
  return { line, col, endLine, endCol, start, end, severity, code, message };
}

function lexWithDiagnostics(code: string, diagnostics: LuauDiagnostic[]): LexToken[] {
  const tokens: LexToken[] = [];
  const len = code.length;
  let i = 0;
  let line = 1;
  let col = 1;

  const advance = (ch: number): void => {
    if (ch === 10) {
      line++;
      col = 1;
    } else if (ch !== 13) {
      col++;
    }
    i++;
  };

  const interpBraceStack: number[] = [];

  const scanBacktickSegment = (segStart: number, segStartLine: number, segStartCol: number): void => {
    let closed = false;
    while (i < len) {
      const c = code.charCodeAt(i);
      if (c === 92) {
        advance(c);
        if (i < len) {
          if (code.charCodeAt(i) === 13 && i + 1 < len && code.charCodeAt(i + 1) === 10) {
            advance(13);
            advance(10);
          } else {
            advance(code.charCodeAt(i));
          }
        }
        continue;
      }
      if (c === 96) {
        advance(c);
        closed = true;
        tokens.push({
          kind: 'string',
          value: code.slice(segStart, i),
          start: segStart,
          end: i,
          line: segStartLine,
          col: segStartCol,
          endLine: line,
          endCol: col,
        });
        return;
      }
      if (c === 123) {
        tokens.push({
          kind: 'string',
          value: code.slice(segStart, i),
          start: segStart,
          end: i,
          line: segStartLine,
          col: segStartCol,
          endLine: line,
          endCol: col,
        });
        const braceStart = i;
        const braceLine = line;
        const braceCol = col;
        advance(123);
        tokens.push({
          kind: 'op',
          value: '{',
          start: braceStart,
          end: i,
          line: braceLine,
          col: braceCol,
          endLine: line,
          endCol: col,
          isInterp: true,
        });
        interpBraceStack.push(0);
        return;
      }
      if (c === 10 || c === 13) {
        break;
      }
      advance(c);
    }
    if (!closed) {
      diagnostics.push(
        makeDiag('error', 'unclosed-string', 'Unclosed string literal', segStart, i, segStartLine, segStartCol, line, col),
      );
      tokens.push({
        kind: 'string',
        value: code.slice(segStart, i),
        start: segStart,
        end: i,
        line: segStartLine,
        col: segStartCol,
        endLine: line,
        endCol: col,
      });
    }
  };

  while (i < len) {
    const ch = code.charCodeAt(i);
    const start = i;
    const startLine = line;
    const startCol = col;

    // Newline
    if (ch === 10) {
      advance(ch);
      tokens.push({ kind: 'nl', value: '\n', start, end: i, line: startLine, col: startCol, endLine: line, endCol: col });
      continue;
    }
    if (ch === 13) {
      i++;
      if (i < len && code.charCodeAt(i) === 10) i++;
      line++;
      col = 1;
      tokens.push({ kind: 'nl', value: code.slice(start, i), start, end: i, line: startLine, col: startCol, endLine: line, endCol: col });
      continue;
    }

    // Horizontal whitespace
    if (ch === 32 || ch === 9 || ch === 11 || ch === 12) {
      while (i < len) {
        const c = code.charCodeAt(i);
        if (c !== 32 && c !== 9 && c !== 11 && c !== 12) break;
        advance(c);
      }
      tokens.push({ kind: 'ws', value: code.slice(start, i), start, end: i, line: startLine, col: startCol, endLine: line, endCol: col });
      continue;
    }

    // Comments: -- or --[=*[ ... ]=*]
    if (ch === 45 && i + 1 < len && code.charCodeAt(i + 1) === 45) {
      advance(45);
      advance(45);
      const eqCount = matchLongOpenAt(code, i);
      if (eqCount >= 0) {
        for (let k = 0; k < eqCount + 2; k++) advance(code.charCodeAt(i));
        let closed = false;
        while (i < len) {
          if (code.charCodeAt(i) === 93) {
            let j = i + 1;
            let eq = 0;
            while (j < len && eq < eqCount && code.charCodeAt(j) === 61) {
              j++;
              eq++;
            }
            if (eq === eqCount && j < len && code.charCodeAt(j) === 93) {
              const target = j + 1;
              while (i < target) advance(code.charCodeAt(i));
              closed = true;
              break;
            }
          }
          advance(code.charCodeAt(i));
        }
        if (!closed) {
          diagnostics.push(
            makeDiag('error', 'unclosed-comment', 'Unclosed multiline comment', start, Math.min(len, start + 4 + eqCount), startLine, startCol, startLine, startCol + 4 + eqCount),
          );
        }
      } else {
        while (i < len && code.charCodeAt(i) !== 10 && code.charCodeAt(i) !== 13) {
          advance(code.charCodeAt(i));
        }
      }
      tokens.push({ kind: 'comment', value: code.slice(start, i), start, end: i, line: startLine, col: startCol, endLine: line, endCol: col });
      continue;
    }

    // Long bracket string: [=*[ ... ]=*]
    if (ch === 91) {
      const eqCount = matchLongOpenAt(code, i);
      if (eqCount >= 0) {
        for (let k = 0; k < eqCount + 2; k++) advance(code.charCodeAt(i));
        let closed = false;
        while (i < len) {
          if (code.charCodeAt(i) === 93) {
            let j = i + 1;
            let eq = 0;
            while (j < len && eq < eqCount && code.charCodeAt(j) === 61) {
              j++;
              eq++;
            }
            if (eq === eqCount && j < len && code.charCodeAt(j) === 93) {
              const target = j + 1;
              while (i < target) advance(code.charCodeAt(i));
              closed = true;
              break;
            }
          }
          advance(code.charCodeAt(i));
        }
        if (!closed) {
          diagnostics.push(
            makeDiag('error', 'unclosed-long-string', 'Unclosed multiline bracket string', start, Math.min(len, start + 2 + eqCount), startLine, startCol, startLine, startCol + 2 + eqCount),
          );
        }
        tokens.push({ kind: 'string', value: code.slice(start, i), start, end: i, line: startLine, col: startCol, endLine: line, endCol: col });
        continue;
      }
    }

    // Quoted strings ("...", '...')
    if (ch === 34 || ch === 39) {
      const quote = ch;
      let closed = false;
      advance(ch);
      while (i < len) {
        const c = code.charCodeAt(i);
        if (c === 92) {
          advance(c);
          if (i < len) {
            if (code.charCodeAt(i) === 13 && i + 1 < len && code.charCodeAt(i + 1) === 10) {
              advance(13);
              advance(10);
            } else {
              advance(code.charCodeAt(i));
            }
          }
          continue;
        }
        if (c === quote) {
          advance(c);
          closed = true;
          break;
        }
        if (c === 10 || c === 13) {
          break;
        }
        advance(c);
      }
      if (!closed) {
        diagnostics.push(
          makeDiag('error', 'unclosed-string', 'Unclosed string literal', start, i, startLine, startCol, line, col),
        );
      }
      tokens.push({ kind: 'string', value: code.slice(start, i), start, end: i, line: startLine, col: startCol, endLine: line, endCol: col });
      continue;
    }

    // Backtick interpolated strings (`...{expr}...`)
    if (ch === 96) {
      advance(96);
      scanBacktickSegment(start, startLine, startCol);
      continue;
    }

    // Braces inside interpolated strings
    if (interpBraceStack.length > 0 && (ch === 123 || ch === 125)) {
      if (ch === 123) {
        interpBraceStack[interpBraceStack.length - 1]++;
        advance(123);
        tokens.push({ kind: 'op', value: '{', start, end: i, line: startLine, col: startCol, endLine: line, endCol: col });
        continue;
      }
      if (interpBraceStack[interpBraceStack.length - 1] > 0) {
        interpBraceStack[interpBraceStack.length - 1]--;
        advance(125);
        tokens.push({ kind: 'op', value: '}', start, end: i, line: startLine, col: startCol, endLine: line, endCol: col });
        continue;
      }
      interpBraceStack.pop();
      advance(125);
      tokens.push({ kind: 'op', value: '}', start, end: i, line: startLine, col: startCol, endLine: line, endCol: col, isInterp: true });
      scanBacktickSegment(i, line, col);
      continue;
    }

    // Identifiers and keywords
    if (isIdentStartCode(ch)) {
      while (i < len && isIdentPartCode(code.charCodeAt(i))) advance(code.charCodeAt(i));
      tokens.push({ kind: 'word', value: code.slice(start, i), start, end: i, line: startLine, col: startCol, endLine: line, endCol: col });
      continue;
    }

    // Numbers (integers, floats, leading-dot floats, hex/binary, exponents, underscores)
    if ((ch >= 48 && ch <= 57) || (ch === 46 && i + 1 < len && code.charCodeAt(i + 1) >= 48 && code.charCodeAt(i + 1) <= 57)) {
      const isHex = ch === 48 && i + 1 < len && (code.charCodeAt(i + 1) === 120 || code.charCodeAt(i + 1) === 88);
      if (ch === 46) advance(46);
      while (i < len) {
        const c = code.charCodeAt(i);
        if (isIdentPartCode(c) || (c === 46 && code.charCodeAt(i + 1) !== 46)) {
          advance(c);
          if (
            ((!isHex && (c === 101 || c === 69)) || (isHex && (c === 112 || c === 80))) &&
            i < len &&
            (code.charCodeAt(i) === 43 || code.charCodeAt(i) === 45)
          ) {
            advance(code.charCodeAt(i));
          }
        } else {
          break;
        }
      }
      tokens.push({ kind: 'number', value: code.slice(start, i), start, end: i, line: startLine, col: startCol, endLine: line, endCol: col });
      continue;
    }

    // Multi-char operators
    const next = i + 1 < len ? code.charCodeAt(i + 1) : 0;
    const next2 = i + 2 < len ? code.charCodeAt(i + 2) : 0;
    let opLen = 1;
    if ((ch === 46 && next === 46 && (next2 === 46 || next2 === 61)) || (ch === 47 && next === 47 && next2 === 61)) {
      opLen = 3;
    } else if (
      (ch === 46 && next === 46) ||
      (ch === 47 && (next === 47 || next === 61)) ||
      (ch === 61 && next === 61) ||
      (ch === 126 && next === 61) ||
      (ch === 60 && next === 61) ||
      (ch === 62 && next === 61) ||
      (ch === 43 && next === 61) ||
      (ch === 45 && (next === 61 || next === 62)) ||
      (ch === 42 && next === 61) ||
      (ch === 37 && next === 61) ||
      (ch === 94 && next === 61) ||
      (ch === 58 && next === 58)
    ) {
      opLen = 2;
    }
    for (let k = 0; k < opLen; k++) advance(code.charCodeAt(i));
    tokens.push({ kind: 'op', value: code.slice(start, i), start, end: i, line: startLine, col: startCol, endLine: line, endCol: col });
  }

  return tokens;
}

interface BlockEntry {
  kind: 'function' | 'if' | 'for' | 'while' | 'do' | 'repeat' | 'declare';
  token: LexToken;
  sawDo?: boolean;
}

interface DelimEntry {
  char: '(' | '{' | '[';
  token: LexToken;
  isInterp?: boolean;
}

const IF_EXPR_PREV_OPS = new Set([
  '=',
  '(',
  '{',
  '[',
  ',',
  '+',
  '-',
  '*',
  '/',
  '//',
  '%',
  '^',
  '..',
  '==',
  '~=',
  '<',
  '<=',
  '>',
  '>=',
  '+=',
  '-=',
  '*=',
  '/=',
  '//=',
  '%=',
  '^=',
  '..=',
]);

const IF_EXPR_PREV_KWS = new Set(['return', 'and', 'or', 'not']);

const EXPR_CONTINUE_OPS: ReadonlySet<string> = new Set([
  '.',
  ':',
  '(',
  '[',
  '{',
  ',',
  '::',
  '+',
  '-',
  '*',
  '/',
  '//',
  '%',
  '^',
  '..',
  '==',
  '~=',
  '<',
  '<=',
  '>',
  '>=',
]);

const EXPR_EXPECT_OPERAND_OPS: ReadonlySet<string> = new Set([
  '=',
  ',',
  '.',
  ':',
  '::',
  '+',
  '-',
  '*',
  '/',
  '//',
  '%',
  '^',
  '..',
  '==',
  '~=',
  '<',
  '<=',
  '>',
  '>=',
  '#',
]);

const EXPR_EXPECT_OPERAND_KWS: ReadonlySet<string> = new Set(['and', 'or', 'not', 'if', 'then', 'else', 'elseif']);
const EXPR_CONTINUE_KWS: ReadonlySet<string> = new Set(['and', 'or', 'then', 'else', 'elseif']);

function skipBalancedTokens(
  tokens: readonly LexToken[],
  openIdx: number,
  openChar: '(' | '{' | '[' | '<',
  closeChar: ')' | '}' | ']' | '>',
  onUnclosed?: (openTok: LexToken) => void,
): number {
  const len = tokens.length;
  if (openIdx >= len || tokens[openIdx].kind !== 'op' || tokens[openIdx].value !== openChar) {
    return openIdx;
  }
  const openTok = tokens[openIdx];
  let idx = openIdx + 1;
  let depth = 1;
  let parenDepth = 0;
  let braceDepth = 0;
  let bracketDepth = 0;
  while (idx < len && depth > 0) {
    const t = tokens[idx];
    if (t.kind === 'op') {
      if (openChar === '<') {
        if (t.value === '(') parenDepth++;
        else if (t.value === ')' && parenDepth > 0) parenDepth--;
        else if (t.value === '{') braceDepth++;
        else if (t.value === '}' && braceDepth > 0) braceDepth--;
        else if (t.value === '[') bracketDepth++;
        else if (t.value === ']' && bracketDepth > 0) bracketDepth--;
        else if (parenDepth === 0 && braceDepth === 0 && bracketDepth === 0) {
          if (t.value === '<') depth++;
          else if (t.value === '>') depth--;
        }
      } else {
        if (t.value === openChar) depth++;
        else if (t.value === closeChar) depth--;
      }
    }
    idx++;
  }
  if (depth > 0 && onUnclosed && openChar !== '<') {
    onUnclosed(openTok);
  }
  return idx;
}

function skipLuauTypeExpr(
  tokens: readonly LexToken[],
  startIdx: number,
  onTypeofIdent?: (tok: LexToken) => void,
  onUnclosed?: (openTok: LexToken) => void,
): number {
  const len = tokens.length;
  let idx = startIdx;

  // Optional leading union/intersection operator (e.g. `type T = | "a" | "b"`)
  if (idx < len && tokens[idx].kind === 'op' && (tokens[idx].value === '|' || tokens[idx].value === '&')) {
    idx++;
  }

  const consumeSimple = (): boolean => {
    if (idx >= len) return false;
    const t = tokens[idx];
    if (t.kind === 'op' && t.value === '...') {
      idx++;
      return consumeSimple();
    }
    if (t.kind === 'op' && t.value === '{') {
      idx = skipBalancedTokens(tokens, idx, '{', '}', onUnclosed);
      return true;
    }
    if (t.kind === 'op' && t.value === '(') {
      idx = skipBalancedTokens(tokens, idx, '(', ')', onUnclosed);
      return true;
    }
    if (t.kind === 'op' && t.value === '<') {
      idx = skipBalancedTokens(tokens, idx, '<', '>', onUnclosed);
      if (idx < len && tokens[idx].kind === 'op' && tokens[idx].value === '(') {
        idx = skipBalancedTokens(tokens, idx, '(', ')', onUnclosed);
      }
      return true;
    }
    if (t.kind === 'string') {
      idx++;
      return true;
    }
    if (t.kind === 'word') {
      if (t.value === 'typeof' && idx + 1 < len && tokens[idx + 1].kind === 'op' && tokens[idx + 1].value === '(') {
        const endIdx = skipBalancedTokens(tokens, idx + 1, '(', ')', onUnclosed);
        if (onTypeofIdent) {
          for (let k = idx + 2; k < endIdx - 1; k++) {
            const inner = tokens[k];
            const prevInner = k > idx + 2 ? tokens[k - 1] : null;
            if (
              inner.kind === 'word' &&
              !LUAU_KEYWORDS.has(inner.value) &&
              !(prevInner && prevInner.kind === 'op' && (prevInner.value === '.' || prevInner.value === ':'))
            ) {
              onTypeofIdent(inner);
            }
          }
        }
        idx = endIdx;
        return true;
      }
      idx++;
      // Qualified type name (e.g. `Enum.KeyCode`, `Module.MyType`)
      while (
        idx + 1 < len &&
        tokens[idx].kind === 'op' &&
        tokens[idx].value === '.' &&
        tokens[idx + 1].kind === 'word'
      ) {
        idx += 2;
      }
      // Variadic type pack suffix (e.g. `T...`)
      if (idx < len && tokens[idx].kind === 'op' && tokens[idx].value === '...') {
        idx++;
      }
      // Generic type arguments (e.g. `ComponentScriptSignal<string>`)
      if (idx < len && tokens[idx].kind === 'op' && tokens[idx].value === '<') {
        idx = skipBalancedTokens(tokens, idx, '<', '>', onUnclosed);
      }
      return true;
    }
    return false;
  };

  while (idx < len) {
    if (!consumeSimple()) break;
    while (idx < len && tokens[idx].kind === 'op' && tokens[idx].value === '?') {
      idx++;
    }
    if (
      idx < len &&
      tokens[idx].kind === 'op' &&
      (tokens[idx].value === '|' || tokens[idx].value === '&' || tokens[idx].value === '->')
    ) {
      idx++;
      continue;
    }
    break;
  }

  return idx;
}

/**
 * Analyzes Luau source code for syntax errors, unclosed blocks/delimiters,
 * undefined globals, and deprecated Roblox/Luau API calls.
 */
export function analyzeLuau(source: string, opts: AnalyzeLuauOptions = {}): LuauDiagnostic[] {
  const checkUndefinedGlobals = opts.checkUndefinedGlobals !== false;
  const checkDeprecated = opts.checkDeprecated !== false;
  const checkUnusedLocals = opts.checkUnusedLocals !== false;
  const checkShadowedLocals = opts.checkShadowedLocals !== false;
  const extraGlobals = opts.extraGlobals ?? [];

  const diagnostics: LuauDiagnostic[] = [];
  const rawTokens = lexWithDiagnostics(source, diagnostics);
  const tokens: LexToken[] = [];
  for (let i = 0; i < rawTokens.length; i++) {
    const t = rawTokens[i];
    if (t.kind !== 'ws' && t.kind !== 'nl' && t.kind !== 'comment') {
      tokens.push(t);
    }
  }

  let allowedGlobals: ReadonlySet<string> = LUAU_GLOBALS;
  if (extraGlobals.length > 0) {
    const merged = new Set<string>(LUAU_GLOBALS);
    for (const g of extraGlobals) merged.add(g);
    allowedGlobals = merged;
  }

  interface LocalBinding {
    name: string;
    token: LexToken | null;
    used: boolean;
    trackUnused: boolean;
  }

  // Lexical scope stack: scopes[0] is file scope
  const scopes: Map<string, LocalBinding>[] = [new Map()];
  const declTokenIndices = new Set<number>();

  const emitUnusedForBinding = (binding: LocalBinding): void => {
    if (!checkUnusedLocals) return;
    if (binding.trackUnused && !binding.used && !binding.name.startsWith('_') && binding.token) {
      const t = binding.token;
      diagnostics.push(
        makeDiag(
          'warning',
          LUAU_WARNING_CODES.UNUSED_LOCAL,
          `Unused local '${binding.name}'`,
          t.start,
          t.end,
          t.line,
          t.col,
          t.endLine,
          t.endCol,
        ),
      );
    }
  };

  const emitUnusedForScope = (scope: Map<string, LocalBinding>): void => {
    if (!checkUnusedLocals) return;
    for (const binding of scope.values()) {
      emitUnusedForBinding(binding);
    }
  };

  const pushScope = (): void => {
    scopes.push(new Map());
  };
  const popScope = (): void => {
    if (scopes.length > 1) {
      const popped = scopes.pop()!;
      emitUnusedForScope(popped);
    }
  };
  const findBinding = (name: string): LocalBinding | null => {
    for (let s = scopes.length - 1; s >= 0; s--) {
      const b = scopes[s].get(name);
      if (b) return b;
    }
    return null;
  };
  const declare = (
    name: string,
    token: LexToken | null = null,
    inRoot = false,
    trackUnused = false,
    checkShadow = false,
  ): void => {
    if (checkShadow && checkShadowedLocals && !name.startsWith('_') && token) {
      const outer = findBinding(name);
      if (outer && outer.token) {
        diagnostics.push(
          makeDiag(
            'warning',
            LUAU_WARNING_CODES.SHADOWED_LOCAL,
            `Local '${name}' shadows an outer declaration at line ${outer.token.line}`,
            token.start,
            token.end,
            token.line,
            token.col,
            token.endLine,
            token.endCol,
          ),
        );
      }
    }
    const target = inRoot ? scopes[0] : scopes[scopes.length - 1];
    const existing = target.get(name);
    if (existing) {
      emitUnusedForBinding(existing);
    }
    target.set(name, { name, token, used: false, trackUnused });
  };

  interface PendingLocalDecl {
    decls: Array<{ name: string; token: LexToken }>;
    baseBlockDepth: number;
    baseDelimDepth: number;
    eqIndex: number;
    sawEq: boolean;
    hasRhsToken: boolean;
  }

  interface IfExprEntry {
    baseBlockDepth: number;
    baseDelimDepth: number;
  }

  interface PendingRepeatPop {
    baseBlockDepth: number;
    baseDelimDepth: number;
    hasCondToken: boolean;
  }

  const blockStack: BlockEntry[] = [];
  const delimStack: DelimEntry[] = [];
  const ifExprStack: IfExprEntry[] = [];
  const pendingLocals: PendingLocalDecl[] = [];
  const seenUndefined = new Set<string>();
  let pendingRepeatPop: PendingRepeatPop | null = null;

  const isExprContinuation = (tok: LexToken, prev: LexToken | null): boolean => {
    if (prev && prev.isInterp && prev.value === '}') return true;
    if (
      tok.kind === 'string' &&
      prev !== null &&
      (prev.kind === 'word' || (prev.kind === 'op' && (prev.value === ')' || prev.value === ']')))
    ) {
      return true;
    }
    const prevExpectsOperand =
      prev !== null &&
      ((prev.kind === 'op' && EXPR_EXPECT_OPERAND_OPS.has(prev.value)) ||
        (prev.kind === 'word' && EXPR_EXPECT_OPERAND_KWS.has(prev.value)));
    if (prevExpectsOperand) return true;
    return (
      (tok.kind === 'op' && EXPR_CONTINUE_OPS.has(tok.value)) ||
      (tok.kind === 'word' && EXPR_CONTINUE_KWS.has(tok.value))
    );
  };

  const flushPendingLocals = (tok: LexToken | null, prev: LexToken | null): void => {
    while (pendingLocals.length > 0) {
      const top = pendingLocals[pendingLocals.length - 1];
      if (blockStack.length > top.baseBlockDepth || delimStack.length > top.baseDelimDepth) {
        break;
      }
      if (tok !== null) {
        if (!top.sawEq) break;
        const isSemi = tok.kind === 'op' && tok.value === ';';
        if (!isSemi) {
          if (!top.hasRhsToken) break;
          if (isExprContinuation(tok, prev)) break;
        }
      }
      pendingLocals.pop();
      for (const d of top.decls) {
        declare(d.name, d.token, false, true, true);
      }
    }
  };

  const markTypeofIdent = (identTok: LexToken): void => {
    const b = findBinding(identTok.value);
    if (b) b.used = true;
  };

  const reportUnclosedTypeDelim = (openTok: LexToken): void => {
    diagnostics.push(
      makeDiag(
        'error',
        'unclosed-delimiter',
        `Unclosed '${openTok.value}'`,
        openTok.start,
        openTok.end,
        openTok.line,
        openTok.col,
        openTok.endLine,
        openTok.endCol,
      ),
    );
  };

  const len = tokens.length;
  for (let i = 0; i < len; i++) {
    const tok = tokens[i];
    const prev = i > 0 ? tokens[i - 1] : null;
    if (pendingLocals.length > 0) {
      const top = pendingLocals[pendingLocals.length - 1];
      if (!top.sawEq && i === top.eqIndex) {
        top.sawEq = true;
        top.hasRhsToken = false;
        continue;
      }
      flushPendingLocals(tok, prev);
      if (pendingLocals.length > 0) {
        const active = pendingLocals[pendingLocals.length - 1];
        if (
          active.sawEq &&
          blockStack.length === active.baseBlockDepth &&
          delimStack.length === active.baseDelimDepth
        ) {
          active.hasRhsToken = true;
        }
      }
    }
    if (
      pendingRepeatPop !== null &&
      blockStack.length <= pendingRepeatPop.baseBlockDepth &&
      delimStack.length <= pendingRepeatPop.baseDelimDepth
    ) {
      const isSemi = tok.kind === 'op' && tok.value === ';';
      if (isSemi || (pendingRepeatPop.hasCondToken && !isExprContinuation(tok, prev))) {
        popScope();
        pendingRepeatPop = null;
      } else {
        pendingRepeatPop.hasCondToken = true;
      }
    }
    const next = i + 1 < len ? tokens[i + 1] : null;
    const afterDotOrColon = prev !== null && prev.kind === 'op' && (prev.value === '.' || prev.value === ':');

    // Delimiters: (, {, [, ), }, ], type casts `::`, and Luau attributes `@native` / `@[...]`
    if (tok.kind === 'op') {
      if (tok.value === '@') {
        if (next && next.kind === 'op' && next.value === '[') {
          const afterAttr = skipBalancedTokens(tokens, i + 1, '[', ']', reportUnclosedTypeDelim);
          i = afterAttr - 1;
          continue;
        }
        if (next && next.kind === 'word') {
          i++;
          continue;
        }
      }
      if (tok.value === '::') {
        const afterType = skipLuauTypeExpr(tokens, i + 1, markTypeofIdent, reportUnclosedTypeDelim);
        if (afterType > i + 1) {
          i = afterType - 1;
        }
        continue;
      }
      if (tok.value === '(' || tok.value === '{' || tok.value === '[') {
        delimStack.push({ char: tok.value, token: tok, isInterp: tok.isInterp });
      } else if (tok.value === ')' || tok.value === '}' || tok.value === ']') {
        const expected = tok.value === ')' ? '(' : tok.value === '}' ? '{' : '[';
        if (delimStack.length === 0) {
          diagnostics.push(
            makeDiag('error', 'unexpected-delimiter', `Unexpected '${tok.value}'`, tok.start, tok.end, tok.line, tok.col, tok.endLine, tok.endCol),
          );
        } else {
          const top = delimStack[delimStack.length - 1];
          if (top.char === expected) {
            delimStack.pop();
          } else {
            diagnostics.push(
              makeDiag('error', 'mismatched-delimiter', `Mismatched '${tok.value}', expected closing for '${top.char}'`, tok.start, tok.end, tok.line, tok.col, tok.endLine, tok.endCol),
            );
            // Unwind if a matching opener exists further down the stack
            for (let k = delimStack.length - 2; k >= 0; k--) {
              if (delimStack[k].char === expected) {
                delimStack.splice(k);
                break;
              }
            }
          }
        }
      }
      continue;
    }

    if (tok.kind !== 'word') continue;

    // Property/method access (after `.` or `:`)
    if (afterDotOrColon) {
      if (checkDeprecated && prev && prev.value === ':' && next && next.kind === 'op' && next.value === '(') {
        const replacement = DEPRECATED_METHODS[tok.value];
        if (replacement) {
          diagnostics.push(
            makeDiag(
              'warning',
              LUAU_WARNING_CODES.DEPRECATED_API,
              `':${tok.value}(' is deprecated; use '${replacement}' instead`,
              prev.start,
              tok.end,
              prev.line,
              prev.col,
              tok.endLine,
              tok.endCol,
            ),
          );
        }
      }
      continue;
    }

    // Inside `declare extern type ... with ... end` or `declare class ... end`
    const topBlock = blockStack.length > 0 ? blockStack[blockStack.length - 1] : null;
    if (topBlock && topBlock.kind === 'declare') {
      if (tok.value === 'end') {
        blockStack.pop();
        continue;
      }
      if (tok.value === 'function') {
        let j = i + 1;
        if (j < len && tokens[j].kind === 'word') j++;
        if (j < len && tokens[j].kind === 'op' && tokens[j].value === '<') {
          j = skipBalancedTokens(tokens, j, '<', '>', reportUnclosedTypeDelim);
        }
        if (j < len && tokens[j].kind === 'op' && tokens[j].value === '(') {
          j = skipBalancedTokens(tokens, j, '(', ')', reportUnclosedTypeDelim);
        }
        if (j < len && tokens[j].kind === 'op' && tokens[j].value === ':') {
          j = skipLuauTypeExpr(tokens, j + 1, markTypeofIdent, reportUnclosedTypeDelim);
        }
        i = j - 1;
        continue;
      }
      if (next && next.kind === 'op' && next.value === ':') {
        const afterPropType = skipLuauTypeExpr(tokens, i + 2, markTypeofIdent, reportUnclosedTypeDelim);
        i = afterPropType - 1;
        continue;
      }
      continue;
    }

    // Luau `declare` statements (`declare extern type ... with ... end`, `declare class ... end`,
    // `declare function ...`, `declare name: Type`)
    if (tok.value === 'declare' && next && next.kind === 'word') {
      if (next.value === 'extern' && i + 2 < len && tokens[i + 2].kind === 'word' && tokens[i + 2].value === 'type') {
        const nameTok = i + 3 < len ? tokens[i + 3] : null;
        if (nameTok && nameTok.kind === 'word') {
          declare(nameTok.value, nameTok, true, false, false);
          let j = i + 4;
          if (j < len && tokens[j].kind === 'word' && tokens[j].value === 'extends') {
            j++;
            if (j < len && tokens[j].kind === 'word') j++;
          }
          if (j < len && tokens[j].kind === 'word' && tokens[j].value === 'with') {
            j++;
          }
          blockStack.push({ kind: 'declare', token: tok });
          i = j - 1;
          continue;
        }
      } else if (next.value === 'class') {
        const nameTok = i + 2 < len ? tokens[i + 2] : null;
        if (nameTok && nameTok.kind === 'word') {
          declare(nameTok.value, nameTok, true, false, false);
          let j = i + 3;
          if (j < len && tokens[j].kind === 'word' && tokens[j].value === 'extends') {
            j++;
            if (j < len && tokens[j].kind === 'word') j++;
          }
          blockStack.push({ kind: 'declare', token: tok });
          i = j - 1;
          continue;
        }
      } else if (next.value === 'function') {
        const nameTok = i + 2 < len ? tokens[i + 2] : null;
        if (nameTok && nameTok.kind === 'word') {
          declare(nameTok.value, nameTok, true, false, false);
          let j = i + 3;
          if (j < len && tokens[j].kind === 'op' && tokens[j].value === '<') {
            j = skipBalancedTokens(tokens, j, '<', '>', reportUnclosedTypeDelim);
          }
          if (j < len && tokens[j].kind === 'op' && tokens[j].value === '(') {
            j = skipBalancedTokens(tokens, j, '(', ')', reportUnclosedTypeDelim);
          }
          if (j < len && tokens[j].kind === 'op' && tokens[j].value === ':') {
            j = skipLuauTypeExpr(tokens, j + 1, markTypeofIdent, reportUnclosedTypeDelim);
          }
          i = j - 1;
          continue;
        }
      } else {
        const next2 = i + 2 < len ? tokens[i + 2] : null;
        if (next2 && next2.kind === 'op' && next2.value === ':') {
          declare(next.value, next, true, false, false);
          const afterType = skipLuauTypeExpr(tokens, i + 3, markTypeofIdent, reportUnclosedTypeDelim);
          i = afterType - 1;
          continue;
        }
      }
    }

    // Luau type alias: `type Foo = ...`, `export type Foo<T> = ...`, or `type function Foo(...)`
    if (tok.value === 'type' && next && next.kind === 'word') {
      if (next.value === 'function') {
        continue;
      }
      if (next.value !== '=' && next.value !== '(') {
        const next2 = i + 2 < len ? tokens[i + 2] : null;
        if (next2 && next2.kind === 'op' && (next2.value === '=' || next2.value === '<')) {
          declare(next.value, next, true, false, false);
          declTokenIndices.add(i + 1);
          let j = i + 2;
          if (j < len && tokens[j].kind === 'op' && tokens[j].value === '<') {
            j = skipBalancedTokens(tokens, j, '<', '>', reportUnclosedTypeDelim);
          }
          if (j < len && tokens[j].kind === 'op' && tokens[j].value === '=') {
            j = skipLuauTypeExpr(tokens, j + 1, markTypeofIdent, reportUnclosedTypeDelim);
          }
          i = j - 1;
          continue;
        }
      }
    }
    if (tok.value === 'export' && next && next.kind === 'word' && next.value === 'type') {
      continue;
    }

    // Handle keywords
    if (LUAU_KEYWORDS.has(tok.value)) {
      if (tok.value === 'local') {
        if (next && next.kind === 'word' && next.value === 'function') {
          const fnName = i + 2 < len ? tokens[i + 2] : null;
          if (fnName && fnName.kind === 'word') {
            declare(fnName.value, fnName, false, true, true);
            declTokenIndices.add(i + 2);
          }
        } else {
          // Parse `local a: Type, b: Type = ...` list; defer binding until after RHS initializer
          const pending: Array<{ name: string; token: LexToken }> = [];
          let j = i + 1;
          while (j < len) {
            const cur = tokens[j];
            if (cur.kind !== 'word' || LUAU_KEYWORDS.has(cur.value)) break;
            pending.push({ name: cur.value, token: cur });
            declTokenIndices.add(j);
            j++;
            // Skip optional Luau type annotation `: TypeExpr`
            if (j < len && tokens[j].kind === 'op' && tokens[j].value === ':') {
              j = skipLuauTypeExpr(tokens, j + 1, markTypeofIdent, reportUnclosedTypeDelim);
            }
            if (j < len && tokens[j].kind === 'op' && tokens[j].value === ',') {
              j++;
            } else {
              break;
            }
          }
          if (pending.length > 0) {
            if (j < len && tokens[j].kind === 'op' && tokens[j].value === '=') {
              pendingLocals.push({
                decls: pending,
                baseBlockDepth: blockStack.length,
                baseDelimDepth: delimStack.length,
                eqIndex: j,
                sawEq: true,
                hasRhsToken: false,
              });
              i = j;
            } else {
              for (const d of pending) {
                declare(d.name, d.token, false, true, true);
              }
              i = j - 1;
            }
          }
        }
      } else if (tok.value === 'function') {
        blockStack.push({ kind: 'function', token: tok });
        let isMethod = false;
        let j = i + 1;
        // Skip optional function name (a, a.b, a.b:c)
        const isLocalFn = prev !== null && prev.kind === 'word' && prev.value === 'local';
        if (j < len && tokens[j].kind === 'word' && !LUAU_KEYWORDS.has(tokens[j].value)) {
          const fnRootTok = tokens[j];
          const hasMemberChain =
            j + 2 < len &&
            tokens[j + 1].kind === 'op' &&
            (tokens[j + 1].value === '.' || tokens[j + 1].value === ':');
          if (!isLocalFn) {
            if (hasMemberChain) {
              // `function M.foo()` / `function M:bar()` references existing table `M`
              const b = findBinding(fnRootTok.value);
              if (b) {
                b.used = true;
              } else if (checkUndefinedGlobals && !allowedGlobals.has(fnRootTok.value)) {
                const key = `${fnRootTok.value}:${fnRootTok.line}:${fnRootTok.col}`;
                if (!seenUndefined.has(key)) {
                  seenUndefined.add(key);
                  diagnostics.push(
                    makeDiag(
                      'warning',
                      LUAU_WARNING_CODES.IMPLICIT_GLOBAL,
                      `Unknown global '${fnRootTok.value}'`,
                      fnRootTok.start,
                      fnRootTok.end,
                      fnRootTok.line,
                      fnRootTok.col,
                      fnRootTok.endLine,
                      fnRootTok.endCol,
                    ),
                  );
                }
              }
            } else {
              declare(fnRootTok.value, fnRootTok, true, false, false);
              declTokenIndices.add(j);
            }
          }
          j++;
          while (j + 1 < len && tokens[j].kind === 'op' && (tokens[j].value === '.' || tokens[j].value === ':')) {
            if (tokens[j].value === ':') isMethod = true;
            j += 2;
          }
        }
        // Optional generic type parameter list `<T, U...>`
        if (j < len && tokens[j].kind === 'op' && tokens[j].value === '<') {
          j = skipBalancedTokens(tokens, j, '<', '>', reportUnclosedTypeDelim);
        }
        pushScope();
        if (isMethod) declare('self', null, false, false, false);
        // Declare parameter list and skip parameter/return type annotations
        if (j < len && tokens[j].kind === 'op' && tokens[j].value === '(') {
          const openParenTok = tokens[j];
          j++;
          let closedParams = false;
          while (j < len) {
            const pt = tokens[j];
            if (pt.kind === 'op' && pt.value === ')') {
              j++;
              closedParams = true;
              break;
            }
            if (pt.kind === 'op' && pt.value === '...') {
              j++;
              if (j < len && tokens[j].kind === 'op' && tokens[j].value === ':') {
                j = skipLuauTypeExpr(tokens, j + 1, markTypeofIdent, reportUnclosedTypeDelim);
              }
            } else if (pt.kind === 'word' && !LUAU_KEYWORDS.has(pt.value)) {
              declare(pt.value, pt, false, false, false);
              declTokenIndices.add(j);
              j++;
              if (j < len && tokens[j].kind === 'op' && tokens[j].value === ':') {
                j = skipLuauTypeExpr(tokens, j + 1, markTypeofIdent, reportUnclosedTypeDelim);
              }
            } else {
              j++;
            }
            if (j < len && tokens[j].kind === 'op' && tokens[j].value === ',') {
              j++;
            }
          }
          if (!closedParams) {
            reportUnclosedTypeDelim(openParenTok);
          } else if (j < len && tokens[j].kind === 'op' && tokens[j].value === ':') {
            j = skipLuauTypeExpr(tokens, j + 1, markTypeofIdent, reportUnclosedTypeDelim);
          }
          i = j - 1;
        }
      } else if (tok.value === 'if') {
        const topIfExpr = ifExprStack.length > 0 ? ifExprStack[ifExprStack.length - 1] : null;
        const inActiveIfExpr =
          topIfExpr !== null &&
          topIfExpr.baseBlockDepth === blockStack.length &&
          topIfExpr.baseDelimDepth === delimStack.length;
        const isIfExpr =
          prev !== null &&
          ((prev.kind === 'op' && IF_EXPR_PREV_OPS.has(prev.value)) ||
            (prev.kind === 'word' && IF_EXPR_PREV_KWS.has(prev.value)) ||
            (inActiveIfExpr && prev.kind === 'word' && (prev.value === 'then' || prev.value === 'else' || prev.value === 'elseif')));
        if (isIfExpr) {
          ifExprStack.push({ baseBlockDepth: blockStack.length, baseDelimDepth: delimStack.length });
        } else {
          blockStack.push({ kind: 'if', token: tok });
          pushScope();
        }
      } else if (tok.value === 'elseif' || tok.value === 'else') {
        const topIfExpr = ifExprStack.length > 0 ? ifExprStack[ifExprStack.length - 1] : null;
        const matchesIfExpr =
          topIfExpr !== null &&
          topIfExpr.baseBlockDepth === blockStack.length &&
          topIfExpr.baseDelimDepth === delimStack.length;
        if (matchesIfExpr) {
          if (tok.value === 'else') {
            ifExprStack.pop();
          }
        } else {
          const topBlock = blockStack.length > 0 ? blockStack[blockStack.length - 1] : null;
          if (topBlock && topBlock.kind === 'if') {
            popScope();
            pushScope();
          } else {
            diagnostics.push(
              makeDiag(
                'error',
                `unexpected-${tok.value}`,
                `Unexpected '${tok.value}' without matching 'if'`,
                tok.start,
                tok.end,
                tok.line,
                tok.col,
                tok.endLine,
                tok.endCol,
              ),
            );
          }
        }
      } else if (tok.value === 'for') {
        blockStack.push({ kind: 'for', token: tok, sawDo: false });
        pushScope();
        let j = i + 1;
        while (j < len) {
          const cur = tokens[j];
          if (cur.kind !== 'word' || LUAU_KEYWORDS.has(cur.value)) break;
          declare(cur.value, cur, false, false, false);
          declTokenIndices.add(j);
          j++;
          if (j < len && tokens[j].kind === 'op' && tokens[j].value === ':') {
            j = skipLuauTypeExpr(tokens, j + 1, markTypeofIdent, reportUnclosedTypeDelim);
          }
          if (j < len && tokens[j].kind === 'op' && tokens[j].value === ',') {
            j++;
          } else {
            break;
          }
        }
        i = j - 1;
      } else if (tok.value === 'while') {
        blockStack.push({ kind: 'while', token: tok, sawDo: false });
        pushScope();
      } else if (tok.value === 'do') {
        const top = blockStack.length > 0 ? blockStack[blockStack.length - 1] : null;
        if (top && (top.kind === 'for' || top.kind === 'while') && !top.sawDo) {
          top.sawDo = true;
        } else {
          blockStack.push({ kind: 'do', token: tok });
          pushScope();
        }
      } else if (tok.value === 'repeat') {
        blockStack.push({ kind: 'repeat', token: tok });
        pushScope();
      } else if (tok.value === 'until') {
        if (blockStack.length === 0) {
          diagnostics.push(
            makeDiag('error', 'unexpected-until', "Unexpected 'until' without matching 'repeat'", tok.start, tok.end, tok.line, tok.col, tok.endLine, tok.endCol),
          );
        } else {
          const top = blockStack[blockStack.length - 1];
          if (top.kind === 'repeat') {
            blockStack.pop();
            // In Luau, locals declared in a repeat body stay in scope for the `until` condition.
            pendingRepeatPop = {
              baseBlockDepth: blockStack.length,
              baseDelimDepth: delimStack.length,
              hasCondToken: false,
            };
          } else {
            diagnostics.push(
              makeDiag('error', 'unexpected-until', `'until' does not match '${top.kind}' at line ${top.token.line}`, tok.start, tok.end, tok.line, tok.col, tok.endLine, tok.endCol),
            );
          }
        }
      } else if (tok.value === 'break') {
        let inLoop = false;
        for (let b = blockStack.length - 1; b >= 0; b--) {
          const bk = blockStack[b].kind;
          if (bk === 'for' || bk === 'while' || bk === 'repeat') {
            inLoop = true;
            break;
          }
          if (bk === 'function') break;
        }
        if (!inLoop) {
          diagnostics.push(
            makeDiag(
              'error',
              'invalid-break',
              "'break' statement is only valid inside a loop",
              tok.start,
              tok.end,
              tok.line,
              tok.col,
              tok.endLine,
              tok.endCol,
            ),
          );
        }
      } else if (tok.value === 'end') {
        if (blockStack.length === 0) {
          diagnostics.push(
            makeDiag('error', 'unexpected-end', "Unexpected 'end' with no open block", tok.start, tok.end, tok.line, tok.col, tok.endLine, tok.endCol),
          );
        } else {
          const top = blockStack[blockStack.length - 1];
          if (top.kind === 'repeat') {
            diagnostics.push(
              makeDiag('error', 'missing-until', `Expected 'until' for 'repeat' at line ${top.token.line}, got 'end'`, tok.start, tok.end, tok.line, tok.col, tok.endLine, tok.endCol),
            );
          } else {
            blockStack.pop();
            popScope();
          }
        }
      }
      continue;
    }

    // Deprecated global call warnings (wait(, spawn(, delay(, LoadLibrary()
    if (checkDeprecated && next && next.kind === 'op' && next.value === '(') {
      const repl = DEPRECATED_GLOBALS[tok.value];
      if (repl && !findBinding(tok.value)) {
        diagnostics.push(
          makeDiag(
            'warning',
            LUAU_WARNING_CODES.DEPRECATED_API,
            `'${tok.value}(' is deprecated; use '${repl}' instead`,
            tok.start,
            tok.end,
            tok.line,
            tok.col,
            tok.endLine,
            tok.endCol,
          ),
        );
      }
    }

    // Skip table constructor keys (`{ foo = 1 }`)
    const topDelim = delimStack.length > 0 ? delimStack[delimStack.length - 1] : null;
    const inTable = topDelim !== null && topDelim.char === '{' && !topDelim.isInterp;
    const isTableKey =
      inTable &&
      next !== null &&
      next.kind === 'op' &&
      next.value === '=' &&
      (prev === null || (prev.kind === 'op' && (prev.value === '{' || prev.value === ',' || prev.value === ';')));
    if (isTableKey) continue;

    // Skip Luau type annotations immediately after `:` or `::` or `->`
    if (prev && prev.kind === 'op' && (prev.value === '::' || prev.value === '->')) {
      continue;
    }

    // Skip identifiers in declaration positions (already handled above)
    if (
      declTokenIndices.has(i) ||
      (prev && prev.kind === 'word' && (prev.value === 'local' || prev.value === 'function' || prev.value === 'for'))
    ) {
      continue;
    }

    // Mark local binding as referenced
    const binding = findBinding(tok.value);
    if (binding) {
      binding.used = true;
      continue;
    }

    // Undefined global check
    if (checkUndefinedGlobals && !allowedGlobals.has(tok.value)) {
      const key = `${tok.value}:${tok.line}:${tok.col}`;
      if (!seenUndefined.has(key)) {
        seenUndefined.add(key);
        diagnostics.push(
          makeDiag(
            'warning',
            LUAU_WARNING_CODES.IMPLICIT_GLOBAL,
            `Unknown global '${tok.value}'`,
            tok.start,
            tok.end,
            tok.line,
            tok.col,
            tok.endLine,
            tok.endCol,
          ),
        );
      }
    }
  }

  // Flush any remaining deferred local declarations before checking unused locals
  flushPendingLocals(null, tokens.length > 0 ? tokens[tokens.length - 1] : null);

  // Emit unused local warnings for any remaining open scopes (including file scope)
  for (let s = scopes.length - 1; s >= 0; s--) {
    emitUnusedForScope(scopes[s]);
  }

  // Unclosed delimiters
  for (const d of delimStack) {
    diagnostics.push(
      makeDiag(
        'error',
        'unclosed-delimiter',
        `Unclosed '${d.char}'`,
        d.token.start,
        d.token.end,
        d.token.line,
        d.token.col,
        d.token.endLine,
        d.token.endCol,
      ),
    );
  }

  // Unclosed blocks
  for (const b of blockStack) {
    if (b.kind === 'repeat') {
      diagnostics.push(
        makeDiag(
          'error',
          'missing-until',
          `Unclosed 'repeat' block (expected 'until')`,
          b.token.start,
          b.token.end,
          b.token.line,
          b.token.col,
          b.token.endLine,
          b.token.endCol,
        ),
      );
    } else {
      diagnostics.push(
        makeDiag(
          'error',
          'missing-end',
          `Unclosed '${b.kind}' block (expected 'end')`,
          b.token.start,
          b.token.end,
          b.token.line,
          b.token.col,
          b.token.endLine,
          b.token.endCol,
        ),
      );
    }
  }

  diagnostics.sort((a, b) => a.start - b.start || a.end - b.end);
  return diagnostics;
}

function extractBufferLocals(source: string, cursorOffset = source.length): LspCompletionItem[] {
  const diags: LuauDiagnostic[] = [];
  const tokens = lexWithDiagnostics(source, diags).filter(
    (t) => t.kind !== 'ws' && t.kind !== 'nl' && t.kind !== 'comment',
  );
  const seen = new Set<string>();
  const items: LspCompletionItem[] = [];

  const add = (name: string, kind: 'local' | 'function', detail: string): void => {
    if (seen.has(name) || LUAU_KEYWORDS.has(name)) return;
    seen.add(name);
    items.push({ label: name, kind, detail });
  };

  for (let i = 0; i < tokens.length; i++) {
    const t = tokens[i];
    if (t.kind !== 'word') continue;
    const next = i + 1 < tokens.length ? tokens[i + 1] : null;
    if (t.value === 'local' && next && next.kind === 'word') {
      if (next.value === 'function') {
        const fn = i + 2 < tokens.length ? tokens[i + 2] : null;
        if (fn && fn.kind === 'word') add(fn.value, 'function', 'local function');
      } else {
        let j = i + 1;
        while (j < tokens.length && tokens[j].kind === 'word' && !LUAU_KEYWORDS.has(tokens[j].value)) {
          add(tokens[j].value, 'local', 'local');
          j++;
          if (j < tokens.length && tokens[j].kind === 'op' && tokens[j].value === ':') {
            j = skipLuauTypeExpr(tokens, j + 1);
          }
          if (j < tokens.length && tokens[j].kind === 'op' && tokens[j].value === ',') j++;
          else break;
        }
      }
    } else if (t.value === 'function') {
      const prev = i > 0 ? tokens[i - 1] : null;
      let j = i + 1;
      if (j < tokens.length && tokens[j].kind === 'word' && !LUAU_KEYWORDS.has(tokens[j].value)) {
        const hasMemberChain =
          j + 2 < tokens.length &&
          tokens[j + 1].kind === 'op' &&
          (tokens[j + 1].value === '.' || tokens[j + 1].value === ':');
        if ((!prev || prev.value !== 'local') && !hasMemberChain) {
          add(tokens[j].value, 'function', 'function');
        }
        j++;
        while (
          j + 1 < tokens.length &&
          tokens[j].kind === 'op' &&
          (tokens[j].value === '.' || tokens[j].value === ':')
        ) {
          j += 2;
        }
      }
      if (j < tokens.length && tokens[j].kind === 'op' && tokens[j].value === '<') {
        j = skipBalancedTokens(tokens, j, '<', '>');
      }
      // Extract parameters for functions declared before cursorOffset
      if (t.start <= cursorOffset && j < tokens.length && tokens[j].kind === 'op' && tokens[j].value === '(') {
        j++;
        while (j < tokens.length && !(tokens[j].kind === 'op' && tokens[j].value === ')')) {
          if (tokens[j].kind === 'word' && !LUAU_KEYWORDS.has(tokens[j].value)) {
            add(tokens[j].value, 'local', 'parameter');
            j++;
            if (j < tokens.length && tokens[j].kind === 'op' && tokens[j].value === ':') {
              j = skipLuauTypeExpr(tokens, j + 1);
            }
          } else {
            j++;
          }
          if (j < tokens.length && tokens[j].kind === 'op' && tokens[j].value === ',') j++;
        }
      }
    } else if (t.value === 'for' && t.start <= cursorOffset) {
      let j = i + 1;
      while (j < tokens.length && tokens[j].kind === 'word' && !LUAU_KEYWORDS.has(tokens[j].value)) {
        add(tokens[j].value, 'local', 'for variable');
        j++;
        if (j < tokens.length && tokens[j].kind === 'op' && tokens[j].value === ':') {
          j = skipLuauTypeExpr(tokens, j + 1);
        }
        if (j < tokens.length && tokens[j].kind === 'op' && tokens[j].value === ',') j++;
        else break;
      }
    } else if (t.value === 'type' && next && next.kind === 'word') {
      if (next.value === 'function') {
        const tf = i + 2 < tokens.length ? tokens[i + 2] : null;
        if (tf && tf.kind === 'word' && !LUAU_KEYWORDS.has(tf.value)) {
          add(tf.value, 'function', 'type function');
        }
      } else {
        const next2 = i + 2 < tokens.length ? tokens[i + 2] : null;
        if (next2 && next2.kind === 'op' && (next2.value === '=' || next2.value === '<')) {
          add(next.value, 'local', 'type');
        }
      }
    }
  }

  return items;
}

function filterAndRank(items: readonly LspCompletionItem[], prefix: string, limit: number): LspCompletionItem[] {
  const maxItems = Number.isFinite(limit) ? Math.max(0, Math.floor(limit)) : 25;
  if (maxItems === 0) return [];
  const q = prefix.toLowerCase();
  const seen = new Set<string>();
  const scored: { item: LspCompletionItem; rank: number }[] = [];

  for (const item of items) {
    if (seen.has(item.label)) continue;
    let rank = 0;
    if (q.length > 0) {
      const low = item.label.toLowerCase();
      if (item.label.startsWith(prefix)) rank = 0;
      else if (low.startsWith(q)) rank = 1;
      else if (low.includes(q)) rank = 2;
      else continue;
    }
    seen.add(item.label);
    scored.push({ item, rank });
  }

  scored.sort((a, b) => a.rank - b.rank || a.item.label.localeCompare(b.item.label));
  return scored.slice(0, maxItems).map((s) => s.item);
}

function inferServiceBindings(source: string): Record<string, string> {
  const clean = stripCommentsPreserveOffsets(source);
  const bindings: Record<string, string> = Object.create(null);
  bindings['game'] = 'DataModel';
  bindings['workspace'] = 'Workspace';
  bindings['Workspace'] = 'Workspace';
  bindings['script'] = 'LuaSourceContainer';
  bindings['plugin'] = 'Plugin';
  const getSvcRe = /\blocal\s+([A-Za-z_][A-Za-z0-9_]*)\s*(?::[^=\n]+)?=\s*game\s*:\s*GetService\s*\(\s*["']([A-Za-z0-9_]+)["']\s*\)/g;
  let m: RegExpExecArray | null;
  while ((m = getSvcRe.exec(clean)) !== null) {
    bindings[m[1]] = m[2];
  }
  const propSvcRe = /\blocal\s+([A-Za-z_][A-Za-z0-9_]*)\s*(?::[^=\n]+)?=\s*game\s*\.\s*([A-Za-z_][A-Za-z0-9_]*)\b/g;
  while ((m = propSvcRe.exec(clean)) !== null) {
    if (SERVICE_MEMBERS[m[2]]) {
      bindings[m[1]] = m[2];
    }
  }
  const instNewRe = /\blocal\s+([A-Za-z_][A-Za-z0-9_]*)\s*(?::[^=\n]+)?=\s*Instance\s*\.\s*new\s*\(\s*["']([A-Za-z0-9_]+)["']/g;
  while ((m = instNewRe.exec(clean)) !== null) {
    if (SERVICE_MEMBERS[m[2]]) {
      bindings[m[1]] = m[2];
    }
  }
  // Datatype constructors: `local v = Vector3.new(...)`, `local nv = vector.create(...)`, `local rp = RaycastParams.new()`, etc.
  const ctorRe = /\blocal\s+([A-Za-z_][A-Za-z0-9_]*)\s*(?::[^=\n]+)?=\s*(Vector3|Vector2|CFrame|Color3|UDim2|Random|DateTime|RaycastParams|OverlapParams|TweenInfo|vector)\s*\.\s*[A-Za-z_][A-Za-z0-9_]*/g;
  while ((m = ctorRe.exec(clean)) !== null) {
    if (!bindings[m[1]] && VALUE_MEMBERS[m[2]]) {
      bindings[m[1]] = m[2];
    }
  }
  // Common singleton property bindings: `local cam = workspace.CurrentCamera`, `local lp = Players.LocalPlayer`
  const camRe = /\blocal\s+([A-Za-z_][A-Za-z0-9_]*)\s*(?::[^=\n]+)?=\s*(?:workspace|Workspace)\s*\.\s*CurrentCamera\b/g;
  while ((m = camRe.exec(clean)) !== null) {
    if (!bindings[m[1]]) bindings[m[1]] = 'Camera';
  }
  const terRe = /\blocal\s+([A-Za-z_][A-Za-z0-9_]*)\s*(?::[^=\n]+)?=\s*(?:workspace|Workspace)\s*\.\s*Terrain\b/g;
  while ((m = terRe.exec(clean)) !== null) {
    if (!bindings[m[1]]) bindings[m[1]] = 'Terrain';
  }
  const lpRe = /\blocal\s+([A-Za-z_][A-Za-z0-9_]*)\s*(?::[^=\n]+)?=\s*[A-Za-z_][A-Za-z0-9_]*\s*\.\s*LocalPlayer\b/g;
  while ((m = lpRe.exec(clean)) !== null) {
    if (!bindings[m[1]]) bindings[m[1]] = 'Player';
  }
  // Common method return-type inference
  const retRe = /\blocal\s+([A-Za-z_][A-Za-z0-9_]*)\s*(?::[^=\n]+)?=\s*[A-Za-z_][A-Za-z0-9_]*\s*:\s*(Create|Raycast|Blockcast|Spherecast|CreateEditableImage|CreateEditableImageAsync|CreateEditableMesh|CreateEditableMeshAsync|GetDataStore|GetGlobalDataStore|GetOrderedDataStore|CreatePath|CreateToolbar|CreateButton|CreateDockWidgetPluginGui|CreatePluginAction|CreatePluginMenu|FindScriptDocument|LoadAnimation)\s*\(/g;
  while ((m = retRe.exec(clean)) !== null) {
    if (bindings[m[1]]) continue;
    const method = m[2];
    if (method === 'Create') bindings[m[1]] = 'Tween';
    else if (method === 'Raycast' || method === 'Blockcast' || method === 'Spherecast') bindings[m[1]] = 'RaycastResult';
    else if (method.startsWith('CreateEditableImage')) bindings[m[1]] = 'EditableImage';
    else if (method.startsWith('CreateEditableMesh')) bindings[m[1]] = 'EditableMesh';
    else if (method === 'GetDataStore' || method === 'GetGlobalDataStore') bindings[m[1]] = 'DataStore';
    else if (method === 'GetOrderedDataStore') bindings[m[1]] = 'OrderedDataStore';
    else if (method === 'CreatePath') bindings[m[1]] = 'Path';
    else if (method === 'CreateToolbar') bindings[m[1]] = 'PluginToolbar';
    else if (method === 'CreateButton') bindings[m[1]] = 'PluginToolbarButton';
    else if (method === 'CreateDockWidgetPluginGui') bindings[m[1]] = 'DockWidgetPluginGui';
    else if (method === 'CreatePluginAction') bindings[m[1]] = 'PluginAction';
    else if (method === 'CreatePluginMenu') bindings[m[1]] = 'PluginMenu';
    else if (method === 'FindScriptDocument') bindings[m[1]] = 'ScriptDocument';
    else if (method === 'LoadAnimation') bindings[m[1]] = 'AnimationTrack';
  }
  // String literal locals: `local s = "..."` / `'...'` / `` `...` ``
  const strLitRe = /\blocal\s+([A-Za-z_][A-Za-z0-9_]*)\s*(?::[^=\n]+)?=\s*(?:["'`]|\[\[)/g;
  while ((m = strLitRe.exec(clean)) !== null) {
    if (!bindings[m[1]]) bindings[m[1]] = 'string';
  }
  // Typed parameters & locals: `player: AudioPlayer`, `local mesh: EditableMesh`, `v: Vector3`
  const typedBindRe = /\b([A-Za-z_][A-Za-z0-9_]*)\s*:\s*([A-Za-z_][A-Za-z0-9_]*)\??/g;
  while ((m = typedBindRe.exec(clean)) !== null) {
    if (!bindings[m[1]] && (SERVICE_MEMBERS[m[2]] || VALUE_MEMBERS[m[2]])) {
      bindings[m[1]] = m[2];
    }
  }
  return bindings;
}

function getCursorLexContext(before: string): 'code' | 'comment' | 'string' {
  const len = before.length;
  let i = 0;
  const interpBraceStack: number[] = [];

  const scanBacktick = (): boolean => {
    while (i < len) {
      const c = before.charCodeAt(i);
      if (c === 92) {
        i += 2;
        continue;
      }
      if (c === 96) {
        i++;
        return false;
      }
      if (c === 123) {
        i++;
        interpBraceStack.push(0);
        return false;
      }
      if (c === 10 || c === 13) {
        i++;
        return false;
      }
      i++;
    }
    return true;
  };

  while (i < len) {
    const ch = before.charCodeAt(i);
    // Comment: -- or --[=*[ ... ]=*]
    if (ch === 45 && i + 1 < len && before.charCodeAt(i + 1) === 45) {
      i += 2;
      const eqCount = matchLongOpenAt(before, i);
      if (eqCount >= 0) {
        i += eqCount + 2;
        let closed = false;
        while (i < len) {
          if (before.charCodeAt(i) === 93) {
            let j = i + 1;
            let eq = 0;
            while (j < len && eq < eqCount && before.charCodeAt(j) === 61) {
              j++;
              eq++;
            }
            if (eq === eqCount && j < len && before.charCodeAt(j) === 93) {
              i = j + 1;
              closed = true;
              break;
            }
          }
          i++;
        }
        if (!closed) return 'comment';
      } else {
        while (i < len && before.charCodeAt(i) !== 10 && before.charCodeAt(i) !== 13) i++;
        if (i >= len) return 'comment';
      }
      continue;
    }
    // Long string: [=*[ ... ]=*]
    if (ch === 91) {
      const eqCount = matchLongOpenAt(before, i);
      if (eqCount >= 0) {
        i += eqCount + 2;
        let closed = false;
        while (i < len) {
          if (before.charCodeAt(i) === 93) {
            let j = i + 1;
            let eq = 0;
            while (j < len && eq < eqCount && before.charCodeAt(j) === 61) {
              j++;
              eq++;
            }
            if (eq === eqCount && j < len && before.charCodeAt(j) === 93) {
              i = j + 1;
              closed = true;
              break;
            }
          }
          i++;
        }
        if (!closed) return 'string';
        continue;
      }
    }
    // Quoted strings ("...", '...')
    if (ch === 34 || ch === 39) {
      const quote = ch;
      i++;
      let closed = false;
      while (i < len) {
        const c = before.charCodeAt(i);
        if (c === 92) {
          i += 2;
          continue;
        }
        if (c === quote) {
          i++;
          closed = true;
          break;
        }
        if (c === 10 || c === 13) {
          i++;
          closed = true;
          break;
        }
        i++;
      }
      if (!closed) return 'string';
      continue;
    }
    // Backtick interpolated strings
    if (ch === 96) {
      i++;
      if (scanBacktick()) return 'string';
      continue;
    }
    if (interpBraceStack.length > 0 && (ch === 123 || ch === 125)) {
      if (ch === 123) {
        interpBraceStack[interpBraceStack.length - 1]++;
        i++;
        continue;
      }
      if (interpBraceStack[interpBraceStack.length - 1] > 0) {
        interpBraceStack[interpBraceStack.length - 1]--;
        i++;
        continue;
      }
      interpBraceStack.pop();
      i++;
      if (scanBacktick()) return 'string';
      continue;
    }
    i++;
  }
  return 'code';
}

function stripCommentsPreserveOffsets(text: string): string {
  const len = text.length;
  let out = '';
  let i = 0;
  let lastCopy = 0;
  while (i < len) {
    const ch = text.charCodeAt(i);
    if (ch === 45 && i + 1 < len && text.charCodeAt(i + 1) === 45) {
      out += text.slice(lastCopy, i);
      const start = i;
      i += 2;
      const eqCount = matchLongOpenAt(text, i);
      if (eqCount >= 0) {
        i += eqCount + 2;
        while (i < len) {
          if (text.charCodeAt(i) === 93) {
            let j = i + 1;
            let eq = 0;
            while (j < len && eq < eqCount && text.charCodeAt(j) === 61) {
              j++;
              eq++;
            }
            if (eq === eqCount && j < len && text.charCodeAt(j) === 93) {
              i = j + 1;
              break;
            }
          }
          i++;
        }
      } else {
        while (i < len && text.charCodeAt(i) !== 10 && text.charCodeAt(i) !== 13) i++;
      }
      out += ' '.repeat(i - start);
      lastCopy = i;
      continue;
    }
    if (ch === 91) {
      const eqCount = matchLongOpenAt(text, i);
      if (eqCount >= 0) {
        i += eqCount + 2;
        while (i < len) {
          if (text.charCodeAt(i) === 93) {
            let j = i + 1;
            let eq = 0;
            while (j < len && eq < eqCount && text.charCodeAt(j) === 61) {
              j++;
              eq++;
            }
            if (eq === eqCount && j < len && text.charCodeAt(j) === 93) {
              i = j + 1;
              break;
            }
          }
          i++;
        }
        continue;
      }
    }
    if (ch === 34 || ch === 39) {
      const quote = ch;
      i++;
      while (i < len) {
        const c = text.charCodeAt(i);
        if (c === 92) {
          i += 2;
          continue;
        }
        if (c === quote || c === 10 || c === 13) {
          i++;
          break;
        }
        i++;
      }
      continue;
    }
    i++;
  }
  return lastCopy === 0 ? text : out + text.slice(lastCopy);
}

/**
 * Scope- and context-aware Luau autocomplete provider.
 * Supports `game:GetService("...")`, `Instance.new("...")`, `Enum.*`, `Enum.<Name>.*`,
 * service-type inference (`local S = game:GetService("...")`), library/datatype member
 * access (`task.*`, `buffer.*`, `vector.*`, `math.*`, `table.*`, `string.*`, `bit32.*`,
 * `utf8.*`, `os.*`, `coroutine.*`, `debug.*`, `CFrame.*`, `Vector3.*`, `Vector2.*`,
 * `Color3.*`, `UDim2.*`, etc.), Instance methods (`:*`), Instance properties (`.*`),
 * and local variables/functions/parameters extracted from the buffer.
 */
export function getLspCompletions(
  source: string,
  cursorOffset: number,
  limit = 25,
): LspCompletionItem[] {
  const safeOffset = Number.isFinite(cursorOffset) ? Math.trunc(cursorOffset) : 0;
  const pos = Math.max(0, Math.min(source.length, safeOffset));
  const before = source.slice(0, pos);

  const lexCtx = getCursorLexContext(before);
  if (lexCtx === 'comment') {
    return [];
  }

  // 1. game:GetService("...")
  const svcMatch = before.match(/\bgame\s*:\s*GetService\s*\(\s*["']([A-Za-z0-9_]*)$/);
  if (svcMatch) {
    const items: LspCompletionItem[] = ROBLOX_SERVICES.map((name) => ({
      label: name,
      kind: 'service',
      detail: 'Service',
      documentation: `Roblox service: ${name}`,
    }));
    return filterAndRank(items, svcMatch[1], limit);
  }

  // 2. Instance.new("...")
  const instMatch = before.match(/\bInstance\s*\.\s*new\s*\(\s*["']([A-Za-z0-9_]*)$/);
  if (instMatch) {
    const items: LspCompletionItem[] = ROBLOX_CREATABLE_CLASSES.map((name) => ({
      label: name,
      kind: 'class',
      detail: 'Class',
      documentation: `Creatable Roblox Instance class: ${name}`,
    }));
    return filterAndRank(items, instMatch[1], limit);
  }

  if (lexCtx === 'string') {
    return [];
  }

  // 2b. Inline chained game:GetService("Svc"):<prefix> or .<prefix>
  const inlineSvcMatch = before.match(/\bgame\s*:\s*GetService\s*\(\s*["']([A-Za-z0-9_]+)["']\s*\)\s*([.:])([A-Za-z0-9_]*)$/);
  if (inlineSvcMatch) {
    const [, svcName, sep, memberPrefix] = inlineSvcMatch;
    const svcMembers = SERVICE_MEMBERS[svcName];
    const items: LspCompletionItem[] = [];
    if (svcMembers) {
      for (const m of svcMembers) {
        if ((sep === ':' && m.kind === 'method') || (sep === '.' && m.kind === 'property')) {
          items.push({
            label: m.label,
            kind: m.kind,
            detail: m.signature,
            signature: m.signature,
            documentation: m.documentation,
          });
        }
      }
    }
    const fallbackList = sep === ':' ? INSTANCE_METHODS : INSTANCE_PROPERTIES;
    for (const m of fallbackList) {
      items.push({
        label: m.label,
        kind: m.kind,
        detail: m.signature,
        signature: m.signature,
        documentation: m.documentation,
      });
    }
    return filterAndRank(items, memberPrefix, limit);
  }

  // 3a. Enum.<EnumName>.<prefix>
  const enumItemMatch = before.match(/\bEnum\.([A-Za-z0-9_]+)\.([A-Za-z0-9_]*)$/);
  if (enumItemMatch) {
    const enumName = enumItemMatch[1];
    const itemPrefix = enumItemMatch[2];
    const enumValues = ENUM_ITEMS[enumName];
    if (!enumValues) return [];
    const items: LspCompletionItem[] = enumValues.map((val) => ({
      label: val,
      kind: 'enum',
      detail: `Enum.${enumName}.${val}`,
      documentation: `Roblox EnumItem Enum.${enumName}.${val}`,
    }));
    return filterAndRank(items, itemPrefix, limit);
  }

  // 3b. Enum.<prefix>
  const enumMatch = before.match(/\bEnum\.([A-Za-z0-9_]*)$/);
  if (enumMatch) {
    const items: LspCompletionItem[] = ROBLOX_ENUMS.map((name) => ({
      label: name,
      kind: 'enum',
      detail: 'Enum',
      documentation: `Roblox Enum.${name}`,
    }));
    return filterAndRank(items, enumMatch[1], limit);
  }

  // 4. Method call completion: expr:<prefix> (service/datatype-aware + Instance methods)
  const methodMatch = before.match(/([A-Za-z_][A-Za-z0-9_]*|\)|\]|\})\s*:([A-Za-z0-9_]*)$/);
  if (methodMatch) {
    const receiver = methodMatch[1];
    const methodPrefix = methodMatch[2];
    const svcBindings = inferServiceBindings(source);
    const inferredType = svcBindings[receiver] ?? (SERVICE_MEMBERS[receiver] ? receiver : undefined);
    const valueMembers = inferredType ? VALUE_MEMBERS[inferredType] : undefined;
    if (valueMembers) {
      const valItems: LspCompletionItem[] = valueMembers
        .filter((m) => m.kind === 'method')
        .map((m) => ({
          label: m.label,
          kind: m.kind,
          detail: m.signature,
          signature: m.signature,
          documentation: m.documentation,
        }));
      return filterAndRank(valItems, methodPrefix, limit);
    }
    const items: LspCompletionItem[] = [];
    if (inferredType && SERVICE_MEMBERS[inferredType]) {
      for (const m of SERVICE_MEMBERS[inferredType]) {
        if (m.kind === 'method') {
          items.push({
            label: m.label,
            kind: m.kind,
            detail: m.signature,
            signature: m.signature,
            documentation: m.documentation,
          });
        }
      }
    }
    for (const m of INSTANCE_METHODS) {
      items.push({
        label: m.label,
        kind: m.kind,
        detail: m.signature,
        signature: m.signature,
        documentation: m.documentation,
      });
    }
    return filterAndRank(items, methodPrefix, limit);
  }

  // 5. Library/datatype, DataModel (`game.*`), service, or Instance member access
  const memberMatch = before.match(/\b([A-Za-z_][A-Za-z0-9_]*)\.([A-Za-z0-9_]*)$/);
  if (memberMatch) {
    const libName = memberMatch[1];
    const memberPrefix = memberMatch[2];
    if (libName === 'game') {
      const dmItems: LspCompletionItem[] = [];
      for (const m of SERVICE_MEMBERS.DataModel) {
        if (m.kind === 'property') {
          dmItems.push({
            label: m.label,
            kind: m.kind,
            detail: m.signature,
            signature: m.signature,
            documentation: m.documentation,
          });
        }
      }
      for (const svc of ROBLOX_SERVICES) {
        dmItems.push({
          label: svc,
          kind: 'service',
          detail: `${svc} (Service)`,
          documentation: `Roblox service: game.${svc}`,
        });
      }
      return filterAndRank(dmItems, memberPrefix, limit);
    }
    const members = LIBRARY_MEMBERS[libName];
    if (members) {
      const items: LspCompletionItem[] = members.map((m) => ({
        label: m.label,
        kind: m.kind,
        detail: m.signature,
        signature: m.signature,
        documentation: m.documentation,
      }));
      return filterAndRank(items, memberPrefix, limit);
    }
    const svcBindings = inferServiceBindings(source);
    const inferredType = svcBindings[libName] ?? (SERVICE_MEMBERS[libName] ? libName : undefined);
    const valueMembers = inferredType ? VALUE_MEMBERS[inferredType] : undefined;
    if (valueMembers) {
      const valProps: LspCompletionItem[] = valueMembers
        .filter((m) => m.kind === 'property')
        .map((m) => ({
          label: m.label,
          kind: m.kind,
          detail: m.signature,
          signature: m.signature,
          documentation: m.documentation,
        }));
      return filterAndRank(valProps, memberPrefix, limit);
    }
    const propItems: LspCompletionItem[] = [];
    if (inferredType && SERVICE_MEMBERS[inferredType]) {
      for (const m of SERVICE_MEMBERS[inferredType]) {
        if (m.kind === 'property') {
          propItems.push({
            label: m.label,
            kind: m.kind,
            detail: m.signature,
            signature: m.signature,
            documentation: m.documentation,
          });
        }
      }
    }
    for (const p of INSTANCE_PROPERTIES) {
      propItems.push({
        label: p.label,
        kind: p.kind,
        detail: p.signature,
        signature: p.signature,
        documentation: p.documentation,
      });
    }
    return filterAndRank(propItems, memberPrefix, limit);
  }

  // 6. General identifier completion: locals/functions from buffer + globals + keywords + snippets
  const identMatch = before.match(/([A-Za-z_][A-Za-z0-9_]*)$/);
  const prefix = identMatch ? identMatch[1] : '';

  const candidates: LspCompletionItem[] = [];
  for (const loc of extractBufferLocals(source, pos)) {
    candidates.push(loc);
  }
  for (const g of LUAU_GLOBALS) {
    if (g === 'self') continue;
    const doc = HOVER_DOCS[g];
    candidates.push({
      label: g,
      kind: 'global',
      detail: doc ? doc.signature : 'global',
      documentation: doc?.documentation,
    });
  }
  for (const kw of LUAU_KEYWORDS) {
    candidates.push({
      label: kw,
      kind: 'keyword',
      detail: 'keyword',
    });
  }
  for (const snip of LUAU_SNIPPETS) {
    candidates.push(snip);
  }

  return filterAndRank(candidates, prefix, limit);
}

/**
 * Returns hover documentation for a Luau or Roblox symbol (e.g. `task.wait`,
 * `Vector3.new`, `game:GetService`, `Instance.new`, `part:WaitForChild`, `Players`).
 * When `source` is provided, also resolves inferred local variable types
 * (e.g. `local v = Vector3.new(); v.Magnitude` or `local HS = game:GetService("HttpService"); HS:JSONEncode`).
 */
export function getHoverDoc(symbol: string, source?: string): HoverDoc | null {
  const key = symbol.trim();
  if (!key) return null;
  if (HOVER_DOCS[key]) return HOVER_DOCS[key];

  // Resolve receiver via source type inference when available
  if (source) {
    const sepIdx = key.search(/[.:]/);
    if (sepIdx > 0) {
      const receiver = key.slice(0, sepIdx);
      const rest = key.slice(sepIdx);
      const inferred = inferServiceBindings(source)[receiver];
      if (inferred) {
        const resolvedKey = `${inferred}${rest}`;
        if (HOVER_DOCS[resolvedKey]) return HOVER_DOCS[resolvedKey];
      }
    }
  }

  // Fallback for `obj:Method` -> `:Method`
  const colonIdx = key.lastIndexOf(':');
  if (colonIdx > 0) {
    const methodKey = key.slice(colonIdx);
    if (HOVER_DOCS[methodKey]) return HOVER_DOCS[methodKey];
  }

  // Dynamic hover docs for `Enum.<Name>` and `Enum.<Name>.<Item>`
  const enumItem = key.match(/^Enum\.([A-Za-z0-9_]+)\.([A-Za-z0-9_]+)$/);
  if (enumItem) {
    const [, enumName, itemName] = enumItem;
    return {
      symbol: key,
      kind: 'enum',
      signature: `${key}: Enum.${enumName}`,
      documentation: `Roblox EnumItem ${itemName} of Enum.${enumName}.`,
    };
  }
  const enumType = key.match(/^Enum\.([A-Za-z0-9_]+)$/);
  if (enumType) {
    const [, enumName] = enumType;
    return {
      symbol: key,
      kind: 'enum',
      signature: `${key}: Enum`,
      documentation: `Roblox Enum type ${enumName}.`,
    };
  }

  // Fallback for `obj.Property` -> `.Property`
  const dotIdx = key.lastIndexOf('.');
  if (dotIdx > 0) {
    const propKey = key.slice(dotIdx);
    if (HOVER_DOCS[propKey]) return HOVER_DOCS[propKey];
  }

  return null;
}

function parseSignatureParameters(signature: string): string[] {
  const openIdx = signature.indexOf('(');
  if (openIdx === -1) return [];
  let depth = 0;
  let closeIdx = -1;
  for (let i = openIdx; i < signature.length; i++) {
    const ch = signature[i];
    if (ch === '(') depth++;
    else if (ch === ')') {
      depth--;
      if (depth === 0) {
        closeIdx = i;
        break;
      }
    }
  }
  if (closeIdx === -1 || closeIdx <= openIdx + 1) return [];

  const inner = signature.slice(openIdx + 1, closeIdx);
  const params: string[] = [];
  let start = 0;
  let pDepth = 0;
  let bDepth = 0;
  let sDepth = 0;
  let aDepth = 0;

  for (let i = 0; i < inner.length; i++) {
    const ch = inner[i];
    if (ch === '(') pDepth++;
    else if (ch === ')' && pDepth > 0) pDepth--;
    else if (ch === '{') bDepth++;
    else if (ch === '}' && bDepth > 0) bDepth--;
    else if (ch === '[') sDepth++;
    else if (ch === ']' && sDepth > 0) sDepth--;
    else if (ch === '<') aDepth++;
    else if (ch === '>' && inner[i - 1] !== '-' && aDepth > 0) aDepth--;
    else if (ch === ',' && pDepth === 0 && bDepth === 0 && sDepth === 0 && aDepth === 0) {
      const part = inner.slice(start, i).trim();
      if (part) params.push(part);
      start = i + 1;
    }
  }
  const last = inner.slice(start).trim();
  if (last) params.push(last);
  return params;
}

/**
 * Computes active signature help for the enclosing unclosed call at `cursorOffset`.
 */
export function getSignatureHelp(source: string, cursorOffset: number): SignatureHelp | null {
  const safeOffset = Number.isFinite(cursorOffset) ? Math.trunc(cursorOffset) : 0;
  const pos = Math.max(0, Math.min(source.length, safeOffset));
  const before = stripCommentsPreserveOffsets(source.slice(0, pos));

  let parenDepth = 0;
  let braceDepth = 0;
  let bracketDepth = 0;
  let commaCount = 0;
  let callParenIdx = -1;
  let inQuote: string | null = null;

  for (let i = before.length - 1; i >= 0; i--) {
    const ch = before[i];
    if (inQuote) {
      if (ch === inQuote) {
        let bs = 0;
        while (i - 1 - bs >= 0 && before[i - 1 - bs] === '\\') bs++;
        if (bs % 2 === 0) inQuote = null;
      }
      continue;
    }
    if (ch === '"' || ch === "'" || ch === '`') {
      inQuote = ch;
      continue;
    }
    if (ch === '}') braceDepth++;
    else if (ch === '{') {
      if (braceDepth > 0) braceDepth--;
    } else if (ch === ']') bracketDepth++;
    else if (ch === '[') {
      if (bracketDepth > 0) bracketDepth--;
    } else if (ch === ')') parenDepth++;
    else if (ch === '(') {
      if (parenDepth === 0 && braceDepth === 0 && bracketDepth === 0) {
        callParenIdx = i;
        break;
      }
      if (parenDepth > 0) parenDepth--;
    } else if (ch === ',' && parenDepth === 0 && braceDepth === 0 && bracketDepth === 0) {
      commaCount++;
    }
  }

  if (callParenIdx === -1) return null;
  const beforeParen = before.slice(0, callParenIdx);
  let callee: string | null = null;

  // 1. Inline chained `game:GetService("Svc"):Method(`
  const inlineSvcCall = beforeParen.match(
    /\bgame\s*:\s*GetService\s*\(\s*["']([A-Za-z0-9_]+)["']\s*\)\s*:([A-Za-z_][A-Za-z0-9_]*)\s*$/,
  );
  if (inlineSvcCall) {
    callee = `${inlineSvcCall[1]}:${inlineSvcCall[2]}`;
  } else {
    // 2. Chained call receiver `expr():Method(` or `expr[i]:Method(`
    const chainedMethod = beforeParen.match(/[)\]}]\s*:([A-Za-z_][A-Za-z0-9_]*)\s*$/);
    if (chainedMethod) {
      callee = `:${chainedMethod[1]}`;
    } else {
      const calleeMatch = beforeParen.match(/([A-Za-z_][A-Za-z0-9_]*(?:[.:][A-Za-z_][A-Za-z0-9_]*)?)\s*$/);
      if (calleeMatch) {
        callee = calleeMatch[1];
        const sepIdx = callee.search(/[.:]/);
        if (sepIdx > 0) {
          const receiver = callee.slice(0, sepIdx);
          const svcBindings = inferServiceBindings(source);
          if (svcBindings[receiver]) {
            callee = `${svcBindings[receiver]}${callee.slice(sepIdx)}`;
          }
        }
      }
    }
  }

  if (!callee) return null;

  const doc = getHoverDoc(callee);
  if (!doc) return null;

  const parameters = parseSignatureParameters(doc.signature);

  return {
    label: doc.signature,
    activeParameter: parameters.length > 0 ? Math.min(commaCount, parameters.length - 1) : 0,
    parameters,
    documentation: doc.documentation,
  };
}

function escapeRegExp(str: string): string {
  return str.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
}

/**
 * Finds and replaces across a map of open scripts (`name -> source`).
 * Returns updated sources along with total and per-file match counts.
 */
export function findAndReplaceAll(
  sources: Readonly<Record<string, string>>,
  query: string,
  replacement: string,
  opts: FindReplaceOptions = {},
): FindReplaceResult {
  const outSources: Record<string, string> = {};
  const matchesByFile: Record<string, number> = {};

  if (!query) {
    for (const [key, val] of Object.entries(sources)) {
      outSources[key] = val;
      matchesByFile[key] = 0;
    }
    return { sources: outSources, totalMatches: 0, filesChanged: 0, matchesByFile };
  }

  let patternSource = opts.regex ? query : escapeRegExp(query);
  if (opts.wholeWord) {
    if (opts.regex) {
      patternSource = `\\b(?:${patternSource})\\b`;
    } else {
      const lead = /^\w/.test(query) ? '\\b' : '';
      const trail = /\w$/.test(query) ? '\\b' : '';
      patternSource = `${lead}(?:${patternSource})${trail}`;
    }
  }
  const flags = opts.caseSensitive ? 'g' : 'gi';

  let re: RegExp;
  try {
    re = new RegExp(patternSource, flags);
  } catch {
    for (const [key, val] of Object.entries(sources)) {
      outSources[key] = val;
      matchesByFile[key] = 0;
    }
    return { sources: outSources, totalMatches: 0, filesChanged: 0, matchesByFile };
  }

  let totalMatches = 0;
  let filesChanged = 0;

  for (const [key, val] of Object.entries(sources)) {
    let count = 0;
    const nextVal = val.replace(re, (...args) => {
      count++;
      if (!opts.regex) return replacement;
      const match = String(args[0]);
      const lastArg = args[args.length - 1];
      const hasNamedGroups = typeof lastArg === 'object' && lastArg !== null;
      const namedGroups = hasNamedGroups ? (lastArg as Record<string, string | undefined>) : null;
      const offset = Number(args[hasNamedGroups ? args.length - 3 : args.length - 2]);
      const fullStr = String(args[hasNamedGroups ? args.length - 2 : args.length - 1]);
      const groups = args.slice(1, hasNamedGroups ? -3 : -2);
      return replacement.replace(/\$\$|\$&|\$`|\$'|\$<([^>]+)>|\$(\d+)/g, (tok, groupName, num) => {
        if (tok === '$$') return '$';
        if (tok === '$&') return match;
        if (tok === '$`') return fullStr.slice(0, offset);
        if (tok === "$'") return fullStr.slice(offset + match.length);
        if (groupName !== undefined) {
          return namedGroups && namedGroups[groupName] !== undefined ? String(namedGroups[groupName]) : '';
        }
        const idx = Number(num) - 1;
        return idx >= 0 && idx < groups.length && groups[idx] !== undefined ? String(groups[idx]) : '';
      });
    });
    outSources[key] = nextVal;
    matchesByFile[key] = count;
    totalMatches += count;
    if (count > 0 && nextVal !== val) filesChanged++;
  }

  return {
    sources: outSources,
    totalMatches,
    filesChanged,
    matchesByFile,
  };
}
