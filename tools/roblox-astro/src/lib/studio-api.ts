// Roblox API runtime layer for the Studio clone (https://roblox.int.eli.gift/studio).
// Backed strictly by recovered reflection metadata (api_summary.json: 983 classes,
// 4,433 typed properties, 682 enums, 1,166 events). Zero invented classes or defaults.

export interface EnumItemDef {
  name: string;
  value: number;
}

export interface PropertyDef {
  name: string;
  type: string;
  type_category: string;
  category?: string;
  default?: string;
  read_security?: string;
  write_security?: string;
  deprecated?: boolean;
  readonly?: boolean;
  className?: string;
}

export interface EventDef {
  name: string;
  params?: number;
  deprecated?: boolean;
}

export interface FunctionDef {
  name: string;
  returns?: string;
  params?: number;
  deprecated?: boolean;
}

export interface ClassDef {
  name: string;
  superclass: string | null;
  subclasses?: string[];
  category?: string;
  tags?: string[];
  insertable?: boolean;
  order?: number;
  summary?: string;
  properties?: PropertyDef[];
  events?: EventDef[];
  functions?: FunctionDef[];
}

export interface EnumEntry {
  name: string;
  items: EnumItemDef[];
}

export interface ExplorerTreeNode {
  id: number;
  parentId: number | null;
  name: string;
  className: string;
  path?: string;
  container?: string;
}

export interface ExplorerTreeInput {
  source?: string;
  package_count?: number;
  node_count?: number;
  packages?: Record<string, unknown>;
  nodes: ExplorerTreeNode[];
}

export interface StudioDataStore {
  readonly name: string;
  readonly scope: string;
  GetAsync(key: string): Promise<unknown>;
  SetAsync(key: string, value: unknown): Promise<string>;
  UpdateAsync(key: string, transform: (current: unknown) => unknown): Promise<unknown>;
  RemoveAsync(key: string): Promise<unknown>;
  IncrementAsync(key: string, delta?: number): Promise<number>;
  ListKeysAsync(prefix?: string): Promise<string[]>;
}

export interface StudioOrderedDataStore {
  readonly name: string;
  readonly scope: string;
  GetAsync(key: string): Promise<number | null>;
  SetAsync(key: string, value: number): Promise<string>;
  IncrementAsync(key: string, delta?: number): Promise<number>;
  RemoveAsync(key: string): Promise<number | null>;
  GetSortedAsync(
    ascending: boolean,
    pageSize?: number,
    minValue?: number,
    maxValue?: number
  ): Promise<Array<{ key: string; value: number }>>;
}

export interface StudioApiOptions {
  classes: unknown[];
  properties: unknown[];
  enums: unknown[];
  explorerTree?: ExplorerTreeInput;
  backend?: StudioBackendOptions;
}

export interface ApiSummaryInput {
  classes: ClassDef[];
  enums: Record<string, EnumItemDef[]>;
  inheritance?: Record<string, string | null>;
}

export interface StudioApi {
  getInstance(id: number): StudioInstance | null;
  getInstanceByPath(path: string): StudioInstance | null;
  createInstance(className: string, parent?: unknown): StudioInstance;
  newInstance(className: string, parent?: unknown): StudioInstance;
  methodCall(instance: unknown, method: string, args?: unknown[]): unknown;
  destroy(instance: unknown): void;
  getProperty(instance: unknown, name: string): unknown;
  setProperty(instance: unknown, name: string, value: unknown): boolean;
  connect(signal: unknown, fn: (args: unknown[]) => void): () => void;
  getService(name: string): StudioInstance;
  findService(name: string): StudioInstance | null;
  getServices(): StudioInstance[];
  getTagged(tag: string): StudioInstance[];
  getInstanceAddedSignal(tag: string): RBXScriptSignal;
  getInstanceRemovedSignal(tag: string): RBXScriptSignal;
  getPartBoundsInRadius(
    position: Vector3,
    radius: number,
    params?: OverlapParams
  ): StudioInstance[];
  getPartBoundsInBox(
    cframe: CFrame,
    size: Vector3,
    params?: OverlapParams
  ): StudioInstance[];
  getPartsInPart(part: StudioInstance, params?: OverlapParams): StudioInstance[];
  getDataStore(name: string, scope?: string): StudioDataStore;
  getOrderedDataStore(name: string, scope?: string): StudioOrderedDataStore;
  raycast(
    origin: Vector3,
    direction: Vector3,
    params?: RaycastParams
  ): { Instance: StudioInstance; Position: Vector3; Normal: Vector3; Distance: number } | null;
  getInstancesWhichIsA(className: string): StudioInstance[];
  getEnumItem(enumName: string, item: string): EnumItemValue | null;
  getEnumItems(enumName: string): EnumItemValue[];
  getStats(): { instances: number; services: number; classes: number };
  loadExplorerTree(tree: ExplorerTreeInput): { loaded: number; skipped: number; rootIds: number[] };
  // Extended runtime surface for Studio UI / Viewport / Integrator
  readonly game: StudioInstance;
  readonly dataModel: StudioInstance;
  readonly Enums: Record<string, Record<string, EnumItemValue>>;
  isA(instance: unknown, className: string): boolean;
  getClass(className: string): ClassDef | null;
  getInheritanceChain(className: string): string[];
  getSubclasses(className: string): string[];
  getProperties(className: string): PropertyDef[];
  getEvents(className: string): EventDef[];
  getFunctions(className: string): FunctionDef[];
  getLastError(): string | null;
  serializeInstance(instance: unknown, recursive?: boolean): Record<string, unknown> | null;
  deserializeInstance(
    snapshot: Record<string, unknown>,
    parent?: unknown
  ): StudioInstance | null;
  readonly datatypes: typeof STUDIO_DATATYPES;
  readonly backend: StudioBackendClient;
}

// ============================================================================
// Standard services & core Explorer tree roots
// ============================================================================

export const CORE_EXPLORER_SERVICES: readonly string[] = [
  'Workspace',
  'Players',
  'Lighting',
  'ReplicatedStorage',
  'ServerScriptService',
  'ServerStorage',
  'StarterGui',
  'StarterPack',
  'StarterPlayer',
  'SoundService',
  'Teams',
];

export const STANDARD_SERVICES: readonly string[] = [
  'Players',
  'Workspace',
  'ReplicatedStorage',
  'ServerStorage',
  'ServerScriptService',
  'StarterGui',
  'StarterPack',
  'StarterPlayer',
  'Lighting',
  'SoundService',
  'Teams',
  'TweenService',
  'RunService',
  'UserInputService',
  'Selection',
  'ContextActionService',
  'GuiService',
  'Debris',
  'CollectionService',
  'MarketplaceService',
  'HttpService',
  'PluginManager',
  'TextService',
  'InsertService',
  'Tool',
  'Camera',
  'ContentProvider',
  'AssetService',
  'Chat',
  'PhysicsService',
  'ProximityPromptService',
  'TeleportService',
  'PathfindingService',
  'RemoteEvent',
  'RemoteFunction',
  'Folder',
  'Configuration',
  'Settings',
  'StudioService',
  'MaterialService',
  'TextChatService',
  'VoiceChatService',
  'DataStoreService',
  'LocalizationService',
  'ReplicatedFirst',
  'TestService',
  'BadgeService',
];

// ============================================================================
// Value types & math (erasable TypeScript syntax for native Node --test)
// ============================================================================

export class Vector3 {
  readonly __rbxType = 'Vector3';
  readonly x: number;
  readonly y: number;
  readonly z: number;

  constructor(x = 0, y = 0, z = 0) {
    this.x = Number(x) || 0;
    this.y = Number(y) || 0;
    this.z = Number(z) || 0;
  }

  get X(): number {
    return this.x;
  }
  get Y(): number {
    return this.y;
  }
  get Z(): number {
    return this.z;
  }
  get Magnitude(): number {
    return Math.sqrt(this.x * this.x + this.y * this.y + this.z * this.z);
  }
  get Unit(): Vector3 {
    const m = this.Magnitude;
    if (m === 0) return new Vector3(0, 0, 0);
    return new Vector3(this.x / m, this.y / m, this.z / m);
  }

  add(o: Vector3): Vector3 {
    return new Vector3(this.x + o.x, this.y + o.y, this.z + o.z);
  }
  sub(o: Vector3): Vector3 {
    return new Vector3(this.x - o.x, this.y - o.y, this.z - o.z);
  }
  mul(o: Vector3 | number): Vector3 {
    if (typeof o === 'number') return new Vector3(this.x * o, this.y * o, this.z * o);
    return new Vector3(this.x * o.x, this.y * o.y, this.z * o.z);
  }
  div(o: Vector3 | number): Vector3 {
    if (typeof o === 'number') return new Vector3(this.x / o, this.y / o, this.z / o);
    return new Vector3(this.x / o.x, this.y / o.y, this.z / o.z);
  }
  neg(): Vector3 {
    return new Vector3(-this.x, -this.y, -this.z);
  }
  Dot(o: Vector3): number {
    return this.x * o.x + this.y * o.y + this.z * o.z;
  }
  Cross(o: Vector3): Vector3 {
    return new Vector3(
      this.y * o.z - this.z * o.y,
      this.z * o.x - this.x * o.z,
      this.x * o.y - this.y * o.x
    );
  }
  Lerp(goal: Vector3, alpha: number): Vector3 {
    return new Vector3(
      this.x + (goal.x - this.x) * alpha,
      this.y + (goal.y - this.y) * alpha,
      this.z + (goal.z - this.z) * alpha
    );
  }
  Abs(): Vector3 {
    return new Vector3(Math.abs(this.x), Math.abs(this.y), Math.abs(this.z));
  }
  Floor(): Vector3 {
    return new Vector3(Math.floor(this.x), Math.floor(this.y), Math.floor(this.z));
  }
  Ceil(): Vector3 {
    return new Vector3(Math.ceil(this.x), Math.ceil(this.y), Math.ceil(this.z));
  }
  FuzzyEq(o: Vector3, epsilon = 1e-5): boolean {
    return (
      Math.abs(this.x - o.x) <= epsilon &&
      Math.abs(this.y - o.y) <= epsilon &&
      Math.abs(this.z - o.z) <= epsilon
    );
  }
  Min(o: Vector3): Vector3 {
    return new Vector3(Math.min(this.x, o.x), Math.min(this.y, o.y), Math.min(this.z, o.z));
  }
  Max(o: Vector3): Vector3 {
    return new Vector3(Math.max(this.x, o.x), Math.max(this.y, o.y), Math.max(this.z, o.z));
  }
  Sign(): Vector3 {
    return new Vector3(Math.sign(this.x), Math.sign(this.y), Math.sign(this.z));
  }
  Angle(other: Vector3, axis?: Vector3): number {
    const m1 = this.Magnitude;
    const m2 = other.Magnitude;
    if (m1 === 0 || m2 === 0) return 0;
    const cosTheta = Math.max(-1, Math.min(1, this.Dot(other) / (m1 * m2)));
    const angle = Math.acos(cosTheta);
    if (axis) {
      const cross = this.Cross(other);
      return cross.Dot(axis) < 0 ? -angle : angle;
    }
    return angle;
  }
  toString(): string {
    return `${this.x}, ${this.y}, ${this.z}`;
  }

  static new(x = 0, y = 0, z = 0): Vector3 {
    return new Vector3(x, y, z);
  }
  static FromNormalId(normal: string | number | EnumItemValue): Vector3 {
    const key = normal instanceof EnumItemValue ? normal.Name : normal;
    switch (key) {
      case 'Right':
      case 0:
        return Vector3.xAxis;
      case 'Top':
      case 1:
        return Vector3.yAxis;
      case 'Back':
      case 2:
        return Vector3.zAxis;
      case 'Left':
      case 3:
        return new Vector3(-1, 0, 0);
      case 'Bottom':
      case 4:
        return new Vector3(0, -1, 0);
      case 'Front':
      case 5:
        return new Vector3(0, 0, -1);
      default:
        return Vector3.zero;
    }
  }
  static FromAxis(axis: string | number | EnumItemValue): Vector3 {
    const key = axis instanceof EnumItemValue ? axis.Name : axis;
    switch (key) {
      case 'X':
      case 0:
        return Vector3.xAxis;
      case 'Y':
      case 1:
        return Vector3.yAxis;
      case 'Z':
      case 2:
        return Vector3.zAxis;
      default:
        return Vector3.zero;
    }
  }
  static readonly zero = new Vector3(0, 0, 0);
  static readonly one = new Vector3(1, 1, 1);
  static readonly xAxis = new Vector3(1, 0, 0);
  static readonly yAxis = new Vector3(0, 1, 0);
  static readonly zAxis = new Vector3(0, 0, 1);
}

export class Vector2 {
  readonly __rbxType = 'Vector2';
  readonly x: number;
  readonly y: number;

  constructor(x = 0, y = 0) {
    this.x = Number(x) || 0;
    this.y = Number(y) || 0;
  }

  get X(): number {
    return this.x;
  }
  get Y(): number {
    return this.y;
  }
  get Magnitude(): number {
    return Math.sqrt(this.x * this.x + this.y * this.y);
  }
  get Unit(): Vector2 {
    const m = this.Magnitude;
    if (m === 0) return new Vector2(0, 0);
    return new Vector2(this.x / m, this.y / m);
  }

  add(o: Vector2): Vector2 {
    return new Vector2(this.x + o.x, this.y + o.y);
  }
  sub(o: Vector2): Vector2 {
    return new Vector2(this.x - o.x, this.y - o.y);
  }
  mul(o: Vector2 | number): Vector2 {
    if (typeof o === 'number') return new Vector2(this.x * o, this.y * o);
    return new Vector2(this.x * o.x, this.y * o.y);
  }
  div(o: Vector2 | number): Vector2 {
    if (typeof o === 'number') return new Vector2(this.x / o, this.y / o);
    return new Vector2(this.x / o.x, this.y / o.y);
  }
  Dot(o: Vector2): number {
    return this.x * o.x + this.y * o.y;
  }
  Cross(o: Vector2): number {
    return this.x * o.y - this.y * o.x;
  }
  Lerp(goal: Vector2, alpha: number): Vector2 {
    return new Vector2(this.x + (goal.x - this.x) * alpha, this.y + (goal.y - this.y) * alpha);
  }
  Abs(): Vector2 {
    return new Vector2(Math.abs(this.x), Math.abs(this.y));
  }
  Floor(): Vector2 {
    return new Vector2(Math.floor(this.x), Math.floor(this.y));
  }
  Ceil(): Vector2 {
    return new Vector2(Math.ceil(this.x), Math.ceil(this.y));
  }
  Min(o: Vector2): Vector2 {
    return new Vector2(Math.min(this.x, o.x), Math.min(this.y, o.y));
  }
  Max(o: Vector2): Vector2 {
    return new Vector2(Math.max(this.x, o.x), Math.max(this.y, o.y));
  }
  FuzzyEq(o: Vector2, epsilon = 1e-5): boolean {
    return Math.abs(this.x - o.x) <= epsilon && Math.abs(this.y - o.y) <= epsilon;
  }
  Sign(): Vector2 {
    return new Vector2(Math.sign(this.x), Math.sign(this.y));
  }
  Angle(other: Vector2, isSigned = false): number {
    const m1 = this.Magnitude;
    const m2 = other.Magnitude;
    if (m1 === 0 || m2 === 0) return 0;
    const cosTheta = Math.max(-1, Math.min(1, this.Dot(other) / (m1 * m2)));
    const angle = Math.acos(cosTheta);
    if (isSigned && this.Cross(other) < 0) return -angle;
    return angle;
  }
  toString(): string {
    return `${this.x}, ${this.y}`;
  }

  static new(x = 0, y = 0): Vector2 {
    return new Vector2(x, y);
  }
  static readonly zero = new Vector2(0, 0);
  static readonly one = new Vector2(1, 1);
  static readonly xAxis = new Vector2(1, 0);
  static readonly yAxis = new Vector2(0, 1);
}

export class Vector3int16 {
  readonly __rbxType = 'Vector3int16';
  readonly x: number;
  readonly y: number;
  readonly z: number;

  constructor(x = 0, y = 0, z = 0) {
    this.x = clampInt16(x);
    this.y = clampInt16(y);
    this.z = clampInt16(z);
  }

  get X(): number {
    return this.x;
  }
  get Y(): number {
    return this.y;
  }
  get Z(): number {
    return this.z;
  }
  add(o: Vector3int16): Vector3int16 {
    return new Vector3int16(this.x + o.x, this.y + o.y, this.z + o.z);
  }
  sub(o: Vector3int16): Vector3int16 {
    return new Vector3int16(this.x - o.x, this.y - o.y, this.z - o.z);
  }
  mul(o: Vector3int16 | number): Vector3int16 {
    if (typeof o === 'number') return new Vector3int16(this.x * o, this.y * o, this.z * o);
    return new Vector3int16(this.x * o.x, this.y * o.y, this.z * o.z);
  }
  div(o: Vector3int16 | number): Vector3int16 {
    if (typeof o === 'number') return new Vector3int16(this.x / o, this.y / o, this.z / o);
    return new Vector3int16(this.x / o.x, this.y / o.y, this.z / o.z);
  }
  toString(): string {
    return `${this.x}, ${this.y}, ${this.z}`;
  }
  static new(x = 0, y = 0, z = 0): Vector3int16 {
    return new Vector3int16(x, y, z);
  }
}

export class Vector2int16 {
  readonly __rbxType = 'Vector2int16';
  readonly x: number;
  readonly y: number;

  constructor(x = 0, y = 0) {
    this.x = clampInt16(x);
    this.y = clampInt16(y);
  }

  get X(): number {
    return this.x;
  }
  get Y(): number {
    return this.y;
  }
  add(o: Vector2int16): Vector2int16 {
    return new Vector2int16(this.x + o.x, this.y + o.y);
  }
  sub(o: Vector2int16): Vector2int16 {
    return new Vector2int16(this.x - o.x, this.y - o.y);
  }
  mul(o: Vector2int16 | number): Vector2int16 {
    if (typeof o === 'number') return new Vector2int16(this.x * o, this.y * o);
    return new Vector2int16(this.x * o.x, this.y * o.y);
  }
  div(o: Vector2int16 | number): Vector2int16 {
    if (typeof o === 'number') return new Vector2int16(this.x / o, this.y / o);
    return new Vector2int16(this.x / o.x, this.y / o.y);
  }
  toString(): string {
    return `${this.x}, ${this.y}`;
  }
  static new(x = 0, y = 0): Vector2int16 {
    return new Vector2int16(x, y);
  }
}

function clampInt16(v: number): number {
  const n = Math.trunc(Number(v) || 0);
  return Math.max(-32768, Math.min(32767, n));
}

export class CFrame {
  readonly __rbxType = 'CFrame';
  readonly x: number;
  readonly y: number;
  readonly z: number;
  readonly r00: number;
  readonly r01: number;
  readonly r02: number;
  readonly r10: number;
  readonly r11: number;
  readonly r12: number;
  readonly r20: number;
  readonly r21: number;
  readonly r22: number;

  constructor(
    x = 0,
    y = 0,
    z = 0,
    r00 = 1,
    r01 = 0,
    r02 = 0,
    r10 = 0,
    r11 = 1,
    r12 = 0,
    r20 = 0,
    r21 = 0,
    r22 = 1
  ) {
    this.x = Number(x) || 0;
    this.y = Number(y) || 0;
    this.z = Number(z) || 0;
    this.r00 = Number(r00);
    this.r01 = Number(r01);
    this.r02 = Number(r02);
    this.r10 = Number(r10);
    this.r11 = Number(r11);
    this.r12 = Number(r12);
    this.r20 = Number(r20);
    this.r21 = Number(r21);
    this.r22 = Number(r22);
  }

  get X(): number {
    return this.x;
  }
  get Y(): number {
    return this.y;
  }
  get Z(): number {
    return this.z;
  }
  get Position(): Vector3 {
    return new Vector3(this.x, this.y, this.z);
  }
  get RightVector(): Vector3 {
    return new Vector3(this.r00, this.r10, this.r20);
  }
  get UpVector(): Vector3 {
    return new Vector3(this.r01, this.r11, this.r21);
  }
  get LookVector(): Vector3 {
    return new Vector3(-this.r02, -this.r12, -this.r22);
  }
  get XVector(): Vector3 {
    return this.RightVector;
  }
  get YVector(): Vector3 {
    return this.UpVector;
  }
  get ZVector(): Vector3 {
    return new Vector3(this.r02, this.r12, this.r22);
  }
  get Rotation(): CFrame {
    return new CFrame(
      0,
      0,
      0,
      this.r00,
      this.r01,
      this.r02,
      this.r10,
      this.r11,
      this.r12,
      this.r20,
      this.r21,
      this.r22
    );
  }

  GetComponents(): [
    number,
    number,
    number,
    number,
    number,
    number,
    number,
    number,
    number,
    number,
    number,
    number,
  ] {
    return [
      this.x,
      this.y,
      this.z,
      this.r00,
      this.r01,
      this.r02,
      this.r10,
      this.r11,
      this.r12,
      this.r20,
      this.r21,
      this.r22,
    ];
  }

  components(): number[] {
    return this.GetComponents();
  }

  Inverse(): CFrame {
    // Transpose of orthonormal 3x3 rotation matrix
    const r00 = this.r00;
    const r01 = this.r10;
    const r02 = this.r20;
    const r10 = this.r01;
    const r11 = this.r11;
    const r12 = this.r21;
    const r20 = this.r02;
    const r21 = this.r12;
    const r22 = this.r22;
    const nx = -(r00 * this.x + r01 * this.y + r02 * this.z);
    const ny = -(r10 * this.x + r11 * this.y + r12 * this.z);
    const nz = -(r20 * this.x + r21 * this.y + r22 * this.z);
    return new CFrame(nx, ny, nz, r00, r01, r02, r10, r11, r12, r20, r21, r22);
  }

  ToWorldSpace(cf: CFrame): CFrame {
    const nx = this.r00 * cf.x + this.r01 * cf.y + this.r02 * cf.z + this.x;
    const ny = this.r10 * cf.x + this.r11 * cf.y + this.r12 * cf.z + this.y;
    const nz = this.r20 * cf.x + this.r21 * cf.y + this.r22 * cf.z + this.z;
    return new CFrame(
      nx,
      ny,
      nz,
      this.r00 * cf.r00 + this.r01 * cf.r10 + this.r02 * cf.r20,
      this.r00 * cf.r01 + this.r01 * cf.r11 + this.r02 * cf.r21,
      this.r00 * cf.r02 + this.r01 * cf.r12 + this.r02 * cf.r22,
      this.r10 * cf.r00 + this.r11 * cf.r10 + this.r12 * cf.r20,
      this.r10 * cf.r01 + this.r11 * cf.r11 + this.r12 * cf.r21,
      this.r10 * cf.r02 + this.r11 * cf.r12 + this.r12 * cf.r22,
      this.r20 * cf.r00 + this.r21 * cf.r10 + this.r22 * cf.r20,
      this.r20 * cf.r01 + this.r21 * cf.r11 + this.r22 * cf.r21,
      this.r20 * cf.r02 + this.r21 * cf.r12 + this.r22 * cf.r22
    );
  }

  ToObjectSpace(cf: CFrame): CFrame {
    return this.Inverse().ToWorldSpace(cf);
  }

  PointToWorldSpace(v: Vector3): Vector3 {
    return new Vector3(
      this.r00 * v.x + this.r01 * v.y + this.r02 * v.z + this.x,
      this.r10 * v.x + this.r11 * v.y + this.r12 * v.z + this.y,
      this.r20 * v.x + this.r21 * v.y + this.r22 * v.z + this.z
    );
  }

  PointToObjectSpace(v: Vector3): Vector3 {
    return this.Inverse().PointToWorldSpace(v);
  }

  VectorToWorldSpace(v: Vector3): Vector3 {
    return new Vector3(
      this.r00 * v.x + this.r01 * v.y + this.r02 * v.z,
      this.r10 * v.x + this.r11 * v.y + this.r12 * v.z,
      this.r20 * v.x + this.r21 * v.y + this.r22 * v.z
    );
  }

  VectorToObjectSpace(v: Vector3): Vector3 {
    return this.Inverse().VectorToWorldSpace(v);
  }

  mul(other: CFrame | Vector3): CFrame | Vector3 {
    if (other instanceof Vector3) return this.PointToWorldSpace(other);
    return this.ToWorldSpace(other);
  }

  add(v: Vector3): CFrame {
    return new CFrame(
      this.x + v.x,
      this.y + v.y,
      this.z + v.z,
      this.r00,
      this.r01,
      this.r02,
      this.r10,
      this.r11,
      this.r12,
      this.r20,
      this.r21,
      this.r22
    );
  }

  sub(v: Vector3): CFrame {
    return new CFrame(
      this.x - v.x,
      this.y - v.y,
      this.z - v.z,
      this.r00,
      this.r01,
      this.r02,
      this.r10,
      this.r11,
      this.r12,
      this.r20,
      this.r21,
      this.r22
    );
  }

  ToEulerAnglesXYZ(): [number, number, number] {
    const sy = Math.max(-1, Math.min(1, this.r02));
    const ry = Math.asin(sy);
    if (Math.abs(sy) < 0.999999) {
      const rx = Math.atan2(-this.r12, this.r22);
      const rz = Math.atan2(-this.r01, this.r00);
      return [rx, ry, rz];
    }
    const rx = Math.atan2(this.r21, this.r11);
    return [rx, ry, 0];
  }

  ToEulerAnglesYXZ(): [number, number, number] {
    const sx = Math.max(-1, Math.min(1, -this.r12));
    const rx = Math.asin(sx);
    if (Math.abs(sx) < 0.999999) {
      const ry = Math.atan2(this.r02, this.r22);
      const rz = Math.atan2(this.r10, this.r11);
      return [rx, ry, rz];
    }
    const ry = Math.atan2(-this.r20, this.r00);
    return [rx, ry, 0];
  }

  ToOrientation(): [number, number, number] {
    return this.ToEulerAnglesYXZ();
  }

  ToAxisAngle(): [Vector3, number] {
    const trace = this.r00 + this.r11 + this.r22;
    const cosAngle = Math.max(-1, Math.min(1, (trace - 1) * 0.5));
    const angle = Math.acos(cosAngle);
    if (angle < 1e-6) return [Vector3.xAxis, 0];
    const denom = 2 * Math.sin(angle);
    if (Math.abs(denom) < 1e-6) {
      // 180-degree rotation: pick largest diagonal term and recover off-diagonal signs
      if (this.r00 >= this.r11 && this.r00 >= this.r22) {
        const x = Math.sqrt(Math.max(0, (this.r00 + 1) * 0.5));
        const inv2x = x > 1e-6 ? 0.5 / x : 0;
        return [new Vector3(x, this.r01 * inv2x, this.r02 * inv2x).Unit, angle];
      }
      if (this.r11 >= this.r22) {
        const y = Math.sqrt(Math.max(0, (this.r11 + 1) * 0.5));
        const inv2y = y > 1e-6 ? 0.5 / y : 0;
        return [new Vector3(this.r01 * inv2y, y, this.r12 * inv2y).Unit, angle];
      }
      const z = Math.sqrt(Math.max(0, (this.r22 + 1) * 0.5));
      const inv2z = z > 1e-6 ? 0.5 / z : 0;
      return [new Vector3(this.r02 * inv2z, this.r12 * inv2z, z).Unit, angle];
    }
    return [
      new Vector3(
        (this.r21 - this.r12) / denom,
        (this.r02 - this.r20) / denom,
        (this.r10 - this.r01) / denom
      ).Unit,
      angle,
    ];
  }

  Lerp(goal: CFrame, alpha: number): CFrame {
    const pos = this.Position.Lerp(goal.Position, alpha);
    const rel = this.Rotation.Inverse().ToWorldSpace(goal.Rotation);
    const [axis, angle] = rel.ToAxisAngle();
    const rot = this.Rotation.ToWorldSpace(CFrame.fromAxisAngle(axis, angle * alpha));
    return new CFrame(
      pos.x,
      pos.y,
      pos.z,
      rot.r00,
      rot.r01,
      rot.r02,
      rot.r10,
      rot.r11,
      rot.r12,
      rot.r20,
      rot.r21,
      rot.r22
    );
  }

  Orthonormalize(): CFrame {
    const xAxis = this.RightVector.Unit;
    const zAxis = xAxis.Cross(this.UpVector).Unit;
    const yAxis = zAxis.Cross(xAxis).Unit;
    return CFrame.fromMatrix(this.Position, xAxis, yAxis, zAxis);
  }

  FuzzyEq(other: CFrame, epsilon = 1e-5): boolean {
    return (
      Math.abs(this.x - other.x) <= epsilon &&
      Math.abs(this.y - other.y) <= epsilon &&
      Math.abs(this.z - other.z) <= epsilon &&
      Math.abs(this.r00 - other.r00) <= epsilon &&
      Math.abs(this.r01 - other.r01) <= epsilon &&
      Math.abs(this.r02 - other.r02) <= epsilon &&
      Math.abs(this.r10 - other.r10) <= epsilon &&
      Math.abs(this.r11 - other.r11) <= epsilon &&
      Math.abs(this.r12 - other.r12) <= epsilon &&
      Math.abs(this.r20 - other.r20) <= epsilon &&
      Math.abs(this.r21 - other.r21) <= epsilon &&
      Math.abs(this.r22 - other.r22) <= epsilon
    );
  }

  toString(): string {
    return this.GetComponents().join(', ');
  }

  static readonly identity = new CFrame();

  static fromMatrix(pos: Vector3, vX: Vector3, vY: Vector3, vZ?: Vector3): CFrame {
    let z = vZ;
    if (!z) {
      const cross = vX.Cross(vY);
      z = cross.Magnitude > 1e-6 ? cross.Unit : Vector3.zAxis;
    }
    return new CFrame(pos.x, pos.y, pos.z, vX.x, vY.x, z.x, vX.y, vY.y, z.y, vX.z, vY.z, z.z);
  }

  static FromMatrix(pos: Vector3, vX: Vector3, vY: Vector3, vZ?: Vector3): CFrame {
    return CFrame.fromMatrix(pos, vX, vY, vZ);
  }

  static lookAt(at: Vector3, lookAtPos: Vector3, up: Vector3 = Vector3.yAxis): CFrame {
    const diff = lookAtPos.sub(at);
    if (diff.Magnitude < 1e-6) return new CFrame(at.x, at.y, at.z);
    const back = at.sub(lookAtPos).Unit;
    let right = up.Cross(back);
    if (right.Magnitude < 1e-6) {
      const altUp = Math.abs(back.y) < 0.99 ? Vector3.yAxis : Vector3.zAxis;
      right = altUp.Cross(back);
    }
    right = right.Unit;
    const trueUp = back.Cross(right).Unit;
    return CFrame.fromMatrix(at, right, trueUp, back);
  }

  static LookAt(at: Vector3, lookAtPos: Vector3, up: Vector3 = Vector3.yAxis): CFrame {
    return CFrame.lookAt(at, lookAtPos, up);
  }

  static fromEulerAnglesXYZ(rx: number, ry: number, rz: number): CFrame {
    const cx = Math.cos(rx);
    const sx = Math.sin(rx);
    const cy = Math.cos(ry);
    const sy = Math.sin(ry);
    const cz = Math.cos(rz);
    const sz = Math.sin(rz);
    return new CFrame(
      0,
      0,
      0,
      cy * cz,
      -cy * sz,
      sy,
      sx * sy * cz + cx * sz,
      -sx * sy * sz + cx * cz,
      -sx * cy,
      -cx * sy * cz + sx * sz,
      cx * sy * sz + sx * cz,
      cx * cy
    );
  }

  static Angles(rx: number, ry: number, rz: number): CFrame {
    return CFrame.fromEulerAnglesXYZ(rx, ry, rz);
  }

  static fromEulerAnglesYXZ(rx: number, ry: number, rz: number): CFrame {
    const cx = Math.cos(rx);
    const sx = Math.sin(rx);
    const cy = Math.cos(ry);
    const sy = Math.sin(ry);
    const cz = Math.cos(rz);
    const sz = Math.sin(rz);
    return new CFrame(
      0,
      0,
      0,
      cy * cz + sy * sx * sz,
      -cy * sz + sy * sx * cz,
      sy * cx,
      cx * sz,
      cx * cz,
      -sx,
      -sy * cz + cy * sx * sz,
      sy * sz + cy * sx * cz,
      cy * cx
    );
  }

  static fromOrientation(rx: number, ry: number, rz: number): CFrame {
    return CFrame.fromEulerAnglesYXZ(rx, ry, rz);
  }

  static FromEulerAnglesXYZ(rx: number, ry: number, rz: number): CFrame {
    return CFrame.fromEulerAnglesXYZ(rx, ry, rz);
  }

  static FromEulerAnglesYXZ(rx: number, ry: number, rz: number): CFrame {
    return CFrame.fromEulerAnglesYXZ(rx, ry, rz);
  }

  static FromOrientation(rx: number, ry: number, rz: number): CFrame {
    return CFrame.fromOrientation(rx, ry, rz);
  }

  static FromAxisAngle(axis: Vector3, angle: number): CFrame {
    return CFrame.fromAxisAngle(axis, angle);
  }

  static fromAxisAngle(axis: Vector3, angle: number): CFrame {
    const u = axis.Unit;
    const c = Math.cos(angle);
    const s = Math.sin(angle);
    const t = 1 - c;
    return new CFrame(
      0,
      0,
      0,
      t * u.x * u.x + c,
      t * u.x * u.y - s * u.z,
      t * u.x * u.z + s * u.y,
      t * u.x * u.y + s * u.z,
      t * u.y * u.y + c,
      t * u.y * u.z - s * u.x,
      t * u.x * u.z - s * u.y,
      t * u.y * u.z + s * u.x,
      t * u.z * u.z + c
    );
  }

