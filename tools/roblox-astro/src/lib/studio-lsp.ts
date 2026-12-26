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
  'Sky',
  'Atmosphere',
  'Clouds',
  'BloomEffect',
  'BlurEffect',
  'ColorCorrectionEffect',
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
  'Wire',
  'AudioPlayer',
  'AudioEmitter',
  'AudioListener',
  'AudioDeviceOutput',
  'AudioFader',
  'Path2D',
  'UIDragDetector',
  'Actor',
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
    documentation: 'Returns the Roblox or Luau type name of value (e.g. "Vector3", "Instance").',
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

    // Quoted strings ("...", '...', `...`)
    if (ch === 34 || ch === 39 || ch === 96) {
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

    // Identifiers and keywords
    if (isIdentStartCode(ch)) {
      while (i < len && isIdentPartCode(code.charCodeAt(i))) advance(code.charCodeAt(i));
      tokens.push({ kind: 'word', value: code.slice(start, i), start, end: i, line: startLine, col: startCol, endLine: line, endCol: col });
      continue;
    }

    // Numbers
    if (ch >= 48 && ch <= 57) {
      while (i < len && (isIdentPartCode(code.charCodeAt(i)) || (code.charCodeAt(i) === 46 && code.charCodeAt(i + 1) !== 46))) {
        advance(code.charCodeAt(i));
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
  kind: 'function' | 'if' | 'for' | 'while' | 'do' | 'repeat';
  token: LexToken;
  sawDo?: boolean;
}

interface DelimEntry {
  char: '(' | '{' | '[';
  token: LexToken;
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

  const allowedGlobals = new Set<string>(LUAU_GLOBALS);
  for (const g of extraGlobals) allowedGlobals.add(g);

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
  const isDeclared = (name: string): boolean => {
    if (allowedGlobals.has(name)) return true;
    return findBinding(name) !== null;
  };

  interface PendingLocalDecl {
    decls: Array<{ name: string; token: LexToken }>;
    baseBlockDepth: number;
    baseDelimDepth: number;
    eqIndex: number;
    sawEq: boolean;
    hasRhsToken: boolean;
  }

  const EXPR_CONTINUE_OPS = new Set([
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

  const EXPR_EXPECT_OPERAND_OPS = new Set([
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

  const EXPR_EXPECT_OPERAND_KWS = new Set(['and', 'or', 'not', 'if', 'then', 'else', 'elseif']);
  const EXPR_CONTINUE_KWS = new Set(['and', 'or', 'then', 'else', 'elseif']);

  const blockStack: BlockEntry[] = [];
  const delimStack: DelimEntry[] = [];
  const pendingLocals: PendingLocalDecl[] = [];
  const seenUndefined = new Set<string>();
  let pendingRepeatPopLine: number | null = null;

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
          const prevExpectsOperand =
            prev !== null &&
            ((prev.kind === 'op' && EXPR_EXPECT_OPERAND_OPS.has(prev.value)) ||
              (prev.kind === 'word' && EXPR_EXPECT_OPERAND_KWS.has(prev.value)));
          if (prevExpectsOperand) break;
          const tokContinues =
            (tok.kind === 'op' && EXPR_CONTINUE_OPS.has(tok.value)) ||
            (tok.kind === 'word' && EXPR_CONTINUE_KWS.has(tok.value));
          if (tokContinues) break;
        }
      }
      pendingLocals.pop();
      for (const d of top.decls) {
        declare(d.name, d.token, false, true, true);
      }
    }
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
    if (pendingRepeatPopLine !== null && tok.line !== pendingRepeatPopLine) {
      popScope();
      pendingRepeatPopLine = null;
    }
    const next = i + 1 < len ? tokens[i + 1] : null;
    const afterDotOrColon = prev !== null && prev.kind === 'op' && (prev.value === '.' || prev.value === ':');

    // Delimiters: (, {, [, ), }, ]
    if (tok.kind === 'op') {
      if (tok.value === '(' || tok.value === '{' || tok.value === '[') {
        delimStack.push({ char: tok.value, token: tok });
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

    // Luau type alias: `type Foo = ...` or `export type Foo = ...`
    if (tok.value === 'type' && next && next.kind === 'word' && next.value !== '=' && next.value !== '(') {
      const next2 = i + 2 < len ? tokens[i + 2] : null;
      if (next2 && next2.kind === 'op' && (next2.value === '=' || next2.value === '<')) {
        declare(next.value, next, true, false, false);
        declTokenIndices.add(i + 1);
        i++;
        continue;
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
          // Parse `local a, b, c` list; defer binding until after RHS initializer
          const pending: Array<{ name: string; token: LexToken }> = [];
          let j = i + 1;
          while (j < len) {
            const cur = tokens[j];
            if (cur.kind !== 'word' || LUAU_KEYWORDS.has(cur.value)) break;
            pending.push({ name: cur.value, token: cur });
            declTokenIndices.add(j);
            j++;
            // Skip optional Luau type annotation `: Type`
            if (j < len && tokens[j].kind === 'op' && tokens[j].value === ':') {
              j++;
              if (j < len && tokens[j].kind === 'word') j++;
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
                sawEq: false,
                hasRhsToken: false,
              });
            } else {
              for (const d of pending) {
                declare(d.name, d.token, false, true, true);
              }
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
          if (!isLocalFn) {
            declare(tokens[j].value, tokens[j], true, false, false);
            declTokenIndices.add(j);
          }
          j++;
          while (j + 1 < len && tokens[j].kind === 'op' && (tokens[j].value === '.' || tokens[j].value === ':')) {
            if (tokens[j].value === ':') isMethod = true;
            j += 2;
          }
        }
        pushScope();
        if (isMethod) declare('self', null, false, false, false);
        // Declare parameter list
        if (j < len && tokens[j].kind === 'op' && tokens[j].value === '(') {
          j++;
          let parenDepth = 1;
          while (j < len && parenDepth > 0) {
            const pt = tokens[j];
            if (pt.kind === 'op') {
              if (pt.value === '(') parenDepth++;
              else if (pt.value === ')') parenDepth--;
              else if (parenDepth === 1 && pt.value === ':') {
                // Skip simple parameter type annotation
                j++;
                while (j < len && !(tokens[j].kind === 'op' && (tokens[j].value === ',' || tokens[j].value === ')'))) {
                  j++;
                }
                continue;
              }
            } else if (parenDepth === 1 && pt.kind === 'word' && !LUAU_KEYWORDS.has(pt.value)) {
              declare(pt.value, pt, false, false, false);
              declTokenIndices.add(j);
            }
            j++;
          }
        }
      } else if (tok.value === 'if') {
        const isIfExpr =
          prev !== null &&
          ((prev.kind === 'op' && IF_EXPR_PREV_OPS.has(prev.value)) ||
            (prev.kind === 'word' && IF_EXPR_PREV_KWS.has(prev.value)));
        if (!isIfExpr) {
          blockStack.push({ kind: 'if', token: tok });
          pushScope();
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
            j++;
            if (j < len && tokens[j].kind === 'word') j++;
          }
          if (j < len && tokens[j].kind === 'op' && tokens[j].value === ',') {
            j++;
          } else {
            break;
          }
        }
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
            pendingRepeatPopLine = tok.line;
          } else {
            diagnostics.push(
              makeDiag('error', 'unexpected-until', `'until' does not match '${top.kind}' at line ${top.token.line}`, tok.start, tok.end, tok.line, tok.col, tok.endLine, tok.endCol),
            );
          }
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
    const inTable = delimStack.length > 0 && delimStack[delimStack.length - 1].char === '{';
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

function extractBufferLocals(source: string): LspCompletionItem[] {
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
          if (j < tokens.length && tokens[j].kind === 'op' && tokens[j].value === ',') j++;
          else break;
        }
      }
    } else if (t.value === 'function' && next && next.kind === 'word' && !LUAU_KEYWORDS.has(next.value)) {
      const prev = i > 0 ? tokens[i - 1] : null;
      if (!prev || prev.value !== 'local') {
        add(next.value, 'function', 'function');
      }
    }
  }

  return items;
}

function filterAndRank(items: readonly LspCompletionItem[], prefix: string, limit: number): LspCompletionItem[] {
  const maxItems = Math.max(0, Math.floor(limit));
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

/**
 * Scope- and context-aware Luau autocomplete provider.
 * Supports `game:GetService("...")`, `Instance.new("...")`, `Enum.*`,
 * library member access (`task.*`, `buffer.*`, `vector.*`, `math.*`, `table.*`,
 * `string.*`, `CFrame.*`, `Vector3.*`, `Color3.*`, `UDim2.*`), and local
 * variables/functions extracted from the buffer.
 */
export function getLspCompletions(
  source: string,
  cursorOffset: number,
  limit = 25,
): LspCompletionItem[] {
  const pos = Math.max(0, Math.min(source.length, Math.trunc(cursorOffset)));
  const before = source.slice(0, pos);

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

  // 3. Enum.<prefix>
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

  // 4. Library/datatype member access: task.*, buffer.*, vector.*, etc.
  const memberMatch = before.match(/\b([A-Za-z_][A-Za-z0-9_]*)\.([A-Za-z0-9_]*)$/);
  if (memberMatch) {
    const libName = memberMatch[1];
    const memberPrefix = memberMatch[2];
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
  }

  // 5. General identifier completion: locals/functions from buffer + globals + keywords
  const identMatch = before.match(/([A-Za-z_][A-Za-z0-9_]*)$/);
  const prefix = identMatch ? identMatch[1] : '';

  const candidates: LspCompletionItem[] = [];
  for (const loc of extractBufferLocals(source)) {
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

  return filterAndRank(candidates, prefix, limit);
}

/**
 * Returns hover documentation for a Luau or Roblox symbol (e.g. `task.wait`,
 * `Vector3.new`, `game:GetService`, `Instance.new`, `Players`).
 */
export function getHoverDoc(symbol: string): HoverDoc | null {
  const key = symbol.trim();
  if (!key) return null;
  return HOVER_DOCS[key] ?? null;
}

/**
 * Computes active signature help for the enclosing unclosed call at `cursorOffset`.
 */
export function getSignatureHelp(source: string, cursorOffset: number): SignatureHelp | null {
  const pos = Math.max(0, Math.min(source.length, Math.trunc(cursorOffset)));
  const before = source.slice(0, pos);

  let depth = 0;
  let commaCount = 0;
  let callParenIdx = -1;
  let inQuote: string | null = null;

  for (let i = before.length - 1; i >= 0; i--) {
    const ch = before[i];
    if (inQuote) {
      if (ch === inQuote && before[i - 1] !== '\\') inQuote = null;
      continue;
    }
    if (ch === '"' || ch === "'" || ch === '`') {
      inQuote = ch;
      continue;
    }
    if (ch === ')') depth++;
    else if (ch === '(') {
      if (depth === 0) {
        callParenIdx = i;
        break;
      }
      depth--;
    } else if (ch === ',' && depth === 0) {
      commaCount++;
    }
  }

  if (callParenIdx === -1) return null;
  const calleeMatch = before.slice(0, callParenIdx).match(/([A-Za-z_][A-Za-z0-9_]*(?:[.:][A-Za-z_][A-Za-z0-9_]*)?)\s*$/);
  if (!calleeMatch) return null;

  const doc = getHoverDoc(calleeMatch[1]);
  if (!doc) return null;

  const paramsMatch = doc.signature.match(/\(([^)]*)\)/);
  const rawParams = paramsMatch ? paramsMatch[1].trim() : '';
  const parameters = rawParams
    ? rawParams.split(',').map((p) => p.trim()).filter(Boolean)
    : [];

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
    patternSource = `\\b(?:${patternSource})\\b`;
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
      const groups = args.slice(1, -2);
      return replacement.replace(/\$\$|\$(\d+)/g, (tok, num) => {
        if (tok === '$$') return '$';
        const idx = Number(num) - 1;
        return idx >= 0 && idx < groups.length && groups[idx] !== undefined ? String(groups[idx]) : '';
      });
    });
    outSources[key] = nextVal;
    matchesByFile[key] = count;
    totalMatches += count;
    if (count > 0) filesChanged++;
  }

  return {
    sources: outSources,
    totalMatches,
    filesChanged,
    matchesByFile,
  };
}
