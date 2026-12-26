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

export interface StudioApiOptions {
  classes: unknown[];
  properties: unknown[];
  enums: unknown[];
  explorerTree?: ExplorerTreeInput;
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
  getEnumItem(enumName: string, item: string): EnumItemValue | null;
  getStats(): { instances: number; services: number; classes: number };
  loadExplorerTree(tree: ExplorerTreeInput): { loaded: number; skipped: number; rootIds: number[] };
  // Extended runtime surface for Studio UI / Viewport / Integrator
  readonly game: StudioInstance;
  readonly dataModel: StudioInstance;
  readonly Enums: Record<string, Record<string, EnumItemValue>>;
  isA(instance: unknown, className: string): boolean;
  getClass(className: string): ClassDef | null;
  getInheritanceChain(className: string): string[];
  getProperties(className: string): PropertyDef[];
  getEvents(className: string): EventDef[];
  getLastError(): string | null;
  readonly datatypes: typeof STUDIO_DATATYPES;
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
  toString(): string {
    return `${this.x}, ${this.y}, ${this.z}`;
  }

  static new(x = 0, y = 0, z = 0): Vector3 {
    return new Vector3(x, y, z);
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
  toString(): string {
    return `${this.x}, ${this.y}, ${this.z}`;
  }
  static new(x = 0, y = 0, z = 0): Vector3int16 {
    return new Vector3int16(x, y, z);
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

  Lerp(goal: CFrame, alpha: number): CFrame {
    const pos = this.Position.Lerp(goal.Position, alpha);
    const rv = this.RightVector.Lerp(goal.RightVector, alpha).Unit;
    const uv = this.UpVector.Lerp(goal.UpVector, alpha).Unit;
    return CFrame.fromMatrix(pos, rv, uv);
  }

  Orthonormalize(): CFrame {
    const xAxis = this.RightVector.Unit;
    const zAxis = xAxis.Cross(this.UpVector).Unit;
    const yAxis = zAxis.Cross(xAxis).Unit;
    return CFrame.fromMatrix(this.Position, xAxis, yAxis, zAxis);
  }

  toString(): string {
    return this.GetComponents().join(', ');
  }

  static readonly identity = new CFrame();

  static fromMatrix(pos: Vector3, vX: Vector3, vY: Vector3, vZ?: Vector3): CFrame {
    const z = vZ ?? vX.Cross(vY).Unit;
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
    const clean = hex.replace(/^#/, '').trim();
    if (clean.length === 3) {
      const r = parseInt(clean[0] + clean[0], 16) / 255;
      const g = parseInt(clean[1] + clean[1], 16) / 255;
      const b = parseInt(clean[2] + clean[2], 16) / 255;
      return new Color3(r, g, b);
    }
    const r = parseInt(clean.slice(0, 2), 16) / 255;
    const g = parseInt(clean.slice(2, 4), 16) / 255;
    const b = parseInt(clean.slice(4, 6), 16) / 255;
    return new Color3(r, g, b);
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
  [194, 'Medium stone grey', 163, 162, 165],
  [199, 'Dark stone grey', 99, 95, 98],
  [1001, 'Institutional white', 248, 248, 248],
  [1002, 'Mid gray', 205, 205, 205],
  [1003, 'Really black', 17, 17, 17],
  [1004, 'Really red', 255, 0, 0],
  [1010, 'Really blue', 0, 0, 255],
  [1020, 'Lime green', 0, 255, 0],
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
  toString(): string {
    return `${this.Min.x}, ${this.Min.y}, ${this.Max.x}, ${this.Max.y}`;
  }
  static new(minX = 0, minY = 0, maxX = 0, maxY = 0): Rect {
    return new Rect(minX, minY, maxX, maxY);
  }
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
  toString(): string {
    return `Region3(${this.CFrame.Position.toString()}; ${this.Size.toString()})`;
  }
  static new(min: Vector3 = Vector3.zero, max: Vector3 = Vector3.zero): Region3 {
    return new Region3(min, max);
  }
}

export class NumberRange {
  readonly __rbxType = 'NumberRange';
  readonly Min: number;
  readonly Max: number;

  constructor(min = 0, max?: number) {
    this.Min = Number(min) || 0;
    this.Max = max === undefined ? this.Min : Number(max) || 0;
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
  toString(): string {
    return this.Keypoints.map((k) => `${k.Time} ${k.Value} ${k.Envelope}`).join(' ');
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
  toString(): string {
    return this.Keypoints.map((k) => `${k.Time} ${k.Value.r} ${k.Value.g} ${k.Value.b} 0`).join(' ');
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
}

export const STUDIO_DATATYPES = {
  Vector3,
  Vector2,
  Vector3int16,
  CFrame,
  Color3,
  Color3uint8,
  UDim,
  UDim2,
  BrickColor,
  Ray,
  Rect,
  Region3,
  NumberRange,
  NumberSequence,
  ColorSequence,
  Faces,
  Axes,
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
  readonly children: StudioInstance[];
  destroyed: boolean;
  GetChildren(): StudioInstance[];
  GetDescendants(): StudioInstance[];
  FindFirstChild(name: string, recursive?: boolean): StudioInstance | null;
  GetFullName(): string;
  GetPropertyChangedSignal(propName: string): RBXScriptSignal;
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
    case 'Content':
    case 'ContentId':
    case 'BinaryString':
    case 'SharedString': {
      if (typeof value === 'string') return { ok: true, value };
      if (typeof value === 'number' || typeof value === 'boolean') {
        return { ok: true, value: String(value) };
      }
      return { ok: false, error: `Expected string for '${def.name}', got ${typeof value}` };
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
      return { ok: false, error: `Expected UDim2 for '${def.name}'` };
    }
    case 'BrickColor': {
      if (value instanceof BrickColor) return { ok: true, value };
      if (typeof value === 'string' || isFiniteNum(value)) {
        return { ok: true, value: new BrickColor(value) };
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
      return { ok: false, error: `Expected Rect for '${def.name}'` };
    }
    case 'Region3': {
      if (value instanceof Region3) return { ok: true, value };
      return { ok: false, error: `Expected Region3 for '${def.name}'` };
    }
    case 'NumberRange': {
      if (value instanceof NumberRange) return { ok: true, value };
      if (isFiniteNum(value)) return { ok: true, value: new NumberRange(value, value) };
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
  const enumMap = new Map<string, Map<string, EnumItemValue>>();
  const Enums: Record<string, Record<string, EnumItemValue>> = {};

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

  // Cache inheritance chains, merged properties, merged events
  const chainCache = new Map<string, string[]>();
  const mergedPropsCache = new Map<string, Map<string, PropertyDef>>();
  const mergedEventsCache = new Map<string, Map<string, EventDef>>();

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

  function reparent(inst: StudioInstance, newParent: StudioInstance | null) {
    const oldParent = inst.Parent;
    if (oldParent === newParent) return;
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
  }

  function createRawInstance(className: string, name?: string): StudioInstance {
    const id = nextId++;
    const props: Record<string, unknown> = {};
    const mergedProps = getMergedProperties(className);
    for (const [propName, def] of mergedProps.entries()) {
      props[propName] = parseDefaultValue(def, enumMap);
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

    const inst: StudioInstance = {
      __rbxType: 'Instance',
      id,
      ClassName: className,
      Name: name ?? className,
      Parent: null,
      props,
      events,
      propertySignals,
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
      GetFullName(): string {
        const parts: string[] = [];
        let cur: StudioInstance | null = inst;
        while (cur && cur.ClassName !== 'DataModel') {
          parts.unshift(cur.Name);
          cur = cur.Parent;
        }
        return parts.join('.');
      },
      GetPropertyChangedSignal(propName: string): RBXScriptSignal {
        let sig = inst.propertySignals[propName];
        if (!sig) {
          sig = new RBXScriptSignal(`${propName}Changed`);
          inst.propertySignals[propName] = sig;
        }
        return sig;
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
      case 'GetChildren':
        return inst.GetChildren();
      case 'GetDescendants':
        return inst.GetDescendants();
      case 'GetFullName':
        return inst.GetFullName();
      case 'IsA':
        return inst.IsA(String(a[0] ?? ''));
      case 'Destroy':
        inst.Destroy();
        return undefined;
      case 'GetPropertyChangedSignal':
        return inst.GetPropertyChangedSignal(String(a[0] ?? ''));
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
    if (parts[0] === 'game' || parts[0] === 'Game') parts.shift();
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
      const pObj = asObj(value);
      if (!pObj || pObj.__rbxType !== 'Instance') {
        lastError = 'Parent must be an Instance or null';
        return false;
      }
      reparent(inst, value as StudioInstance);
      return true;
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

  function getEnumItem(enumName: string, item: string): EnumItemValue | null {
    return enumMap.get(enumName)?.get(item) ?? null;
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
    getEnumItem,
    getStats,
    loadExplorerTree,
    game: dataModel,
    dataModel,
    Enums,
    isA,
    getClass: (className: string) => classMap.get(className) ?? null,
    getInheritanceChain,
    getProperties: (className: string) => Array.from(getMergedProperties(className).values()),
    getEvents: (className: string) => Array.from(getMergedEvents(className).values()),
    getLastError: () => lastError,
    datatypes: STUDIO_DATATYPES,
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