  static new(...args: unknown[]): CFrame {
    if (args.length === 0) return CFrame.identity;
    if (args.length === 1 && args[0] instanceof Vector3) {
      const v = args[0];
      return new CFrame(v.x, v.y, v.z);
    }
    if (args.length === 2 && args[0] instanceof Vector3 && args[1] instanceof Vector3) {
      return CFrame.lookAt(args[0], args[1]);
    }
    if (args.length === 3) {
      return new CFrame(Number(args[0]), Number(args[1]), Number(args[2]));
    }
    if (args.length === 7) {
      const [px, py, pz, qx, qy, qz, qw] = args.map(Number);
      const len = Math.sqrt(qx * qx + qy * qy + qz * qz + qw * qw) || 1;
      const x = qx / len;
      const y = qy / len;
      const z = qz / len;
      const w = qw / len;
      return new CFrame(
        px,
        py,
        pz,
        1 - 2 * (y * y + z * z),
        2 * (x * y - z * w),
        2 * (x * z + y * w),
        2 * (x * y + z * w),
        1 - 2 * (x * x + z * z),
        2 * (y * z - x * w),
        2 * (x * z - y * w),
        2 * (y * z + x * w),
        1 - 2 * (x * x + y * y)
      );
    }
    if (args.length === 12) {
      const n = args.map(Number);
      return new CFrame(n[0], n[1], n[2], n[3], n[4], n[5], n[6], n[7], n[8], n[9], n[10], n[11]);
    }
    return CFrame.identity;
  }
}

export class Color3 {
  readonly __rbxType = 'Color3';
  readonly r: number;
  readonly g: number;
  readonly b: number;

  constructor(r = 0, g = 0, b = 0) {
    this.r = Number(r) || 0;
    this.g = Number(g) || 0;
    this.b = Number(b) || 0;
  }

  get R(): number {
    return this.r;
  }
  get G(): number {
    return this.g;
  }
  get B(): number {
    return this.b;
  }

  Lerp(goal: Color3, alpha: number): Color3 {
    return new Color3(
      this.r + (goal.r - this.r) * alpha,
      this.g + (goal.g - this.g) * alpha,
      this.b + (goal.b - this.b) * alpha
    );
  }

  ToHSV(): [number, number, number] {
    const max = Math.max(this.r, this.g, this.b);
    const min = Math.min(this.r, this.g, this.b);
    const d = max - min;
    let h = 0;
    const s = max === 0 ? 0 : d / max;
    const v = max;
    if (d !== 0) {
      if (max === this.r) h = ((this.g - this.b) / d + (this.g < this.b ? 6 : 0)) / 6;
      else if (max === this.g) h = ((this.b - this.r) / d + 2) / 6;
      else h = ((this.r - this.g) / d + 4) / 6;
    }
    return [h, s, v];
  }

  ToHex(): string {
    const toByte = (c: number) =>
      Math.max(0, Math.min(255, Math.round(c * 255)))
        .toString(16)
        .padStart(2, '0');
    return `${toByte(this.r)}${toByte(this.g)}${toByte(this.b)}`;
  }
  FuzzyEq(o: Color3, epsilon = 1e-4): boolean {
    return (
      Math.abs(this.r - o.r) <= epsilon &&
      Math.abs(this.g - o.g) <= epsilon &&
      Math.abs(this.b - o.b) <= epsilon
    );
  }
  toString(): string {
    return `${this.r}, ${this.g}, ${this.b}`;
  }

  static new(r = 0, g = 0, b = 0): Color3 {
    return new Color3(r, g, b);
  }
  static fromRGB(r = 0, g = 0, b = 0): Color3 {
    return new Color3(r / 255, g / 255, b / 255);
  }
  static fromHSV(h: number, s: number, v: number): Color3 {
    const i = Math.floor(h * 6);
    const f = h * 6 - i;
    const p = v * (1 - s);
    const q = v * (1 - f * s);
    const t = v * (1 - (1 - f) * s);
    switch (((i % 6) + 6) % 6) {
      case 0:
        return new Color3(v, t, p);
      case 1:
        return new Color3(q, v, p);
      case 2:
        return new Color3(p, v, t);
      case 3:
        return new Color3(p, q, v);
      case 4:
        return new Color3(t, p, v);
      default:
        return new Color3(v, p, q);
    }
  }
  static fromHex(hex: string): Color3 {
    const clean = String(hex ?? '').replace(/^#/, '').trim();
    if (clean.length === 3) {
      const r = (parseInt(clean[0] + clean[0], 16) || 0) / 255;
      const g = (parseInt(clean[1] + clean[1], 16) || 0) / 255;
      const b = (parseInt(clean[2] + clean[2], 16) || 0) / 255;
      return new Color3(r, g, b);
    }
    const r = (parseInt(clean.slice(0, 2), 16) || 0) / 255;
    const g = (parseInt(clean.slice(2, 4), 16) || 0) / 255;
    const b = (parseInt(clean.slice(4, 6), 16) || 0) / 255;
    return new Color3(r, g, b);
  }
  static FromRGB(r = 0, g = 0, b = 0): Color3 {
    return Color3.fromRGB(r, g, b);
  }
  static FromHSV(h: number, s: number, v: number): Color3 {
    return Color3.fromHSV(h, s, v);
  }
  static FromHex(hex: string): Color3 {
    return Color3.fromHex(hex);
  }
}

export class Color3uint8 {
  readonly __rbxType = 'Color3uint8';
  readonly r: number;
  readonly g: number;
  readonly b: number;

  constructor(r = 0, g = 0, b = 0) {
    this.r = Math.max(0, Math.min(255, Math.round(Number(r) || 0)));
    this.g = Math.max(0, Math.min(255, Math.round(Number(g) || 0)));
    this.b = Math.max(0, Math.min(255, Math.round(Number(b) || 0)));
  }

  toColor3(): Color3 {
    return Color3.fromRGB(this.r, this.g, this.b);
  }
  toString(): string {
    return `${this.r}, ${this.g}, ${this.b}`;
  }
  static fromColor3(c: Color3): Color3uint8 {
    return new Color3uint8(c.r * 255, c.g * 255, c.b * 255);
  }
}

export class UDim {
  readonly __rbxType = 'UDim';
  readonly Scale: number;
  readonly Offset: number;

  constructor(scale = 0, offset = 0) {
    this.Scale = Number(scale) || 0;
    this.Offset = Math.trunc(Number(offset) || 0);
  }
  add(o: UDim): UDim {
    return new UDim(this.Scale + o.Scale, this.Offset + o.Offset);
  }
  sub(o: UDim): UDim {
    return new UDim(this.Scale - o.Scale, this.Offset - o.Offset);
  }
  toString(): string {
    return `${this.Scale}, ${this.Offset}`;
  }
  static new(scale = 0, offset = 0): UDim {
    return new UDim(scale, offset);
  }
}

export class UDim2 {
  readonly __rbxType = 'UDim2';
  readonly X: UDim;
  readonly Y: UDim;

  constructor(xScale = 0, xOffset = 0, yScale = 0, yOffset = 0) {
    this.X = new UDim(xScale, xOffset);
    this.Y = new UDim(yScale, yOffset);
  }
  get Width(): UDim {
    return this.X;
  }
  get Height(): UDim {
    return this.Y;
  }
  add(o: UDim2): UDim2 {
    return new UDim2(
      this.X.Scale + o.X.Scale,
      this.X.Offset + o.X.Offset,
      this.Y.Scale + o.Y.Scale,
      this.Y.Offset + o.Y.Offset
    );
  }
  sub(o: UDim2): UDim2 {
    return new UDim2(
      this.X.Scale - o.X.Scale,
      this.X.Offset - o.X.Offset,
      this.Y.Scale - o.Y.Scale,
      this.Y.Offset - o.Y.Offset
    );
  }
  Lerp(goal: UDim2, alpha: number): UDim2 {
    return new UDim2(
      this.X.Scale + (goal.X.Scale - this.X.Scale) * alpha,
      this.X.Offset + (goal.X.Offset - this.X.Offset) * alpha,
      this.Y.Scale + (goal.Y.Scale - this.Y.Scale) * alpha,
      this.Y.Offset + (goal.Y.Offset - this.Y.Offset) * alpha
    );
  }
  toString(): string {
    return `{${this.X.Scale}, ${this.X.Offset}}, {${this.Y.Scale}, ${this.Y.Offset}}`;
  }
  static new(xScale = 0, xOffset = 0, yScale = 0, yOffset = 0): UDim2 {
    return new UDim2(xScale, xOffset, yScale, yOffset);
  }
  static fromScale(x: number, y: number): UDim2 {
    return new UDim2(x, 0, y, 0);
  }
  static fromOffset(x: number, y: number): UDim2 {
    return new UDim2(0, x, 0, y);
  }
  static readonly zero = new UDim2(0, 0, 0, 0);
}

const BRICK_COLORS: ReadonlyArray<[number, string, number, number, number]> = [
  [1, 'White', 242, 243, 243],
  [21, 'Bright red', 196, 40, 28],
  [23, 'Bright blue', 13, 105, 172],
  [24, 'Bright yellow', 245, 205, 48],
  [26, 'Black', 27, 42, 53],
  [28, 'Dark green', 40, 127, 71],
  [37, 'Bright green', 75, 151, 75],
  [104, 'Bright violet', 107, 50, 124],
  [106, 'Bright orange', 218, 133, 65],
  [107, 'Bright bluish green', 0, 143, 156],
  [102, 'Medium blue', 110, 153, 202],
  [151, 'Sand green', 120, 144, 130],
  [153, 'Sand red', 149, 121, 119],
  [135, 'Sand blue', 116, 134, 157],
  [18, 'Nougat', 204, 142, 105],
  [192, 'Reddish brown', 105, 64, 40],
  [194, 'Medium stone grey', 163, 162, 165],
  [199, 'Dark stone grey', 99, 95, 98],
  [208, 'Light stone grey', 229, 228, 223],
  [217, 'Brown', 124, 92, 70],
  [333, 'Gold', 239, 184, 56],
  [1001, 'Institutional white', 248, 248, 248],
  [1002, 'Mid gray', 205, 205, 205],
  [1003, 'Really black', 17, 17, 17],
  [1004, 'Really red', 255, 0, 0],
  [1005, 'Deep orange', 255, 176, 0],
  [1010, 'Really blue', 0, 0, 255],
  [1013, 'Cyan', 4, 175, 236],
  [1017, 'Neon orange', 213, 115, 61],
  [1019, 'Toothpaste', 0, 255, 255],
  [1020, 'Lime green', 0, 255, 0],
  [1031, 'Electric blue', 9, 137, 207],
  [1032, 'Hot pink', 255, 0, 191],
];

export class BrickColor {
  readonly __rbxType = 'BrickColor';
  readonly Number: number;
  readonly Name: string;
  readonly Color: Color3;

  constructor(value: number | string = 'Medium stone grey') {
    let found = BRICK_COLORS.find((c) => c[1] === value || c[0] === value);
    if (!found && typeof value === 'string') {
      const lower = value.toLowerCase();
      found = BRICK_COLORS.find((c) => c[1].toLowerCase() === lower);
    }
    if (!found) {
      found = BRICK_COLORS.find((c) => c[0] === 194)!;
    }
    this.Number = found[0];
    this.Name = found[1];
    this.Color = Color3.fromRGB(found[2], found[3], found[4]);
  }
  toString(): string {
    return this.Name;
  }
  static new(value: number | string = 'Medium stone grey'): BrickColor {
    return new BrickColor(value);
  }
  static White(): BrickColor {
    return new BrickColor(1);
  }
  static Gray(): BrickColor {
    return new BrickColor(194);
  }
  static DarkGray(): BrickColor {
    return new BrickColor(199);
  }
  static Black(): BrickColor {
    return new BrickColor(26);
  }
  static Red(): BrickColor {
    return new BrickColor(21);
  }
  static Yellow(): BrickColor {
    return new BrickColor(24);
  }
  static Green(): BrickColor {
    return new BrickColor(37);
  }
  static Blue(): BrickColor {
    return new BrickColor(23);
  }
  static random(): BrickColor {
    const idx = Math.floor(Math.random() * BRICK_COLORS.length);
    return new BrickColor(BRICK_COLORS[idx][0]);
  }
  static palette(index: number): BrickColor {
    const i = ((Math.trunc(Number(index) || 0) % BRICK_COLORS.length) + BRICK_COLORS.length) % BRICK_COLORS.length;
    return new BrickColor(BRICK_COLORS[i][0]);
  }
  static fromColor3(color: Color3): BrickColor {
    let best = BRICK_COLORS[0];
    let bestDist = Infinity;
    for (const entry of BRICK_COLORS) {
      const dr = entry[2] / 255 - color.r;
      const dg = entry[3] / 255 - color.g;
      const db = entry[4] / 255 - color.b;
      const d = dr * dr + dg * dg + db * db;
      if (d < bestDist) {
        bestDist = d;
        best = entry;
      }
    }
    return new BrickColor(best[0]);
  }
}

export class Ray {
  readonly __rbxType = 'Ray';
  readonly Origin: Vector3;
  readonly Direction: Vector3;

  constructor(origin: Vector3 = Vector3.zero, direction: Vector3 = Vector3.zero) {
    this.Origin = origin;
    this.Direction = direction;
  }
  get Unit(): Ray {
    return new Ray(this.Origin, this.Direction.Unit);
  }
  ClosestPoint(point: Vector3): Vector3 {
    const d = this.Direction;
    const magSq = d.Dot(d);
    if (magSq === 0) return this.Origin;
    const t = Math.max(0, point.sub(this.Origin).Dot(d) / magSq);
    return this.Origin.add(d.mul(t));
  }
  Distance(point: Vector3): number {
    return point.sub(this.ClosestPoint(point)).Magnitude;
  }
  toString(): string {
    return `{${this.Origin.toString()}}, {${this.Direction.toString()}}`;
  }
  static new(origin: Vector3 = Vector3.zero, direction: Vector3 = Vector3.zero): Ray {
    return new Ray(origin, direction);
  }
}

export class Rect {
  readonly __rbxType = 'Rect';
  readonly Min: Vector2;
  readonly Max: Vector2;

  constructor(minX = 0, minY = 0, maxX = 0, maxY = 0) {
    this.Min = new Vector2(minX, minY);
    this.Max = new Vector2(maxX, maxY);
  }
  get Width(): number {
    return this.Max.x - this.Min.x;
  }
  get Height(): number {
    return this.Max.y - this.Min.y;
  }
  get Center(): Vector2 {
    return new Vector2((this.Min.x + this.Max.x) * 0.5, (this.Min.y + this.Max.y) * 0.5);
  }
  Contains(point: Vector2): boolean {
    return (
      point.x >= this.Min.x &&
      point.x <= this.Max.x &&
      point.y >= this.Min.y &&
      point.y <= this.Max.y
    );
  }
  toString(): string {
    return `${this.Min.x}, ${this.Min.y}, ${this.Max.x}, ${this.Max.y}`;
  }
  static new(minX: number | Vector2 = 0, minY: number | Vector2 = 0, maxX = 0, maxY = 0): Rect {
    if (minX instanceof Vector2 && minY instanceof Vector2) {
      return new Rect(minX.x, minX.y, minY.x, minY.y);
    }
    return new Rect(Number(minX) || 0, Number(minY) || 0, maxX, maxY);
  }
  static readonly zero = new Rect(0, 0, 0, 0);
}

export class Region3 {
  readonly __rbxType = 'Region3';
  readonly CFrame: CFrame;
  readonly Size: Vector3;

  constructor(min: Vector3 = Vector3.zero, max: Vector3 = Vector3.zero) {
    const center = min.add(max).mul(0.5);
    this.CFrame = new CFrame(center.x, center.y, center.z);
    this.Size = max.sub(min).Abs();
  }
  ExpandToGrid(resolution = 4): Region3 {
    const res = Number.isFinite(resolution) && resolution > 0 ? resolution : 4;
    const half = this.Size.mul(0.5);
    const min = this.CFrame.Position.sub(half);
    const max = this.CFrame.Position.add(half);
    const snappedMin = new Vector3(
      Math.floor(min.x / res) * res,
      Math.floor(min.y / res) * res,
      Math.floor(min.z / res) * res
    );
    const snappedMax = new Vector3(
      Math.ceil(max.x / res) * res,
      Math.ceil(max.y / res) * res,
      Math.ceil(max.z / res) * res
    );
    return new Region3(snappedMin, snappedMax);
  }
  toString(): string {
    return `Region3(${this.CFrame.Position.toString()}; ${this.Size.toString()})`;
  }
  static new(min: Vector3 = Vector3.zero, max: Vector3 = Vector3.zero): Region3 {
    return new Region3(min, max);
  }
}

export class Region3int16 {
  readonly __rbxType = 'Region3int16';
  readonly Min: Vector3int16;
  readonly Max: Vector3int16;

  constructor(min: Vector3int16 = new Vector3int16(), max: Vector3int16 = new Vector3int16()) {
    this.Min = min;
    this.Max = max;
  }
  toString(): string {
    return `${this.Min.toString()}; ${this.Max.toString()}`;
  }
  static new(min: Vector3int16 = new Vector3int16(), max: Vector3int16 = new Vector3int16()): Region3int16 {
    return new Region3int16(min, max);
  }
}

export class NumberRange {
  readonly __rbxType = 'NumberRange';
  readonly Min: number;
  readonly Max: number;

  constructor(min = 0, max?: number) {
    const a = Number(min) || 0;
    const b = max === undefined ? a : Number(max) || 0;
    this.Min = Math.min(a, b);
    this.Max = Math.max(a, b);
  }
  toString(): string {
    return `${this.Min} ${this.Max}`;
  }
  static new(min = 0, max?: number): NumberRange {
    return new NumberRange(min, max);
  }
}

export interface NumberSequenceKeypoint {
  Time: number;
  Value: number;
  Envelope: number;
}

export class NumberSequence {
  readonly __rbxType = 'NumberSequence';
  readonly Keypoints: NumberSequenceKeypoint[];

  constructor(keypoints: NumberSequenceKeypoint[] = []) {
    this.Keypoints = keypoints.length
      ? keypoints
      : [
          { Time: 0, Value: 0, Envelope: 0 },
          { Time: 1, Value: 0, Envelope: 0 },
        ];
  }
  Eval(t: number): number {
    const kps = this.Keypoints;
    if (kps.length === 0) return 0;
    const clamped = Math.max(0, Math.min(1, Number(t) || 0));
    if (clamped <= kps[0].Time) return kps[0].Value;
    for (let i = 0; i + 1 < kps.length; i++) {
      const a = kps[i];
      const b = kps[i + 1];
      if (clamped <= b.Time) {
        const span = b.Time - a.Time;
        const alpha = span > 0 ? (clamped - a.Time) / span : 0;
        return a.Value + (b.Value - a.Value) * alpha;
      }
    }
    return kps[kps.length - 1].Value;
  }
  toString(): string {
    return this.Keypoints.map((k) => `${k.Time} ${k.Value} ${k.Envelope}`).join(' ');
  }
  static new(
    a: number | NumberSequenceKeypoint[] = 0,
    b?: number
  ): NumberSequence {
    if (Array.isArray(a)) return new NumberSequence(a);
    const v0 = Number(a) || 0;
    const v1 = b === undefined ? v0 : Number(b) || 0;
    return new NumberSequence([
      { Time: 0, Value: v0, Envelope: 0 },
      { Time: 1, Value: v1, Envelope: 0 },
    ]);
  }
}

export interface ColorSequenceKeypoint {
  Time: number;
  Value: Color3;
}

export class ColorSequence {
  readonly __rbxType = 'ColorSequence';
  readonly Keypoints: ColorSequenceKeypoint[];

  constructor(keypoints: ColorSequenceKeypoint[] = []) {
    this.Keypoints = keypoints.length
      ? keypoints
      : [
          { Time: 0, Value: new Color3(1, 1, 1) },
          { Time: 1, Value: new Color3(1, 1, 1) },
        ];
  }
  Eval(t: number): Color3 {
    const kps = this.Keypoints;
    if (kps.length === 0) return new Color3(1, 1, 1);
    const clamped = Math.max(0, Math.min(1, Number(t) || 0));
    if (clamped <= kps[0].Time) return kps[0].Value;
    for (let i = 0; i + 1 < kps.length; i++) {
      const a = kps[i];
      const b = kps[i + 1];
      if (clamped <= b.Time) {
        const span = b.Time - a.Time;
        const alpha = span > 0 ? (clamped - a.Time) / span : 0;
        return a.Value.Lerp(b.Value, alpha);
      }
    }
    return kps[kps.length - 1].Value;
  }
  toString(): string {
    return this.Keypoints.map((k) => `${k.Time} ${k.Value.r} ${k.Value.g} ${k.Value.b} 0`).join(' ');
  }
  static new(
    a: Color3 | ColorSequenceKeypoint[] = new Color3(1, 1, 1),
    b?: Color3
  ): ColorSequence {
    if (Array.isArray(a)) return new ColorSequence(a);
    const c0 = a instanceof Color3 ? a : new Color3(1, 1, 1);
    const c1 = b instanceof Color3 ? b : c0;
    return new ColorSequence([
      { Time: 0, Value: c0 },
      { Time: 1, Value: c1 },
    ]);
  }
}

export class Faces {
  readonly __rbxType = 'Faces';
  readonly Right: boolean;
  readonly Top: boolean;
  readonly Back: boolean;
  readonly Left: boolean;
  readonly Bottom: boolean;
  readonly Front: boolean;

  constructor(faces: string[] = []) {
    const s = new Set(faces.map((f) => f.trim()));
    this.Right = s.has('Right');
    this.Top = s.has('Top');
    this.Back = s.has('Back');
    this.Left = s.has('Left');
    this.Bottom = s.has('Bottom');
    this.Front = s.has('Front');
  }
  toString(): string {
    const out: string[] = [];
    if (this.Right) out.push('Right');
    if (this.Top) out.push('Top');
    if (this.Back) out.push('Back');
    if (this.Left) out.push('Left');
    if (this.Bottom) out.push('Bottom');
    if (this.Front) out.push('Front');
    return out.join(', ');
  }
  static new(...faces: Array<string | EnumItemValue>): Faces {
    return new Faces(faces.map((f) => (f instanceof EnumItemValue ? f.Name : String(f))));
  }
}

export class Axes {
  readonly __rbxType = 'Axes';
  readonly X: boolean;
  readonly Y: boolean;
  readonly Z: boolean;

  constructor(axes: string[] = []) {
    const s = new Set(axes.map((a) => a.trim()));
    this.X = s.has('X');
    this.Y = s.has('Y');
    this.Z = s.has('Z');
  }
  toString(): string {
    const out: string[] = [];
    if (this.X) out.push('X');
    if (this.Y) out.push('Y');
    if (this.Z) out.push('Z');
    return out.join(', ');
  }
  static new(...axes: Array<string | EnumItemValue>): Axes {
    return new Axes(axes.map((a) => (a instanceof EnumItemValue ? a.Name : String(a))));
  }
}

export class Font {
  readonly __rbxType = 'Font';
  readonly Family: string;
  readonly Weight: string;
  readonly Style: string;
  readonly Bold: boolean;

  constructor(
    family = 'rbxasset://fonts/families/SourceSansPro.json',
    weight = 'Regular',
    style = 'Normal'
  ) {
    this.Family = String(family || 'rbxasset://fonts/families/SourceSansPro.json');
    this.Weight = String(weight || 'Regular');
    this.Style = String(style || 'Normal');
    this.Bold =
      this.Weight === 'Bold' || this.Weight === 'ExtraBold' || this.Weight === 'Heavy';
  }
  toString(): string {
    return `Font { Family = ${this.Family}, Weight = ${this.Weight}, Style = ${this.Style} }`;
  }
  static new(family?: string, weight?: string, style?: string): Font {
    return new Font(family, weight, style);
  }
  static fromName(name: string, weight = 'Regular', style = 'Normal'): Font {
    return new Font(`rbxasset://fonts/families/${name}.json`, weight, style);
  }
  static fromId(id: number, weight = 'Regular', style = 'Normal'): Font {
    return new Font(`rbxassetid://${Math.trunc(id)}`, weight, style);
  }
  static fromEnum(fontEnum: string | EnumItemValue): Font {
    const name = fontEnum instanceof EnumItemValue ? fontEnum.Name : String(fontEnum);
    return Font.fromName(name);
  }
}

export class PhysicalProperties {
  readonly __rbxType = 'PhysicalProperties';
  readonly Density: number;
  readonly Friction: number;
  readonly Elasticity: number;
  readonly FrictionWeight: number;
  readonly ElasticityWeight: number;

  constructor(
    density = 0.7,
    friction = 0.3,
    elasticity = 0.5,
    frictionWeight = 1,
    elasticityWeight = 1
  ) {
    this.Density = Number(density);
    this.Friction = Number(friction);
    this.Elasticity = Number(elasticity);
    this.FrictionWeight = Number(frictionWeight);
    this.ElasticityWeight = Number(elasticityWeight);
  }
  toString(): string {
    return `${this.Density}, ${this.Friction}, ${this.Elasticity}, ${this.FrictionWeight}, ${this.ElasticityWeight}`;
  }
  static new(
    density = 0.7,
    friction = 0.3,
    elasticity = 0.5,
    frictionWeight = 1,
    elasticityWeight = 1
  ): PhysicalProperties {
    return new PhysicalProperties(density, friction, elasticity, frictionWeight, elasticityWeight);
  }
}

export class TweenInfo {
  readonly __rbxType = 'TweenInfo';
  readonly Time: number;
  readonly EasingStyle: string;
  readonly EasingDirection: string;
  readonly RepeatCount: number;
  readonly Reverses: boolean;
  readonly DelayTime: number;

  constructor(
    time = 1,
    easingStyle = 'Quad',
    easingDirection = 'Out',
    repeatCount = 0,
    reverses = false,
    delayTime = 0
  ) {
    this.Time = Number(time);
    this.EasingStyle = String(easingStyle);
    this.EasingDirection = String(easingDirection);
    this.RepeatCount = Math.trunc(Number(repeatCount) || 0);
    this.Reverses = Boolean(reverses);
    this.DelayTime = Number(delayTime) || 0;
  }
  toString(): string {
    return `TweenInfo(${this.Time}, ${this.EasingStyle}, ${this.EasingDirection}, ${this.RepeatCount}, ${this.Reverses}, ${this.DelayTime})`;
  }
  static new(
    time = 1,
    easingStyle = 'Quad',
    easingDirection = 'Out',
    repeatCount = 0,
    reverses = false,
    delayTime = 0
  ): TweenInfo {
    return new TweenInfo(time, easingStyle, easingDirection, repeatCount, reverses, delayTime);
  }
}

export class DateTime {
  readonly __rbxType = 'DateTime';
  readonly UnixTimestampMillis: number;

  constructor(unixTimestampMillis = Date.now()) {
    this.UnixTimestampMillis = Math.trunc(Number(unixTimestampMillis) || 0);
  }
  get UnixTimestamp(): number {
    return Math.floor(this.UnixTimestampMillis / 1000);
  }
  ToIsoDate(): string {
    return new Date(this.UnixTimestampMillis).toISOString();
  }
  ToUniversalTime(): {
    Year: number;
    Month: number;
    Day: number;
    Hour: number;
    Minute: number;
    Second: number;
    Millisecond: number;
  } {
    const d = new Date(this.UnixTimestampMillis);
    return {
      Year: d.getUTCFullYear(),
      Month: d.getUTCMonth() + 1,
      Day: d.getUTCDate(),
      Hour: d.getUTCHours(),
      Minute: d.getUTCMinutes(),
      Second: d.getUTCSeconds(),
      Millisecond: d.getUTCMilliseconds(),
    };
  }
  toString(): string {
    return this.ToIsoDate();
  }
  static now(): DateTime {
    return new DateTime(Date.now());
  }
  static fromUnixTimestamp(sec: number): DateTime {
    return new DateTime(sec * 1000);
  }
  static fromUnixTimestampMillis(ms: number): DateTime {
    return new DateTime(ms);
  }
  static fromIsoDate(iso: string): DateTime | null {
    const parsed = Date.parse(iso);
    return Number.isFinite(parsed) ? new DateTime(parsed) : null;
  }
}

export class RaycastParams {
  readonly __rbxType = 'RaycastParams';
  FilterDescendantsInstances: StudioInstance[];
  FilterType: string;
  IgnoreWater: boolean;
  CollisionGroup: string;
  RespectCanCollide: boolean;
  BruteForceAllSlow: boolean;

  constructor() {
    this.FilterDescendantsInstances = [];
    this.FilterType = 'Exclude';
    this.IgnoreWater = false;
    this.CollisionGroup = 'Default';
    this.RespectCanCollide = false;
    this.BruteForceAllSlow = false;
  }
  AddToFilter(instances: StudioInstance | StudioInstance[]): void {
    const list = Array.isArray(instances) ? instances : [instances];
    for (const item of list) {
      if (item && !this.FilterDescendantsInstances.includes(item)) {
        this.FilterDescendantsInstances.push(item);
      }
    }
  }
  static new(): RaycastParams {
    return new RaycastParams();
  }
}

export class OverlapParams {
  readonly __rbxType = 'OverlapParams';
  FilterDescendantsInstances: StudioInstance[];
  FilterType: string;
  MaxParts: number;
  CollisionGroup: string;
  RespectCanCollide: boolean;
  BruteForceAllSlow: boolean;

  constructor() {
    this.FilterDescendantsInstances = [];
    this.FilterType = 'Exclude';
    this.MaxParts = 0;
    this.CollisionGroup = 'Default';
    this.RespectCanCollide = false;
    this.BruteForceAllSlow = false;
  }
  AddToFilter(instances: StudioInstance | StudioInstance[]): void {
    const list = Array.isArray(instances) ? instances : [instances];
    for (const item of list) {
      if (item && !this.FilterDescendantsInstances.includes(item)) {
        this.FilterDescendantsInstances.push(item);
      }
    }
  }
  static new(): OverlapParams {
    return new OverlapParams();
  }
}

export class EnumItemValue {
  readonly __rbxType = 'EnumItem';
  readonly EnumType: string;
  readonly Name: string;
  readonly Value: number;

  constructor(enumType: string, name: string, value: number) {
    this.EnumType = enumType;
    this.Name = name;
    this.Value = value;
  }
  toString(): string {
    return `Enum.${this.EnumType}.${this.Name}`;
  }
}

export class Content {
  readonly __rbxType = 'Content';
  readonly SourceType: 'None' | 'Uri' | 'Object';
  readonly Uri: string | null;
  readonly Object: StudioInstance | null;

  constructor(
    sourceType: 'None' | 'Uri' | 'Object' = 'None',
    uri: string | null = null,
    object: StudioInstance | null = null
  ) {
    this.SourceType = sourceType;
    this.Uri = sourceType === 'Uri' ? String(uri ?? '') : null;
    this.Object = sourceType === 'Object' ? object : null;
  }
  toString(): string {
    if (this.SourceType === 'Uri') return this.Uri ?? '';
    if (this.SourceType === 'Object') return this.Object ? this.Object.Name : '';
    return '';
  }
  static readonly none = new Content('None', null, null);
  static fromUri(uri: string): Content {
    const s = String(uri ?? '');
    return s.length > 0 ? new Content('Uri', s, null) : Content.none;
  }
  static fromObject(obj: StudioInstance | null): Content {
    return obj ? new Content('Object', null, obj) : Content.none;
  }
}

// ============================================================================
// Events: RBXScriptSignal & RBXScriptConnection
// ============================================================================

export interface RBXScriptConnection {
  Connected: boolean;
  Disconnect(): void;
}

interface SignalListener {
  fn: (...args: unknown[]) => void;
  once: boolean;
  conn: RBXScriptConnection;
}

export class RBXScriptSignal {
  readonly __rbxType = 'RBXScriptSignal';
  readonly name: string;
  private listeners: SignalListener[] = [];

  constructor(name = 'Signal') {
    this.name = name;
  }

  Connect(fn: (...args: unknown[]) => void): RBXScriptConnection {
    const conn: RBXScriptConnection = {
      Connected: true,
      Disconnect: () => {
        if (!conn.Connected) return;
        conn.Connected = false;
        this.listeners = this.listeners.filter((l) => l.conn !== conn);
      },
    };
    this.listeners.push({ fn, once: false, conn });
    return conn;
  }

  Once(fn: (...args: unknown[]) => void): RBXScriptConnection {
    const conn: RBXScriptConnection = {
      Connected: true,
      Disconnect: () => {
        if (!conn.Connected) return;
        conn.Connected = false;
        this.listeners = this.listeners.filter((l) => l.conn !== conn);
      },
    };
    this.listeners.push({ fn, once: true, conn });
    return conn;
  }

  Wait(): Promise<unknown> {
    return new Promise((resolve) => {
      this.Once((...args: unknown[]) => {
        resolve(args.length <= 1 ? args[0] : args);
      });
    });
  }

  Fire(...args: unknown[]): void {
    const snapshot = this.listeners.slice();
    for (const listener of snapshot) {
      if (!listener.conn.Connected) continue;
      if (listener.once) {
        listener.conn.Disconnect();
      }
      listener.fn(...args);
    }
  }

  getConnectionCount(): number {
    return this.listeners.length;
  }

  DisconnectAll(): void {
    for (const listener of this.listeners) {
      listener.conn.Connected = false;
    }
    this.listeners = [];
  }
}

export const STUDIO_DATATYPES = {
  Vector3,
  Vector2,
  Vector3int16,
  Vector2int16,
  CFrame,
  Color3,
  Color3uint8,
  UDim,
  UDim2,
  BrickColor,
  Ray,
  Rect,
  Region3,
  Region3int16,
  NumberRange,
  NumberSequence,
  ColorSequence,
  Faces,
  Axes,
  Font,
  PhysicalProperties,
  TweenInfo,
  DateTime,
  RaycastParams,
  OverlapParams,
  Content,
  EnumItem: EnumItemValue,
  RBXScriptSignal,
};

// ============================================================================
// Instance representation
// ============================================================================

export interface StudioInstance {
  readonly __rbxType: 'Instance';
  readonly id: number;
  readonly ClassName: string;
  Name: string;
  Parent: StudioInstance | null;
  readonly props: Record<string, unknown>;
  readonly events: Record<string, RBXScriptSignal>;
  readonly propertySignals: Record<string, RBXScriptSignal>;
  readonly attributeSignals: Record<string, RBXScriptSignal>;
  readonly attributes: Record<string, unknown>;
  readonly tags: Set<string>;
  readonly children: StudioInstance[];
  destroyed: boolean;
  GetChildren(): StudioInstance[];
  GetDescendants(): StudioInstance[];
  FindFirstChild(name: string, recursive?: boolean): StudioInstance | null;
  FindFirstChildOfClass(className: string): StudioInstance | null;
  FindFirstChildWhichIsA(className: string, recursive?: boolean): StudioInstance | null;
  FindFirstDescendant(name: string): StudioInstance | null;
  WaitForChild(name: string, timeoutSec?: number): Promise<StudioInstance | null>;
  FindFirstAncestor(name: string): StudioInstance | null;
  FindFirstAncestorOfClass(className: string): StudioInstance | null;
  FindFirstAncestorWhichIsA(className: string): StudioInstance | null;
  IsDescendantOf(ancestor: StudioInstance | null): boolean;
  IsAncestorOf(descendant: StudioInstance | null): boolean;
  GetFullName(): string;
  GetDebugId(): string;
  GetPropertyChangedSignal(propName: string): RBXScriptSignal;
  GetAttributeChangedSignal(attrName: string): RBXScriptSignal;
  IsPropertyModified(propName: string): boolean;
  ResetPropertyToDefault(propName: string): boolean;
  GetModifiedProperties(): string[];
  GetTouchingParts(): StudioInstance[];
  GetAttribute(name: string): unknown;
  SetAttribute(name: string, value: unknown): void;
  GetAttributes(): Record<string, unknown>;
  AddTag(tag: string): void;
  RemoveTag(tag: string): void;
  HasTag(tag: string): boolean;
  GetTags(): string[];
  GetPivot(): CFrame;
  PivotTo(targetCFrame: CFrame): void;
  GetBoundingBox(): [CFrame, Vector3];
  GetScale(): number;
  ScaleTo(newScale: number): void;
  ClearAllChildren(): void;
  Clone(): StudioInstance | null;
  IsA(className: string): boolean;
  Destroy(): void;
}

// ============================================================================
// Default value parsing from api_summary.json
// ============================================================================

function parseNums(s: string): number[] {
  const m = s.match(/-?\d+(?:\.\d+)?(?:e[+-]?\d+)?/gi);
  return m ? m.map(Number) : [];
}

function isApiDumpSentinel(v: unknown): boolean {
  return typeof v === 'string' && v.startsWith('__api_dump_');
}

function parseDefaultValue(
  def: PropertyDef,
  enumMap: Map<string, Map<string, EnumItemValue>>
): unknown {
  const raw = def.default;
  const hasRealDefault = raw !== undefined && raw !== null && !isApiDumpSentinel(raw);
  const t = def.type;

  if (def.type_category === 'Enum') {
    const items = enumMap.get(t);
    if (items) {
      if (hasRealDefault) {
        const hit = items.get(String(raw));
        if (hit) return hit;
      }
      const first = items.values().next().value;
      return first ?? null;
    }
    return hasRealDefault ? String(raw) : null;
  }

  if (def.type_category === 'Class') {
    return null;
  }

  switch (t) {
    case 'bool':
    case 'Boolean':
      return hasRealDefault ? String(raw).toLowerCase() === 'true' : false;
    case 'int':
    case 'int64':
    case 'Int32':
      return hasRealDefault ? Math.trunc(Number(raw) || 0) : 0;
    case 'float':
    case 'double':
    case 'Number':
    case 'Float32':
      return hasRealDefault ? Number(raw) || 0 : 0;
    case 'string':
    case 'Content':
    case 'ContentId':
    case 'BinaryString':
    case 'SharedString':
      return hasRealDefault ? String(raw) : '';
    case 'Vector3': {
      const n = hasRealDefault ? parseNums(String(raw)) : [];
      return new Vector3(n[0] ?? 0, n[1] ?? 0, n[2] ?? 0);
    }
    case 'Vector2': {
      const n = hasRealDefault ? parseNums(String(raw)) : [];
      return new Vector2(n[0] ?? 0, n[1] ?? 0);
    }
    case 'Vector3int16':
    case 'Vector3int': {
      const n = hasRealDefault ? parseNums(String(raw)) : [];
      return new Vector3int16(n[0] ?? 0, n[1] ?? 0, n[2] ?? 0);
    }
    case 'Vector2int16': {
      const n = hasRealDefault ? parseNums(String(raw)) : [];
      return new Vector2int16(n[0] ?? 0, n[1] ?? 0);
    }
    case 'CFrame': {
      const n = hasRealDefault ? parseNums(String(raw)) : [];
      if (n.length >= 12) {
        return new CFrame(n[0], n[1], n[2], n[3], n[4], n[5], n[6], n[7], n[8], n[9], n[10], n[11]);
      }
      return CFrame.identity;
    }
    case 'Color3': {
      const n = hasRealDefault ? parseNums(String(raw)) : [];
      return new Color3(n[0] ?? 0, n[1] ?? 0, n[2] ?? 0);
    }
    case 'Color3uint8': {
      const n = hasRealDefault ? parseNums(String(raw)) : [];
      return new Color3uint8(n[0] ?? 0, n[1] ?? 0, n[2] ?? 0);
    }
    case 'UDim': {
      const n = hasRealDefault ? parseNums(String(raw)) : [];
      return new UDim(n[0] ?? 0, n[1] ?? 0);
    }
    case 'UDim2': {
      const n = hasRealDefault ? parseNums(String(raw)) : [];
      return new UDim2(n[0] ?? 0, n[1] ?? 0, n[2] ?? 0, n[3] ?? 0);
    }
    case 'BrickColor':
      return hasRealDefault ? new BrickColor(String(raw)) : new BrickColor('Medium stone grey');
    case 'Ray': {
      const n = hasRealDefault ? parseNums(String(raw)) : [];
      return new Ray(
        new Vector3(n[0] ?? 0, n[1] ?? 0, n[2] ?? 0),
        new Vector3(n[3] ?? 0, n[4] ?? 0, n[5] ?? 0)
      );
    }
    case 'Rect': {
      const n = hasRealDefault ? parseNums(String(raw)) : [];
      return new Rect(n[0] ?? 0, n[1] ?? 0, n[2] ?? 0, n[3] ?? 0);
    }
    case 'Region3':
      return new Region3();
    case 'Region3int16':
      return new Region3int16();
    case 'NumberRange': {
      const n = hasRealDefault ? parseNums(String(raw)) : [];
      return new NumberRange(n[0] ?? 0, n[1] ?? n[0] ?? 0);
    }
    case 'NumberSequence': {
      const n = hasRealDefault ? parseNums(String(raw)) : [];
      const kps: NumberSequenceKeypoint[] = [];
      for (let i = 0; i + 2 < n.length; i += 3) {
        kps.push({ Time: n[i], Value: n[i + 1], Envelope: n[i + 2] });
      }
      return new NumberSequence(kps);
    }
    case 'ColorSequence': {
      const n = hasRealDefault ? parseNums(String(raw)) : [];
      const kps: ColorSequenceKeypoint[] = [];
      for (let i = 0; i + 3 < n.length; i += 5) {
        kps.push({ Time: n[i], Value: new Color3(n[i + 1], n[i + 2], n[i + 3]) });
      }
      return new ColorSequence(kps);
    }
    case 'Faces':
      return new Faces(hasRealDefault ? String(raw).split(',') : []);
    case 'Axes':
      return new Axes(hasRealDefault ? String(raw).split(',') : []);
    case 'Font':
      return new Font(hasRealDefault ? String(raw) : undefined);
    case 'PhysicalProperties':
      return null;
    default:
      return hasRealDefault ? raw : null;
  }
}

// ============================================================================
// Property coercion & strict validation
// ============================================================================

function isFiniteNum(v: unknown): v is number {
  return typeof v === 'number' && Number.isFinite(v);
}

function asObj(v: unknown): Record<string, unknown> | null {
  return v !== null && typeof v === 'object' ? (v as Record<string, unknown>) : null;
}

function coerceValue(
  def: PropertyDef,
  value: unknown,
  enumMap: Map<string, Map<string, EnumItemValue>>,
  isInstanceOf: (inst: unknown, className: string) => boolean,
  getInstanceById?: (id: number) => StudioInstance | null
): { ok: true; value: unknown } | { ok: false; error: string } {
  const t = def.type;

  if (def.type_category === 'Enum') {
    const items = enumMap.get(t);
    if (!items) return { ok: false, error: `Unknown enum type '${t}'` };
    if (value instanceof EnumItemValue) {
      if (value.EnumType === t && items.has(value.Name)) {
        return { ok: true, value: items.get(value.Name)! };
      }
      return { ok: false, error: `Expected Enum.${t}, got Enum.${value.EnumType}.${value.Name}` };
    }
    const eo = asObj(value);
    if (eo && eo.__rbxType === 'EnumItem' && typeof eo.Name === 'string') {
      if (typeof eo.EnumType === 'string' && eo.EnumType !== t) {
        return { ok: false, error: `Expected Enum.${t}, got Enum.${eo.EnumType}.${eo.Name}` };
      }
      const hit = items.get(eo.Name);
      if (hit) return { ok: true, value: hit };
      return { ok: false, error: `Invalid item '${eo.Name}' for Enum.${t}` };
    }
    if (typeof value === 'string') {
      const stripped = value.startsWith(`Enum.${t}.`) ? value.slice(`Enum.${t}.`.length) : value;
      const hit = items.get(stripped);
      if (hit) return { ok: true, value: hit };
      return { ok: false, error: `Invalid item '${value}' for Enum.${t}` };
    }
    if (isFiniteNum(value)) {
      for (const item of items.values()) {
        if (item.Value === value) return { ok: true, value: item };
      }
      return { ok: false, error: `Invalid numeric value ${value} for Enum.${t}` };
    }
    return { ok: false, error: `Cannot coerce ${typeof value} to Enum.${t}` };
  }

  if (def.type_category === 'Class') {
    if (value === null || value === undefined) return { ok: true, value: null };
    const resolved =
      isFiniteNum(value) && getInstanceById ? getInstanceById(Math.trunc(value)) : value;
    const obj = asObj(resolved);
    if (obj && obj.__rbxType === 'Instance') {
      if (isInstanceOf(resolved, t)) return { ok: true, value: resolved };
      return {
        ok: false,
        error: `Expected Instance of class '${t}', got '${String(obj.ClassName)}'`,
      };
    }
    return { ok: false, error: `Expected Instance (${t}) or null` };
  }

  switch (t) {
    case 'bool':
    case 'Boolean': {
      if (typeof value === 'boolean') return { ok: true, value };
      return { ok: false, error: `Expected boolean for '${def.name}', got ${typeof value}` };
    }
    case 'int':
    case 'int64':
    case 'Int32': {
      if (isFiniteNum(value)) return { ok: true, value: Math.trunc(value) };
      return { ok: false, error: `Expected integer for '${def.name}', got ${String(value)}` };
    }
    case 'float':
    case 'double':
    case 'Number':
    case 'Float32': {
      if (isFiniteNum(value)) return { ok: true, value };
      return { ok: false, error: `Expected number for '${def.name}', got ${String(value)}` };
    }
    case 'string':
    case 'ContentId':
    case 'BinaryString':
    case 'SharedString': {
      if (typeof value === 'string') return { ok: true, value };
      if (value instanceof Content) return { ok: true, value: value.Uri ?? '' };
      if (typeof value === 'number' || typeof value === 'boolean') {
        return { ok: true, value: String(value) };
      }
      return { ok: false, error: `Expected string for '${def.name}', got ${typeof value}` };
    }
    case 'Content': {
      if (value instanceof Content) return { ok: true, value };
      if (typeof value === 'string') return { ok: true, value };
      const co = asObj(value);
      if (co && co.__rbxType === 'Content') {
        if (typeof co.Uri === 'string' && co.Uri.length > 0) {
          return { ok: true, value: Content.fromUri(co.Uri) };
        }
        return { ok: true, value: Content.none };
      }
      if (typeof value === 'number' || typeof value === 'boolean') {
        return { ok: true, value: String(value) };
      }
      return { ok: false, error: `Expected Content or string for '${def.name}', got ${typeof value}` };
    }
    case 'Vector3': {
      if (value instanceof Vector3) return { ok: true, value };
      const o = asObj(value);
      if (o && isFiniteNum(o.x ?? o.X) && isFiniteNum(o.y ?? o.Y) && isFiniteNum(o.z ?? o.Z)) {
        return {
          ok: true,
          value: new Vector3(Number(o.x ?? o.X), Number(o.y ?? o.Y), Number(o.z ?? o.Z)),
        };
      }
      if (Array.isArray(value) && value.length === 3 && value.every(isFiniteNum)) {
        return { ok: true, value: new Vector3(value[0], value[1], value[2]) };
      }
      return { ok: false, error: `Expected Vector3 for '${def.name}'` };
    }
    case 'Vector2': {
      if (value instanceof Vector2) return { ok: true, value };
      const o = asObj(value);
      if (o && isFiniteNum(o.x ?? o.X) && isFiniteNum(o.y ?? o.Y)) {
        return { ok: true, value: new Vector2(Number(o.x ?? o.X), Number(o.y ?? o.Y)) };
      }
      if (Array.isArray(value) && value.length === 2 && value.every(isFiniteNum)) {
        return { ok: true, value: new Vector2(value[0], value[1]) };
      }
      return { ok: false, error: `Expected Vector2 for '${def.name}'` };
    }
    case 'Vector3int16':
    case 'Vector3int': {
      if (value instanceof Vector3int16) return { ok: true, value };
      const o = asObj(value);
      if (o && isFiniteNum(o.x ?? o.X) && isFiniteNum(o.y ?? o.Y) && isFiniteNum(o.z ?? o.Z)) {
        return {
          ok: true,
          value: new Vector3int16(Number(o.x ?? o.X), Number(o.y ?? o.Y), Number(o.z ?? o.Z)),
        };
      }
      return { ok: false, error: `Expected Vector3int16 for '${def.name}'` };
    }
    case 'Vector2int16': {
      if (value instanceof Vector2int16) return { ok: true, value };
      const o = asObj(value);
      if (o && isFiniteNum(o.x ?? o.X) && isFiniteNum(o.y ?? o.Y)) {
        return {
          ok: true,
          value: new Vector2int16(Number(o.x ?? o.X), Number(o.y ?? o.Y)),
        };
      }
      if (Array.isArray(value) && value.length === 2 && value.every(isFiniteNum)) {
        return { ok: true, value: new Vector2int16(value[0], value[1]) };
      }
      return { ok: false, error: `Expected Vector2int16 for '${def.name}'` };
    }
    case 'CFrame': {
      if (value instanceof CFrame) return { ok: true, value };
      if (Array.isArray(value) && value.length === 12 && value.every(isFiniteNum)) {
        return {
          ok: true,
          value: new CFrame(
            value[0],
            value[1],
            value[2],
            value[3],
            value[4],
            value[5],
            value[6],
            value[7],
            value[8],
            value[9],
            value[10],
            value[11]
          ),
        };
      }
      const o = asObj(value);
      if (o && Array.isArray(o.components) && o.components.length === 12 && o.components.every(isFiniteNum)) {
        const c = o.components as number[];
        return {
          ok: true,
          value: new CFrame(c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7], c[8], c[9], c[10], c[11]),
        };
      }
      if (
        o &&
        isFiniteNum(o.x ?? o.X) &&
        isFiniteNum(o.y ?? o.Y) &&
        isFiniteNum(o.z ?? o.Z)
      ) {
        return {
          ok: true,
          value: new CFrame(
            Number(o.x ?? o.X),
            Number(o.y ?? o.Y),
            Number(o.z ?? o.Z),
            isFiniteNum(o.r00) ? o.r00 : 1,
            isFiniteNum(o.r01) ? o.r01 : 0,
            isFiniteNum(o.r02) ? o.r02 : 0,
            isFiniteNum(o.r10) ? o.r10 : 0,
            isFiniteNum(o.r11) ? o.r11 : 1,
            isFiniteNum(o.r12) ? o.r12 : 0,
            isFiniteNum(o.r20) ? o.r20 : 0,
            isFiniteNum(o.r21) ? o.r21 : 0,
            isFiniteNum(o.r22) ? o.r22 : 1
          ),
        };
      }
      return { ok: false, error: `Expected CFrame for '${def.name}'` };
    }
    case 'Color3': {
      if (value instanceof Color3) return { ok: true, value };
      const o = asObj(value);
      if (o && isFiniteNum(o.r ?? o.R) && isFiniteNum(o.g ?? o.G) && isFiniteNum(o.b ?? o.B)) {
        return {
          ok: true,
          value: new Color3(Number(o.r ?? o.R), Number(o.g ?? o.G), Number(o.b ?? o.B)),
        };
      }
      if (typeof value === 'string' && /^#?[0-9a-f]{3}([0-9a-f]{3})?$/i.test(value.trim())) {
        return { ok: true, value: Color3.fromHex(value) };
      }
      return { ok: false, error: `Expected Color3 for '${def.name}'` };
    }
    case 'Color3uint8': {
      if (value instanceof Color3uint8) return { ok: true, value };
      if (value instanceof Color3) return { ok: true, value: Color3uint8.fromColor3(value) };
      const o = asObj(value);
      if (o && isFiniteNum(o.r ?? o.R) && isFiniteNum(o.g ?? o.G) && isFiniteNum(o.b ?? o.B)) {
        return {
          ok: true,
          value: new Color3uint8(Number(o.r ?? o.R), Number(o.g ?? o.G), Number(o.b ?? o.B)),
        };
      }
      return { ok: false, error: `Expected Color3uint8 for '${def.name}'` };
    }
    case 'UDim': {
      if (value instanceof UDim) return { ok: true, value };
      const o = asObj(value);
      if (o && isFiniteNum(o.Scale) && isFiniteNum(o.Offset)) {
        return { ok: true, value: new UDim(o.Scale, o.Offset) };
      }
      return { ok: false, error: `Expected UDim for '${def.name}'` };
    }
    case 'UDim2': {
      if (value instanceof UDim2) return { ok: true, value };
      if (Array.isArray(value) && value.length === 4 && value.every(isFiniteNum)) {
        return { ok: true, value: new UDim2(value[0], value[1], value[2], value[3]) };
      }
      const o = asObj(value);
      const ox = o ? asObj(o.X ?? o.x) : null;
      const oy = o ? asObj(o.Y ?? o.y) : null;
      if (
        ox &&
        oy &&
        isFiniteNum(ox.Scale) &&
        isFiniteNum(ox.Offset) &&
        isFiniteNum(oy.Scale) &&
        isFiniteNum(oy.Offset)
      ) {
        return {
          ok: true,
          value: new UDim2(ox.Scale, ox.Offset, oy.Scale, oy.Offset),
        };
      }
      return { ok: false, error: `Expected UDim2 for '${def.name}'` };
    }
    case 'BrickColor': {
      if (value instanceof BrickColor) return { ok: true, value };
      if (typeof value === 'string' || isFiniteNum(value)) {
        return { ok: true, value: new BrickColor(value) };
      }
      const bo = asObj(value);
      if (bo && (typeof bo.Name === 'string' || isFiniteNum(bo.Number))) {
        return { ok: true, value: new BrickColor((bo.Name ?? bo.Number) as string | number) };
      }
      return { ok: false, error: `Expected BrickColor for '${def.name}'` };
    }
    case 'Ray': {
      if (value instanceof Ray) return { ok: true, value };
      return { ok: false, error: `Expected Ray for '${def.name}'` };
    }
    case 'Rect': {
      if (value instanceof Rect) return { ok: true, value };
      if (Array.isArray(value) && value.length === 4 && value.every(isFiniteNum)) {
        return { ok: true, value: new Rect(value[0], value[1], value[2], value[3]) };
      }
      const o = asObj(value);
      const mn = o ? asObj(o.Min ?? o.min) : null;
      const mx = o ? asObj(o.Max ?? o.max) : null;
      if (
        mn &&
        mx &&
        isFiniteNum(mn.x ?? mn.X) &&
        isFiniteNum(mn.y ?? mn.Y) &&
        isFiniteNum(mx.x ?? mx.X) &&
        isFiniteNum(mx.y ?? mx.Y)
      ) {
        return {
          ok: true,
          value: new Rect(
            Number(mn.x ?? mn.X),
            Number(mn.y ?? mn.Y),
            Number(mx.x ?? mx.X),
            Number(mx.y ?? mx.Y)
          ),
        };
      }
      return { ok: false, error: `Expected Rect for '${def.name}'` };
    }
    case 'Region3': {
      if (value instanceof Region3) return { ok: true, value };
      return { ok: false, error: `Expected Region3 for '${def.name}'` };
    }
    case 'Region3int16': {
      if (value instanceof Region3int16) return { ok: true, value };
      const o = asObj(value);
      const mn = o ? asObj(o.Min ?? o.min) : null;
      const mx = o ? asObj(o.Max ?? o.max) : null;
      if (
        mn &&
        mx &&
        isFiniteNum(mn.x ?? mn.X) &&
        isFiniteNum(mn.y ?? mn.Y) &&
        isFiniteNum(mn.z ?? mn.Z) &&
        isFiniteNum(mx.x ?? mx.X) &&
        isFiniteNum(mx.y ?? mx.Y) &&
        isFiniteNum(mx.z ?? mx.Z)
      ) {
        return {
          ok: true,
          value: new Region3int16(
            new Vector3int16(Number(mn.x ?? mn.X), Number(mn.y ?? mn.Y), Number(mn.z ?? mn.Z)),
            new Vector3int16(Number(mx.x ?? mx.X), Number(mx.y ?? mx.Y), Number(mx.z ?? mx.Z))
          ),
        };
      }
      return { ok: false, error: `Expected Region3int16 for '${def.name}'` };
    }
    case 'NumberRange': {
      if (value instanceof NumberRange) return { ok: true, value };
      if (isFiniteNum(value)) return { ok: true, value: new NumberRange(value, value) };
      if (Array.isArray(value) && value.length === 2 && value.every(isFiniteNum)) {
        return { ok: true, value: new NumberRange(value[0], value[1]) };
      }
      const o = asObj(value);
      if (o && isFiniteNum(o.Min) && isFiniteNum(o.Max)) {
        return { ok: true, value: new NumberRange(o.Min, o.Max) };
      }
      return { ok: false, error: `Expected NumberRange for '${def.name}'` };
    }
    case 'NumberSequence': {
      if (value instanceof NumberSequence) return { ok: true, value };
      if (isFiniteNum(value)) {
        return {
          ok: true,
          value: new NumberSequence([
            { Time: 0, Value: value, Envelope: 0 },
            { Time: 1, Value: value, Envelope: 0 },
          ]),
        };
      }
      const nso = asObj(value);
      const nsArr = Array.isArray(value)
        ? value
        : nso && Array.isArray(nso.Keypoints)
          ? nso.Keypoints
          : null;
      if (nsArr && nsArr.length > 0) {
        const kps: NumberSequenceKeypoint[] = [];
        for (const item of nsArr) {
          const o = asObj(item);
          if (!o || !isFiniteNum(o.Time) || !isFiniteNum(o.Value)) {
            return { ok: false, error: `Invalid NumberSequenceKeypoint for '${def.name}'` };
          }
          kps.push({ Time: o.Time, Value: o.Value, Envelope: isFiniteNum(o.Envelope) ? o.Envelope : 0 });
        }
        return { ok: true, value: new NumberSequence(kps) };
      }
      return { ok: false, error: `Expected NumberSequence for '${def.name}'` };
    }
    case 'ColorSequence': {
      if (value instanceof ColorSequence) return { ok: true, value };
      if (value instanceof Color3) {
        return {
          ok: true,
          value: new ColorSequence([
            { Time: 0, Value: value },
            { Time: 1, Value: value },
          ]),
        };
      }
      const cso = asObj(value);
      const csArr = Array.isArray(value)
        ? value
        : cso && Array.isArray(cso.Keypoints)
          ? cso.Keypoints
          : null;
      if (csArr && csArr.length > 0) {
        const kps: ColorSequenceKeypoint[] = [];
        for (const item of csArr) {
          const o = asObj(item);
          if (!o || !isFiniteNum(o.Time)) {
            return { ok: false, error: `Invalid ColorSequenceKeypoint for '${def.name}'` };
          }
          let col: Color3 | null = null;
          if (o.Value instanceof Color3) {
            col = o.Value;
          } else {
            const vo = asObj(o.Value);
            if (vo && isFiniteNum(vo.r ?? vo.R) && isFiniteNum(vo.g ?? vo.G) && isFiniteNum(vo.b ?? vo.B)) {
              col = new Color3(Number(vo.r ?? vo.R), Number(vo.g ?? vo.G), Number(vo.b ?? vo.B));
            }
          }
          if (!col) return { ok: false, error: `Invalid ColorSequenceKeypoint color for '${def.name}'` };
          kps.push({ Time: o.Time, Value: col });
        }
        return { ok: true, value: new ColorSequence(kps) };
      }
      return { ok: false, error: `Expected ColorSequence for '${def.name}'` };
    }
    case 'Faces': {
      if (value instanceof Faces) return { ok: true, value };
      if (Array.isArray(value)) return { ok: true, value: new Faces(value.map(String)) };
      return { ok: false, error: `Expected Faces for '${def.name}'` };
    }
    case 'Axes': {
      if (value instanceof Axes) return { ok: true, value };
      if (Array.isArray(value)) return { ok: true, value: new Axes(value.map(String)) };
      return { ok: false, error: `Expected Axes for '${def.name}'` };
    }
    case 'Font': {
      if (value instanceof Font) return { ok: true, value };
      if (typeof value === 'string') return { ok: true, value: new Font(value) };
      const o = asObj(value);
      if (o && typeof o.Family === 'string') {
        return {
          ok: true,
          value: new Font(
            o.Family,
            typeof o.Weight === 'string' ? o.Weight : 'Regular',
            typeof o.Style === 'string' ? o.Style : 'Normal'
          ),
        };
      }
      return { ok: false, error: `Expected Font for '${def.name}'` };
    }
    case 'PhysicalProperties': {
      if (value === null || value === undefined) return { ok: true, value: null };
      if (value instanceof PhysicalProperties) return { ok: true, value };
      const o = asObj(value);
      if (o && isFiniteNum(o.Density) && isFiniteNum(o.Friction) && isFiniteNum(o.Elasticity)) {
        return {
          ok: true,
          value: new PhysicalProperties(
            o.Density,
            o.Friction,
            o.Elasticity,
            isFiniteNum(o.FrictionWeight) ? o.FrictionWeight : 1,
            isFiniteNum(o.ElasticityWeight) ? o.ElasticityWeight : 1
          ),
        };
      }
      return { ok: false, error: `Expected PhysicalProperties or null for '${def.name}'` };
    }
    default:
      return { ok: true, value };
  }
}

// ============================================================================
// Adapter helper for api_summary.json
// ============================================================================

export function summaryToApiOptions(summary: ApiSummaryInput): StudioApiOptions {
  const enums: EnumEntry[] = Object.entries(summary.enums || {}).map(([name, items]) => ({
    name,
    items,
  }));
  const properties: PropertyDef[] = [];
  for (const cls of summary.classes || []) {
    if (Array.isArray(cls.properties)) {
      for (const p of cls.properties) {
        properties.push({ ...p, className: cls.name });
      }
    }
  }
  return { classes: summary.classes || [], properties, enums };
}

// ============================================================================
// Factory: createStudioApi
// ============================================================================

export function createStudioApi(opts: StudioApiOptions): StudioApi {
  const classMap = new Map<string, ClassDef>();
  const propMapByClass = new Map<string, Map<string, PropertyDef>>();
  const eventMapByClass = new Map<string, Map<string, EventDef>>();
  const funcMapByClass = new Map<string, Map<string, FunctionDef>>();
  const subclassesByClass = new Map<string, string[]>();
  const enumMap = new Map<string, Map<string, EnumItemValue>>();
  const Enums: Record<string, Record<string, EnumItemValue>> = {};
  Object.defineProperty(Enums, 'GetEnums', {
    enumerable: false,
    value: () => Object.values(Enums),
  });

  // 1. Register enums
  const rawEnums = opts.enums as unknown;
  if (Array.isArray(rawEnums)) {
    for (const entry of rawEnums) {
      const o = asObj(entry);
      if (!o || typeof o.name !== 'string') continue;
      const items = Array.isArray(o.items) ? o.items : [];
      const innerMap = new Map<string, EnumItemValue>();
      const innerObj: Record<string, EnumItemValue> = {};
      for (const it of items) {
        const io = asObj(it);
        if (!io || typeof io.name !== 'string') continue;
        const val = new EnumItemValue(o.name, io.name, Number(io.value) || 0);
        innerMap.set(io.name, val);
        innerObj[io.name] = val;
      }
      Object.defineProperty(innerObj, 'GetEnumItems', {
        enumerable: false,
        value: () => Array.from(innerMap.values()),
      });
      enumMap.set(o.name, innerMap);
      Enums[o.name] = innerObj;
    }
  } else if (rawEnums && typeof rawEnums === 'object') {
    for (const [enumName, items] of Object.entries(rawEnums as Record<string, unknown>)) {
      if (!Array.isArray(items)) continue;
      const innerMap = new Map<string, EnumItemValue>();
      const innerObj: Record<string, EnumItemValue> = {};
      for (const it of items) {
        const io = asObj(it);
        if (!io || typeof io.name !== 'string') continue;
        const val = new EnumItemValue(enumName, io.name, Number(io.value) || 0);
        innerMap.set(io.name, val);
        innerObj[io.name] = val;
      }
      Object.defineProperty(innerObj, 'GetEnumItems', {
        enumerable: false,
        value: () => Array.from(innerMap.values()),
      });
      enumMap.set(enumName, innerMap);
      Enums[enumName] = innerObj;
    }
  }

  // 2. Register classes & embedded properties/events
  for (const rawCls of opts.classes || []) {
    const cls = rawCls as ClassDef;
    if (!cls || typeof cls.name !== 'string') continue;
    classMap.set(cls.name, cls);

    const pMap = propMapByClass.get(cls.name) ?? new Map<string, PropertyDef>();
    if (Array.isArray(cls.properties)) {
      for (const p of cls.properties) {
        if (p && typeof p.name === 'string') pMap.set(p.name, p);
      }
    }
    propMapByClass.set(cls.name, pMap);

    const eMap = eventMapByClass.get(cls.name) ?? new Map<string, EventDef>();
    if (Array.isArray(cls.events)) {
      for (const ev of cls.events) {
        if (ev && typeof ev.name === 'string') eMap.set(ev.name, ev);
      }
    }
    eventMapByClass.set(cls.name, eMap);

    const fMap = funcMapByClass.get(cls.name) ?? new Map<string, FunctionDef>();
    if (Array.isArray(cls.functions)) {
      for (const fn of cls.functions) {
        if (fn && typeof fn.name === 'string') fMap.set(fn.name, fn);
      }
    }
    funcMapByClass.set(cls.name, fMap);

    if (cls.superclass) {
      let subs = subclassesByClass.get(cls.superclass);
      if (!subs) {
        subs = [];
        subclassesByClass.set(cls.superclass, subs);
      }
      if (!subs.includes(cls.name)) subs.push(cls.name);
    }
  }

  // Also register any standalone property entries passed via opts.properties
  for (const rawProp of opts.properties || []) {
    const p = rawProp as PropertyDef;
    if (!p || typeof p.name !== 'string') continue;
    if (p.className) {
      let pMap = propMapByClass.get(p.className);
      if (!pMap) {
        pMap = new Map<string, PropertyDef>();
        propMapByClass.set(p.className, pMap);
      }
      if (!pMap.has(p.name)) pMap.set(p.name, p);
    }
  }

  // Cache inheritance chains, merged properties, merged events, merged functions
  const chainCache = new Map<string, string[]>();
  const mergedPropsCache = new Map<string, Map<string, PropertyDef>>();
  const mergedEventsCache = new Map<string, Map<string, EventDef>>();
  const mergedFuncsCache = new Map<string, Map<string, FunctionDef>>();

  function getInheritanceChain(className: string): string[] {
    const cached = chainCache.get(className);
    if (cached) return cached;
    const chain: string[] = [];
    const seen = new Set<string>();
    let cur: string | null = className;
    while (cur && !seen.has(cur)) {
      seen.add(cur);
      chain.push(cur);
      const cls = classMap.get(cur);
      cur = cls ? (cls.superclass ?? null) : null;
    }
    chainCache.set(className, chain);
    return chain;
  }

  function getMergedProperties(className: string): Map<string, PropertyDef> {
    const cached = mergedPropsCache.get(className);
    if (cached) return cached;
    const merged = new Map<string, PropertyDef>();
    const chain = getInheritanceChain(className).slice().reverse();
    for (const cName of chain) {
      const pMap = propMapByClass.get(cName);
      if (!pMap) continue;
      for (const [k, v] of pMap.entries()) merged.set(k, v);
    }
    mergedPropsCache.set(className, merged);
    return merged;
  }

  function getMergedEvents(className: string): Map<string, EventDef> {
    const cached = mergedEventsCache.get(className);
    if (cached) return cached;
    const merged = new Map<string, EventDef>();
    const chain = getInheritanceChain(className).slice().reverse();
    for (const cName of chain) {
      const eMap = eventMapByClass.get(cName);
      if (!eMap) continue;
      for (const [k, v] of eMap.entries()) merged.set(k, v);
    }
    mergedEventsCache.set(className, merged);
    return merged;
  }

  function getMergedFunctions(className: string): Map<string, FunctionDef> {
    const cached = mergedFuncsCache.get(className);
    if (cached) return cached;
    const merged = new Map<string, FunctionDef>();
    const chain = getInheritanceChain(className).slice().reverse();
    for (const cName of chain) {
      const fMap = funcMapByClass.get(cName);
      if (!fMap) continue;
      for (const [k, v] of fMap.entries()) merged.set(k, v);
    }
    mergedFuncsCache.set(className, merged);
    return merged;
  }

  function getSubclasses(className: string): string[] {
    return (subclassesByClass.get(className) ?? []).slice();
  }

  function isA(instance: unknown, className: string): boolean {
    const o = asObj(instance);
    if (!o || o.__rbxType !== 'Instance') return false;
    const instClass = String(o.ClassName);
    if (instClass === className) return true;
    return getInheritanceChain(instClass).includes(className);
  }

  // Instance registry
  let nextId = 1;
  const instances = new Map<number, StudioInstance>();
  const services = new Map<string, StudioInstance>();
  let lastError: string | null = null;

  function fireAncestry(inst: StudioInstance, child: StudioInstance, parent: StudioInstance | null) {
    inst.events.AncestryChanged?.Fire(child, parent);
    for (const c of inst.children) {
      fireAncestry(c, child, parent);
    }
  }

  function fireDescendantAdded(ancestor: StudioInstance | null, descendant: StudioInstance) {
    let cur = ancestor;
    while (cur) {
      cur.events.DescendantAdded?.Fire(descendant);
      cur = cur.Parent;
    }
  }

  function fireDescendantRemoving(ancestor: StudioInstance | null, descendant: StudioInstance) {
    let cur = ancestor;
    while (cur) {
      cur.events.DescendantRemoving?.Fire(descendant);
      cur = cur.Parent;
    }
  }

  function isAncestorOrSelf(candidate: StudioInstance, node: StudioInstance | null): boolean {
    let cur = node;
    while (cur) {
      if (cur === candidate) return true;
      cur = cur.Parent;
    }
    return false;
  }

  function reparent(inst: StudioInstance, newParent: StudioInstance | null): boolean {
    const oldParent = inst.Parent;
    if (oldParent === newParent) return true;
    if (newParent && newParent.destroyed) {
      lastError = `Cannot parent '${inst.Name}' to destroyed Instance '${newParent.Name}'`;
      return false;
    }
    if (newParent && isAncestorOrSelf(inst, newParent)) {
      lastError = `Attempt to set parent of '${inst.Name}' to itself or a descendant '${newParent.Name}'`;
      return false;
    }
    if (oldParent) {
      fireDescendantRemoving(oldParent, inst);
      const idx = oldParent.children.indexOf(inst);
      if (idx !== -1) oldParent.children.splice(idx, 1);
      oldParent.events.ChildRemoved?.Fire(inst);
    }
    inst.Parent = newParent;
    inst.props.Parent = newParent;
    if (newParent) {
      newParent.children.push(inst);
      newParent.events.ChildAdded?.Fire(inst);
      fireDescendantAdded(newParent, inst);
    }
    fireAncestry(inst, inst, newParent);
    inst.events.Changed?.Fire('Parent');
    inst.propertySignals.Parent?.Fire();
    return true;
  }

  function cloneInstance(source: StudioInstance): StudioInstance | null {
    if (source.destroyed) return null;
    if (source.props.Archivable === false) return null;

    const origToClone = new Map<StudioInstance, StudioInstance>();
    const clonedNodes: StudioInstance[] = [];

    const cloneSubtree = (node: StudioInstance): StudioInstance | null => {
      if (node.destroyed || node.props.Archivable === false) return null;
      const copy = createRawInstance(node.ClassName, node.Name);
      origToClone.set(node, copy);
      clonedNodes.push(copy);
      for (const [k, v] of Object.entries(node.props)) {
        if (k === 'Parent' || k === 'ClassName') continue;
        copy.props[k] = v;
      }
      copy.Name = node.Name;
      for (const [ak, av] of Object.entries(node.attributes)) {
        copy.attributes[ak] = av;
      }
      for (const tag of node.tags) {
        copy.tags.add(tag);
      }
      for (const child of node.children) {
        const clonedChild = cloneSubtree(child);
        if (clonedChild) {
          reparent(clonedChild, copy);
        }
      }
      return copy;
    };

    const rootCopy = cloneSubtree(source);
    if (!rootCopy) return null;

    // Pass 2: remap any Instance property pointing inside the cloned subtree to its cloned counterpart
    for (const copy of clonedNodes) {
      for (const [k, v] of Object.entries(copy.props)) {
        if (k === 'Parent') continue;
        const vo = asObj(v);
        if (vo && vo.__rbxType === 'Instance') {
          const remapped = origToClone.get(v as StudioInstance);
          if (remapped) {
            copy.props[k] = remapped;
          }
        }
      }
    }
    return rootCopy;
  }

  function createRawInstance(className: string, name?: string): StudioInstance {
    const id = nextId++;
    const props: Record<string, unknown> = {};
    const defaultProps: Record<string, unknown> = {};
    const mergedProps = getMergedProperties(className);
    for (const [propName, def] of mergedProps.entries()) {
      const defVal = parseDefaultValue(def, enumMap);
      props[propName] = defVal;
      defaultProps[propName] = defVal;
    }
    props.ClassName = className;
    props.Name = name ?? className;
    props.Parent = null;

    const events: Record<string, RBXScriptSignal> = {};
    const mergedEvents = getMergedEvents(className);
    for (const evName of mergedEvents.keys()) {
      events[evName] = new RBXScriptSignal(evName);
    }
    // Guarantee core Instance events exist even if caller passes a minimal subset
    for (const coreEv of [
      'Changed',
      'ChildAdded',
      'ChildRemoved',
      'AncestryChanged',
      'DescendantAdded',
      'DescendantRemoving',
      'AttributeChanged',
      'Destroying',
    ]) {
      if (!events[coreEv]) events[coreEv] = new RBXScriptSignal(coreEv);
    }

    const propertySignals: Record<string, RBXScriptSignal> = {};
    const attributeSignals: Record<string, RBXScriptSignal> = {};
    const attributes: Record<string, unknown> = {};
    const tags = new Set<string>();
    let modelScale = 1;

    const inst: StudioInstance = {
      __rbxType: 'Instance',
      id,
      ClassName: className,
      Name: name ?? className,
      Parent: null,
      props,
      events,
      propertySignals,
      attributeSignals,
      attributes,
      tags,
      children: [],
      destroyed: false,
      GetChildren() {
        return inst.children.slice();
      },
      GetDescendants() {
        const out: StudioInstance[] = [];
        const walk = (node: StudioInstance) => {
          for (const child of node.children) {
            out.push(child);
            walk(child);
          }
        };
        walk(inst);
        return out;
      },
      FindFirstChild(childName: string, recursive = false): StudioInstance | null {
        for (const c of inst.children) {
          if (c.Name === childName) return c;
        }
        if (recursive) {
          for (const c of inst.children) {
            const hit = c.FindFirstChild(childName, true);
            if (hit) return hit;
          }
        }
        return null;
      },
      FindFirstChildOfClass(targetClass: string): StudioInstance | null {
        for (const c of inst.children) {
          if (c.ClassName === targetClass) return c;
        }
        return null;
      },
      FindFirstChildWhichIsA(targetClass: string, recursive = false): StudioInstance | null {
        for (const c of inst.children) {
          if (c.IsA(targetClass)) return c;
        }
        if (recursive) {
          for (const c of inst.children) {
            const hit = c.FindFirstChildWhichIsA(targetClass, true);
            if (hit) return hit;
          }
        }
        return null;
      },
      FindFirstDescendant(childName: string): StudioInstance | null {
        return inst.FindFirstChild(childName, true);
      },
      WaitForChild(childName: string, timeoutSec?: number): Promise<StudioInstance | null> {
        const existing = inst.FindFirstChild(childName, false);
        if (existing) return Promise.resolve(existing);
        if (inst.destroyed) return Promise.resolve(null);
        return new Promise((resolve) => {
          let settled = false;
          let timer: ReturnType<typeof setTimeout> | null = null;
          let childConn: RBXScriptConnection | null = null;
          let destroyConn: RBXScriptConnection | null = null;
          const finish = (val: StudioInstance | null) => {
            if (settled) return;
            settled = true;
            if (timer !== null) clearTimeout(timer);
            childConn?.Disconnect();
            destroyConn?.Disconnect();
            resolve(val);
          };
          childConn = inst.events.ChildAdded.Connect((child: unknown) => {
            const co = asObj(child);
            if (co && co.__rbxType === 'Instance' && co.Name === childName) {
              finish(child as StudioInstance);
            }
          });
          destroyConn = inst.events.Destroying.Connect(() => finish(null));
          if (typeof timeoutSec === 'number' && Number.isFinite(timeoutSec) && timeoutSec >= 0) {
            timer = setTimeout(() => finish(null), Math.round(timeoutSec * 1000));
          }
        });
      },
      FindFirstAncestor(targetName: string): StudioInstance | null {
        let cur = inst.Parent;
        while (cur) {
          if (cur.Name === targetName) return cur;
          cur = cur.Parent;
        }
        return null;
      },
      FindFirstAncestorOfClass(targetClass: string): StudioInstance | null {
        let cur = inst.Parent;
        while (cur) {
          if (cur.ClassName === targetClass) return cur;
          cur = cur.Parent;
        }
        return null;
      },
      FindFirstAncestorWhichIsA(targetClass: string): StudioInstance | null {
        let cur = inst.Parent;
        while (cur) {
          if (cur.IsA(targetClass)) return cur;
          cur = cur.Parent;
        }
        return null;
      },
      IsDescendantOf(ancestor: StudioInstance | null): boolean {
        if (!ancestor) return false;
        let cur = inst.Parent;
        while (cur) {
          if (cur === ancestor) return true;
          cur = cur.Parent;
        }
        return false;
      },
      IsAncestorOf(descendant: StudioInstance | null): boolean {
        return descendant ? descendant.IsDescendantOf(inst) : false;
      },
      GetFullName(): string {
        const parts: string[] = [];
        let cur: StudioInstance | null = inst;
        while (cur && cur.ClassName !== 'DataModel') {
          parts.unshift(cur.Name);
          cur = cur.Parent;
        }
        return parts.join('.');
      },
      GetDebugId(): string {
        return `RBX${id.toString(16).toUpperCase().padStart(8, '0')}`;
      },
      GetPropertyChangedSignal(propName: string): RBXScriptSignal {
        let sig = inst.propertySignals[propName];
        if (!sig) {
          sig = new RBXScriptSignal(`${propName}Changed`);
          inst.propertySignals[propName] = sig;
        }
        return sig;
      },
      GetAttributeChangedSignal(attrName: string): RBXScriptSignal {
        let sig = inst.attributeSignals[attrName];
        if (!sig) {
          sig = new RBXScriptSignal(`Attribute_${attrName}_Changed`);
          inst.attributeSignals[attrName] = sig;
        }
        return sig;
      },
      IsPropertyModified(propName: string): boolean {
        if (propName === 'Name') return inst.Name !== (name ?? className);
        if (!Object.prototype.hasOwnProperty.call(defaultProps, propName)) return false;
        const cur = inst.props[propName];
        const def = defaultProps[propName];
        if (cur === def) return false;
        if (cur === null || def === null || cur === undefined || def === undefined) return true;
        if (typeof cur === 'object' && typeof def === 'object') {
          return String(cur) !== String(def);
        }
        return true;
      },
      ResetPropertyToDefault(propName: string): boolean {
        if (inst.destroyed) return false;
        if (propName === 'Name') {
          return setProperty(inst, 'Name', name ?? className);
        }
        if (!Object.prototype.hasOwnProperty.call(defaultProps, propName)) return false;
        const defVal = defaultProps[propName];
        const propDef = mergedProps.get(propName);
        const restored = propDef ? parseDefaultValue(propDef, enumMap) : defVal;
        if (propDef && !propDef.readonly && restored !== undefined) {
          return setProperty(inst, propName, restored);
        }
        inst.props[propName] = restored;
        inst.events.Changed?.Fire(propName);
        inst.propertySignals[propName]?.Fire();
        return true;
      },
      GetModifiedProperties(): string[] {
        const out: string[] = [];
        if (inst.IsPropertyModified('Name')) out.push('Name');
        for (const propName of Object.keys(defaultProps)) {
          if (inst.IsPropertyModified(propName)) out.push(propName);
        }
        return out;
      },
      GetTouchingParts(): StudioInstance[] {
        if (inst.destroyed || !isA(inst, 'BasePart')) return [];
        const params = new OverlapParams();
        params.FilterType = 'Exclude';
        params.AddToFilter(inst);
        return getPartsInPart(inst, params);
      },
      GetAttribute(attrName: string): unknown {
        return Object.prototype.hasOwnProperty.call(attributes, attrName)
          ? attributes[attrName]
          : undefined;
      },
      SetAttribute(attrName: string, value: unknown): void {
        if (inst.destroyed) return;
        if (value === null || value === undefined) {
          if (Object.prototype.hasOwnProperty.call(attributes, attrName)) {
            delete attributes[attrName];
            inst.events.AttributeChanged?.Fire(attrName);
            inst.attributeSignals[attrName]?.Fire();
          }
          return;
        }
        attributes[attrName] = value;
        inst.events.AttributeChanged?.Fire(attrName);
        inst.attributeSignals[attrName]?.Fire();
      },
      GetAttributes(): Record<string, unknown> {
        return { ...attributes };
      },
      AddTag(tag: string): void {
        if (inst.destroyed || !tag || tags.has(tag)) return;
        tags.add(tag);
        tagAddedSignals.get(tag)?.Fire(inst);
      },
      RemoveTag(tag: string): void {
        if (inst.destroyed || !tag || !tags.has(tag)) return;
        tags.delete(tag);
        tagRemovedSignals.get(tag)?.Fire(inst);
      },
      HasTag(tag: string): boolean {
        return tags.has(tag);
      },
      GetTags(): string[] {
        return Array.from(tags);
      },
      GetPivot(): CFrame {
        if (isA(inst, 'BasePart')) {
          return inst.props.CFrame instanceof CFrame ? inst.props.CFrame : CFrame.identity;
        }
        if (isA(inst, 'Model')) {
          const pp = asObj(inst.props.PrimaryPart);
          if (pp && pp.__rbxType === 'Instance') {
            const pcf = (pp as unknown as StudioInstance).props.CFrame;
            if (pcf instanceof CFrame) return pcf;
          }
          if (inst.props.WorldPivot instanceof CFrame) {
            return inst.props.WorldPivot;
          }
          const parts = inst.GetDescendants().filter((d) => isA(d, 'BasePart'));
          if (parts.length > 0) {
            let sx = 0;
            let sy = 0;
            let sz = 0;
            for (const pt of parts) {
              const cf = pt.props.CFrame instanceof CFrame ? pt.props.CFrame : CFrame.identity;
              sx += cf.x;
              sy += cf.y;
              sz += cf.z;
            }
            return new CFrame(sx / parts.length, sy / parts.length, sz / parts.length);
          }
        }
        return CFrame.identity;
      },
      PivotTo(targetCFrame: CFrame): void {
        if (inst.destroyed || !(targetCFrame instanceof CFrame)) return;
        if (isA(inst, 'BasePart')) {
          setProperty(inst, 'CFrame', targetCFrame);
          return;
        }
        if (isA(inst, 'Model')) {
          const curPivot = inst.GetPivot();
          const invPivot = curPivot.Inverse();
          for (const desc of inst.GetDescendants()) {
            if (!isA(desc, 'BasePart')) continue;
            const partCf = desc.props.CFrame instanceof CFrame ? desc.props.CFrame : CFrame.identity;
            const nextCf = targetCFrame.ToWorldSpace(invPivot.ToWorldSpace(partCf));
            setProperty(desc, 'CFrame', nextCf);
          }
          if (Object.prototype.hasOwnProperty.call(inst.props, 'WorldPivot')) {
            setProperty(inst, 'WorldPivot', targetCFrame);
          }
        }
      },
      GetBoundingBox(): [CFrame, Vector3] {
        const parts: StudioInstance[] = isA(inst, 'BasePart')
          ? [inst]
          : inst.GetDescendants().filter((d) => isA(d, 'BasePart'));
        if (parts.length === 0) {
          return [inst.GetPivot(), Vector3.zero];
        }
        let minX = Infinity;
        let minY = Infinity;
        let minZ = Infinity;
        let maxX = -Infinity;
        let maxY = -Infinity;
        let maxZ = -Infinity;
        for (const pt of parts) {
          const cf = pt.props.CFrame instanceof CFrame ? pt.props.CFrame : CFrame.identity;
          const sz = pt.props.Size instanceof Vector3 ? pt.props.Size : new Vector3(4, 1, 2);
          const hx = Math.abs(sz.x) * 0.5;
          const hy = Math.abs(sz.y) * 0.5;
          const hz = Math.abs(sz.z) * 0.5;
          const ex = Math.abs(cf.r00) * hx + Math.abs(cf.r01) * hy + Math.abs(cf.r02) * hz;
          const ey = Math.abs(cf.r10) * hx + Math.abs(cf.r11) * hy + Math.abs(cf.r12) * hz;
          const ez = Math.abs(cf.r20) * hx + Math.abs(cf.r21) * hy + Math.abs(cf.r22) * hz;
          minX = Math.min(minX, cf.x - ex);
          minY = Math.min(minY, cf.y - ey);
          minZ = Math.min(minZ, cf.z - ez);
          maxX = Math.max(maxX, cf.x + ex);
          maxY = Math.max(maxY, cf.y + ey);
          maxZ = Math.max(maxZ, cf.z + ez);
        }
        const center = new CFrame((minX + maxX) * 0.5, (minY + maxY) * 0.5, (minZ + maxZ) * 0.5);
        const size = new Vector3(maxX - minX, maxY - minY, maxZ - minZ);
        return [center, size];
      },
      GetScale(): number {
        return modelScale;
      },
      ScaleTo(newScale: number): void {
        if (inst.destroyed || !Number.isFinite(newScale) || newScale <= 0) return;
        const clamped = Math.max(1e-4, newScale);
        const ratio = clamped / modelScale;
        if (Math.abs(ratio - 1) < 1e-9) return;
        const pivot = inst.GetPivot();
        for (const desc of inst.GetDescendants()) {
          if (!isA(desc, 'BasePart')) continue;
          const cf = desc.props.CFrame instanceof CFrame ? desc.props.CFrame : CFrame.identity;
          const rel = cf.Position.sub(pivot.Position).mul(ratio);
          const nextPos = pivot.Position.add(rel);
          setProperty(
            desc,
            'CFrame',
            new CFrame(
              nextPos.x,
              nextPos.y,
              nextPos.z,
              cf.r00,
              cf.r01,
              cf.r02,
              cf.r10,
              cf.r11,
              cf.r12,
              cf.r20,
              cf.r21,
              cf.r22
            )
          );
          if (desc.props.Size instanceof Vector3) {
            setProperty(desc, 'Size', desc.props.Size.mul(ratio));
          }
        }
        modelScale = clamped;
      },
      ClearAllChildren(): void {
        for (const child of inst.children.slice()) {
          destroy(child);
        }
      },
      Clone(): StudioInstance | null {
        return cloneInstance(inst);
      },
      IsA(targetClass: string): boolean {
        return isA(inst, targetClass);
      },
      Destroy() {
        destroy(inst);
      },
    };

    instances.set(id, inst);
    return inst;
  }

  function resolveInstanceArg(target: unknown): StudioInstance | null {
    if (typeof target === 'number' && Number.isFinite(target)) {
      return instances.get(Math.trunc(target)) ?? null;
    }
    const o = asObj(target);
    if (o && o.__rbxType === 'Instance') return target as StudioInstance;
    return null;
  }

  function createInstance(className: string, parent?: unknown): StudioInstance {
    if (!classMap.has(className)) {
      lastError = `Unknown class '${className}'`;
      throw new Error(lastError);
    }
    const inst = createRawInstance(className, className);
    if (parent !== undefined && parent !== null) {
      const resolvedParent = resolveInstanceArg(parent);
      if (resolvedParent) {
        reparent(inst, resolvedParent);
      }
    }
    return inst;
  }

  const newInstance = createInstance;

  function methodCall(instance: unknown, method: string, args: unknown[] = []): unknown {
    const inst = resolveInstanceArg(instance);
    if (!inst) {
      lastError = `methodCall target is not a valid Instance`;
      return undefined;
    }
    const a = Array.isArray(args) ? args : [];
    switch (method) {
      case 'FindFirstChild':
        return inst.FindFirstChild(String(a[0] ?? ''), Boolean(a[1]));
      case 'FindFirstChildOfClass':
        return inst.FindFirstChildOfClass(String(a[0] ?? ''));
      case 'FindFirstChildWhichIsA':
        return inst.FindFirstChildWhichIsA(String(a[0] ?? ''), Boolean(a[1]));
      case 'FindFirstDescendant':
        return inst.FindFirstDescendant(String(a[0] ?? ''));
      case 'WaitForChild':
        return inst.WaitForChild(
          String(a[0] ?? ''),
          typeof a[1] === 'number' ? a[1] : undefined
        );
      case 'FindFirstAncestor':
        return inst.FindFirstAncestor(String(a[0] ?? ''));
      case 'FindFirstAncestorOfClass':
        return inst.FindFirstAncestorOfClass(String(a[0] ?? ''));
      case 'FindFirstAncestorWhichIsA':
        return inst.FindFirstAncestorWhichIsA(String(a[0] ?? ''));
      case 'IsDescendantOf':
        return inst.IsDescendantOf(resolveInstanceArg(a[0]));
      case 'IsAncestorOf':
        return inst.IsAncestorOf(resolveInstanceArg(a[0]));
      case 'GetChildren':
        return inst.GetChildren();
      case 'GetDescendants':
        return inst.GetDescendants();
      case 'GetFullName':
        return inst.GetFullName();
      case 'GetDebugId':
        return inst.GetDebugId();
      case 'IsA':
        return inst.IsA(String(a[0] ?? ''));
      case 'Clone':
        return inst.Clone();
      case 'ClearAllChildren':
        inst.ClearAllChildren();
        return undefined;
      case 'GetAttribute':
        return inst.GetAttribute(String(a[0] ?? ''));
      case 'SetAttribute':
        inst.SetAttribute(String(a[0] ?? ''), a[1]);
        return undefined;
      case 'GetAttributes':
        return inst.GetAttributes();
      case 'AddTag':
        inst.AddTag(String(a[0] ?? ''));
        return undefined;
      case 'RemoveTag':
        inst.RemoveTag(String(a[0] ?? ''));
        return undefined;
      case 'HasTag':
        return inst.HasTag(String(a[0] ?? ''));
      case 'GetTags':
        return inst.GetTags();
      case 'GetPivot':
        return inst.GetPivot();
      case 'PivotTo':
        if (a[0] instanceof CFrame) inst.PivotTo(a[0]);
        return undefined;
      case 'GetBoundingBox':
        return inst.GetBoundingBox();
      case 'GetScale':
        return inst.GetScale();
      case 'ScaleTo':
        if (typeof a[0] === 'number') inst.ScaleTo(a[0]);
        return undefined;
      case 'Destroy':
        inst.Destroy();
        return undefined;
      case 'GetPropertyChangedSignal':
        return inst.GetPropertyChangedSignal(String(a[0] ?? ''));
      case 'GetAttributeChangedSignal':
        return inst.GetAttributeChangedSignal(String(a[0] ?? ''));
      case 'IsPropertyModified':
        return inst.IsPropertyModified(String(a[0] ?? ''));
      case 'ResetPropertyToDefault':
        return inst.ResetPropertyToDefault(String(a[0] ?? ''));
      case 'GetModifiedProperties':
        return inst.GetModifiedProperties();
      case 'GetTouchingParts':
        return inst.GetTouchingParts();
      default:
        lastError = `Unknown method '${method}' on class '${inst.ClassName}'`;
        return undefined;
    }
  }

  function destroy(instance: unknown): void {
    const o = asObj(instance);
    if (!o || o.__rbxType !== 'Instance') return;
    const inst = instance as StudioInstance;
    if (inst.destroyed) return;
    inst.destroyed = true;
    inst.events.Destroying?.Fire();
    for (const child of inst.children.slice()) {
      destroy(child);
    }
    reparent(inst, null);
    for (const sig of Object.values(inst.events)) {
      sig.DisconnectAll();
    }
    for (const sig of Object.values(inst.propertySignals)) {
      sig.DisconnectAll();
    }
    for (const sig of Object.values(inst.attributeSignals)) {
      sig.DisconnectAll();
    }
    if (inst.tags.size > 0) {
      const removedTags = Array.from(inst.tags);
      inst.tags.clear();
      for (const tag of removedTags) {
        tagRemovedSignals.get(tag)?.Fire(inst);
      }
    }
    for (const k of Object.keys(inst.attributes)) {
      delete inst.attributes[k];
    }
    instances.delete(inst.id);
    if (services.get(inst.ClassName) === inst) {
      services.delete(inst.ClassName);
    }
  }

  function getInstance(id: number): StudioInstance | null {
    return instances.get(id) ?? null;
  }

  function getInstanceByPath(path: string): StudioInstance | null {
    if (!path) return null;
    const clean = path.trim();
    if (clean === 'game' || clean === 'Game' || clean === 'DataModel') return dataModel;
    const parts = clean.split('.').filter(Boolean);
    if (parts[0] === 'game' || parts[0] === 'Game' || parts[0] === 'DataModel') parts.shift();
    let cur: StudioInstance | null = dataModel;
    for (const part of parts) {
      if (!cur) return null;
      cur = cur.FindFirstChild(part, false);
    }
    return cur;
  }

  function getProperty(instance: unknown, name: string): unknown {
    const o = asObj(instance);
    if (!o || o.__rbxType !== 'Instance') return undefined;
    const inst = instance as StudioInstance;
    if (name === 'ClassName') return inst.ClassName;
    if (name === 'Name') return inst.Name;
    if (name === 'Parent') return inst.Parent;
    if (Object.prototype.hasOwnProperty.call(inst.props, name)) {
      return inst.props[name];
    }
    if (Object.prototype.hasOwnProperty.call(inst.events, name)) {
      return inst.events[name];
    }
    return undefined;
  }

  function setProperty(instance: unknown, name: string, value: unknown): boolean {
    const o = asObj(instance);
    if (!o || o.__rbxType !== 'Instance') {
      lastError = 'setProperty target is not an Instance';
      return false;
    }
    const inst = instance as StudioInstance;
    if (inst.destroyed) {
      lastError = `Cannot set property '${name}' on destroyed Instance '${inst.Name}'`;
      return false;
    }
    if (name === 'ClassName') {
      lastError = 'ClassName is read-only';
      return false;
    }
    if (name === 'Parent') {
      if (value === null || value === undefined) {
        reparent(inst, null);
        return true;
      }
      const resolved = resolveInstanceArg(value);
      if (!resolved) {
        lastError = 'Parent must be an Instance or null';
        return false;
      }
      if (resolved.destroyed) {
        lastError = `Cannot parent '${inst.Name}' to destroyed Instance '${resolved.Name}'`;
        return false;
      }
      return reparent(inst, resolved);
    }
    if (name === 'Name') {
      if (typeof value !== 'string') {
        lastError = `Expected string for 'Name', got ${typeof value}`;
        return false;
      }
      inst.Name = value;
      inst.props.Name = value;
      inst.events.Changed?.Fire('Name');
      inst.propertySignals.Name?.Fire();
      return true;
    }

    const mergedProps = getMergedProperties(inst.ClassName);
    const def = mergedProps.get(name);
    if (!def) {
      lastError = `Property '${name}' does not exist on class '${inst.ClassName}'`;
      return false;
    }
    if (def.readonly) {
      lastError = `Property '${name}' on class '${inst.ClassName}' is read-only`;
      return false;
    }

    const coerced = coerceValue(def, value, enumMap, isA, getInstance);
    if (!coerced.ok) {
      lastError = coerced.error;
      return false;
    }
    inst.props[name] = coerced.value;
    inst.events.Changed?.Fire(name);
    inst.propertySignals[name]?.Fire();

    // Roblox Studio 0.751 BasePart property synchronization (CFrame <-> Position/Orientation, BrickColor -> Color)
    if (isA(inst, 'BasePart')) {
      const RAD_TO_DEG = 180 / Math.PI;
      const DEG_TO_RAD = Math.PI / 180;
      const emitSynced = (propName: string, propVal: unknown) => {
        if (!Object.prototype.hasOwnProperty.call(inst.props, propName)) return;
        inst.props[propName] = propVal;
        inst.events.Changed?.Fire(propName);
        inst.propertySignals[propName]?.Fire();
      };
      if (name === 'Position' && coerced.value instanceof Vector3) {
        const curCf = inst.props.CFrame instanceof CFrame ? inst.props.CFrame : CFrame.identity;
        const p = coerced.value;
        emitSynced(
          'CFrame',
          new CFrame(
            p.x,
            p.y,
            p.z,
            curCf.r00,
            curCf.r01,
            curCf.r02,
            curCf.r10,
            curCf.r11,
            curCf.r12,
            curCf.r20,
            curCf.r21,
            curCf.r22
          )
        );
      } else if (name === 'Orientation' && coerced.value instanceof Vector3) {
        const curCf = inst.props.CFrame instanceof CFrame ? inst.props.CFrame : CFrame.identity;
        const o = coerced.value;
        const rot = CFrame.fromOrientation(o.x * DEG_TO_RAD, o.y * DEG_TO_RAD, o.z * DEG_TO_RAD);
        emitSynced(
          'CFrame',
          new CFrame(
            curCf.x,
            curCf.y,
            curCf.z,
            rot.r00,
            rot.r01,
            rot.r02,
            rot.r10,
            rot.r11,
            rot.r12,
            rot.r20,
            rot.r21,
            rot.r22
          )
        );
      } else if (name === 'CFrame' && coerced.value instanceof CFrame) {
        const cf = coerced.value;
        emitSynced('Position', cf.Position);
        const [rx, ry, rz] = cf.ToOrientation();
        emitSynced('Orientation', new Vector3(rx * RAD_TO_DEG, ry * RAD_TO_DEG, rz * RAD_TO_DEG));
      } else if (name === 'BrickColor' && coerced.value instanceof BrickColor) {
        emitSynced('Color', coerced.value.Color);
      }
    }
    return true;
  }

  function connect(signal: unknown, fn: (args: unknown[]) => void): () => void {
    if (signal instanceof RBXScriptSignal) {
      const conn = signal.Connect((...args: unknown[]) => {
        fn(args);
      });
      return () => conn.Disconnect();
    }
    throw new Error('connect target is not an RBXScriptSignal');
  }

  function getService(name: string): StudioInstance {
    const existing = services.get(name);
    if (existing) return existing;
    // Only instantiate real classes present in the recovered registry
    const cls = classMap.has(name) ? name : null;
    if (!cls) {
      lastError = `Unknown service '${name}'`;
      throw new Error(lastError);
    }
    const svc = createRawInstance(cls, cls);
    services.set(name, svc);
    reparent(svc, dataModel);
    return svc;
  }

  function findService(name: string): StudioInstance | null {
    return services.get(name) ?? null;
  }

  function getServices(): StudioInstance[] {
    return Array.from(services.values());
  }

  const tagAddedSignals = new Map<string, RBXScriptSignal>();
  const tagRemovedSignals = new Map<string, RBXScriptSignal>();
  const dataStoreBuckets = new Map<string, Map<string, { value: unknown; version: number }>>();

  function getInstanceAddedSignal(tag: string): RBXScriptSignal {
    let sig = tagAddedSignals.get(tag);
    if (!sig) {
      sig = new RBXScriptSignal(`TagAdded_${tag}`);
      tagAddedSignals.set(tag, sig);
    }
    return sig;
  }

  function getInstanceRemovedSignal(tag: string): RBXScriptSignal {
    let sig = tagRemovedSignals.get(tag);
    if (!sig) {
      sig = new RBXScriptSignal(`TagRemoved_${tag}`);
      tagRemovedSignals.set(tag, sig);
    }
    return sig;
  }

  function matchesOverlapParams(inst: StudioInstance, params?: OverlapParams): boolean {
    if (!params) return true;
    if (params.RespectCanCollide && inst.props.CanCollide === false) return false;
    if (
      params.CollisionGroup &&
      params.CollisionGroup !== 'Default' &&
      typeof inst.props.CollisionGroup === 'string' &&
      inst.props.CollisionGroup !== params.CollisionGroup
    ) {
      return false;
    }
    const filters = params.FilterDescendantsInstances;
    if (filters.length > 0) {
      const hitFilter = filters.some((f) => f === inst || inst.IsDescendantOf(f));
      if (params.FilterType === 'Include') return hitFilter;
      if (hitFilter) return false;
    } else if (params.FilterType === 'Include') {
      return false;
    }
    return true;
  }

  function partWorldCenterAndHalfExtents(pt: StudioInstance): { c: Vector3; h: Vector3 } {
    const cf = pt.props.CFrame instanceof CFrame ? pt.props.CFrame : null;
    const pos = cf
      ? cf.Position
      : pt.props.Position instanceof Vector3
        ? pt.props.Position
        : Vector3.zero;
    const sz = pt.props.Size instanceof Vector3 ? pt.props.Size : new Vector3(4, 1, 2);
    const hx = Math.abs(sz.x) * 0.5;
    const hy = Math.abs(sz.y) * 0.5;
    const hz = Math.abs(sz.z) * 0.5;
    if (!cf) return { c: pos, h: new Vector3(hx, hy, hz) };
    return {
      c: pos,
      h: new Vector3(
        Math.abs(cf.r00) * hx + Math.abs(cf.r01) * hy + Math.abs(cf.r02) * hz,
        Math.abs(cf.r10) * hx + Math.abs(cf.r11) * hy + Math.abs(cf.r12) * hz,
        Math.abs(cf.r20) * hx + Math.abs(cf.r21) * hy + Math.abs(cf.r22) * hz
      ),
    };
  }

  function getPartBoundsInRadius(
    position: Vector3,
    radius: number,
    params?: OverlapParams
  ): StudioInstance[] {
    const r = Math.max(0, Number(radius) || 0);
    const rSq = r * r;
    const maxParts = params && params.MaxParts > 0 ? params.MaxParts : Infinity;
    const out: StudioInstance[] = [];
    for (const inst of instances.values()) {
      if (out.length >= maxParts) break;
      if (inst.destroyed || !isA(inst, 'BasePart')) continue;
      if (!matchesOverlapParams(inst, params)) continue;
      const { c, h } = partWorldCenterAndHalfExtents(inst);
      const dx = Math.max(Math.abs(position.x - c.x) - h.x, 0);
      const dy = Math.max(Math.abs(position.y - c.y) - h.y, 0);
      const dz = Math.max(Math.abs(position.z - c.z) - h.z, 0);
      if (dx * dx + dy * dy + dz * dz <= rSq) out.push(inst);
    }
    return out;
  }

  function getPartBoundsInBox(
    cframe: CFrame,
    size: Vector3,
    params?: OverlapParams
  ): StudioInstance[] {
    const hx = Math.abs(size.x) * 0.5;
    const hy = Math.abs(size.y) * 0.5;
    const hz = Math.abs(size.z) * 0.5;
    const boxHalf = new Vector3(
      Math.abs(cframe.r00) * hx + Math.abs(cframe.r01) * hy + Math.abs(cframe.r02) * hz,
      Math.abs(cframe.r10) * hx + Math.abs(cframe.r11) * hy + Math.abs(cframe.r12) * hz,
      Math.abs(cframe.r20) * hx + Math.abs(cframe.r21) * hy + Math.abs(cframe.r22) * hz
    );
    const bc = cframe.Position;
    const maxParts = params && params.MaxParts > 0 ? params.MaxParts : Infinity;
    const out: StudioInstance[] = [];
    for (const inst of instances.values()) {
      if (out.length >= maxParts) break;
      if (inst.destroyed || !isA(inst, 'BasePart')) continue;
      if (!matchesOverlapParams(inst, params)) continue;
      const { c, h } = partWorldCenterAndHalfExtents(inst);
      if (
        Math.abs(bc.x - c.x) <= boxHalf.x + h.x &&
        Math.abs(bc.y - c.y) <= boxHalf.y + h.y &&
        Math.abs(bc.z - c.z) <= boxHalf.z + h.z
      ) {
        out.push(inst);
      }
    }
    return out;
  }

  function getPartsInPart(part: StudioInstance, params?: OverlapParams): StudioInstance[] {
    if (!part || part.destroyed || !isA(part, 'BasePart')) return [];
    const cf =
      part.props.CFrame instanceof CFrame
        ? part.props.CFrame
        : new CFrame(
            part.props.Position instanceof Vector3 ? part.props.Position.x : 0,
            part.props.Position instanceof Vector3 ? part.props.Position.y : 0,
            part.props.Position instanceof Vector3 ? part.props.Position.z : 0
          );
    const sz = part.props.Size instanceof Vector3 ? part.props.Size : new Vector3(4, 1, 2);
    return getPartBoundsInBox(cf, sz, params).filter((hit) => hit !== part);
  }

  function getDataStore(name: string, scope = 'global'): StudioDataStore {
    const bucketKey = `${name}\0${scope}`;
    let bucket = dataStoreBuckets.get(bucketKey);
    if (!bucket) {
      bucket = new Map();
      dataStoreBuckets.set(bucketKey, bucket);
    }
    const cloneJson = (v: unknown): unknown =>
      v === undefined ? undefined : JSON.parse(JSON.stringify(v));
    return {
      name,
      scope,
      GetAsync: async (key: string) => {
        const entry = bucket!.get(key);
        return entry ? cloneJson(entry.value) : null;
      },
      SetAsync: async (key: string, value: unknown) => {
        const prev = bucket!.get(key);
        const version = (prev?.version ?? 0) + 1;
        bucket!.set(key, { value: cloneJson(value), version });
        return `v${version}`;
      },
      UpdateAsync: async (key: string, transform: (current: unknown) => unknown) => {
        const prev = bucket!.get(key);
        const nextVal = transform(prev ? cloneJson(prev.value) : null);
        if (nextVal === undefined) {
          return prev ? cloneJson(prev.value) : null;
        }
        const version = (prev?.version ?? 0) + 1;
        bucket!.set(key, { value: cloneJson(nextVal), version });
        return cloneJson(nextVal);
      },
      RemoveAsync: async (key: string) => {
        const prev = bucket!.get(key);
        bucket!.delete(key);
        return prev ? cloneJson(prev.value) : null;
      },
      IncrementAsync: async (key: string, delta = 1) => {
        const prev = bucket!.get(key);
        const base = typeof prev?.value === 'number' && Number.isFinite(prev.value) ? prev.value : 0;
        const next = Math.trunc(base + (Number(delta) || 0));
        const version = (prev?.version ?? 0) + 1;
        bucket!.set(key, { value: next, version });
        return next;
      },
      ListKeysAsync: async (prefix = '') => {
        const keys: string[] = [];
        for (const k of bucket!.keys()) {
          if (!prefix || k.startsWith(prefix)) keys.push(k);
        }
        return keys.sort();
      },
    };
  }

  function getOrderedDataStore(name: string, scope = 'global'): StudioOrderedDataStore {
    const bucketKey = `ordered\0${name}\0${scope}`;
    let bucket = dataStoreBuckets.get(bucketKey);
    if (!bucket) {
      bucket = new Map();
      dataStoreBuckets.set(bucketKey, bucket);
    }
    return {
      name,
      scope,
      GetAsync: async (key: string) => {
        const entry = bucket!.get(key);
        return entry && typeof entry.value === 'number' ? entry.value : null;
      },
      SetAsync: async (key: string, value: number) => {
        const n = Math.trunc(Number(value));
        if (!Number.isFinite(n)) throw new Error('OrderedDataStore value must be a finite integer');
        const prev = bucket!.get(key);
        const version = (prev?.version ?? 0) + 1;
        bucket!.set(key, { value: n, version });
        return `v${version}`;
      },
      IncrementAsync: async (key: string, delta = 1) => {
        const prev = bucket!.get(key);
        const base = typeof prev?.value === 'number' ? prev.value : 0;
        const next = Math.trunc(base + (Number(delta) || 0));
        const version = (prev?.version ?? 0) + 1;
        bucket!.set(key, { value: next, version });
        return next;
      },
      RemoveAsync: async (key: string) => {
        const prev = bucket!.get(key);
        bucket!.delete(key);
        return prev && typeof prev.value === 'number' ? prev.value : null;
      },
      GetSortedAsync: async (
        ascending: boolean,
        pageSize = 50,
        minValue = -Infinity,
        maxValue = Infinity
      ) => {
        const rows: Array<{ key: string; value: number }> = [];
        for (const [k, entry] of bucket!.entries()) {
          if (typeof entry.value !== 'number') continue;
          if (entry.value < minValue || entry.value > maxValue) continue;
          rows.push({ key: k, value: entry.value });
        }
        rows.sort((a, b) => (ascending ? a.value - b.value : b.value - a.value));
        return rows.slice(0, Math.max(1, Math.min(100, Math.trunc(pageSize) || 50)));
      },
    };
  }

  function raycast(
    origin: Vector3,
    direction: Vector3,
    params?: RaycastParams
  ): { Instance: StudioInstance; Position: Vector3; Normal: Vector3; Distance: number } | null {
    const dirLen = direction.Magnitude;
    if (dirLen < 1e-8) return null;
    const dir = direction.mul(1 / dirLen);
    let bestT = dirLen;
    let bestInst: StudioInstance | null = null;
    let bestNormal = new Vector3(0, 1, 0);

    for (const inst of instances.values()) {
      if (inst.destroyed || !isA(inst, 'BasePart')) continue;
      if (params) {
        if (params.RespectCanCollide && inst.props.CanCollide === false) continue;
        if (
          params.CollisionGroup &&
          params.CollisionGroup !== 'Default' &&
          typeof inst.props.CollisionGroup === 'string' &&
          inst.props.CollisionGroup !== params.CollisionGroup
        ) {
          continue;
        }
        const filters = params.FilterDescendantsInstances;
        if (filters.length > 0) {
          const hitFilter = filters.some((f) => f === inst || inst.IsDescendantOf(f));
          if (params.FilterType === 'Include') {
            if (!hitFilter) continue;
          } else if (hitFilter) {
            continue;
          }
        } else if (params.FilterType === 'Include') {
          continue;
        }
      }
      const cf =
        inst.props.CFrame instanceof CFrame
          ? inst.props.CFrame
          : new CFrame(
              inst.props.Position instanceof Vector3 ? inst.props.Position.x : 0,
              inst.props.Position instanceof Vector3 ? inst.props.Position.y : 0,
              inst.props.Position instanceof Vector3 ? inst.props.Position.z : 0
            );
      const sz = inst.props.Size instanceof Vector3 ? inst.props.Size : new Vector3(4, 1, 2);
      const lo = cf.PointToObjectSpace(origin);
      const ld = cf.VectorToObjectSpace(dir);
      const hx = Math.abs(sz.x) * 0.5;
      const hy = Math.abs(sz.y) * 0.5;
      const hz = Math.abs(sz.z) * 0.5;
      let tMin = 0;
      let tMax = bestT;
      let hitAxis = -1;
      let hitSign = 1;
      const axes: Array<[number, number, number]> = [
        [lo.x, ld.x, hx],
        [lo.y, ld.y, hy],
        [lo.z, ld.z, hz],
      ];
      let miss = false;
      for (let i = 0; i < 3; i++) {
        const [o, d, h] = axes[i];
        if (Math.abs(d) < 1e-8) {
          if (o < -h || o > h) {
            miss = true;
            break;
          }
          continue;
        }
        let t1 = (-h - o) / d;
        let t2 = (h - o) / d;
        let sign = -1;
        if (t1 > t2) {
          const tmp = t1;
          t1 = t2;
          t2 = tmp;
          sign = 1;
        }
        if (t1 > tMin) {
          tMin = t1;
          hitAxis = i;
          hitSign = sign;
        }
        if (t2 < tMax) tMax = t2;
        if (tMin > tMax) {
          miss = true;
          break;
        }
      }
      if (!miss && tMin >= 0 && tMin <= bestT) {
        bestT = tMin;
        bestInst = inst;
        const ln =
          hitAxis === 0
            ? new Vector3(hitSign, 0, 0)
            : hitAxis === 1
              ? new Vector3(0, hitSign, 0)
              : hitAxis === 2
                ? new Vector3(0, 0, hitSign)
                : new Vector3(0, 1, 0);
        bestNormal = cf.VectorToWorldSpace(ln).Unit;
      }
    }
    if (!bestInst) return null;
    return {
      Instance: bestInst,
      Position: origin.add(dir.mul(bestT)),
      Normal: bestNormal,
      Distance: bestT,
    };
  }

  function getTagged(tag: string): StudioInstance[] {
    if (!tag) return [];
    const out: StudioInstance[] = [];
    for (const inst of instances.values()) {
      if (!inst.destroyed && inst.tags.has(tag)) out.push(inst);
    }
    return out;
  }

  function getInstancesWhichIsA(className: string): StudioInstance[] {
    if (!className) return [];
    const out: StudioInstance[] = [];
    for (const inst of instances.values()) {
      if (!inst.destroyed && isA(inst, className)) out.push(inst);
    }
    return out;
  }

  function getEnumItem(enumName: string, item: string): EnumItemValue | null {
    return enumMap.get(enumName)?.get(item) ?? null;
  }

  function getEnumItems(enumName: string): EnumItemValue[] {
    const map = enumMap.get(enumName);
    return map ? Array.from(map.values()) : [];
  }

  function getStats() {
    return {
      instances: instances.size,
      services: services.size,
      classes: classMap.size,
    };
  }

  function loadExplorerTree(tree: ExplorerTreeInput): {
    loaded: number;
    skipped: number;
    rootIds: number[];
  } {
    const nodes = Array.isArray(tree?.nodes) ? tree.nodes : [];
    const byTreeId = new Map<number, StudioInstance>();
    const rootIds: number[] = [];
    let loaded = 0;
    let skipped = 0;

    // Pass 1: instantiate every node whose class exists in the recovered registry
    for (const node of nodes) {
      if (!node || !classMap.has(node.className)) {
        skipped++;
        continue;
      }
      const inst = createRawInstance(node.className, node.name || node.className);
      byTreeId.set(node.id, inst);
      loaded++;
    }

    // Pass 2: link parent/child hierarchy without recursive AncestryChanged churn
    for (const node of nodes) {
      const inst = byTreeId.get(node.id);
      if (!inst) continue;
      const parent =
        node.parentId === null || node.parentId === undefined
          ? dataModel
          : (byTreeId.get(node.parentId) ?? dataModel);
      inst.Parent = parent;
      inst.props.Parent = parent;
      parent.children.push(inst);
      if (parent === dataModel) {
        rootIds.push(inst.id);
      }
    }

    return { loaded, skipped, rootIds };
  }

  // Create DataModel root and core Explorer tree services if present in registry
  const dataModelClass = classMap.has('DataModel') ? 'DataModel' : 'Instance';
  const dataModel = createRawInstance(dataModelClass, 'Game');
  for (const svcName of CORE_EXPLORER_SERVICES) {
    if (classMap.has(svcName)) {
      getService(svcName);
    }
  }
  if (opts.explorerTree) {
    loadExplorerTree(opts.explorerTree);
  }

  function serializeValue(val: unknown): unknown {
    if (val === null || val === undefined) return null;
    if (typeof val === 'string' || typeof val === 'number' || typeof val === 'boolean') return val;
    if (val instanceof Vector3) return { __rbxType: 'Vector3', x: val.x, y: val.y, z: val.z };
    if (val instanceof Vector2) return { __rbxType: 'Vector2', x: val.x, y: val.y };
    if (val instanceof Vector3int16) return { __rbxType: 'Vector3int16', x: val.x, y: val.y, z: val.z };
    if (val instanceof Vector2int16) return { __rbxType: 'Vector2int16', x: val.x, y: val.y };
    if (val instanceof CFrame) return { __rbxType: 'CFrame', components: val.GetComponents() };
    if (val instanceof Color3) return { __rbxType: 'Color3', r: val.r, g: val.g, b: val.b };
    if (val instanceof Color3uint8) return { __rbxType: 'Color3uint8', r: val.r, g: val.g, b: val.b };
    if (val instanceof UDim) return { __rbxType: 'UDim', Scale: val.Scale, Offset: val.Offset };
    if (val instanceof UDim2) {
      return {
        __rbxType: 'UDim2',
        X: { Scale: val.X.Scale, Offset: val.X.Offset },
        Y: { Scale: val.Y.Scale, Offset: val.Y.Offset },
      };
    }
    if (val instanceof BrickColor) return { __rbxType: 'BrickColor', Number: val.Number, Name: val.Name };
    if (val instanceof Rect) {
      return {
        __rbxType: 'Rect',
        Min: { x: val.Min.x, y: val.Min.y },
        Max: { x: val.Max.x, y: val.Max.y },
      };
    }
    if (val instanceof Region3int16) {
      return {
        __rbxType: 'Region3int16',
        Min: { x: val.Min.x, y: val.Min.y, z: val.Min.z },
        Max: { x: val.Max.x, y: val.Max.y, z: val.Max.z },
      };
    }
    if (val instanceof NumberRange) return { __rbxType: 'NumberRange', Min: val.Min, Max: val.Max };
    if (val instanceof NumberSequence) return { __rbxType: 'NumberSequence', Keypoints: val.Keypoints };
    if (val instanceof ColorSequence) {
      return {
        __rbxType: 'ColorSequence',
        Keypoints: val.Keypoints.map((k) => ({
          Time: k.Time,
          Value: { __rbxType: 'Color3', r: k.Value.r, g: k.Value.g, b: k.Value.b },
        })),
      };
    }
    if (val instanceof Font) {
      return { __rbxType: 'Font', Family: val.Family, Weight: val.Weight, Style: val.Style };
    }
    if (val instanceof PhysicalProperties) {
      return {
        __rbxType: 'PhysicalProperties',
        Density: val.Density,
        Friction: val.Friction,
        Elasticity: val.Elasticity,
        FrictionWeight: val.FrictionWeight,
        ElasticityWeight: val.ElasticityWeight,
      };
    }
    if (val instanceof Content) {
      return {
        __rbxType: 'Content',
        SourceType: val.SourceType,
        Uri: val.Uri,
      };
    }
    if (val instanceof EnumItemValue) {
      return { __rbxType: 'EnumItem', EnumType: val.EnumType, Name: val.Name, Value: val.Value };
    }
    const o = asObj(val);
    if (o && o.__rbxType === 'Instance') {
      return { __rbxType: 'InstanceRef', id: o.id, ClassName: o.ClassName, Name: o.Name };
    }
    return val;
  }

  function serializeInstance(instance: unknown, recursive = false): Record<string, unknown> | null {
    const inst = resolveInstanceArg(instance);
    if (!inst) return null;
    const serializedProps: Record<string, unknown> = {};
    for (const [k, v] of Object.entries(inst.props)) {
      if (k === 'Parent') continue;
      serializedProps[k] = serializeValue(v);
    }
    const out: Record<string, unknown> = {
      id: inst.id,
      ClassName: inst.ClassName,
      Name: inst.Name,
      parentId: inst.Parent ? inst.Parent.id : null,
      props: serializedProps,
      attributes: inst.GetAttributes(),
      tags: inst.GetTags(),
    };
    if (recursive) {
      out.children = inst.children.map((c) => serializeInstance(c, true));
    }
    return out;
  }

  function deserializeInstance(
    snapshot: Record<string, unknown>,
    parent?: unknown
  ): StudioInstance | null {
    const idMap = new Map<number, StudioInstance>();
    const pendingRefs: Array<{ inst: StudioInstance; prop: string; refId: number }> = [];

    const buildNode = (
      snap: Record<string, unknown>,
      targetParent: StudioInstance | null
    ): StudioInstance | null => {
      if (!snap || typeof snap !== 'object') return null;
      const cls = typeof snap.ClassName === 'string' ? snap.ClassName : null;
      if (!cls || !classMap.has(cls)) {
        lastError = `Cannot deserialize unknown class '${String(cls)}'`;
        return null;
      }
      const inst = createRawInstance(cls, typeof snap.Name === 'string' ? snap.Name : cls);
      if (typeof snap.id === 'number' && Number.isFinite(snap.id)) {
        idMap.set(snap.id, inst);
      }
      const propsObj = asObj(snap.props);
      if (propsObj) {
        // Apply BrickColor before Color, and Position/Orientation before CFrame, so custom RGB and exact CFrame win.
        const deferred: Array<[string, unknown]> = [];
        for (const [k, v] of Object.entries(propsObj)) {
          if (k === 'ClassName' || k === 'Parent' || k === 'Name') continue;
          const vo = asObj(v);
          if (vo && vo.__rbxType === 'InstanceRef') {
            if (typeof vo.id === 'number' && Number.isFinite(vo.id)) {
              pendingRefs.push({ inst, prop: k, refId: vo.id });
            }
            continue;
          }
          if (k === 'Color' || k === 'CFrame') {
            deferred.push([k, v]);
            continue;
          }
          setProperty(inst, k, v);
        }
        for (const [k, v] of deferred) {
          setProperty(inst, k, v);
        }
      }
      const attrsObj = asObj(snap.attributes);
      if (attrsObj) {
        for (const [ak, av] of Object.entries(attrsObj)) {
          inst.SetAttribute(ak, av);
        }
      }
      if (Array.isArray(snap.tags)) {
        for (const tag of snap.tags) {
          if (typeof tag === 'string' && tag) inst.AddTag(tag);
        }
      }
      if (Array.isArray(snap.children)) {
        for (const childSnap of snap.children) {
          const co = asObj(childSnap);
          if (co) buildNode(co, inst);
        }
      }
      if (targetParent) reparent(inst, targetParent);
      return inst;
    };

    const resolvedParent =
      parent !== undefined && parent !== null ? resolveInstanceArg(parent) : null;
    const root = buildNode(snapshot, resolvedParent);
    for (const ref of pendingRefs) {
      const target = idMap.get(ref.refId) ?? instances.get(ref.refId) ?? null;
      if (target) {
        setProperty(ref.inst, ref.prop, target);
      }
    }
    return root;
  }

  const backend = createStudioBackendClient(opts.backend);

  return {
    getInstance,
    getInstanceByPath,
    createInstance,
    newInstance,
    methodCall,
    destroy,
    getProperty,
    setProperty,
    connect,
    getService,
    findService,
    getServices,
    getTagged,
    getInstanceAddedSignal,
    getInstanceRemovedSignal,
    getPartBoundsInRadius,
    getPartBoundsInBox,
    getPartsInPart,
    getDataStore,
    getOrderedDataStore,
    raycast,
    getInstancesWhichIsA,
    getEnumItem,
    getEnumItems,
    getStats,
    loadExplorerTree,
    game: dataModel,
    dataModel,
    Enums,
    isA,
    getClass: (className: string) => classMap.get(className) ?? null,
    getInheritanceChain,
    getSubclasses,
    getProperties: (className: string) => Array.from(getMergedProperties(className).values()),
    getEvents: (className: string) => Array.from(getMergedEvents(className).values()),
    getFunctions: (className: string) => Array.from(getMergedFunctions(className).values()),
    getLastError: () => lastError,
    serializeInstance,
    deserializeInstance,
    datatypes: STUDIO_DATATYPES,
    backend,
  };
}

// ============================================================================
// Live holyWisp C11 Backend HTTP Client (Roblox Studio 0.751 API Parity)
// Matches src/apps/roblox_api_compat.c and src/apps/rcc_rooms.c schemas.
// ============================================================================

export interface RobloxApiErrorEntry {
  code: number;
  message: string;
  subcode?: number;
  userFacingMessage?: string;
}

export class StudioApiError extends Error {
  readonly status: number;
  readonly url: string;
  readonly method: string;
  readonly errors: RobloxApiErrorEntry[];
  readonly code?: string | number;
  readonly retryAfterSec?: number;
  readonly rawBody: unknown;

  constructor(
    status: number,
    method: string,
    url: string,
    message: string,
    errors: RobloxApiErrorEntry[] = [],
    rawBody: unknown = null,
    code?: string | number,
    retryAfterSec?: number
  ) {
    super(message);
    this.name = 'StudioApiError';
    this.status = status;
    this.method = method;
    this.url = url;
    this.errors = errors;
    this.rawBody = rawBody;
    this.code = code;
    this.retryAfterSec = retryAfterSec;
  }
}

export interface StudioBackendOptions {
  baseUrl?: string;
  fetchImpl?: typeof fetch;
  csrfToken?: string | null;
  cookie?: string | null;
  bearerToken?: string | null;
  defaultHeaders?: Record<string, string>;
  timeoutMs?: number;
  credentials?: RequestCredentials;
  onUnauthorized?: (err: StudioApiError) => void;
  onCsrfUpdated?: (token: string) => void;
}

export interface StudioAuthenticatedUser {
  id: number;
  name: string;
  displayName: string;
}

export interface StudioLoginResponse {
  success: boolean;
  user: {
    UserId: number;
    Username: string;
    AgeBracket: number;
    Roles: unknown[];
    Email: { value: string; isVerified: boolean };
    IsBanned: boolean;
  };
}

export interface StudioOAuthUserInfo {
  sub: string;
  id: number;
  name: string;
  nickname: string;
  preferred_username: string;
  created_at: number;
  exp: number;
  profile: string;
  email: string;
  email_verified: boolean;
  verified: boolean;
  age_bracket: string;
  premium: boolean;
  roles: unknown[];
  internal_user: boolean;
}

export interface StudioInfoResponse {
  version: string;
  studioLocale: string;
  isInternalUser: boolean;
}

export interface StudioUserSettingsResponse {
  theme: string;
  autoSaveEnabled: boolean;
  autoSaveIntervalMinutes: number;
}

export interface StudioGameTemplate {
  gameTemplateType: string;
  hasTutorials: boolean;
  universe: {
    id: number;
    name: string;
    description: string;
    isArchived: boolean;
    rootPlaceId: number;
    isActive: boolean;
    privacyType: string;
    creatorType: string;
    creatorTargetId: number;
    creatorName: string;
    created: string;
    updated: string;
  };
}

export interface StudioOpenPlaceResponse {
  teamCreateEnabled: boolean;
  universe: { Id: number };
  place: {
    Id: number;
    Name: string;
    Creator: { CreatorTargetId: number; CreatorType: string };
  };
}

export interface StudioUniverseConfiguration {
  id: number;
  name: string;
  description: string;
  genre: string;
  privacyType: string;
  universeAvatarType: string;
  isForSale: boolean;
  studioAccessToApisAllowed: boolean;
  allowPrivateServers: boolean;
  isCopyingAllowed: boolean;
  isActive: boolean;
  playableDevices: string[];
}

export interface StudioUniverseConfigurationPatch {
  name?: string;
  description?: string;
  genre?: string;
  privacyType?: string;
  universeAvatarType?: string;
  isForSale?: boolean;
  studioAccessToApisAllowed?: boolean;
  allowPrivateServers?: boolean;
  isCopyingAllowed?: boolean;
}

export interface StudioPlaceDetails {
  id: number;
  universeId: number;
  name: string;
  description: string;
  maxPlayerCount: number;
  allowPrivateServers: boolean;
  allowCopying: boolean;
  isRootPlace: boolean;
  currentSavedVersion: number;
}

export interface StudioPlacePatch {
  name?: string;
  description?: string;
  maxPlayerCount?: number;
  allowCopying?: boolean;
  allowPrivateServers?: boolean;
}

export interface StudioUniverseSummary {
  id: number;
  rootPlaceId: number;
  name: string;
  description: string;
  creatorType: string;
  creatorTargetId: number;
  creatorName: string;
  isActive: boolean;
  privacyType: string;
}

export interface StudioUniversePermission {
  universeId?: number;
  canManage: boolean;
  canCloudEdit: boolean;
}

export interface StudioAssetDeliveryLocation {
  assetFormat: string;
  location: string;
}

export interface StudioAssetDeliveryResponse {
  requestId: string;
  location?: string;
  locations?: StudioAssetDeliveryLocation[];
  isArchived?: boolean;
  isRecordable?: boolean;
  errors?: RobloxApiErrorEntry[];
}

export interface StudioAssetBatchRequestItem {
  requestId?: string;
  assetId: number;
  version?: number;
  assetType?: string;
}

export interface StudioCreatorStoreAsset {
  asset: {
    id: number;
    name: string;
    description: string;
    assetTypeId: number;
    isEndorsed: boolean;
    createdUtc: string;
    updatedUtc: string;
  };
  creator: {
    id: number;
    name: string;
    type: number;
    isVerifiedCreator: boolean;
  };
  voting: {
    showVotes: boolean;
    upVotes: number;
    downVotes: number;
    canVote: boolean;
    userVote: boolean | null;
    hasVoted: boolean;
    voteCount: number;
    upVotePercent: number;
  };
  fiatProduct: {
    purchasable: boolean;
    price: { quantity: { significand: number; exponent: number } };
  };
}

export interface StudioToolboxSearchResponse {
  totalResults: number;
  filteredKeyword: string;
  nextPageCursor: string | null;
  data: Array<{ id: number; searchResultSource?: string }>;
}

export interface StudioJoinGameResponse {
  jobId: string | null;
  status: number;
  statusData: unknown;
  joinScriptUrl: string | null;
  authenticationUrl: string | null;
  authenticationTicket: string | null;
  message: string;
  placeId?: number;
  roomId?: string;
  joinScript: Record<string, unknown> | null;
  queuePosition: number;
}

export interface StudioRccRoomCreateRequest {
  place: string;
  title?: string;
  isPrivate?: boolean;
  maxPlayers?: number;
}

export interface StudioOAuthTokenRequest {
  grant_type: 'authorization_code' | 'refresh_token' | string;
  code?: string;
  code_verifier?: string;
  refresh_token?: string;
  client_id?: string;
  scope?: string;
}

export interface StudioOAuthTokenResponse {
  access_token: string;
  refresh_token?: string;
  id_token?: string;
  token_type: string;
  expires_in: number;
  scope?: string;
}

export interface StudioThumbnailBatchRequestItem {
  requestId?: string;
  targetId: number;
  type: string;
  size?: string;
  format?: string;
  isCircular?: boolean;
}

export interface StudioRccRoomListOptions {
  place?: string;
  excludeFullGames?: boolean;
  sortOrder?: 'Asc' | 'Desc';
}

export interface StudioBackendClient {
  readonly baseUrl: string;
  getCsrfToken(): string | null;
  setCsrfToken(token: string | null): void;
  setCookie(cookie: string | null): void;
  setBearerToken(token: string | null): void;
  setPlaceContext(ctx: { placeId?: number | null; universeId?: number | null } | null): void;
  getPlaceContext(): { placeId?: number | null; universeId?: number | null } | null;
  request<T = unknown>(
    method: string,
    path: string,
    opts?: {
      query?: Record<string, string | number | boolean | undefined | null>;
      body?: unknown;
      headers?: Record<string, string>;
      rawBody?: BodyInit | Uint8Array;
      contentType?: string;
      timeoutMs?: number;
      signal?: AbortSignal;
      expectText?: boolean;
      expectBinary?: boolean;
    }
  ): Promise<{ status: number; headers: Headers; data: T }>;

  // Auth & Studio Session
  getAuthenticatedUser(): Promise<StudioAuthenticatedUser>;
  getAccountInfo(): Promise<Record<string, unknown>>;
  getMySettings(): Promise<Record<string, unknown>>;
  studioLogin(username: string): Promise<StudioLoginResponse>;
  login(username: string, password: string): Promise<Record<string, unknown>>;
  signup(username: string, password: string): Promise<Record<string, unknown>>;
  logout(): Promise<Record<string, unknown>>;
  getOAuthUserInfo(): Promise<StudioOAuthUserInfo>;
  createAuthTicket(): Promise<{ ticket: string | null; data: Record<string, unknown> }>;
  redeemAuthTicket(ticket?: string): Promise<Record<string, unknown>>;
  getStudioInfo(): Promise<StudioInfoResponse>;
  getStudioUserSettings(): Promise<StudioUserSettingsResponse>;
  getStudioNotifications(): Promise<{ notifications: unknown[]; data: unknown[] }>;
  filterText(text: string): Promise<{ filteredText: string; isFiltered: boolean }>;

  // Universes, Places & Publishing
  getGameTemplates(): Promise<{ data: StudioGameTemplate[] }>;
  openPlace(placeId: number): Promise<StudioOpenPlaceResponse>;
  getPlaceUniverse(placeId: number): Promise<{ universeId: number }>;
  getPlaceDefaultSettings(): Promise<Record<string, unknown>>;
  getPlace(placeId: number): Promise<StudioPlaceDetails>;
  updatePlace(placeId: number, patch: StudioPlacePatch): Promise<StudioPlaceDetails>;
  createUniverse(): Promise<{ universeId: number; rootPlaceId: number }>;
  multigetUniverses(ids?: number[]): Promise<{
    previousPageCursor: string | null;
    nextPageCursor: string | null;
    data: StudioUniverseSummary[];
  }>;
  multigetUniversePermissions(ids?: number[]): Promise<{ data: StudioUniversePermission[] }>;
  getUniversePermissions(universeId: number): Promise<StudioUniversePermission>;
  getUniverseConfiguration(universeId: number): Promise<StudioUniverseConfiguration>;
  updateUniverseConfiguration(
    universeId: number,
    patch: StudioUniverseConfigurationPatch
  ): Promise<StudioUniverseConfiguration>;
  activateUniverse(universeId: number): Promise<Record<string, unknown>>;
  deactivateUniverse(universeId: number): Promise<Record<string, unknown>>;
  getUniversePlaces(universeId: number): Promise<{ data: unknown[] }>;
  getCloudUniverse(universeId: number): Promise<Record<string, unknown>>;
  getCloudPlace(universeId: number, placeId: number): Promise<Record<string, unknown>>;
  canManageAsset(userId: number, assetId: number): Promise<{ Success: boolean; CanManage: boolean }>;
  uploadPlaceAsset(
    assetId: number,
    payload: Uint8Array | string,
    opts?: { isCloudEdit?: boolean; isNewAsset?: boolean; name?: string }
  ): Promise<number>;

  // OAuth2 / OIDC & ClientSettings
  getOidcConfiguration(): Promise<Record<string, unknown>>;
  exchangeOAuthToken(params: StudioOAuthTokenRequest): Promise<StudioOAuthTokenResponse>;
  introspectOAuthToken(token: string): Promise<Record<string, unknown>>;
  revokeOAuthToken(token: string): Promise<Record<string, unknown>>;
  getOAuthResources(token: string): Promise<Record<string, unknown>>;
  getOAuthCerts(): Promise<{ keys: unknown[] }>;
  getClientVersion(binaryType?: string): Promise<Record<string, unknown>>;
  getClientSettings(appName?: string): Promise<{ applicationSettings: Record<string, string> }>;

  // Plugins, Packages, Localization, Monetization, Thumbnails, Presence & Voice
  getStudioPlugins(): Promise<{ plugins: unknown[]; data: unknown[] }>;
  getPlacePackages(placeId: number): Promise<{ data: unknown[] }>;
  getSupportedLanguages(universeId: number): Promise<{ data: unknown[] }>;
  getAutoLocalizationTable(universeId: number): Promise<Record<string, unknown>>;
  getUniverseGamePasses(universeId: number): Promise<{ data: unknown[] }>;
  getUniverseDeveloperProducts(universeId: number): Promise<Record<string, unknown>>;
  getUniverseBadges(universeId: number): Promise<{ data: unknown[] }>;
  getUniversePrivateServers(universeId: number): Promise<{ data: unknown[] }>;
  getUniverseCreatorStats(universeId: number): Promise<Record<string, unknown>>;
  batchThumbnails(items: StudioThumbnailBatchRequestItem[]): Promise<{ data: unknown[] }>;
  getPlaceIcons(placeIds: number[], size?: string): Promise<{ data: unknown[] }>;
  getUsersPresence(userIds: number[]): Promise<{ userPresences: unknown[] }>;
  getUsersLastOnline(userIds: number[]): Promise<{ lastOnlineTimestamps: unknown[] }>;
  getVoiceUserSettings(): Promise<Record<string, unknown>>;
  setVoiceUserOptIn(isUserOptIn: boolean): Promise<{ isUserOptIn: boolean }>;

  // SignalR, Users, Groups, Games & Studio User Data
  negotiateSignalR(): Promise<Record<string, unknown>>;
  negotiateNotifications(): Promise<Record<string, unknown>>;
  getUserById(userId: number): Promise<Record<string, unknown>>;
  searchUsers(keyword: string, limit?: number): Promise<{ data: unknown[]; nextPageCursor: string | null }>;
  batchGetUsers(userIds: number[]): Promise<{ data: unknown[] }>;
  batchGetUsersByUsernames(usernames: string[]): Promise<{ data: unknown[] }>;
  batchGetUserProfiles(
    userIds: number[],
    fields?: string[]
  ): Promise<{ profileDetails: unknown[] }>;
  getUserGroupRoles(userId: number): Promise<{ data: unknown[] }>;
  getManageableGroups(): Promise<{ data: unknown[] }>;
  getCreatorHomeGroups(): Promise<{ groups: unknown[]; data: unknown[] }>;
  getGroupById(groupId: number): Promise<Record<string, unknown>>;
  getGroupRoles(groupId: number): Promise<{ groupId: number; roles: unknown[] }>;
  searchGroups(keyword: string, limit?: number): Promise<{ data: unknown[]; nextPageCursor: string | null }>;
  getGamesByUniverseIds(universeIds: number[]): Promise<{ data: unknown[] }>;
  multigetPlaceDetails(placeIds: number[]): Promise<unknown[]>;
  getPlaceSummary(): Promise<Record<string, unknown>>;
  getPublicGameServers(
    placeId: number,
    opts?: { limit?: number; sortOrder?: 'Asc' | 'Desc'; excludeFullGames?: boolean }
  ): Promise<{ data: unknown[]; nextPageCursor: string | null; previousPageCursor: string | null }>;
  getVipGameServers(
    placeId: number,
    opts?: { limit?: number; sortOrder?: 'Asc' | 'Desc' }
  ): Promise<{ data: unknown[]; nextPageCursor: string | null; previousPageCursor: string | null }>;
  getAssetQuotas(): Promise<{ quotas: unknown[] }>;
  getAssetLatestVersions(assetIds: number[]): Promise<{ data: unknown[] }>;
  getMarketplaceProductInfo(assetId: number): Promise<Record<string, unknown>>;
  getStudioData(key?: string): Promise<Record<string, unknown>>;
  setStudioData(key: string, data: Record<string, unknown>): Promise<Record<string, unknown>>;
  getPluginPermissions(): Promise<unknown[]>;
  getVoiceUniverseSettings(universeId: number): Promise<Record<string, unknown>>;
  getVoicePlaceSettings(placeId: number): Promise<Record<string, unknown>>;
  getAssetReviews(assetId: number): Promise<{ comments: unknown[]; data: unknown[]; nextPageCursor: string | null }>;
  getGameRecommendations(universeId: number, maxRows?: number): Promise<{ games: unknown[] }>;
  getOmniRecommendations(): Promise<Record<string, unknown>>;
  getChatSettings(): Promise<Record<string, unknown>>;
  getChatUserConversations(pageNumber?: number, pageSize?: number): Promise<unknown[]>;
  getChatMessages(conversationId: string, pageSize?: number): Promise<unknown[]>;
  sendChatMessage(conversationId: string, message: string): Promise<Record<string, unknown>>;
  getChatUnreadCount(): Promise<{ count: number }>;
  markChatAsRead(conversationId: string, endMessageId: string): Promise<Record<string, unknown>>;

  // VIP Servers & GamePass Ownership/Purchase
  createVipServer(universeId: number, payload: { name: string; expectedPrice?: number }): Promise<Record<string, unknown>>;
  getVipServer(serverId: number): Promise<Record<string, unknown>>;
  updateVipServer(serverId: number, patch: Record<string, unknown>): Promise<Record<string, unknown>>;
  updateVipServerPermissions(serverId: number, patch: Record<string, unknown>): Promise<Record<string, unknown>>;
  updateVipServerSubscription(serverId: number, patch: Record<string, unknown>): Promise<Record<string, unknown>>;
  shutdownGameInstance(placeId: number, gameId: string): Promise<Record<string, unknown>>;
  isGamePassOwned(userId: number, gamePassId: number): Promise<boolean>;
  purchaseGamePass(gamePassId: number, expectedPrice?: number): Promise<Record<string, unknown>>;

  // Catalog, Avatar, Votes, Playability, Media, Locales & Discovery
  getCatalogItemsDetails(items: Array<{ itemType: string; id: number }>): Promise<{ data: unknown[] }>;
  searchCatalogItems(opts?: { keyword?: string; category?: string; limit?: number; cursor?: string }): Promise<Record<string, unknown>>;
  searchCatalogV2(opts?: { keyword?: string; category?: string; limit?: number; cursor?: string }): Promise<Record<string, unknown>>;
  getCatalogMetadata(): Promise<Record<string, unknown>>;
  getCategories(): Promise<Record<string, number>>;
  getSubcategories(): Promise<Record<string, number>>;
  getUserOutfits(userId: number): Promise<{ filteredCount: number; data: unknown[]; total: number }>;
  getBadgeById(badgeId: number): Promise<Record<string, unknown>>;
  getAvatarSelf(): Promise<Record<string, unknown>>;
  getAvatarFetch(userId?: number): Promise<Record<string, unknown>>;
  getUserAvatar(userId: number): Promise<Record<string, unknown>>;
  getUserCurrentlyWearing(userId: number): Promise<{ assetIds: number[] }>;
  getAvatarRules(): Promise<Record<string, unknown>>;
  getGamesVotes(universeIds: number[]): Promise<{ data: unknown[] }>;
  getGamesPlayabilityStatus(universeIds: number[]): Promise<unknown[]>;
  getGameMedia(universeId: number): Promise<{ data: unknown[] }>;
  getLocales(): Promise<{ data: unknown[] }>;
  getExploreSorts(): Promise<Record<string, unknown>>;
  omniSearch(searchQuery: string, opts?: { pageToken?: string; sessionId?: string }): Promise<Record<string, unknown>>;

  // Policy, GUAC, PEP, Localization Settings, Feature Access & Heartbeats (Probe #1-#4)
  getPolicyDetails(): Promise<Record<string, unknown>>;
  getGuacBundle(bundleName: string): Promise<Record<string, unknown>>;
  getPepValues(projectId: number, payload?: Record<string, unknown>): Promise<Record<string, unknown>>;
  sendHeartbeatPulse(payload?: Record<string, unknown>): Promise<Record<string, unknown>>;
  getUserLocalizationSettings(userId: number): Promise<Record<string, unknown>>;
  getFeatureAccess(): Promise<{ featureAccessList: unknown[] }>;
  getUserSettings(): Promise<Record<string, unknown>>;
  updateUserSettings(patch: Record<string, unknown>): Promise<Record<string, unknown>>;
  getUserGames(userId: number): Promise<{ data: unknown[] }>;
  getUserFriends(userId: number): Promise<{ data: unknown[] }>;
  getUserFriendsCount(userId: number): Promise<{ count: number }>;
  getUserCurrency(userId: number): Promise<{ robux: number }>;
  getUserEmotes(userId: number): Promise<{ data: unknown[] }>;
  setAllEmotes(slots: unknown[]): Promise<Record<string, unknown>>;
  joinPrivateGame(payload: Record<string, unknown>): Promise<StudioJoinGameResponse>;
  joinReservedGame(payload: Record<string, unknown>): Promise<StudioJoinGameResponse>;
  playWithUser(userId: number): Promise<StudioJoinGameResponse>;
  sendStudioTelemetry(payload: Record<string, unknown>): Promise<Record<string, unknown>>;

  // Team Create
  getTeamCreateSettings(universeId: number): Promise<{ isEnabled: boolean }>;
  setTeamCreateEnabled(universeId: number, isEnabled: boolean): Promise<{ isEnabled: boolean }>;
  multigetTeamCreate(ids?: number[]): Promise<{ data: Array<{ id: number; isEnabled: boolean }> }>;
  getTeamCreateCollaborators(universeId: number): Promise<{ data: unknown[] }>;
  getTeamCreateActiveMembers(placeId: number): Promise<{ data: unknown[] }>;
  multigetActiveSessionMembers(universeIds?: number[]): Promise<{ universes: unknown[]; data: unknown[] }>;

  // Asset Delivery, Toolbox & Creator Store
  getAssetUrl(assetId: number, version?: number): string;
  fetchAssetBytes(assetId: number, version?: number): Promise<Uint8Array>;
  getAssetDelivery(assetId: number, version?: number): Promise<StudioAssetDeliveryResponse>;
  batchAssetDelivery(items: StudioAssetBatchRequestItem[]): Promise<StudioAssetDeliveryResponse[]>;
  checkAssetPermissions(requests: unknown[]): Promise<{ results: unknown[]; data: unknown[] }>;
  getCreatorStoreAsset(assetId: number): Promise<StudioCreatorStoreAsset>;
  searchToolboxMarketplace(
    category: string | number,
    opts?: { keyword?: string; cursor?: string; limit?: number; sortType?: string }
  ): Promise<StudioToolboxSearchResponse>;
  getToolboxCreations(
    assetTypeId: string | number,
    opts?: { keyword?: string; cursor?: string; limit?: number }
  ): Promise<StudioToolboxSearchResponse>;
  getToolboxItemDetails(assetIds: number[]): Promise<{ data: StudioCreatorStoreAsset[] }>;
  getToolboxItem(assetId: number): Promise<StudioCreatorStoreAsset>;
  getToolboxCategories(): Promise<Record<string, unknown>>;
  searchToolboxAssetsV2(opts?: {
    keyword?: string;
    categoryName?: string;
    assetType?: string;
    limit?: number;
    cursor?: string;
    sortType?: string;
    verifiedCreatorsOnly?: boolean;
  }): Promise<Record<string, unknown>>;
  getToolboxAssetV2(assetId: number): Promise<Record<string, unknown>>;
  batchGetCreatorStoreAssets(assetIds: number[]): Promise<{ data: StudioCreatorStoreAsset[] }>;
  getToolboxUserInventory(
    assetTypeId: string | number,
    opts?: { keyword?: string; cursor?: string; limit?: number }
  ): Promise<StudioToolboxSearchResponse>;
  getToolboxGroupInventory(
    groupId: number,
    assetTypeId: string | number,
    opts?: { keyword?: string; cursor?: string; limit?: number }
  ): Promise<StudioToolboxSearchResponse>;
  getToolboxRecentItems(
    assetTypeId: string | number,
    opts?: { cursor?: string; limit?: number }
  ): Promise<StudioToolboxSearchResponse>;
  voteToolboxAsset(assetId: number, vote: boolean | null): Promise<Record<string, unknown>>;
  searchToolboxItemsDetails(opts?: {
    keyword?: string;
    category?: string | number;
    limit?: number;
    cursor?: string;
    sortType?: string;
  }): Promise<Record<string, unknown>>;
  searchCreatorStoreAssets(opts?: {
    keyword?: string;
    category?: string;
    limit?: number;
    cursor?: string;
  }): Promise<Record<string, unknown>>;

  // DataStores, OrderedDataStores, MessagingService, Secrets & Game Join
  listStandardDataStores(
    universeId: number,
    opts?: { prefix?: string; limit?: number; cursor?: string }
  ): Promise<{ datastores: unknown[]; nextPageCursor: string }>;
  listDataStoreEntries(
    universeId: number,
    datastoreName: string,
    opts?: { scope?: string; prefix?: string; limit?: number; cursor?: string; allScopes?: boolean }
  ): Promise<{ keys: unknown[]; nextPageCursor?: string }>;
  getDataStoreEntry(
    universeId: number,
    datastoreName: string,
    entryKey: string,
    scope?: string
  ): Promise<unknown>;
  setDataStoreEntry(
    universeId: number,
    datastoreName: string,
    entryKey: string,
    value: unknown,
    opts?: { scope?: string; matchVersion?: string; exclusiveCreate?: boolean }
  ): Promise<Record<string, unknown>>;
  deleteDataStoreEntry(
    universeId: number,
    datastoreName: string,
    entryKey: string,
    scope?: string
  ): Promise<Record<string, unknown>>;
  listOrderedDataStoreEntries(
    universeId: number,
    datastoreName: string,
    opts?: { scope?: string; max_page_size?: number; page_token?: string; order_by?: string }
  ): Promise<{ entries: unknown[]; nextPageToken?: string }>;
  createOrderedDataStoreEntry(
    universeId: number,
    datastoreName: string,
    entryId: string,
    value: number,
    scope?: string
  ): Promise<Record<string, unknown>>;
  publishMessagingTopic(
    universeId: number,
    topic: string,
    message: string
  ): Promise<Record<string, unknown>>;
  listUniverseSecrets(universeId: number): Promise<{ secrets: unknown[]; data?: unknown[] }>;
  createCloudAsset(payload: Record<string, unknown>): Promise<Record<string, unknown>>;
  getCloudAssetOperation(operationId: string): Promise<Record<string, unknown>>;
  getAssetManagerAssets(
    universeId: number,
    opts?: { assetType?: string; limit?: number; cursor?: string }
  ): Promise<{ data: unknown[]; nextPageCursor?: string | null }>;
  getPackageDetails(packageId: number): Promise<Record<string, unknown>>;
  getCollaborationSessions(universeId: number): Promise<{ data: unknown[]; sessions?: unknown[] }>;
  getCreatorHomeExperiences(opts?: { limit?: number; cursor?: string }): Promise<Record<string, unknown>>;
  searchCreatorStore(opts?: { keyword?: string; category?: string; limit?: number }): Promise<Record<string, unknown>>;
  setPlayerAvatarType(playerAvatarType: 'R6' | 'R15'): Promise<{ success: boolean }>;
  setWearingAssets(assetIds: number[]): Promise<Record<string, unknown>>;
  setBodyColors(bodyColors: Record<string, number>): Promise<Record<string, unknown>>;
  setAvatarScales(scales: Record<string, number>): Promise<Record<string, unknown>>;
  setGameUserVote(universeId: number, vote: boolean | null): Promise<Record<string, unknown>>;
  setGameFavorite(universeId: number, isFavorited: boolean): Promise<Record<string, unknown>>;
  joinGame(placeId: number, gameId?: string): Promise<StudioJoinGameResponse>;

  // RCC Rooms & Places (src/apps/rcc_rooms.c)
  listRccPlaces(): Promise<{ places: unknown[] }>;
  uploadRccPlace(name: string, data: Uint8Array | string): Promise<Record<string, unknown>>;
  listRccRooms(opts?: StudioRccRoomListOptions): Promise<{ rooms: unknown[] }>;
  createRccRoom(req: StudioRccRoomCreateRequest): Promise<Record<string, unknown>>;
  getRccRoom(roomId: string, accessCode?: string): Promise<Record<string, unknown>>;
  deleteRccRoom(roomId: string, accessCode?: string): Promise<Record<string, unknown>>;
  joinRccRoom(roomId: string, accessCode?: string): Promise<Record<string, unknown>>;
  getRccRoomDataModel(roomId: string, accessCode?: string): Promise<Record<string, unknown>>;
  getRccRoomStats(roomId: string, accessCode?: string): Promise<Record<string, unknown>>;
  getRccRoomConsole(roomId: string, since?: number, accessCode?: string): Promise<Record<string, unknown>>;
  clearRccRoomConsole(roomId: string, accessCode?: string): Promise<Record<string, unknown>>;
  execRccRoomLuau(roomId: string, code: string, accessCode?: string): Promise<Record<string, unknown>>;
  pauseRccRoom(roomId: string, accessCode?: string): Promise<Record<string, unknown>>;
  resumeRccRoom(roomId: string, accessCode?: string): Promise<Record<string, unknown>>;
  stepRccRoom(roomId: string, accessCode?: string): Promise<Record<string, unknown>>;
  upsertRccRoomInstance(
    roomId: string,
    payload: Record<string, unknown>,
    accessCode?: string
  ): Promise<Record<string, unknown>>;
  deleteRccRoomInstance(
    roomId: string,
    partId: number,
    accessCode?: string
  ): Promise<Record<string, unknown>>;
  spawnRccRoomPart(
    roomId: string,
    payload: Record<string, unknown>,
    accessCode?: string
  ): Promise<Record<string, unknown>>;
  updateRccRoomPart(
    roomId: string,
    partId: number,
    payload: Record<string, unknown>,
    accessCode?: string
  ): Promise<Record<string, unknown>>;
  deleteRccRoomPart(roomId: string, partId: number, accessCode?: string): Promise<Record<string, unknown>>;
  respawnRccRoom(roomId: string, accessCode?: string): Promise<Record<string, unknown>>;
  kickRccRoomPlayer(
    roomId: string,
    payload: Record<string, unknown>,
    accessCode?: string
  ): Promise<Record<string, unknown>>;
  cleanupRccRoom(roomId: string, accessCode?: string): Promise<Record<string, unknown>>;
  putRccRoomTerrain(
    roomId: string,
    payload: Record<string, unknown>,
    accessCode?: string
  ): Promise<Record<string, unknown>>;
  deleteRccRoomTerrain(roomId: string, accessCode?: string): Promise<Record<string, unknown>>;
  getRccVoiceConfig(): Promise<Record<string, unknown>>;
  joinRccVoiceRoom(
    roomId: string,
    payload: { peerId: string; displayName?: string; muted?: boolean },
    accessCode?: string
  ): Promise<Record<string, unknown>>;
  leaveRccVoiceRoom(
    roomId: string,
    peerId: string,
    accessCode?: string
  ): Promise<Record<string, unknown>>;
  signalRccVoiceRoom(
    roomId: string,
    payload: Record<string, unknown>,
    accessCode?: string
  ): Promise<Record<string, unknown>>;
  pollRccVoiceRoom(
    roomId: string,
    peerId: string,
    accessCode?: string
  ): Promise<Record<string, unknown>>;
  getRccRoomWebSocketUrl(roomId: string, ticket?: string, accessCode?: string): string;
  getWtRelayWebSocketUrl(roomId: string, ticket?: string): string;
  getHealth(): Promise<{ status: string }>;
  getServerStats(): Promise<Record<string, unknown>>;
  getRccDebugRooms(): Promise<Record<string, unknown>>;
  getRccDebugRoom(roomId: string, sub: 'players' | 'datamodel' | 'console'): Promise<Record<string, unknown>>;
  triggerRccCheckpoint(): Promise<{ ok: boolean; rooms: number; players: number }>;
  triggerRccDrain(): Promise<{ ok: boolean; rooms: number; players: number }>;
  getAdsConfiguration(): Promise<Record<string, unknown>>;
  serveAd(slot?: 'leaderboard' | 'skyscraper' | 'rectangle' | 1 | 2 | 3): Promise<Record<string, unknown>>;
  listUserAds(): Promise<{ data: unknown[] }>;
  createUserAd(payload: Record<string, unknown>): Promise<Record<string, unknown>>;
  listGiveaways(): Promise<Record<string, unknown>>;
  getSignupBonus(): Promise<Record<string, unknown>>;

  // Pass 24: Authenticated Profile, Game Metadata, Asset Versions, Permissions, Inventory & 3D Thumbnails
  getAuthenticatedAgeBracket(): Promise<{ ageBracket: number }>;
  getAuthenticatedCountryCode(): Promise<{ countryCode: string }>;
  getAuthenticatedRoles(): Promise<{ roles: string[] }>;
  getAuthenticatedBirthdate(): Promise<Record<string, unknown>>;
  getAuthenticatedGender(): Promise<{ gender: number }>;
  getGameFavoritesCount(universeId: number): Promise<{ favoritesCount: number }>;
  getGameSocialLinks(universeId: number): Promise<{ data: unknown[] }>;
  getFriendGameServers(placeId: number): Promise<{ data: unknown[] }>;
  isPrivateServersEnabled(universeId: number): Promise<{ enabled: boolean }>;
  getUniverseVipServerConfig(universeId: number): Promise<Record<string, unknown>>;
  getUniverseSymbolicLinks(universeId: number): Promise<{ data: unknown[] }>;
  getAssetSavedVersions(assetId: number): Promise<{ data: unknown[] }>;
  getUniverseAssetPermissions(universeId: number, assetId: number): Promise<Record<string, unknown>>;
  getUserInventory(userId: number, assetTypeId: number): Promise<{ data: unknown[]; nextPageCursor?: string | null }>;
  getUserBundles(userId: number): Promise<{ data: unknown[]; nextPageCursor?: string | null }>;
  canViewUserInventory(userId: number): Promise<{ canView: boolean }>;
  getUserFriendsOnline(userId: number): Promise<{ data: unknown[] }>;
  getUserUsernameHistory(userId: number): Promise<{ data: unknown[] }>;
  getUserStatus(userId: number): Promise<{ status: string }>;
  getUserAvatar3d(userId: number): Promise<Record<string, unknown>>;
  getAssetThumbnail3d(assetId: number): Promise<Record<string, unknown>>;
  getBadgeIcons(badgeIds: number[], size?: string): Promise<{ data: unknown[] }>;
  getBadgesMetadata(): Promise<Record<string, unknown>>;
  getCurrentParty(): Promise<Record<string, unknown>>;
  getExperienceAgeRecommendation(universeId?: number): Promise<Record<string, unknown>>;

  // Pass 25: Social Follow/Requests, Notifications, Presence Register, GamePasses Batch, Trades, Locales & OAuth
  checkFollowingExists(targetUserIds: number[]): Promise<{ followings: unknown[] }>;
  getFriendRequestsCount(): Promise<{ count: number }>;
  getUserFollowers(userId: number, limit?: number): Promise<{ data: unknown[]; nextPageCursor: string | null }>;
  getUserFollowings(userId: number, limit?: number): Promise<{ data: unknown[]; nextPageCursor: string | null }>;
  registerAppPresence(location: string, placeId?: number): Promise<Record<string, unknown>>;
  getNotificationsUnreadCount(): Promise<{ unreadNotifications: number }>;
  getGamePassesByIds(gamePassIds: number[]): Promise<{ data: unknown[] }>;
  getUserLocusSupportedLocales(): Promise<Record<string, unknown>>;
  getOAuthAuthorizations(): Promise<Record<string, unknown>>;
  getTrades(statusType?: string): Promise<{ data: unknown[]; nextPageCursor: string | null }>;

  // Pass 26: Friends Mutations, Group Membership, Badge Quota, User Badges & Avatar Metadata
  requestFriendship(userId: number): Promise<{ success: boolean; isCaptchaRequired: boolean }>;
  acceptFriendRequest(userId: number): Promise<Record<string, unknown>>;
  declineFriendRequest(userId: number): Promise<Record<string, unknown>>;
  unfriend(userId: number): Promise<Record<string, unknown>>;
  getFriendStatuses(userId: number, targetUserIds: number[]): Promise<{ data: unknown[] }>;
  getMyFriendRequests(): Promise<{ data: unknown[]; nextPageCursor: string | null; previousPageCursor: string | null }>;
  getMyFriendsCount(): Promise<{ count: number }>;
  getGroupMembership(groupId: number): Promise<Record<string, unknown>>;
  getUniverseFreeBadgesQuota(universeId: number): Promise<number>;
  getUserBadges(userId: number): Promise<{ data: unknown[]; nextPageCursor: string | null; previousPageCursor: string | null }>;
  getAvatarMetadata(): Promise<Record<string, unknown>>;

  // Pass 33: Studio Widgets, Feedback, Localization Tables, Bundle/Game Thumbnails, Metadata & Ad Events
  getStudioRecentPlaces(): Promise<{ data: unknown[] }>;
  getStudioWidgetPlaces(): Promise<{ data: unknown[] }>;
  submitStudioFeedback(payload: Record<string, unknown>): Promise<Record<string, unknown>>;
  getCreatorDashboardUniverses(): Promise<{ data: unknown[] }>;
  getLocalizationTables(universeId: number): Promise<{ data: unknown[]; failedEntryCount: number }>;
  getUserBadgeAwardedDates(userId: number, badgeIds: number[]): Promise<{ data: unknown[] }>;
  multigetGameThumbnails(universeIds: number[], size?: string): Promise<{ data: unknown[] }>;
  getBundleDetails(bundleIds: number[]): Promise<unknown[]>;
  getBundleThumbnails(bundleIds: number[], size?: string): Promise<{ data: unknown[] }>;
  getDeveloperProductIcons(productIds: number[], size?: string): Promise<{ data: unknown[] }>;
  getThumbnailsMetadata(): Promise<Record<string, unknown>>;
  getGroupsMetadata(): Promise<Record<string, unknown>>;
  getGroupsSearchMetadata(): Promise<Record<string, unknown>>;
  getExploreSortIds(): Promise<Record<string, unknown>>;
  getCatalogNavigationMenuItems(): Promise<Record<string, unknown>>;
  getCatalogTopics(items?: unknown[]): Promise<Record<string, unknown>>;
  getAdsMetadata(): Promise<Record<string, unknown>>;
  recordAdImpression(adId: number): Promise<Record<string, unknown>>;
  recordAdClick(adId: number): Promise<Record<string, unknown>>;

  // Pass 34: User Universes, Place Publishing, Chat v1, Game Events, Asset Actions & Account Security
  getUserUniverses(opts?: { limit?: number; cursor?: string }): Promise<{ data: unknown[]; nextPageCursor: string | null }>;
  getPlacePublishingPlaces(universeId: number): Promise<{ data: unknown[] }>;
  getChatConversationsV1(): Promise<unknown[]>;
  reportGameEvent(payload: Record<string, unknown>): Promise<Record<string, unknown>>;
  checkAssetActions(requests: unknown[]): Promise<{ results: unknown[]; data: unknown[] }>;
  getAccountPin(): Promise<Record<string, unknown>>;
  startPasskeyAuthentication(): Promise<{ authenticationOptions: string; sessionId: string }>;
  getStudioTemplatesWidget(): Promise<{ data: StudioGameTemplate[] }>;
}

function normalizeBaseUrl(raw?: string): string {
  if (!raw) return '';
  return raw.replace(/\/+$/, '');
}

function buildQueryString(query?: Record<string, string | number | boolean | undefined | null>): string {
  if (!query) return '';
  const parts: string[] = [];
  for (const [k, v] of Object.entries(query)) {
    if (v === undefined || v === null || v === '') continue;
    parts.push(`${encodeURIComponent(k)}=${encodeURIComponent(String(v))}`);
  }
  return parts.length ? `?${parts.join('&')}` : '';
}

function isMutatingMethod(method: string): boolean {
  const m = method.toUpperCase();
  return m === 'POST' || m === 'PATCH' || m === 'PUT' || m === 'DELETE';
}

function parseErrorBody(
  status: number,
  method: string,
  url: string,
  body: unknown,
  retryAfterSec?: number
): StudioApiError {
  if (body && typeof body === 'object') {
    const obj = body as Record<string, unknown>;
    if (Array.isArray(obj.errors) && obj.errors.length > 0) {
      const entries: RobloxApiErrorEntry[] = obj.errors
        .filter((e): e is Record<string, unknown> => e !== null && typeof e === 'object')
        .map((e) => ({
          code: Number(e.code) || 0,
          message: String(e.message ?? `HTTP ${status}`),
          subcode: typeof e.subcode === 'number' ? e.subcode : undefined,
          userFacingMessage:
            typeof e.userFacingMessage === 'string' ? e.userFacingMessage : undefined,
        }));
      const first = entries[0];
      return new StudioApiError(
        status,
        method,
        url,
        first ? first.message : `HTTP ${status}`,
        entries,
        body,
        first?.code,
        retryAfterSec
      );
    }
    if (typeof obj.error === 'string' || typeof obj.message === 'string') {
      const msg = String(obj.message ?? obj.error ?? `HTTP ${status}`);
      const code =
        typeof obj.code === 'string' || typeof obj.code === 'number' ? obj.code : undefined;
      return new StudioApiError(status, method, url, msg, [], body, code, retryAfterSec);
    }
  }
  return new StudioApiError(
    status,
    method,
    url,
    `HTTP ${status} ${method} ${url}`,
    [],
    body,
    undefined,
    retryAfterSec
  );
}

export function createStudioBackendClient(opts: StudioBackendOptions = {}): StudioBackendClient {
  const baseUrl = normalizeBaseUrl(opts.baseUrl);
  const fetchImpl = opts.fetchImpl ?? (typeof fetch === 'function' ? fetch.bind(globalThis) : null);
  let csrfToken: string | null = opts.csrfToken ?? null;
  let cookieHeader: string | null = opts.cookie ?? null;
  let bearerToken: string | null = opts.bearerToken ?? null;
  let placeContext: { placeId?: number | null; universeId?: number | null } | null = null;
  const defaultTimeoutMs = opts.timeoutMs ?? 15000;
  const credentials = opts.credentials ?? 'include';
  const defaultHeaders = opts.defaultHeaders ?? {};

  async function request<T = unknown>(
    method: string,
    path: string,
    reqOpts: {
      query?: Record<string, string | number | boolean | undefined | null>;
      body?: unknown;
      headers?: Record<string, string>;
      rawBody?: BodyInit | Uint8Array;
      contentType?: string;
      timeoutMs?: number;
      signal?: AbortSignal;
      expectText?: boolean;
      expectBinary?: boolean;
    } = {}
  ): Promise<{ status: number; headers: Headers; data: T }> {
    if (!fetchImpl) {
      throw new StudioApiError(0, method, path, 'No fetch implementation available');
    }
    const upperMethod = method.toUpperCase();
    const normPath = path.startsWith('/') ? path : `/${path}`;
    const url = `${baseUrl}${normPath}${buildQueryString(reqOpts.query)}`;

    const execute = async (retryOnCsrf: boolean): Promise<{ status: number; headers: Headers; data: T }> => {
      const headers = new Headers(defaultHeaders);
      headers.set('Accept', 'application/json');
      if (cookieHeader) headers.set('Cookie', cookieHeader);
      if (bearerToken) headers.set('Authorization', `Bearer ${bearerToken}`);
      if (placeContext?.placeId && placeContext.placeId > 0) {
        headers.set('Roblox-Place-Id', String(Math.trunc(placeContext.placeId)));
      }
      if (placeContext?.universeId && placeContext.universeId > 0) {
        headers.set('Roblox-Universe-Id', String(Math.trunc(placeContext.universeId)));
      }
      if (isMutatingMethod(upperMethod) && csrfToken) {
        headers.set('X-CSRF-TOKEN', csrfToken);
      }
      if (reqOpts.headers) {
        for (const [k, v] of Object.entries(reqOpts.headers)) {
          headers.set(k, v);
        }
      }

      let payload: BodyInit | undefined;
      if (upperMethod !== 'GET' && upperMethod !== 'HEAD') {
        if (reqOpts.rawBody !== undefined) {
          payload = reqOpts.rawBody as BodyInit;
          if (reqOpts.contentType && !headers.has('Content-Type')) {
            headers.set('Content-Type', reqOpts.contentType);
          }
        } else if (reqOpts.body !== undefined) {
          payload = JSON.stringify(reqOpts.body);
          if (!headers.has('Content-Type')) {
            headers.set('Content-Type', reqOpts.contentType ?? 'application/json');
          }
        }
      }

      const timeoutMs = reqOpts.timeoutMs ?? defaultTimeoutMs;
      let controller: AbortController | null = null;
      let timer: ReturnType<typeof setTimeout> | null = null;
      let onExternalAbort: (() => void) | null = null;
      let signal = reqOpts.signal;
      if (timeoutMs > 0 && typeof AbortController !== 'undefined') {
        controller = new AbortController();
        if (reqOpts.signal) {
          if (reqOpts.signal.aborted) {
            controller.abort(reqOpts.signal.reason);
          } else {
            onExternalAbort = () => controller?.abort(reqOpts.signal?.reason);
            reqOpts.signal.addEventListener('abort', onExternalAbort, { once: true });
          }
        }
        signal = controller.signal;
        timer = setTimeout(() => controller?.abort(), timeoutMs);
      }

      if (signal?.aborted) {
        if (timer !== null) clearTimeout(timer);
        if (onExternalAbort && reqOpts.signal) {
          reqOpts.signal.removeEventListener('abort', onExternalAbort);
        }
        throw signal.reason instanceof Error
          ? signal.reason
          : new StudioApiError(0, upperMethod, url, 'Request aborted');
      }

      let resp: Response;
      try {
        resp = await fetchImpl(url, {
          method: upperMethod,
          headers,
          body: payload,
          credentials,
          signal,
        });
      } finally {
        if (timer !== null) clearTimeout(timer);
        if (onExternalAbort && reqOpts.signal) {
          reqOpts.signal.removeEventListener('abort', onExternalAbort);
        }
      }

      const nextCsrf = resp.headers.get('x-csrf-token');
      if (nextCsrf) {
        csrfToken = nextCsrf;
        opts.onCsrfUpdated?.(nextCsrf);
      }
      const setCookie = resp.headers.get('set-cookie');
      if (setCookie) {
        const match = setCookie.match(/\.ROBLOSECURITY=([^;,\s]+)/);
        if (match) {
          cookieHeader = `.ROBLOSECURITY=${match[1]}`;
        }
      }

      if (resp.status === 403 && retryOnCsrf && isMutatingMethod(upperMethod) && nextCsrf) {
        return execute(false);
      }

      let parsed: unknown = null;
      if (upperMethod !== 'HEAD' && resp.status !== 204) {
        if (reqOpts.expectBinary && resp.ok) {
          parsed = new Uint8Array(await resp.arrayBuffer());
        } else {
          const text = await resp.text();
          if (reqOpts.expectText) {
            parsed = text;
          } else if (text.length > 0) {
            try {
              parsed = JSON.parse(text);
            } catch {
              parsed = text;
            }
          }
        }
      }

      if (!resp.ok) {
        const raRaw = resp.headers.get('retry-after');
        const raNum = raRaw ? Number(raRaw) : NaN;
        const retryAfterSec = Number.isFinite(raNum) && raNum >= 0 ? raNum : undefined;
        const apiErr = parseErrorBody(resp.status, upperMethod, url, parsed, retryAfterSec);
        if (resp.status === 401) {
          opts.onUnauthorized?.(apiErr);
        }
        throw apiErr;
      }

      return { status: resp.status, headers: resp.headers, data: parsed as T };
    };

    return execute(true);
  }

  const withAccessCodeQuery = (
    accessCode?: string,
    extra?: Record<string, string | number | boolean | undefined | null>
  ) => ({
    ...(extra ?? {}),
    ...(accessCode ? { accessCode } : {}),
  });

  const enc = (s: string | number) => encodeURIComponent(String(s));
  const idsCsv = (ids?: number[]) => (ids && ids.length ? ids.join(',') : undefined);

  return {
    baseUrl,
    getCsrfToken: () => csrfToken,
    setCsrfToken: (token: string | null) => {
      csrfToken = token;
    },
    setCookie: (cookie: string | null) => {
      cookieHeader = cookie;
    },
    setBearerToken: (token: string | null) => {
      bearerToken = token;
    },
    setPlaceContext: (ctx: { placeId?: number | null; universeId?: number | null } | null) => {
      placeContext = ctx ? { placeId: ctx.placeId ?? null, universeId: ctx.universeId ?? null } : null;
    },
    getPlaceContext: () => (placeContext ? { ...placeContext } : null),
    request,

    // Auth & Studio Session
    getAuthenticatedUser: async () => (await request<StudioAuthenticatedUser>('GET', '/v1/users/authenticated')).data,
    getAccountInfo: async () => (await request<Record<string, unknown>>('GET', '/users/account-info')).data,
    getMySettings: async () => (await request<Record<string, unknown>>('GET', '/my/settings/json')).data,
    studioLogin: async (username: string) =>
      (await request<StudioLoginResponse>('POST', '/studio-login/v1/login', { body: { username } })).data,
    login: async (username: string, password: string) =>
      (
        await request<Record<string, unknown>>('POST', '/v2/login', {
          body: { ctype: 'Username', cvalue: username, password },
        })
      ).data,
    signup: async (username: string, password: string) =>
      (await request<Record<string, unknown>>('POST', '/v2/signup', { body: { username, password } })).data,
    logout: async () => (await request<Record<string, unknown>>('POST', '/v2/logout', { body: {} })).data,
    getOAuthUserInfo: async () => (await request<StudioOAuthUserInfo>('GET', '/oauth/v1/userinfo')).data,
    createAuthTicket: async () => {
      const res = await request<Record<string, unknown>>('POST', '/v1/authentication-ticket', { body: {} });
      return {
        ticket: res.headers.get('rbx-authentication-ticket'),
        data: res.data,
      };
    },
    redeemAuthTicket: async (ticket?: string) =>
      (
        await request<Record<string, unknown>>('POST', '/v1/authentication-ticket/redeem', {
          body: ticket ? { authenticationTicket: ticket } : {},
        })
      ).data,
    getStudioInfo: async () => (await request<StudioInfoResponse>('GET', '/studio-service/v1/studio/info')).data,
    getStudioUserSettings: async () =>
      (await request<StudioUserSettingsResponse>('GET', '/studio-user-settings/v1/settings')).data,
    getStudioNotifications: async () =>
      (await request<{ notifications: unknown[]; data: unknown[] }>('GET', '/studio-notifications/v1/notifications'))
        .data,
    filterText: async (text: string) =>
      (
        await request<{ filteredText: string; isFiltered: boolean }>('POST', '/studio-moderation/v1/text-filter', {
          body: { text },
        })
      ).data,

    // Universes, Places & Publishing
    getGameTemplates: async () => (await request<{ data: StudioGameTemplate[] }>('GET', '/v1/gametemplates')).data,
    openPlace: async (placeId: number) =>
      (await request<StudioOpenPlaceResponse>('GET', '/studio-open-place/v1/openplace', { query: { placeId } })).data,
    getPlaceUniverse: async (placeId: number) =>
      (await request<{ universeId: number }>('GET', `/universes/v1/places/${enc(placeId)}/universe`)).data,
    getPlaceDefaultSettings: async () =>
      (await request<Record<string, unknown>>('GET', '/ide/places/defaultsettings')).data,
    getPlace: async (placeId: number) =>
      (await request<StudioPlaceDetails>('GET', `/v2/places/${enc(placeId)}`)).data,
    updatePlace: async (placeId: number, patch: StudioPlacePatch) =>
      (await request<StudioPlaceDetails>('PATCH', `/v2/places/${enc(placeId)}`, { body: patch })).data,
    createUniverse: async () =>
      (await request<{ universeId: number; rootPlaceId: number }>('POST', '/universes/v1/universes/create', { body: {} }))
        .data,
    multigetUniverses: async (ids?: number[]) =>
      (
        await request<{
          previousPageCursor: string | null;
          nextPageCursor: string | null;
          data: StudioUniverseSummary[];
        }>('GET', '/v1/universes/multiget', { query: { ids: idsCsv(ids) } })
      ).data,
    multigetUniversePermissions: async (ids?: number[]) =>
      (
        await request<{ data: StudioUniversePermission[] }>('GET', '/v1/universes/multiget/permissions', {
          query: { ids: idsCsv(ids) },
        })
      ).data,
    getUniversePermissions: async (universeId: number) =>
      (await request<StudioUniversePermission>('GET', `/v1/universes/${enc(universeId)}/permissions`)).data,
    getUniverseConfiguration: async (universeId: number) =>
      (await request<StudioUniverseConfiguration>('GET', `/v2/universes/${enc(universeId)}/configuration`)).data,
    updateUniverseConfiguration: async (universeId: number, patch: StudioUniverseConfigurationPatch) =>
      (
        await request<StudioUniverseConfiguration>('PATCH', `/v2/universes/${enc(universeId)}/configuration`, {
          body: patch,
        })
      ).data,
    activateUniverse: async (universeId: number) =>
      (await request<Record<string, unknown>>('POST', `/v1/universes/${enc(universeId)}/activate`, { body: {} })).data,
    deactivateUniverse: async (universeId: number) =>
      (await request<Record<string, unknown>>('POST', `/v1/universes/${enc(universeId)}/deactivate`, { body: {} }))
        .data,
    getUniversePlaces: async (universeId: number) =>
      (await request<{ data: unknown[] }>('GET', `/universes/v2/universes/${enc(universeId)}/places`)).data,
    getCloudUniverse: async (universeId: number) =>
      (await request<Record<string, unknown>>('GET', `/cloud/v2/universes/${enc(universeId)}`)).data,
    getCloudPlace: async (universeId: number, placeId: number) =>
      (await request<Record<string, unknown>>('GET', `/cloud/v2/universes/${enc(universeId)}/places/${enc(placeId)}`))
        .data,
    canManageAsset: async (userId: number, assetId: number) =>
      (
        await request<{ Success: boolean; CanManage: boolean }>(
          'GET',
          `/v1/user/${enc(userId)}/canmanage/${enc(assetId)}`
        )
      ).data,
    uploadPlaceAsset: async (
      assetId: number,
      payload: Uint8Array | string,
      uploadOpts?: { isCloudEdit?: boolean; isNewAsset?: boolean; name?: string }
    ) => {
      const endpoint = uploadOpts?.isNewAsset
        ? '/ide/publish/uploadnewasset'
        : uploadOpts?.isCloudEdit
          ? '/ide/publish/UploadFromCloudEdit'
          : '/ide/publish/UploadExistingAsset';
      const res = await request<number>('POST', endpoint, {
        query: { assetid: assetId, name: uploadOpts?.name },
        rawBody: payload,
        contentType: typeof payload === 'string' ? 'application/xml' : 'application/octet-stream',
      });
      return Number(res.data);
    },

    // OAuth2 / OIDC & ClientSettings
    getOidcConfiguration: async () =>
      (await request<Record<string, unknown>>('GET', '/oauth/.well-known/openid-configuration')).data,
    exchangeOAuthToken: async (params: StudioOAuthTokenRequest) => {
      const form = new URLSearchParams();
      for (const [k, v] of Object.entries(params)) {
        if (v !== undefined && v !== null && v !== '') form.set(k, String(v));
      }
      return (
        await request<StudioOAuthTokenResponse>('POST', '/oauth/v1/token', {
          rawBody: form.toString(),
          contentType: 'application/x-www-form-urlencoded',
        })
      ).data;
    },
    introspectOAuthToken: async (token: string) =>
      (
        await request<Record<string, unknown>>('POST', '/oauth/v1/token/introspect', {
          rawBody: new URLSearchParams({ token }).toString(),
          contentType: 'application/x-www-form-urlencoded',
        })
      ).data,
    revokeOAuthToken: async (token: string) =>
      (
        await request<Record<string, unknown>>('POST', '/oauth/v1/token/revoke', {
          rawBody: new URLSearchParams({ token }).toString(),
          contentType: 'application/x-www-form-urlencoded',
        })
      ).data,
    getOAuthResources: async (token: string) =>
      (
        await request<Record<string, unknown>>('POST', '/oauth/v1/token/resources', {
          rawBody: new URLSearchParams({ token }).toString(),
          contentType: 'application/x-www-form-urlencoded',
        })
      ).data,
    getOAuthCerts: async () => (await request<{ keys: unknown[] }>('GET', '/oauth/v1/certs')).data,
    getClientVersion: async (binaryType = 'WindowsStudio64') =>
      (await request<Record<string, unknown>>('GET', `/v2/client-version/${enc(binaryType)}`)).data,
    getClientSettings: async (appName = 'PCStudioApp') =>
      (
        await request<{ applicationSettings: Record<string, string> }>(
          'GET',
          `/v2/settings/application/${enc(appName)}`
        )
      ).data,

    // Plugins, Packages, Localization, Monetization, Thumbnails, Presence & Voice
    getStudioPlugins: async () =>
      (await request<{ plugins: unknown[]; data: unknown[] }>('GET', '/studio-plugins-api/v1/plugins')).data,
    getPlacePackages: async (placeId: number) =>
      (await request<{ data: unknown[] }>('GET', `/packages-api/v1/places/${enc(placeId)}/packages`)).data,
    getSupportedLanguages: async (universeId: number) =>
      (
        await request<{ data: unknown[] }>(
          'GET',
          `/game-internationalization/v1/supported-languages/games/${enc(universeId)}`
        )
      ).data,
    getAutoLocalizationTable: async (universeId: number) =>
      (
        await request<Record<string, unknown>>(
          'GET',
          `/localization-tables-api/v1/auto-localization-table/games/${enc(universeId)}/auto-localization-table`
        )
      ).data,
    getUniverseGamePasses: async (universeId: number) =>
      (await request<{ data: unknown[] }>('GET', `/game-passes/v1/universes/${enc(universeId)}/game-passes`)).data,
    getUniverseDeveloperProducts: async (universeId: number) =>
      (
        await request<Record<string, unknown>>(
          'GET',
          `/developer-products/v1/universes/${enc(universeId)}/developerproducts`
        )
      ).data,
    getUniverseBadges: async (universeId: number) =>
      (await request<{ data: unknown[] }>('GET', `/badges/v1/universes/${enc(universeId)}/badges`)).data,
    getUniversePrivateServers: async (universeId: number) =>
      (
        await request<{ data: unknown[] }>(
          'GET',
          `/private-servers/v1/universes/${enc(universeId)}/private-servers`
        )
      ).data,
    getUniverseCreatorStats: async (universeId: number) =>
      (
        await request<Record<string, unknown>>(
          'GET',
          `/economy-creator-stats/v1/universes/${enc(universeId)}/stats`
        )
      ).data,
    batchThumbnails: async (items: StudioThumbnailBatchRequestItem[]) =>
      (await request<{ data: unknown[] }>('POST', '/v1/thumbnails/batch', { body: items })).data,
    getPlaceIcons: async (placeIds: number[], size = '150x150') =>
      (
        await request<{ data: unknown[] }>('GET', '/v1/places/gameicons', {
          query: { placeIds: idsCsv(placeIds), size, format: 'Png' },
        })
      ).data,
    getUsersPresence: async (userIds: number[]) =>
      (await request<{ userPresences: unknown[] }>('POST', '/v1/presence/users', { body: { userIds } })).data,
    getUsersLastOnline: async (userIds: number[]) =>
      (
        await request<{ lastOnlineTimestamps: unknown[] }>('POST', '/v1/presence/last-online', {
          body: { userIds },
        })
      ).data,
    getVoiceUserSettings: async () =>
      (await request<Record<string, unknown>>('GET', '/voice/v1/settings/user')).data,
    setVoiceUserOptIn: async (isUserOptIn: boolean) =>
      (
        await request<{ isUserOptIn: boolean }>('POST', '/voice/v1/settings/user-opt-in', {
          body: { isUserOptIn },
        })
      ).data,

    // SignalR, Users, Groups, Games & Studio User Data
    negotiateSignalR: async () =>
      (await request<Record<string, unknown>>('GET', '/realtime/v1/signalr/negotiate')).data,
    negotiateNotifications: async () =>
      (await request<Record<string, unknown>>('GET', '/notifications/negotiate')).data,
    getUserById: async (userId: number) =>
      (await request<Record<string, unknown>>('GET', `/v1/users/${enc(userId)}`)).data,
    searchUsers: async (keyword: string, limit = 10) =>
      (
        await request<{ data: unknown[]; nextPageCursor: string | null }>('GET', '/v1/users/search', {
          query: { keyword, limit },
        })
      ).data,
    batchGetUsers: async (userIds: number[]) =>
      (await request<{ data: unknown[] }>('POST', '/v1/users', { body: { userIds } })).data,
    batchGetUsersByUsernames: async (usernames: string[]) =>
      (
        await request<{ data: unknown[] }>('POST', '/v1/usernames/users', {
          body: { usernames, excludeBannedUsers: false },
        })
      ).data,
    batchGetUserProfiles: async (
      userIds: number[],
      fields: string[] = ['names.combinedName', 'names.username', 'names.displayName']
    ) =>
      (
        await request<{ profileDetails: unknown[] }>(
          'POST',
          '/user-profile-api/v1/user/profiles/get-profiles',
          { body: { userIds, fields } }
        )
      ).data,
    getUserGroupRoles: async (userId: number) =>
      (await request<{ data: unknown[] }>('GET', `/v1/users/${enc(userId)}/groups/roles`)).data,
    getManageableGroups: async () =>
      (await request<{ data: unknown[] }>('GET', '/v1/user/groups/canmanage')).data,
    getCreatorHomeGroups: async () =>
      (await request<{ groups: unknown[]; data: unknown[] }>('GET', '/creator-home-api/v1/groups')).data,
    getGroupById: async (groupId: number) =>
      (await request<Record<string, unknown>>('GET', `/v1/groups/${enc(groupId)}`)).data,
    getGroupRoles: async (groupId: number) =>
      (await request<{ groupId: number; roles: unknown[] }>('GET', `/v1/groups/${enc(groupId)}/roles`)).data,
    searchGroups: async (keyword: string, limit = 10) =>
      (
        await request<{ data: unknown[]; nextPageCursor: string | null }>('GET', '/v1/groups/search', {
          query: { keyword, limit },
        })
      ).data,
    getGamesByUniverseIds: async (universeIds: number[]) =>
      (await request<{ data: unknown[] }>('GET', '/v1/games', { query: { universeIds: idsCsv(universeIds) } })).data,
    multigetPlaceDetails: async (placeIds: number[]) =>
      (
        await request<unknown[]>('GET', '/v1/games/multiget-place-details', {
          query: { placeIds: idsCsv(placeIds) },
        })
      ).data,
    getPlaceSummary: async () =>
      (await request<Record<string, unknown>>('GET', '/v1/GetPlaceSummary')).data,
    getPublicGameServers: async (
      placeId: number,
      srvOpts?: { limit?: number; sortOrder?: 'Asc' | 'Desc'; excludeFullGames?: boolean }
    ) =>
      (
        await request<{ data: unknown[]; nextPageCursor: string | null; previousPageCursor: string | null }>(
          'GET',
          `/v1/games/${enc(placeId)}/servers/Public`,
          { query: srvOpts }
        )
      ).data,
    getVipGameServers: async (
      placeId: number,
      srvOpts?: { limit?: number; sortOrder?: 'Asc' | 'Desc' }
    ) =>
      (
        await request<{ data: unknown[]; nextPageCursor: string | null; previousPageCursor: string | null }>(
          'GET',
          `/v1/games/${enc(placeId)}/servers/VIP`,
          { query: srvOpts }
        )
      ).data,
    getAssetQuotas: async () =>
      (await request<{ quotas: unknown[] }>('GET', '/v1/asset-quotas')).data,
    getAssetLatestVersions: async (assetIds: number[]) =>
      (await request<{ data: unknown[] }>('POST', '/v1/assets/latest-versions', { body: { assetIds } })).data,
    getMarketplaceProductInfo: async (assetId: number) =>
      (await request<Record<string, unknown>>('GET', '/marketplace/productinfo', { query: { assetId } })).data,
    getStudioData: async (key?: string) => {
      const path = key
        ? `/user-settings/v1/user/studiodata/${enc(key)}`
        : '/user-settings/v1/user/studiodata';
      return (await request<Record<string, unknown>>('GET', path)).data;
    },
    setStudioData: async (key: string, data: Record<string, unknown>) =>
      (
        await request<Record<string, unknown>>('POST', `/user-settings/v1/user/studiodata/${enc(key)}`, {
          body: data,
        })
      ).data,
    getPluginPermissions: async () =>
      (await request<unknown[]>('GET', '/user-settings/plugin-permissions')).data,
    getVoiceUniverseSettings: async (universeId: number) =>
      (await request<Record<string, unknown>>('GET', `/voice/v1/settings/universe/${enc(universeId)}`)).data,
    getVoicePlaceSettings: async (placeId: number) =>
      (await request<Record<string, unknown>>('GET', `/voice/v1/settings/place/${enc(placeId)}`)).data,
    getAssetReviews: async (assetId: number) =>
      (
        await request<{ comments: unknown[]; data: unknown[]; nextPageCursor: string | null }>(
          'GET',
          `/asset-reviews-api/v1/assets/${enc(assetId)}/comments`
        )
      ).data,
    getGameRecommendations: async (universeId: number, maxRows = 6) =>
      (
        await request<{ games: unknown[] }>(
          'GET',
          `/v1/games/recommendations/game/${enc(universeId)}`,
          { query: { maxRows } }
        )
      ).data,
    getOmniRecommendations: async () =>
      (await request<Record<string, unknown>>('POST', '/v1/omni-recommendations', { body: {} })).data,
    getChatSettings: async () =>
      (await request<Record<string, unknown>>('GET', '/v2/chat-settings')).data,
    getChatUserConversations: async (pageNumber = 1, pageSize = 20) =>
      (
        await request<unknown[]>('GET', '/v2/get-user-conversations', {
          query: { pageNumber, pageSize },
        })
      ).data,
    getChatMessages: async (conversationId: string, pageSize = 25) =>
      (
        await request<unknown[]>('GET', '/v2/get-messages', {
          query: { conversationId, pageSize },
        })
      ).data,
    sendChatMessage: async (conversationId: string, message: string) =>
      (
        await request<Record<string, unknown>>('POST', '/v2/send-message', {
          body: { conversationId, message },
        })
      ).data,
    getChatUnreadCount: async () =>
      (await request<{ count: number }>('GET', '/v2/get-unread-conversation-count')).data,
    markChatAsRead: async (conversationId: string, endMessageId: string) =>
      (
        await request<Record<string, unknown>>('POST', '/v2/mark-as-read', {
          body: { conversationId, endMessageId },
        })
      ).data,

    // VIP Servers & GamePass Ownership/Purchase
    createVipServer: async (universeId: number, payload: { name: string; expectedPrice?: number }) =>
      (await request<Record<string, unknown>>('POST', `/v1/games/vip-servers/${enc(universeId)}`, { body: payload }))
        .data,
    getVipServer: async (serverId: number) =>
      (await request<Record<string, unknown>>('GET', `/v1/vip-servers/${enc(serverId)}`)).data,
    updateVipServer: async (serverId: number, patch: Record<string, unknown>) =>
      (await request<Record<string, unknown>>('PATCH', `/v1/vip-servers/${enc(serverId)}`, { body: patch })).data,
    updateVipServerPermissions: async (serverId: number, patch: Record<string, unknown>) =>
      (
        await request<Record<string, unknown>>('PATCH', `/v1/vip-servers/${enc(serverId)}/permissions`, {
          body: patch,
        })
      ).data,
    updateVipServerSubscription: async (serverId: number, patch: Record<string, unknown>) =>
      (
        await request<Record<string, unknown>>('PATCH', `/v1/vip-servers/${enc(serverId)}/subscription`, {
          body: patch,
        })
      ).data,
    shutdownGameInstance: async (placeId: number, gameId: string) =>
      (await request<Record<string, unknown>>('POST', '/v1/game-instances/shutdown', { body: { placeId, gameId } }))
        .data,
    isGamePassOwned: async (userId: number, gamePassId: number) =>
      Boolean(
        (await request<boolean>('GET', `/v1/users/${enc(userId)}/items/GamePass/${enc(gamePassId)}/is-owned`)).data
      ),
    purchaseGamePass: async (gamePassId: number, expectedPrice?: number) =>
      (
        await request<Record<string, unknown>>('POST', `/roblox/gamepasses/${enc(gamePassId)}/purchase`, {
          body: expectedPrice !== undefined ? { expectedPrice } : {},
        })
      ).data,

    // Catalog, Avatar, Votes, Playability, Media, Locales & Discovery
    getCatalogItemsDetails: async (items: Array<{ itemType: string; id: number }>) =>
      (await request<{ data: unknown[] }>('POST', '/v1/catalog/items/details', { body: { items } })).data,
    searchCatalogItems: async (searchOpts?: {
      keyword?: string;
      category?: string;
      limit?: number;
      cursor?: string;
    }) => (await request<Record<string, unknown>>('GET', '/v1/search/items', { query: searchOpts })).data,
    searchCatalogV2: async (searchOpts?: {
      keyword?: string;
      category?: string;
      limit?: number;
      cursor?: string;
    }) => (await request<Record<string, unknown>>('GET', '/v2/search/items/details', { query: searchOpts })).data,
    getCatalogMetadata: async () =>
      (await request<Record<string, unknown>>('GET', '/v1/catalog/metadata')).data,
    getCategories: async () =>
      (await request<Record<string, number>>('GET', '/v1/categories')).data,
    getSubcategories: async () =>
      (await request<Record<string, number>>('GET', '/v1/subcategories')).data,
    getUserOutfits: async (userId: number) =>
      (
        await request<{ filteredCount: number; data: unknown[]; total: number }>(
          'GET',
          `/v2/users/${enc(userId)}/outfits`
        )
      ).data,
    getBadgeById: async (badgeId: number) =>
      (await request<Record<string, unknown>>('GET', `/v1/badges/${enc(badgeId)}`)).data,
    getAvatarSelf: async () => (await request<Record<string, unknown>>('GET', '/v1/avatar')).data,
    getAvatarFetch: async (userId?: number) =>
      (await request<Record<string, unknown>>('GET', '/v1/avatar-fetch', { query: { userId } })).data,
    getUserAvatar: async (userId: number) =>
      (await request<Record<string, unknown>>('GET', `/v1/users/${enc(userId)}/avatar`)).data,
    getUserCurrentlyWearing: async (userId: number) =>
      (await request<{ assetIds: number[] }>('GET', `/v1/users/${enc(userId)}/currently-wearing`)).data,
    getAvatarRules: async () =>
      (await request<Record<string, unknown>>('GET', '/v1/avatar/avatar-rules')).data,
    getGamesVotes: async (universeIds: number[]) =>
      (
        await request<{ data: unknown[] }>('GET', '/v1/games/votes', {
          query: { universeIds: idsCsv(universeIds) },
        })
      ).data,
    getGamesPlayabilityStatus: async (universeIds: number[]) =>
      (
        await request<unknown[]>('GET', '/v1/games/multiget-playability-status', {
          query: { universeIds: idsCsv(universeIds) },
        })
      ).data,
    getGameMedia: async (universeId: number) =>
      (await request<{ data: unknown[] }>('GET', `/v2/games/${enc(universeId)}/media`)).data,
    getLocales: async () => (await request<{ data: unknown[] }>('GET', '/v1/locales')).data,
    getExploreSorts: async () =>
      (await request<Record<string, unknown>>('GET', '/explore-api/v1/get-sorts')).data,
    omniSearch: async (searchQuery: string, searchOpts?: { pageToken?: string; sessionId?: string }) =>
      (
        await request<Record<string, unknown>>('GET', '/search-api/omni-search', {
          query: { searchQuery, ...(searchOpts ?? {}) },
        })
      ).data,

    // Policy, GUAC, PEP, Localization Settings, Feature Access & Heartbeats
    getPolicyDetails: async () =>
      (
        await request<Record<string, unknown>>(
          'GET',
          '/universal-app-configuration/v1/behaviors/player-policy/content'
        )
      ).data,
    getGuacBundle: async (bundleName: string) =>
      (await request<Record<string, unknown>>('GET', `/guac-v2/v1/bundles/${enc(bundleName)}`)).data,
    getPepValues: async (projectId: number, payload?: Record<string, unknown>) =>
      (
        await request<Record<string, unknown>>(
          'POST',
          `/product-experimentation-platform/v1/projects/${enc(projectId)}/values`,
          { body: payload ?? {} }
        )
      ).data,
    sendHeartbeatPulse: async (payload?: Record<string, unknown>) =>
      (await request<Record<string, unknown>>('POST', '/user-heartbeats-api/pulse', { body: payload ?? {} })).data,
    getUserLocalizationSettings: async (userId: number) =>
      (await request<Record<string, unknown>>('GET', `/v1/user-localization-settings/${enc(userId)}`)).data,
    getFeatureAccess: async () =>
      (await request<{ featureAccessList: unknown[] }>('GET', '/access-management/v1/feature-access')).data,
    getUserSettings: async () =>
      (await request<Record<string, unknown>>('GET', '/v1/settings/user-settings')).data,
    updateUserSettings: async (patch: Record<string, unknown>) =>
      (await request<Record<string, unknown>>('PATCH', '/v1/settings/user-settings', { body: patch })).data,
    getUserGames: async (userId: number) =>
      (await request<{ data: unknown[] }>('GET', `/v2/users/${enc(userId)}/games`)).data,
    getUserFriends: async (userId: number) =>
      (await request<{ data: unknown[] }>('GET', `/v1/users/${enc(userId)}/friends`)).data,
    getUserFriendsCount: async (userId: number) =>
      (await request<{ count: number }>('GET', `/v1/users/${enc(userId)}/friends/count`)).data,
    getUserCurrency: async (userId: number) =>
      (await request<{ robux: number }>('GET', `/v1/users/${enc(userId)}/currency`)).data,
    getUserEmotes: async (userId: number) =>
      (await request<{ data: unknown[] }>('GET', `/v1/users/${enc(userId)}/emotes`)).data,
    setAllEmotes: async (slots: unknown[]) =>
      (await request<Record<string, unknown>>('POST', '/v1/emotes/set-all-emotes', { body: { slots } })).data,
    joinPrivateGame: async (payload: Record<string, unknown>) =>
      (await request<StudioJoinGameResponse>('POST', '/v1/join-private-game', { body: payload })).data,
    joinReservedGame: async (payload: Record<string, unknown>) =>
      (await request<StudioJoinGameResponse>('POST', '/v1/join-reserved-game', { body: payload })).data,
    playWithUser: async (userId: number) =>
      (await request<StudioJoinGameResponse>('POST', '/v1/play-with-user', { body: { userIdToFollow: userId } })).data,
    sendStudioTelemetry: async (payload: Record<string, unknown>) =>
      (await request<Record<string, unknown>>('POST', '/studio/pbe', { body: payload })).data,

    // Team Create
    getTeamCreateSettings: async (universeId: number) =>
      (await request<{ isEnabled: boolean }>('GET', `/v1/universes/${enc(universeId)}/teamcreate`)).data,
    setTeamCreateEnabled: async (universeId: number, isEnabled: boolean) =>
      (
        await request<{ isEnabled: boolean }>('PATCH', `/v1/universes/${enc(universeId)}/teamcreate`, {
          body: { isEnabled },
        })
      ).data,
    multigetTeamCreate: async (ids?: number[]) =>
      (
        await request<{ data: Array<{ id: number; isEnabled: boolean }> }>('GET', '/v1/universes/multiget/teamcreate', {
          query: { ids: idsCsv(ids) },
        })
      ).data,
    getTeamCreateCollaborators: async (universeId: number) =>
      (await request<{ data: unknown[] }>('GET', `/team-create-api/v1/universes/${enc(universeId)}/collaborators`))
        .data,
    getTeamCreateActiveMembers: async (placeId: number) =>
      (await request<{ data: unknown[] }>('GET', `/v1/places/${enc(placeId)}/teamcreate/active_session/members`)).data,
    multigetActiveSessionMembers: async (universeIds?: number[]) =>
      (
        await request<{ universes: unknown[]; data: unknown[] }>(
          'GET',
          '/v1/MultiGetUniversesActiveSessionMembers',
          { query: { ids: idsCsv(universeIds) } }
        )
      ).data,

    // Asset Delivery, Toolbox & Creator Store
    getAssetUrl: (assetId: number, version?: number) =>
      `${baseUrl}/v1/asset/${buildQueryString({
        id: Math.trunc(assetId),
        version: version && version > 0 ? Math.trunc(version) : undefined,
      })}`,
    fetchAssetBytes: async (assetId: number, version?: number) =>
      (
        await request<Uint8Array>('GET', '/v1/asset/', {
          query: {
            id: Math.trunc(assetId),
            version: version && version > 0 ? Math.trunc(version) : undefined,
          },
          headers: { Accept: '*/*' },
          expectBinary: true,
        })
      ).data,
    getAssetDelivery: async (assetId: number, version?: number) => {
      const path =
        version && version > 0
          ? `/assetdelivery/v2/assetId/${enc(assetId)}/version/${enc(version)}`
          : `/assetdelivery/v2/assetId/${enc(assetId)}`;
      return (await request<StudioAssetDeliveryResponse>('GET', path)).data;
    },
    batchAssetDelivery: async (items: StudioAssetBatchRequestItem[]) =>
      (await request<StudioAssetDeliveryResponse[]>('POST', '/assetdelivery/v2/assets/batch', { body: items })).data,
    checkAssetPermissions: async (requests: unknown[]) =>
      (
        await request<{ results: unknown[]; data: unknown[] }>(
          'POST',
          '/asset-permissions-api/v1/assets/check-permissions',
          { body: { requests } }
        )
      ).data,
    getCreatorStoreAsset: async (assetId: number) =>
      (await request<StudioCreatorStoreAsset>('GET', `/creator-store-api/v1/assets/${enc(assetId)}`)).data,
    searchToolboxMarketplace: async (
      category: string | number,
      searchOpts?: { keyword?: string; cursor?: string; limit?: number; sortType?: string }
    ) =>
      (
        await request<StudioToolboxSearchResponse>('GET', `/toolbox-service/v1/marketplace/${enc(category)}`, {
          query: searchOpts,
        })
      ).data,
    getToolboxCreations: async (
      assetTypeId: string | number,
      searchOpts?: { keyword?: string; cursor?: string; limit?: number }
    ) =>
      (
        await request<StudioToolboxSearchResponse>('GET', `/toolbox-service/v1/creations/${enc(assetTypeId)}`, {
          query: searchOpts,
        })
      ).data,
    getToolboxItemDetails: async (assetIds: number[]) =>
      (
        await request<{ data: StudioCreatorStoreAsset[] }>('GET', '/toolbox-service/v1/items/details', {
          query: { assetIds: idsCsv(assetIds) },
        })
      ).data,
    getToolboxItem: async (assetId: number) =>
      (await request<StudioCreatorStoreAsset>('GET', `/toolbox-service/v1/items/${enc(assetId)}`)).data,
    getToolboxCategories: async () =>
      (await request<Record<string, unknown>>('GET', '/toolbox-service/v1/asset-categories')).data,
    searchToolboxAssetsV2: async (searchOpts?: {
      keyword?: string;
      categoryName?: string;
      assetType?: string;
      limit?: number;
      cursor?: string;
      sortType?: string;
      verifiedCreatorsOnly?: boolean;
    }) =>
      (
        await request<Record<string, unknown>>('GET', '/toolbox-service/v2/assets:search', {
          query: searchOpts,
        })
      ).data,
    getToolboxAssetV2: async (assetId: number) =>
      (await request<Record<string, unknown>>('GET', `/toolbox-service/v2/assets/${enc(assetId)}`)).data,
    batchGetCreatorStoreAssets: async (assetIds: number[]) =>
      (
        await request<{ data: StudioCreatorStoreAsset[] }>('GET', '/creator-store-api/v1/assets:batchGet', {
          query: { assetIds: idsCsv(assetIds) },
        })
      ).data,
    getToolboxUserInventory: async (
      assetTypeId: string | number,
      invOpts?: { keyword?: string; cursor?: string; limit?: number }
    ) =>
      (
        await request<StudioToolboxSearchResponse>(
          'GET',
          `/toolbox-service/v1/inventory/user/${enc(assetTypeId)}`,
          { query: invOpts }
        )
      ).data,
    getToolboxGroupInventory: async (
      groupId: number,
      assetTypeId: string | number,
      invOpts?: { keyword?: string; cursor?: string; limit?: number }
    ) =>
      (
        await request<StudioToolboxSearchResponse>(
          'GET',
          `/toolbox-service/v1/inventory/group/${enc(groupId)}/${enc(assetTypeId)}`,
          { query: invOpts }
        )
      ).data,
    getToolboxRecentItems: async (
      assetTypeId: string | number,
      recOpts?: { cursor?: string; limit?: number }
    ) =>
      (
        await request<StudioToolboxSearchResponse>(
          'GET',
          `/toolbox-service/v1/recent/user/${enc(assetTypeId)}`,
          { query: recOpts }
        )
      ).data,
    voteToolboxAsset: async (assetId: number, vote: boolean | null) =>
      (
        await request<Record<string, unknown>>('POST', `/toolbox-service/v1/voting/assets/${enc(assetId)}`, {
          body: { vote },
        })
      ).data,
    searchToolboxItemsDetails: async (sOpts?: {
      keyword?: string;
      category?: string | number;
      limit?: number;
      cursor?: string;
      sortType?: string;
    }) =>
      (
        await request<Record<string, unknown>>('GET', '/toolbox-service/v1/search/items/details', {
          query: sOpts,
        })
      ).data,
    searchCreatorStoreAssets: async (sOpts?: {
      keyword?: string;
      category?: string;
      limit?: number;
      cursor?: string;
    }) =>
      (
        await request<Record<string, unknown>>('GET', '/creator-store-api/v1/assets:search', {
          query: sOpts,
        })
      ).data,

    // DataStores, OrderedDataStores, MessagingService, Secrets & Game Join
    listStandardDataStores: async (
      universeId: number,
      dsOpts?: { prefix?: string; limit?: number; cursor?: string }
    ) =>
      (
        await request<{ datastores: unknown[]; nextPageCursor: string }>(
          'GET',
          `/datastores/v1/universes/${enc(universeId)}/standard-datastores`,
          { query: dsOpts }
        )
      ).data,
    listDataStoreEntries: async (
      universeId: number,
      datastoreName: string,
      dsOpts?: { scope?: string; prefix?: string; limit?: number; cursor?: string; allScopes?: boolean }
    ) =>
      (
        await request<{ keys: unknown[]; nextPageCursor?: string }>(
          'GET',
          `/datastores/v1/universes/${enc(universeId)}/standard-datastores/datastore/entries`,
          { query: { datastoreName, ...(dsOpts ?? {}) } }
        )
      ).data,
    getDataStoreEntry: async (
      universeId: number,
      datastoreName: string,
      entryKey: string,
      scope = 'global'
    ) =>
      (
        await request<unknown>(
          'GET',
          `/datastores/v1/universes/${enc(universeId)}/standard-datastores/datastore/entries/entry`,
          { query: { datastoreName, entryKey, scope } }
        )
      ).data,
    setDataStoreEntry: async (
      universeId: number,
      datastoreName: string,
      entryKey: string,
      value: unknown,
      dsOpts?: { scope?: string; matchVersion?: string; exclusiveCreate?: boolean }
    ) =>
      (
        await request<Record<string, unknown>>(
          'POST',
          `/datastores/v1/universes/${enc(universeId)}/standard-datastores/datastore/entries/entry`,
          {
            query: {
              datastoreName,
              entryKey,
              scope: dsOpts?.scope ?? 'global',
              matchVersion: dsOpts?.matchVersion,
              exclusiveCreate: dsOpts?.exclusiveCreate,
            },
            body: value,
          }
        )
      ).data,
    deleteDataStoreEntry: async (
      universeId: number,
      datastoreName: string,
      entryKey: string,
      scope = 'global'
    ) =>
      (
        await request<Record<string, unknown>>(
          'DELETE',
          `/datastores/v1/universes/${enc(universeId)}/standard-datastores/datastore/entries/entry`,
          { query: { datastoreName, entryKey, scope } }
        )
      ).data,
    listOrderedDataStoreEntries: async (
      universeId: number,
      datastoreName: string,
      dsOpts?: { scope?: string; max_page_size?: number; page_token?: string; order_by?: string }
    ) =>
      (
        await request<{ entries: unknown[]; nextPageToken?: string }>(
          'GET',
          `/ordered-data-stores/v1/universes/${enc(universeId)}/orderedDataStores/${enc(datastoreName)}/scopes/${enc(dsOpts?.scope ?? 'global')}/entries`,
          {
            query: {
              max_page_size: dsOpts?.max_page_size,
              page_token: dsOpts?.page_token,
              order_by: dsOpts?.order_by,
            },
          }
        )
      ).data,
    createOrderedDataStoreEntry: async (
      universeId: number,
      datastoreName: string,
      entryId: string,
      value: number,
      scope = 'global'
    ) =>
      (
        await request<Record<string, unknown>>(
          'POST',
          `/ordered-data-stores/v1/universes/${enc(universeId)}/orderedDataStores/${enc(datastoreName)}/scopes/${enc(scope)}/entries`,
          { query: { id: entryId }, body: { value } }
        )
      ).data,
    publishMessagingTopic: async (universeId: number, topic: string, message: string) =>
      (
        await request<Record<string, unknown>>(
          'POST',
          `/messaging-service/v1/universes/${enc(universeId)}/topics/${enc(topic)}`,
          { body: { message } }
        )
      ).data,
    listUniverseSecrets: async (universeId: number) =>
      (
        await request<{ secrets: unknown[]; data?: unknown[] }>(
          'GET',
          `/secrets-store/v1/universes/${enc(universeId)}/secrets`
        )
      ).data,
    createCloudAsset: async (payload: Record<string, unknown>) =>
      (await request<Record<string, unknown>>('POST', '/assets/v1/assets', { body: payload })).data,
    getCloudAssetOperation: async (operationId: string) =>
      (await request<Record<string, unknown>>('GET', `/assets/v1/operations/${enc(operationId)}`)).data,
    getAssetManagerAssets: async (
      universeId: number,
      amOpts?: { assetType?: string; limit?: number; cursor?: string }
    ) =>
      (
        await request<{ data: unknown[]; nextPageCursor?: string | null }>(
          'GET',
          `/asset-manager-api/v1/universes/${enc(universeId)}/assets`,
          { query: amOpts }
        )
      ).data,
    getPackageDetails: async (packageId: number) =>
      (await request<Record<string, unknown>>('GET', `/packages-api/v1/packages/${enc(packageId)}`)).data,
    getCollaborationSessions: async (universeId: number) =>
      (
        await request<{ data: unknown[]; sessions?: unknown[] }>(
          'GET',
          `/collaboration-api/v1/universes/${enc(universeId)}/sessions`
        )
      ).data,
    getCreatorHomeExperiences: async (chOpts?: { limit?: number; cursor?: string }) =>
      (await request<Record<string, unknown>>('GET', '/creator-home-api/v1/experiences', { query: chOpts })).data,
    searchCreatorStore: async (csOpts?: { keyword?: string; category?: string; limit?: number }) =>
      (await request<Record<string, unknown>>('GET', '/creator-store-api/v1/search', { query: csOpts })).data,
    setPlayerAvatarType: async (playerAvatarType: 'R6' | 'R15') =>
      (
        await request<{ success: boolean }>('POST', '/v1/avatar/set-player-avatar-type', {
          body: { playerAvatarType },
        })
      ).data,
    setWearingAssets: async (assetIds: number[]) =>
      (await request<Record<string, unknown>>('POST', '/v1/avatar/set-wearing-assets', { body: { assetIds } })).data,
    setBodyColors: async (bodyColors: Record<string, number>) =>
      (await request<Record<string, unknown>>('POST', '/v1/avatar/set-body-colors', { body: bodyColors })).data,
    setAvatarScales: async (scales: Record<string, number>) =>
      (await request<Record<string, unknown>>('POST', '/v1/avatar/set-scales', { body: scales })).data,
    setGameUserVote: async (universeId: number, vote: boolean | null) =>
      (
        await request<Record<string, unknown>>('PATCH', `/v1/games/${enc(universeId)}/user-votes`, {
          body: { vote },
        })
      ).data,
    setGameFavorite: async (universeId: number, isFavorited: boolean) =>
      (
        await request<Record<string, unknown>>('POST', `/v1/games/${enc(universeId)}/favorites`, {
          body: { isFavorited },
        })
      ).data,
    joinGame: async (placeId: number, gameId?: string) =>
      (
        await request<StudioJoinGameResponse>('POST', '/game-join-api/v1/join-game', {
          body: gameId ? { placeId, gameId } : { placeId },
        })
      ).data,

    // RCC Rooms & Places
    listRccPlaces: async () => (await request<{ places: unknown[] }>('GET', '/rcc/places')).data,
    uploadRccPlace: async (name: string, data: Uint8Array | string) =>
      (
        await request<Record<string, unknown>>('POST', `/rcc/places/${enc(name)}`, {
          rawBody: data,
          contentType: typeof data === 'string' ? 'application/xml' : 'application/octet-stream',
        })
      ).data,
    listRccRooms: async (listOpts?: StudioRccRoomListOptions) =>
      (
        await request<{ rooms: unknown[] }>('GET', '/rcc/rooms', {
          query: listOpts
            ? {
                place: listOpts.place,
                excludeFullGames: listOpts.excludeFullGames,
                sortOrder: listOpts.sortOrder,
              }
            : undefined,
        })
      ).data,
    createRccRoom: async (req: StudioRccRoomCreateRequest) =>
      (await request<Record<string, unknown>>('POST', '/rcc/rooms', { body: req })).data,
    getRccRoom: async (roomId: string, accessCode?: string) =>
      (
        await request<Record<string, unknown>>('GET', `/rcc/rooms/${enc(roomId)}`, {
          query: withAccessCodeQuery(accessCode),
        })
      ).data,
    deleteRccRoom: async (roomId: string, accessCode?: string) =>
      (
        await request<Record<string, unknown>>('DELETE', `/rcc/rooms/${enc(roomId)}`, {
          query: withAccessCodeQuery(accessCode),
        })
      ).data,
    joinRccRoom: async (roomId: string, accessCode?: string) =>
      (
        await request<Record<string, unknown>>('POST', `/rcc/rooms/${enc(roomId)}/join`, {
          body: accessCode ? { accessCode } : {},
        })
      ).data,
    getRccRoomDataModel: async (roomId: string, accessCode?: string) =>
      (
        await request<Record<string, unknown>>('GET', `/rcc/rooms/${enc(roomId)}/datamodel`, {
          query: withAccessCodeQuery(accessCode),
        })
      ).data,
    getRccRoomStats: async (roomId: string, accessCode?: string) =>
      (
        await request<Record<string, unknown>>('GET', `/rcc/rooms/${enc(roomId)}/stats`, {
          query: withAccessCodeQuery(accessCode),
        })
      ).data,
    getRccRoomConsole: async (roomId: string, since?: number, accessCode?: string) =>
      (
        await request<Record<string, unknown>>('GET', `/rcc/rooms/${enc(roomId)}/console`, {
          query: withAccessCodeQuery(accessCode, { since }),
        })
      ).data,
    clearRccRoomConsole: async (roomId: string, accessCode?: string) =>
      (
        await request<Record<string, unknown>>('DELETE', `/rcc/rooms/${enc(roomId)}/console`, {
          query: withAccessCodeQuery(accessCode),
        })
      ).data,
    execRccRoomLuau: async (roomId: string, code: string, accessCode?: string) =>
      (
        await request<Record<string, unknown>>('POST', `/rcc/rooms/${enc(roomId)}/exec`, {
          body: accessCode ? { code, accessCode } : { code },
        })
      ).data,
    pauseRccRoom: async (roomId: string, accessCode?: string) =>
      (
        await request<Record<string, unknown>>('POST', `/rcc/rooms/${enc(roomId)}/pause`, {
          body: accessCode ? { accessCode } : {},
        })
      ).data,
    resumeRccRoom: async (roomId: string, accessCode?: string) =>
      (
        await request<Record<string, unknown>>('POST', `/rcc/rooms/${enc(roomId)}/resume`, {
          body: accessCode ? { accessCode } : {},
        })
      ).data,
    stepRccRoom: async (roomId: string, accessCode?: string) =>
      (
        await request<Record<string, unknown>>('POST', `/rcc/rooms/${enc(roomId)}/step`, {
          body: accessCode ? { accessCode } : {},
        })
      ).data,
    upsertRccRoomInstance: async (
      roomId: string,
      payload: Record<string, unknown>,
      accessCode?: string
    ) =>
      (
        await request<Record<string, unknown>>('POST', `/rcc/rooms/${enc(roomId)}/instances`, {
          body: accessCode ? { ...payload, accessCode } : payload,
        })
      ).data,
    deleteRccRoomInstance: async (roomId: string, partId: number, accessCode?: string) =>
      (
        await request<Record<string, unknown>>(
          'DELETE',
          `/rcc/rooms/${enc(roomId)}/instances/${enc(partId)}`,
          { query: withAccessCodeQuery(accessCode) }
        )
      ).data,
    spawnRccRoomPart: async (
      roomId: string,
      payload: Record<string, unknown>,
      accessCode?: string
    ) =>
      (
        await request<Record<string, unknown>>('POST', `/rcc/rooms/${enc(roomId)}/spawn`, {
          body: accessCode ? { ...payload, accessCode } : payload,
        })
      ).data,
    updateRccRoomPart: async (
      roomId: string,
      partId: number,
      payload: Record<string, unknown>,
      accessCode?: string
    ) =>
      (
        await request<Record<string, unknown>>(
          'POST',
          `/rcc/rooms/${enc(roomId)}/parts/${enc(partId)}`,
          { body: accessCode ? { ...payload, accessCode } : payload }
        )
      ).data,
    deleteRccRoomPart: async (roomId: string, partId: number, accessCode?: string) =>
      (
        await request<Record<string, unknown>>(
          'DELETE',
          `/rcc/rooms/${enc(roomId)}/parts/${enc(partId)}`,
          { query: withAccessCodeQuery(accessCode) }
        )
      ).data,
    respawnRccRoom: async (roomId: string, accessCode?: string) =>
      (
        await request<Record<string, unknown>>('POST', `/rcc/rooms/${enc(roomId)}/respawn`, {
          body: accessCode ? { accessCode } : {},
        })
      ).data,
    kickRccRoomPlayer: async (
      roomId: string,
      payload: Record<string, unknown>,
      accessCode?: string
    ) =>
      (
        await request<Record<string, unknown>>('POST', `/rcc/rooms/${enc(roomId)}/kick`, {
          body: accessCode ? { ...payload, accessCode } : payload,
        })
      ).data,
    cleanupRccRoom: async (roomId: string, accessCode?: string) =>
      (
        await request<Record<string, unknown>>('POST', `/rcc/rooms/${enc(roomId)}/cleanup`, {
          body: accessCode ? { accessCode } : {},
        })
      ).data,
    putRccRoomTerrain: async (
      roomId: string,
      payload: Record<string, unknown>,
      accessCode?: string
    ) =>
      (
        await request<Record<string, unknown>>('PUT', `/rcc/rooms/${enc(roomId)}/terrain`, {
          body: accessCode ? { ...payload, accessCode } : payload,
        })
      ).data,
    deleteRccRoomTerrain: async (roomId: string, accessCode?: string) =>
      (
        await request<Record<string, unknown>>('DELETE', `/rcc/rooms/${enc(roomId)}/terrain`, {
          query: withAccessCodeQuery(accessCode),
        })
      ).data,
    getRccVoiceConfig: async () =>
      (await request<Record<string, unknown>>('GET', '/rcc/voice/config')).data,
    joinRccVoiceRoom: async (
      roomId: string,
      payload: { peerId: string; displayName?: string; muted?: boolean },
      accessCode?: string
    ) =>
      (
        await request<Record<string, unknown>>('POST', `/rcc/voice/rooms/${enc(roomId)}/join`, {
          body: accessCode ? { ...payload, accessCode } : payload,
        })
      ).data,
    leaveRccVoiceRoom: async (roomId: string, peerId: string, accessCode?: string) =>
      (
        await request<Record<string, unknown>>('POST', `/rcc/voice/rooms/${enc(roomId)}/leave`, {
          body: accessCode ? { peerId, accessCode } : { peerId },
        })
      ).data,
    signalRccVoiceRoom: async (
      roomId: string,
      payload: Record<string, unknown>,
      accessCode?: string
    ) =>
      (
        await request<Record<string, unknown>>('POST', `/rcc/voice/rooms/${enc(roomId)}/signal`, {
          body: accessCode ? { ...payload, accessCode } : payload,
        })
      ).data,
    pollRccVoiceRoom: async (roomId: string, peerId: string, accessCode?: string) =>
      (
        await request<Record<string, unknown>>('GET', `/rcc/voice/rooms/${enc(roomId)}/poll`, {
          query: withAccessCodeQuery(accessCode, { peerId }),
        })
      ).data,
    getRccRoomWebSocketUrl: (roomId: string, ticket?: string, accessCode?: string) => {
      const wsBase = baseUrl
        ? baseUrl.replace(/^http:\/\//i, 'ws://').replace(/^https:\/\//i, 'wss://')
        : typeof location !== 'undefined'
          ? `${location.protocol === 'https:' ? 'wss:' : 'ws:'}//${location.host}`
          : '';
      return `${wsBase}/rcc/rooms/${enc(roomId)}/ws${buildQueryString({ ticket, accessCode })}`;
    },
    getWtRelayWebSocketUrl: (roomId: string, ticket?: string) => {
      const wsBase = baseUrl
        ? baseUrl.replace(/^http:\/\//i, 'ws://').replace(/^https:\/\//i, 'wss://')
        : typeof location !== 'undefined'
          ? `${location.protocol === 'https:' ? 'wss:' : 'ws:'}//${location.host}`
          : '';
      return `${wsBase}/wt-relay${buildQueryString({ room: roomId, ticket })}`;
    },
    getHealth: async () => (await request<{ status: string }>('GET', '/health')).data,
    getServerStats: async () => (await request<Record<string, unknown>>('GET', '/stats')).data,
    getRccDebugRooms: async () =>
      (await request<Record<string, unknown>>('GET', '/rcc/internal/debug/rooms')).data,
    getRccDebugRoom: async (roomId: string, sub: 'players' | 'datamodel' | 'console') =>
      (
        await request<Record<string, unknown>>(
          'GET',
          `/rcc/internal/debug/rooms/${enc(roomId)}/${enc(sub)}`
        )
      ).data,
    triggerRccCheckpoint: async () =>
      (
        await request<{ ok: boolean; rooms: number; players: number }>(
          'POST',
          '/rcc/internal/checkpoint',
          { body: {} }
        )
      ).data,
    triggerRccDrain: async () =>
      (
        await request<{ ok: boolean; rooms: number; players: number }>(
          'POST',
          '/rcc/internal/drain',
          { body: {} }
        )
      ).data,
    getAdsConfiguration: async () =>
      (await request<Record<string, unknown>>('GET', '/v1/ads/configuration')).data,
    serveAd: async (slot: 'leaderboard' | 'skyscraper' | 'rectangle' | 1 | 2 | 3 = 1) =>
      (await request<Record<string, unknown>>('GET', '/v1/ads/serve', { query: { slot } })).data,
    listUserAds: async () =>
      (await request<{ data: unknown[] }>('GET', '/v1/ads/user-ads')).data,
    createUserAd: async (payload: Record<string, unknown>) =>
      (await request<Record<string, unknown>>('POST', '/v1/ads/user-ads', { body: payload })).data,
    listGiveaways: async () =>
      (await request<Record<string, unknown>>('GET', '/roblox/giveaways')).data,
    getSignupBonus: async () =>
      (await request<Record<string, unknown>>('GET', '/roblox/rewards/signup-bonus')).data,

    // Pass 24: Authenticated Profile, Game Metadata, Asset Versions, Permissions, Inventory & 3D Thumbnails
    getAuthenticatedAgeBracket: async () =>
      (await request<{ ageBracket: number }>('GET', '/v1/users/authenticated/age-bracket')).data,
    getAuthenticatedCountryCode: async () =>
      (await request<{ countryCode: string }>('GET', '/v1/users/authenticated/country-code')).data,
    getAuthenticatedRoles: async () =>
      (await request<{ roles: string[] }>('GET', '/v1/users/authenticated/roles')).data,
    getAuthenticatedBirthdate: async () =>
      (await request<Record<string, unknown>>('GET', '/v1/users/authenticated/birthdate')).data,
    getAuthenticatedGender: async () =>
      (await request<{ gender: number }>('GET', '/v1/users/authenticated/gender')).data,
    getGameFavoritesCount: async (universeId: number) =>
      (await request<{ favoritesCount: number }>('GET', `/v1/games/${enc(universeId)}/favorites/count`)).data,
    getGameSocialLinks: async (universeId: number) =>
      (await request<{ data: unknown[] }>('GET', `/v1/games/${enc(universeId)}/social-links/list`)).data,
    getFriendGameServers: async (placeId: number) =>
      (await request<{ data: unknown[] }>('GET', `/v1/games/${enc(placeId)}/servers/Friend`)).data,
    isPrivateServersEnabled: async (universeId: number) =>
      (
        await request<{ enabled: boolean }>(
          'GET',
          `/v1/private-servers/enabled-in-universe/${enc(universeId)}`
        )
      ).data,
    getUniverseVipServerConfig: async (universeId: number) =>
      (await request<Record<string, unknown>>('GET', `/v1/universes/${enc(universeId)}/configuration/vip-servers`))
        .data,
    getUniverseSymbolicLinks: async (universeId: number) =>
      (await request<{ data: unknown[] }>('GET', `/v1/universes/${enc(universeId)}/symbolic-links`)).data,
    getAssetSavedVersions: async (assetId: number) =>
      (await request<{ data: unknown[] }>('GET', `/v1/assets/${enc(assetId)}/saved-versions`)).data,
    getUniverseAssetPermissions: async (universeId: number, assetId: number) =>
      (
        await request<Record<string, unknown>>(
          'GET',
          `/asset-permissions-api/v1/universes/${enc(universeId)}/assets/${enc(assetId)}/permissions`
        )
      ).data,
    getUserInventory: async (userId: number, assetTypeId: number) =>
      (
        await request<{ data: unknown[]; nextPageCursor?: string | null }>(
          'GET',
          `/v2/users/${enc(userId)}/inventory/${enc(assetTypeId)}`
        )
      ).data,
    getUserBundles: async (userId: number) =>
      (
        await request<{ data: unknown[]; nextPageCursor?: string | null }>(
          'GET',
          `/v1/users/${enc(userId)}/bundles`
        )
      ).data,
    canViewUserInventory: async (userId: number) =>
      (await request<{ canView: boolean }>('GET', `/v1/users/${enc(userId)}/can-view-inventory`)).data,
    getUserFriendsOnline: async (userId: number) =>
      (await request<{ data: unknown[] }>('GET', `/v1/users/${enc(userId)}/friends/online`)).data,
    getUserUsernameHistory: async (userId: number) =>
      (await request<{ data: unknown[] }>('GET', `/v1/users/${enc(userId)}/username-history`)).data,
    getUserStatus: async (userId: number) =>
      (await request<{ status: string }>('GET', `/v1/users/${enc(userId)}/status`)).data,
    getUserAvatar3d: async (userId: number) =>
      (await request<Record<string, unknown>>('GET', '/v1/users/avatar-3d', { query: { userId } })).data,
    getAssetThumbnail3d: async (assetId: number) =>
      (await request<Record<string, unknown>>('GET', '/v1/assets-thumbnail-3d', { query: { assetId } })).data,
    getBadgeIcons: async (badgeIds: number[], size = '150x150') =>
      (
        await request<{ data: unknown[] }>('GET', '/v1/badges/icons', {
          query: { badgeIds: idsCsv(badgeIds), size, format: 'Png' },
        })
      ).data,
    getBadgesMetadata: async () =>
      (await request<Record<string, unknown>>('GET', '/v1/badges/metadata')).data,
    getCurrentParty: async () =>
      (await request<Record<string, unknown>>('GET', '/party-api/v1/party/current')).data,
    getExperienceAgeRecommendation: async (universeId?: number) =>
      (
        await request<Record<string, unknown>>(
          'POST',
          '/experience-guidelines-api/experience-guidelines/get-age-recommendation',
          { body: universeId ? { universeId } : {} }
        )
      ).data,

    // Pass 25: Social Follow/Requests, Notifications, Presence Register, GamePasses Batch, Trades, Locales & OAuth
    checkFollowingExists: async (targetUserIds: number[]) =>
      (
        await request<{ followings: unknown[] }>('POST', '/v1/user/following-exists', {
          body: { targetUserIds },
        })
      ).data,
    getFriendRequestsCount: async () =>
      (await request<{ count: number }>('GET', '/v1/my/friends/requests/count')).data,
    getUserFollowers: async (userId: number, limit = 10) =>
      (
        await request<{ data: unknown[]; nextPageCursor: string | null }>(
          'GET',
          `/v1/users/${enc(userId)}/followers`,
          { query: { limit } }
        )
      ).data,
    getUserFollowings: async (userId: number, limit = 10) =>
      (
        await request<{ data: unknown[]; nextPageCursor: string | null }>(
          'GET',
          `/v1/users/${enc(userId)}/followings`,
          { query: { limit } }
        )
      ).data,
    registerAppPresence: async (location: string, placeId?: number) =>
      (
        await request<Record<string, unknown>>('POST', '/v1/presence/register-app-presence', {
          body: placeId !== undefined ? { location, placeId } : { location },
        })
      ).data,
    getNotificationsUnreadCount: async () =>
      (await request<{ unreadNotifications: number }>('GET', '/v2/stream-notifications/unread-count')).data,
    getGamePassesByIds: async (gamePassIds: number[]) =>
      (
        await request<{ data: unknown[] }>('GET', '/v1/game-passes', {
          query: { ids: idsCsv(gamePassIds) },
        })
      ).data,
    getUserLocusSupportedLocales: async () =>
      (
        await request<Record<string, unknown>>(
          'GET',
          '/v1/locales/user-localization-locus-supported-locales'
        )
      ).data,
    getOAuthAuthorizations: async () =>
      (await request<Record<string, unknown>>('GET', '/oauth/v1/authorizations')).data,
    getTrades: async (statusType = 'Inbound') =>
      (
        await request<{ data: unknown[]; nextPageCursor: string | null }>('GET', '/v1/trades', {
          query: { statusType },
        })
      ).data,

    // Pass 26: Friends Mutations, Group Membership, Badge Quota, User Badges & Avatar Metadata
    requestFriendship: async (userId: number) =>
      (
        await request<{ success: boolean; isCaptchaRequired: boolean }>(
          'POST',
          `/v1/users/${enc(userId)}/request-friendship`,
          { body: {} }
        )
      ).data,
    acceptFriendRequest: async (userId: number) =>
      (await request<Record<string, unknown>>('POST', `/v1/users/${enc(userId)}/accept-friend-request`, { body: {} }))
        .data,
    declineFriendRequest: async (userId: number) =>
      (await request<Record<string, unknown>>('POST', `/v1/users/${enc(userId)}/decline-friend-request`, { body: {} }))
        .data,
    unfriend: async (userId: number) =>
      (await request<Record<string, unknown>>('POST', `/v1/users/${enc(userId)}/unfriend`, { body: {} })).data,
    getFriendStatuses: async (userId: number, targetUserIds: number[]) =>
      (
        await request<{ data: unknown[] }>('GET', `/v1/users/${enc(userId)}/friends/statuses`, {
          query: { userIds: idsCsv(targetUserIds) },
        })
      ).data,
    getMyFriendRequests: async () =>
      (
        await request<{
          data: unknown[];
          nextPageCursor: string | null;
          previousPageCursor: string | null;
        }>('GET', '/v1/my/friends/requests')
      ).data,
    getMyFriendsCount: async () =>
      (await request<{ count: number }>('GET', '/v1/my/friends/count')).data,
    getGroupMembership: async (groupId: number) =>
      (await request<Record<string, unknown>>('GET', `/v1/groups/${enc(groupId)}/membership`)).data,
    getUniverseFreeBadgesQuota: async (universeId: number) =>
      Number(
        (await request<number>('GET', `/badges/v1/universes/${enc(universeId)}/free-badges-quota`)).data
      ),
    getUserBadges: async (userId: number) =>
      (
        await request<{
          data: unknown[];
          nextPageCursor: string | null;
          previousPageCursor: string | null;
        }>('GET', `/v1/users/${enc(userId)}/badges`)
      ).data,
    getAvatarMetadata: async () =>
      (await request<Record<string, unknown>>('GET', '/v1/avatar/metadata')).data,

    // Pass 33: Studio Widgets, Feedback, Localization Tables, Bundle/Game Thumbnails, Metadata & Ad Events
    getStudioRecentPlaces: async () =>
      (await request<{ data: unknown[] }>('GET', '/studio-widgets-api/v1/recent-places')).data,
    getStudioWidgetPlaces: async () =>
      (await request<{ data: unknown[] }>('GET', '/studio-widgets-api/v1/places')).data,
    submitStudioFeedback: async (payload: Record<string, unknown>) =>
      (await request<Record<string, unknown>>('POST', '/studio-feedback-api/v1/feedback', { body: payload })).data,
    getCreatorDashboardUniverses: async () =>
      (await request<{ data: unknown[] }>('GET', '/creator-dashboard-api/v1/universes')).data,
    getLocalizationTables: async (universeId: number) =>
      (
        await request<{ data: unknown[]; failedEntryCount: number }>(
          'GET',
          `/localization-tables-api/v1/localization-table/tables/${enc(universeId)}`
        )
      ).data,
    getUserBadgeAwardedDates: async (userId: number, badgeIds: number[]) =>
      (
        await request<{ data: unknown[] }>('GET', `/v1/users/${enc(userId)}/badges/awarded-dates`, {
          query: { badgeIds: idsCsv(badgeIds) },
        })
      ).data,
    multigetGameThumbnails: async (universeIds: number[], size = '768x432') =>
      (
        await request<{ data: unknown[] }>('GET', '/v1/games/multiget/thumbnails', {
          query: { universeIds: idsCsv(universeIds), size, format: 'Png' },
        })
      ).data,
    getBundleDetails: async (bundleIds: number[]) =>
      (await request<unknown[]>('GET', '/v1/bundles/details', { query: { bundleIds: idsCsv(bundleIds) } })).data,
    getBundleThumbnails: async (bundleIds: number[], size = '150x150') =>
      (
        await request<{ data: unknown[] }>('GET', '/v1/bundles/thumbnails', {
          query: { bundleIds: idsCsv(bundleIds), size, format: 'Png' },
        })
      ).data,
    getDeveloperProductIcons: async (productIds: number[], size = '150x150') =>
      (
        await request<{ data: unknown[] }>('GET', '/v1/developer-products/icons', {
          query: { developerProductIds: idsCsv(productIds), size, format: 'Png' },
        })
      ).data,
    getThumbnailsMetadata: async () =>
      (await request<Record<string, unknown>>('GET', '/v1/thumbnails/metadata')).data,
    getGroupsMetadata: async () =>
      (await request<Record<string, unknown>>('GET', '/v1/groups/metadata')).data,
    getGroupsSearchMetadata: async () =>
      (await request<Record<string, unknown>>('GET', '/v1/groups/search/metadata')).data,
    getExploreSortIds: async () =>
      (await request<Record<string, unknown>>('GET', '/explore-api/v1/get-sort-ids')).data,
    getCatalogNavigationMenuItems: async () =>
      (await request<Record<string, unknown>>('GET', '/v1/search/navigation-menu-items')).data,
    getCatalogTopics: async (items: unknown[] = []) =>
      (await request<Record<string, unknown>>('POST', '/v1/topic/get-topics', { body: { items } })).data,
    getAdsMetadata: async () =>
      (await request<Record<string, unknown>>('GET', '/v1/ads/metadata')).data,
    recordAdImpression: async (adId: number) =>
      (await request<Record<string, unknown>>('POST', '/v1/ads/impression', { body: { adId } })).data,
    recordAdClick: async (adId: number) =>
      (await request<Record<string, unknown>>('POST', '/v1/ads/click', { body: { adId } })).data,

    // Pass 34: User Universes, Place Publishing, Chat v1, Game Events, Asset Actions & Account Security
    getUserUniverses: async (uOpts?: { limit?: number; cursor?: string }) =>
      (
        await request<{ data: unknown[]; nextPageCursor: string | null }>(
          'GET',
          '/v1/user/universes',
          { query: uOpts }
        )
      ).data,
    getPlacePublishingPlaces: async (universeId: number) =>
      (
        await request<{ data: unknown[] }>(
          'GET',
          `/place-publishing-api/v1/universes/${enc(universeId)}/places`
        )
      ).data,
    getChatConversationsV1: async () =>
      (await request<unknown[]>('GET', '/v1/chat/conversations')).data,
    reportGameEvent: async (payload: Record<string, unknown>) =>
      (await request<Record<string, unknown>>('POST', '/v1/games/report-event', { body: payload })).data,
    checkAssetActions: async (requests: unknown[]) =>
      (
        await request<{ results: unknown[]; data: unknown[] }>('POST', '/v1/assets/check-actions', {
          body: { requests },
        })
      ).data,
    getAccountPin: async () =>
      (await request<Record<string, unknown>>('GET', '/v1/account/pin')).data,
    startPasskeyAuthentication: async () =>
      (
        await request<{ authenticationOptions: string; sessionId: string }>(
          'POST',
          '/v1/passkey/StartAuthentication',
          { body: {} }
        )
      ).data,
    getStudioTemplatesWidget: async () =>
      (await request<{ data: StudioGameTemplate[] }>('GET', '/studio-widgets-api/v1/templates')).data,
  };
}

// ============================================================================
// Global window.__studioApi mount helper
// ============================================================================

declare global {
  interface Window {
    __studioApi?: StudioApi;
  }
}

export function mountStudioApi(opts: StudioApiOptions): StudioApi {
  const api = createStudioApi(opts);
  if (typeof window !== 'undefined') {
    window.__studioApi = api;
  }
  return api;
}
