/* Hierarchical Roblox XML place (.rbxlx) serializer for Roblox Studio Web Shell. */

export interface RbxlxPhysicalProperties {
  customPhysics: boolean;
  density?: number;
  friction?: number;
  elasticity?: number;
  frictionWeight?: number;
  elasticityWeight?: number;
}

export interface RbxlxExplorerNode {
  id: number;
  parentId: number;
  name: string;
  className: string;
  icon?: string;
  source?: string;
  Source?: string;
  face?: string | number;
  Face?: string | number;
  texture?: string;
  Texture?: string;
  transparency?: number;
  Transparency?: number;
  locked?: boolean;
  Locked?: boolean;
  archivable?: boolean;
  Archivable?: boolean;
  disabled?: boolean;
  Disabled?: boolean;
  part0?: string | number;
  Part0?: string | number;
  part0Id?: number;
  part1?: string | number;
  Part1?: string | number;
  part1Id?: number;
  studsPerTileU?: number;
  StudsPerTileU?: number;
  studsPerTileV?: number;
  StudsPerTileV?: number;
  offsetStudsU?: number;
  OffsetStudsU?: number;
  offsetStudsV?: number;
  OffsetStudsV?: number;
  runContext?: string | number;
  RunContext?: string | number;
  soundId?: string;
  SoundId?: string;
  tags?: readonly string[];
  Tags?: readonly string[];
  attributes?: Readonly<Record<string, unknown>>;
  Attributes?: Readonly<Record<string, unknown>>;
  properties?: Record<string, unknown>;
}

export interface RbxlxPart {
  id: number;
  name: string;
  className?: string;
  x?: number;
  y?: number;
  z?: number;
  sx?: number;
  sy?: number;
  sz?: number;
  rx?: number;
  ry?: number;
  rz?: number;
  r?: number;
  g?: number;
  b?: number;
  anchored?: boolean;
  canCollide?: boolean;
  canTouch?: boolean;
  canQuery?: boolean;
  castShadow?: boolean;
  locked?: boolean;
  massless?: boolean;
  archivable?: boolean;
  material?: string | number;
  materialVariant?: string;
  shape?: string | number;
  collisionGroup?: string;
  topSurface?: string | number;
  bottomSurface?: string | number;
  transparency?: number;
  reflectance?: number;
  customPhysicalProperties?: RbxlxPhysicalProperties;
  tags?: readonly string[];
  attributes?: Readonly<Record<string, unknown>>;
  parentId?: number;
}

export interface RbxlxPlaceState {
  placeTitle?: string;
  explorer?: readonly RbxlxExplorerNode[];
  parts?: readonly RbxlxPart[];
  sharedStrings?: ReadonlyMap<string, string> | Readonly<Record<string, string>>;
  meta?: ReadonlyMap<string, string> | Readonly<Record<string, string>>;
}

export interface RotationMatrix3x3 {
  r00: number;
  r01: number;
  r02: number;
  r10: number;
  r11: number;
  r12: number;
  r20: number;
  r21: number;
  r22: number;
}

export type ScriptSourceMap =
  | ReadonlyMap<number, string>
  | Readonly<Record<number, string>>
  | Readonly<Record<string, string>>;

export type PropOverrideMap =
  | ReadonlyMap<number, Record<string, unknown>>
  | Readonly<Record<number, Record<string, unknown>>>;

export const MATERIAL_ENUM_TOKENS: Readonly<Record<string, number>> = {
  Plastic: 256,
  SmoothPlastic: 272,
  Neon: 288,
  Wood: 512,
  WoodPlanks: 528,
  Marble: 784,
  Basalt: 788,
  Slate: 800,
  CrackedLava: 804,
  Concrete: 816,
  Limestone: 820,
  Granite: 832,
  Pavement: 836,
  Brick: 848,
  Pebble: 864,
  Cobblestone: 880,
  Rock: 896,
  Sandstone: 912,
  CorrodedMetal: 1040,
  DiamondPlate: 1056,
  Foil: 1072,
  Metal: 1088,
  Grass: 1280,
  LeafyGrass: 1284,
  Sand: 1296,
  Fabric: 1312,
  Snow: 1328,
  Mud: 1344,
  Ground: 1360,
  Asphalt: 1376,
  Salt: 1392,
  Ice: 1536,
  Glacier: 1552,
  Glass: 1568,
  ForceField: 1584,
  Air: 1792,
  Water: 2048,
  Cardboard: 2304,
  Carpet: 2305,
  CeramicTiles: 2306,
  ClayRoofTiles: 2307,
  RoofShingles: 2308,
  Leather: 2309,
  Plaster: 2310,
  Rubber: 2311,
};

export const NORMAL_ID_TOKENS: Readonly<Record<string, number>> = {
  Right: 0,
  Top: 1,
  Back: 2,
  Left: 3,
  Bottom: 4,
  Front: 5,
};

export const PART_TYPE_TOKENS: Readonly<Record<string, number>> = {
  Ball: 0,
  Block: 1,
  Cylinder: 2,
  Wedge: 3,
  CornerWedge: 4,
  Capsule: 5,
};

export const RUN_CONTEXT_TOKENS: Readonly<Record<string, number>> = {
  Legacy: 0,
  Server: 1,
  Client: 2,
  Plugin: 3,
};

export const LIGHTING_TECHNOLOGY_TOKENS: Readonly<Record<string, number>> = {
  Legacy: 0,
  Voxel: 1,
  Compatibility: 2,
  ShadowMap: 3,
  Future: 4,
  Unified: 5,
};

export const LIGHTING_STYLE_TOKENS: Readonly<Record<string, number>> = {
  Realistic: 0,
  Soft: 1,
};

export const ROLL_OFF_MODE_TOKENS: Readonly<Record<string, number>> = {
  Inverse: 0,
  Linear: 1,
  LinearSquare: 2,
  InverseTapered: 3,
};

export const CAMERA_TYPE_TOKENS: Readonly<Record<string, number>> = {
  Fixed: 0,
  Attach: 1,
  Watch: 2,
  Track: 3,
  Follow: 4,
  Custom: 5,
  Scriptable: 6,
  Orbital: 7,
};

export const MESH_TYPE_TOKENS: Readonly<Record<string, number>> = {
  Head: 0,
  Torso: 1,
  Wedge: 2,
  Sphere: 3,
  Cylinder: 4,
  FileMesh: 5,
  Brick: 6,
  Prism: 7,
  Pyramid: 8,
  ParallelRamp: 9,
  RightAngleRamp: 10,
  CornerWedge: 11,
};

export const SURFACE_TYPE_TOKENS: Readonly<Record<string, number>> = {
  Smooth: 0,
  Glue: 1,
  Weld: 2,
  Studs: 3,
  Inlet: 4,
  Universal: 5,
  Hinge: 6,
  Motor: 7,
  SteppingMotor: 8,
  SmoothNoOutlines: 10,
};

export const RIG_TYPE_TOKENS: Readonly<Record<string, number>> = {
  R6: 0,
  R15: 1,
};

export const FILL_DIRECTION_TOKENS: Readonly<Record<string, number>> = {
  Horizontal: 0,
  Vertical: 1,
};

export const SORT_ORDER_TOKENS: Readonly<Record<string, number>> = {
  Name: 0,
  Custom: 1,
  LayoutOrder: 2,
};

export const COLLISION_FIDELITY_TOKENS: Readonly<Record<string, number>> = {
  Default: 0,
  Hull: 1,
  Box: 2,
  PreciseConvexDecomposition: 3,
};

export const RENDER_FIDELITY_TOKENS: Readonly<Record<string, number>> = {
  Automatic: 0,
  Precise: 1,
  Performance: 2,
};

export const ALPHA_MODE_TOKENS: Readonly<Record<string, number>> = {
  Overlay: 0,
  Transparency: 1,
  TintMask: 2,
  Opaque: 3,
};

export const ANIMATION_PRIORITY_TOKENS: Readonly<Record<string, number>> = {
  Idle: 0,
  Movement: 1,
  Action: 2,
  Action2: 3,
  Action3: 4,
  Action4: 5,
  Core: 1000,
};

export const ACTUATOR_TYPE_TOKENS: Readonly<Record<string, number>> = {
  None: 0,
  Motor: 1,
  Servo: 2,
};

export const TONEMAPPER_PRESET_TOKENS: Readonly<Record<string, number>> = {
  Default: 0,
  Retro: 1,
};

export const KEY_CODE_TOKENS: Readonly<Record<string, number>> = {
  Unknown: 0,
  Backspace: 8,
  Tab: 9,
  Return: 13,
  Escape: 27,
  Space: 32,
  Zero: 48,
  One: 49,
  Two: 50,
  Three: 51,
  Four: 52,
  Five: 53,
  Six: 54,
  Seven: 55,
  Eight: 56,
  Nine: 57,
  A: 97,
  B: 98,
  C: 99,
  D: 100,
  E: 101,
  F: 102,
  G: 103,
  H: 104,
  I: 105,
  J: 106,
  K: 107,
  L: 108,
  M: 109,
  N: 110,
  O: 111,
  P: 112,
  Q: 113,
  R: 114,
  S: 115,
  T: 116,
  U: 117,
  V: 118,
  W: 119,
  X: 120,
  Y: 121,
  Z: 122,
  Delete: 127,
  ButtonX: 1002,
  ButtonY: 1003,
  ButtonA: 1000,
  ButtonB: 1001,
};

export const PROXIMITY_PROMPT_STYLE_TOKENS: Readonly<Record<string, number>> = {
  Default: 0,
  Custom: 1,
};

export const PROXIMITY_PROMPT_EXCLUSIVITY_TOKENS: Readonly<Record<string, number>> = {
  OnePerButton: 0,
  OneGlobally: 1,
  AlwaysShow: 2,
};

export const UI_FLEX_MODE_TOKENS: Readonly<Record<string, number>> = {
  None: 0,
  Grow: 1,
  Shrink: 2,
  Fill: 3,
  Custom: 4,
};

export const UI_ITEM_LINE_ALIGNMENT_TOKENS: Readonly<Record<string, number>> = {
  Automatic: 0,
  Start: 1,
  Center: 2,
  End: 3,
  Stretch: 4,
};

export const HORIZONTAL_ALIGNMENT_TOKENS: Readonly<Record<string, number>> = {
  Center: 0,
  Left: 1,
  Right: 2,
};

export const VERTICAL_ALIGNMENT_TOKENS: Readonly<Record<string, number>> = {
  Center: 0,
  Top: 1,
  Bottom: 2,
};

export const AUTOMATIC_SIZE_TOKENS: Readonly<Record<string, number>> = {
  None: 0,
  X: 1,
  Y: 2,
  XY: 3,
};

export const ZINDEX_BEHAVIOR_TOKENS: Readonly<Record<string, number>> = {
  Global: 0,
  Sibling: 1,
};

export const SCALE_TYPE_TOKENS: Readonly<Record<string, number>> = {
  Stretch: 0,
  Slice: 1,
  Tile: 2,
  Fit: 3,
  Crop: 4,
};

export const TEXT_X_ALIGNMENT_TOKENS: Readonly<Record<string, number>> = {
  Left: 0,
  Right: 1,
  Center: 2,
};

export const TEXT_Y_ALIGNMENT_TOKENS: Readonly<Record<string, number>> = {
  Top: 0,
  Center: 1,
  Bottom: 2,
};

export const ASPECT_TYPE_TOKENS: Readonly<Record<string, number>> = {
  FitWithinMaxSize: 0,
  ScaleWithParentSize: 1,
};

export const DOMINANT_AXIS_TOKENS: Readonly<Record<string, number>> = {
  Width: 0,
  Height: 1,
};

export const FONT_ENUM_TOKENS: Readonly<Record<string, number>> = {
  Legacy: 0,
  Arial: 1,
  ArialBold: 2,
  SourceSans: 3,
  SourceSansBold: 4,
  SourceSansSemibold: 16,
  SourceSansLight: 5,
  SourceSansItalic: 6,
  Bodoni: 7,
  Garamond: 8,
  Cartoon: 9,
  Code: 10,
  Highway: 11,
  SciFi: 12,
  Arcade: 13,
  Fantasy: 14,
  Antique: 15,
  Gotham: 17,
  GothamMedium: 18,
  GothamBold: 19,
  GothamBlack: 20,
  AmaticSC: 21,
  Bangers: 22,
  Creepster: 23,
  DenkOne: 24,
  Fondamento: 25,
  FredokaOne: 26,
  GrenzeGotisch: 27,
  IndieFlower: 28,
  JosefinSans: 29,
  Jura: 30,
  Kalam: 31,
  LuckiestGuy: 32,
  Merriweather: 33,
  Michroma: 34,
  Nunito: 35,
  Oswald: 36,
  PatrickHand: 37,
  PermanentMarker: 38,
  Roboto: 39,
  RobotoCondensed: 40,
  RobotoMono: 41,
  Sarpanch: 42,
  SpecialElite: 43,
  TitilliumWeb: 44,
  Ubuntu: 45,
  BuilderSans: 46,
  BuilderSansMedium: 47,
  BuilderSansBold: 48,
  BuilderSansExtraBold: 49,
  Arimo: 50,
  ArimoBold: 51,
};

export const BRICK_COLOR_RGB: Readonly<Record<number, readonly [number, number, number]>> = {
  1: [242, 243, 243], // White
  5: [215, 197, 154], // Brick yellow
  9: [232, 186, 200], // Light reddish violet
  11: [128, 187, 219], // Pastel Blue
  18: [204, 142, 105], // Nougat
  21: [196, 40, 28], // Bright red
  22: [196, 112, 160], // Med. reddish violet
  23: [13, 105, 172], // Bright blue
  24: [245, 205, 48], // Bright yellow
  26: [27, 42, 53], // Black
  28: [40, 127, 71], // Dark green
  29: [161, 196, 140], // Medium green
  37: [75, 151, 75], // Bright green
  38: [160, 95, 53], // Dark orange
  45: [180, 210, 228], // Light blue
  101: [218, 134, 122], // Medium red
  102: [110, 153, 202], // Medium blue
  104: [107, 50, 124], // Bright violet
  105: [226, 155, 64], // Br. yellowish orange
  106: [218, 133, 65], // Bright orange
  107: [0, 143, 156], // Bright bluish green
  119: [164, 189, 71], // Br. yellowish green
  125: [234, 184, 146], // Light orange
  135: [116, 134, 157], // Sand blue
  141: [39, 70, 45], // Earth green
  151: [120, 144, 130], // Sand green
  153: [149, 121, 119], // Sand red
  192: [105, 64, 40], // Reddish brown
  194: [163, 162, 165], // Medium stone grey
  199: [99, 95, 98], // Dark stone grey
  208: [229, 228, 223], // Light stone grey
  217: [124, 92, 70], // Brown
  226: [253, 234, 141], // Cool yellow
  301: [80, 109, 84], // Slime green
  305: [82, 124, 174], // Steel blue
  310: [91, 93, 105], // Smoky grey
  327: [151, 0, 0], // Crimson
  330: [255, 152, 220], // Carnation pink
  333: [239, 184, 56], // Gold
  334: [248, 217, 109], // Daisy orange
  1001: [248, 248, 248], // Institutional white
  1002: [205, 205, 205], // Mid gray
  1003: [17, 17, 17], // Really black
  1004: [255, 0, 0], // Really red
  1006: [180, 128, 255], // Alder
  1009: [255, 255, 0], // New Yeller
  1010: [0, 0, 255], // Really blue
  1011: [0, 32, 96], // Navy blue
  1012: [33, 84, 185], // Deep blue
  1013: [4, 175, 236], // Cyan
  1015: [170, 0, 170], // Magenta
  1016: [255, 102, 204], // Pink
  1017: [255, 175, 0], // Deep orange
  1018: [18, 238, 212], // Toothpaste
  1019: [0, 255, 255], // Toothpaste/Cyan
  1020: [0, 255, 0], // Lime green
  1021: [58, 125, 21], // Camo
  1022: [127, 142, 100], // Grime
  1023: [140, 91, 159], // Lavender
  1024: [175, 221, 255], // Pastel light blue
  1025: [255, 201, 201], // Pastel orange
  1026: [177, 167, 255], // Pastel violet
  1027: [159, 243, 233], // Pastel blue-green
  1028: [204, 255, 204], // Pastel green
  1029: [255, 255, 204], // Pastel yellow
  1030: [255, 204, 153], // Pastel brown
  1031: [98, 37, 209], // Royal purple
  1032: [255, 0, 191], // Hot pink
};

export const MATERIAL_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(MATERIAL_ENUM_TOKENS).map(([k, v]) => [v, k]),
);

export const NORMAL_ID_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(NORMAL_ID_TOKENS).map(([k, v]) => [v, k]),
);

export const PART_TYPE_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(PART_TYPE_TOKENS).map(([k, v]) => [v, k]),
);

export const RUN_CONTEXT_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(RUN_CONTEXT_TOKENS).map(([k, v]) => [v, k]),
);

export const LIGHTING_TECHNOLOGY_TOKEN_TO_NAME: Readonly<Record<number, string>> =
  Object.fromEntries(Object.entries(LIGHTING_TECHNOLOGY_TOKENS).map(([k, v]) => [v, k]));

export const LIGHTING_STYLE_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(LIGHTING_STYLE_TOKENS).map(([k, v]) => [v, k]),
);

export const ROLL_OFF_MODE_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(ROLL_OFF_MODE_TOKENS).map(([k, v]) => [v, k]),
);

export const CAMERA_TYPE_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(CAMERA_TYPE_TOKENS).map(([k, v]) => [v, k]),
);

export const MESH_TYPE_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(MESH_TYPE_TOKENS).map(([k, v]) => [v, k]),
);

export const SURFACE_TYPE_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(SURFACE_TYPE_TOKENS).map(([k, v]) => [v, k]),
);

export const RIG_TYPE_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(RIG_TYPE_TOKENS).map(([k, v]) => [v, k]),
);

export const FILL_DIRECTION_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(FILL_DIRECTION_TOKENS).map(([k, v]) => [v, k]),
);

export const SORT_ORDER_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(SORT_ORDER_TOKENS).map(([k, v]) => [v, k]),
);

export const COLLISION_FIDELITY_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(COLLISION_FIDELITY_TOKENS).map(([k, v]) => [v, k]),
);

export const RENDER_FIDELITY_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(RENDER_FIDELITY_TOKENS).map(([k, v]) => [v, k]),
);

export const ALPHA_MODE_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(ALPHA_MODE_TOKENS).map(([k, v]) => [v, k]),
);

export const ANIMATION_PRIORITY_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(ANIMATION_PRIORITY_TOKENS).map(([k, v]) => [v, k]),
);

export const ACTUATOR_TYPE_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(ACTUATOR_TYPE_TOKENS).map(([k, v]) => [v, k]),
);

export const TONEMAPPER_PRESET_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(TONEMAPPER_PRESET_TOKENS).map(([k, v]) => [v, k]),
);

export const KEY_CODE_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(KEY_CODE_TOKENS).map(([k, v]) => [v, k]),
);

export const PROXIMITY_PROMPT_STYLE_TOKEN_TO_NAME: Readonly<Record<number, string>> =
  Object.fromEntries(Object.entries(PROXIMITY_PROMPT_STYLE_TOKENS).map(([k, v]) => [v, k]));

export const PROXIMITY_PROMPT_EXCLUSIVITY_TOKEN_TO_NAME: Readonly<Record<number, string>> =
  Object.fromEntries(Object.entries(PROXIMITY_PROMPT_EXCLUSIVITY_TOKENS).map(([k, v]) => [v, k]));

export const UI_FLEX_MODE_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(UI_FLEX_MODE_TOKENS).map(([k, v]) => [v, k]),
);

export const UI_ITEM_LINE_ALIGNMENT_TOKEN_TO_NAME: Readonly<Record<number, string>> =
  Object.fromEntries(Object.entries(UI_ITEM_LINE_ALIGNMENT_TOKENS).map(([k, v]) => [v, k]));

export const HORIZONTAL_ALIGNMENT_TOKEN_TO_NAME: Readonly<Record<number, string>> =
  Object.fromEntries(Object.entries(HORIZONTAL_ALIGNMENT_TOKENS).map(([k, v]) => [v, k]));

export const VERTICAL_ALIGNMENT_TOKEN_TO_NAME: Readonly<Record<number, string>> =
  Object.fromEntries(Object.entries(VERTICAL_ALIGNMENT_TOKENS).map(([k, v]) => [v, k]));

export const AUTOMATIC_SIZE_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(AUTOMATIC_SIZE_TOKENS).map(([k, v]) => [v, k]),
);

export const ZINDEX_BEHAVIOR_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(ZINDEX_BEHAVIOR_TOKENS).map(([k, v]) => [v, k]),
);

export const SCALE_TYPE_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(SCALE_TYPE_TOKENS).map(([k, v]) => [v, k]),
);

export const TEXT_X_ALIGNMENT_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(TEXT_X_ALIGNMENT_TOKENS).map(([k, v]) => [v, k]),
);

export const TEXT_Y_ALIGNMENT_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(TEXT_Y_ALIGNMENT_TOKENS).map(([k, v]) => [v, k]),
);

export const ASPECT_TYPE_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(ASPECT_TYPE_TOKENS).map(([k, v]) => [v, k]),
);

export const DOMINANT_AXIS_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(DOMINANT_AXIS_TOKENS).map(([k, v]) => [v, k]),
);

export const FONT_ENUM_TOKEN_TO_NAME: Readonly<Record<number, string>> = Object.fromEntries(
  Object.entries(FONT_ENUM_TOKENS).map(([k, v]) => [v, k]),
);

export interface ParsedRbxlxItem {
  id: number;
  parentId: number;
  referent: string;
  className: string;
  name: string;
  x?: number;
  y?: number;
  z?: number;
  rx?: number;
  ry?: number;
  rz?: number;
  sx?: number;
  sy?: number;
  sz?: number;
  r?: number;
  g?: number;
  b?: number;
  material?: string;
  materialVariant?: string;
  shape?: string;
  collisionGroup?: string;
  topSurface?: string;
  bottomSurface?: string;
  transparency?: number;
  reflectance?: number;
  anchored?: boolean;
  canCollide?: boolean;
  canTouch?: boolean;
  canQuery?: boolean;
  castShadow?: boolean;
  locked?: boolean;
  massless?: boolean;
  archivable?: boolean;
  source?: string;
  disabled?: boolean;
  runContext?: string;
  face?: string;
  texture?: string;
  soundId?: string;
  studsPerTileU?: number;
  studsPerTileV?: number;
  offsetStudsU?: number;
  offsetStudsV?: number;
  part0Ref?: string;
  part1Ref?: string;
  part0Id?: number;
  part1Id?: number;
  attachment0Ref?: string;
  attachment1Ref?: string;
  attachment0Id?: number;
  attachment1Id?: number;
  primaryPartRef?: string;
  primaryPartId?: number;
  meshId?: string;
  uniqueId?: string;
  tags?: string[];
  attributes?: Record<string, unknown>;
  customPhysicalProperties?: RbxlxPhysicalProperties;
  properties?: Record<string, unknown>;
  children: ParsedRbxlxItem[];
}

export interface ParsedRbxlxPlace {
  items: ParsedRbxlxItem[];
  roots: ParsedRbxlxItem[];
  scriptSources: Map<number, string>;
  serviceMap: Map<string, ParsedRbxlxItem>;
  referentMap: Map<string, ParsedRbxlxItem>;
  meta?: Map<string, string>;
  sharedStrings?: Map<string, string>;
}

const PART_CLASSES = new Set<string>([
  'Part',
  'MeshPart',
  'WedgePart',
  'CornerWedgePart',
  'TrussPart',
  'SpawnLocation',
  'Seat',
  'VehicleSeat',
  'UnionOperation',
  'NegateOperation',
  'IntersectOperation',
  'PartOperation',
  'FlagStand',
  'SkateboardPlatform',
]);

const SCRIPT_CLASSES = new Set<string>(['Script', 'LocalScript', 'ModuleScript']);

const LIGHT_CLASSES = new Set<string>(['PointLight', 'SpotLight', 'SurfaceLight']);

const GUI_OBJECT_CLASSES = new Set<string>([
  'Frame',
  'TextLabel',
  'TextButton',
  'ImageLabel',
  'ImageButton',
  'TextBox',
  'ScrollingFrame',
  'ViewportFrame',
  'CanvasGroup',
]);

const VALUE_BASE_CLASSES = new Set<string>([
  'StringValue',
  'NumberValue',
  'IntValue',
  'BoolValue',
  'Color3Value',
  'Vector3Value',
  'CFrameValue',
  'ObjectValue',
  'BrickColorValue',
]);

const JOINT_CLASSES = new Set<string>([
  'WeldConstraint',
  'Weld',
  'Motor6D',
  'Motor',
  'Snap',
  'Glue',
  'ManualWeld',
  'ManualGlue',
  'Rotate',
  'RotateP',
  'RotateV',
  'RigidConstraint',
  'HingeConstraint',
  'BallSocketConstraint',
  'PrismaticConstraint',
  'CylindricalConstraint',
  'RopeConstraint',
  'RodConstraint',
  'SpringConstraint',
  'TorsionSpringConstraint',
  'UniversalConstraint',
  'PlaneConstraint',
  'NoCollisionConstraint',
  'AlignPosition',
  'AlignOrientation',
  'LinearVelocity',
  'AngularVelocity',
  'LineForce',
  'VectorForce',
  'Torque',
]);

const MAX_RBXLX_DEPTH = 512;

export function escapeXml(value: string): string {
  return String(value)
    .replace(/[\x00-\x08\x0B\x0C\x0E-\x1F]/g, '')
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;')
    .replace(/'/g, '&apos;');
}

export function wrapCdata(value: string): string {
  return `<![CDATA[${String(value).replace(/\]\]>/g, ']]]]><![CDATA[>')}]]>`;
}

function sanitizeXmlComment(value: string): string {
  return String(value).replace(/--+/g, '-').replace(/-$/, '');
}

function cleanZero(n: number): number {
  if (!Number.isFinite(n) || Math.abs(n) < 1e-7) return 0;
  return n;
}

function fmtFloat(n: number, decimals = 6): string {
  const v = cleanZero(n);
  if (v === 0) return '0';
  if (Math.abs(v - 1) < 1e-7) return '1';
  if (Math.abs(v + 1) < 1e-7) return '-1';
  return Number(v.toFixed(decimals)).toString();
}

/**
 * Converts Euler XYZ angles in degrees to a 3x3 row-major rotation matrix
 * matching Roblox CFrame.fromEulerAnglesXYZ(rad(rx), rad(ry), rad(rz)).
 */
export function eulerDegToRotationMatrix(
  rxDeg = 0,
  ryDeg = 0,
  rzDeg = 0,
): RotationMatrix3x3 {
  const degToRad = Math.PI / 180;
  const rx = (Number.isFinite(rxDeg) ? rxDeg : 0) * degToRad;
  const ry = (Number.isFinite(ryDeg) ? ryDeg : 0) * degToRad;
  const rz = (Number.isFinite(rzDeg) ? rzDeg : 0) * degToRad;

  const cx = Math.cos(rx);
  const sx = Math.sin(rx);
  const cy = Math.cos(ry);
  const sy = Math.sin(ry);
  const cz = Math.cos(rz);
  const sz = Math.sin(rz);

  return {
    r00: cleanZero(cy * cz),
    r01: cleanZero(-cy * sz),
    r02: cleanZero(sy),
    r10: cleanZero(cx * sz + sx * sy * cz),
    r11: cleanZero(cx * cz - sx * sy * sz),
    r12: cleanZero(-sx * cy),
    r20: cleanZero(sx * sz - cx * sy * cz),
    r21: cleanZero(sx * cz + cx * sy * sz),
    r22: cleanZero(cx * cy),
  };
}

/**
 * Packs 0..255 RGB channels into Roblox's Color3uint8 unsigned 32-bit integer
 * format (0xFF000000 | (R << 16) | (G << 8) | B).
 */
export function rgbToColor3uint8(r = 163, g = 162, b = 165): number {
  const cr = Math.max(0, Math.min(255, Math.round(Number.isFinite(r) ? r : 163)));
  const cg = Math.max(0, Math.min(255, Math.round(Number.isFinite(g) ? g : 162)));
  const cb = Math.max(0, Math.min(255, Math.round(Number.isFinite(b) ? b : 165)));
  return ((0xff << 24) | (cr << 16) | (cg << 8) | cb) >>> 0;
}

function resolveMaterialToken(material: unknown): number {
  if (typeof material === 'number' && Number.isFinite(material)) {
    return Math.trunc(material);
  }
  if (typeof material === 'string') {
    const trimmed = material.trim();
    if (trimmed in MATERIAL_ENUM_TOKENS) {
      return MATERIAL_ENUM_TOKENS[trimmed];
    }
    const lower = trimmed.toLowerCase();
    for (const [k, v] of Object.entries(MATERIAL_ENUM_TOKENS)) {
      if (k.toLowerCase() === lower) return v;
    }
    const asNum = Number(trimmed);
    if (Number.isFinite(asNum) && trimmed.length > 0) return Math.trunc(asNum);
  }
  return MATERIAL_ENUM_TOKENS.Plastic;
}

function resolveNormalIdToken(face: unknown): number {
  if (typeof face === 'number' && Number.isFinite(face)) {
    const n = Math.trunc(face);
    return n >= 0 && n <= 5 ? n : NORMAL_ID_TOKENS.Front;
  }
  if (typeof face === 'string') {
    const trimmed = face.trim();
    if (trimmed in NORMAL_ID_TOKENS) {
      return NORMAL_ID_TOKENS[trimmed];
    }
    const lower = trimmed.toLowerCase();
    for (const [k, v] of Object.entries(NORMAL_ID_TOKENS)) {
      if (k.toLowerCase() === lower) return v;
    }
    const asNum = Number(trimmed);
    if (Number.isFinite(asNum) && trimmed.length > 0) {
      const n = Math.trunc(asNum);
      if (n >= 0 && n <= 5) return n;
    }
  }
  return NORMAL_ID_TOKENS.Front;
}

function resolvePartTypeToken(shape: unknown): number {
  if (typeof shape === 'number' && Number.isFinite(shape)) {
    const n = Math.trunc(shape);
    return n >= 0 && n <= 5 ? n : PART_TYPE_TOKENS.Block;
  }
  if (typeof shape === 'string') {
    const trimmed = shape.trim();
    if (trimmed in PART_TYPE_TOKENS) {
      return PART_TYPE_TOKENS[trimmed];
    }
    const lower = trimmed.toLowerCase();
    if (lower === 'sphere') return PART_TYPE_TOKENS.Ball;
    for (const [k, v] of Object.entries(PART_TYPE_TOKENS)) {
      if (k.toLowerCase() === lower) return v;
    }
    const asNum = Number(trimmed);
    if (Number.isFinite(asNum) && trimmed.length > 0) {
      const n = Math.trunc(asNum);
      if (n >= 0 && n <= 5) return n;
    }
  }
  return PART_TYPE_TOKENS.Block;
}

function parseColorOverrideRgb(raw: unknown): { r: number; g: number; b: number } | null {
  if (raw === undefined || raw === null) return null;
  if (Array.isArray(raw) && raw.length >= 3) {
    const r = Number(raw[0]);
    const g = Number(raw[1]);
    const b = Number(raw[2]);
    if (Number.isFinite(r) && Number.isFinite(g) && Number.isFinite(b)) {
      const isUnit = r >= 0 && r <= 1 && g >= 0 && g <= 1 && b >= 0 && b <= 1 && (r % 1 !== 0 || g % 1 !== 0 || b % 1 !== 0);
      return isUnit
        ? { r: Math.round(r * 255), g: Math.round(g * 255), b: Math.round(b * 255) }
        : { r, g, b };
    }
  }
  if (typeof raw === 'object') {
    const o = raw as Record<string, unknown>;
    const r = Number(o.r ?? o.R);
    const g = Number(o.g ?? o.G);
    const b = Number(o.b ?? o.B);
    if (Number.isFinite(r) && Number.isFinite(g) && Number.isFinite(b)) {
      return { r, g, b };
    }
  }
  if (typeof raw === 'string') {
    const s = raw.trim();
    const hex = /^#?([0-9a-f]{6})$/i.exec(s);
    if (hex) {
      const n = Number.parseInt(hex[1], 16);
      return { r: (n >>> 16) & 0xff, g: (n >>> 8) & 0xff, b: n & 0xff };
    }
    const parts = s.split(/[\s,]+/).filter(Boolean);
    if (parts.length === 3) {
      const r = Number(parts[0]);
      const g = Number(parts[1]);
      const b = Number(parts[2]);
      if (Number.isFinite(r) && Number.isFinite(g) && Number.isFinite(b)) {
        return { r, g, b };
      }
    }
  }
  return null;
}

function resolveEnumToken(
  raw: unknown,
  table: Readonly<Record<string, number>>,
  fallback: number,
): number {
  if (typeof raw === 'number' && Number.isFinite(raw)) {
    return Math.trunc(raw);
  }
  if (typeof raw === 'string') {
    const trimmed = raw.trim();
    if (trimmed in table) return table[trimmed];
    const lower = trimmed.toLowerCase();
    for (const [k, v] of Object.entries(table)) {
      if (k.toLowerCase() === lower) return v;
    }
    const asNum = Number(trimmed);
    if (Number.isFinite(asNum) && trimmed.length > 0) return Math.trunc(asNum);
  }
  return fallback;
}

function decodeEnumValue(
  raw: string,
  nameToToken: Readonly<Record<string, number>>,
  tokenToName: Readonly<Record<number, string>>,
  fallback: string,
): string {
  const trimmed = raw.trim();
  if (!trimmed) return fallback;
  const asNum = Number(trimmed);
  if (Number.isFinite(asNum)) {
    return tokenToName[Math.trunc(asNum)] ?? fallback;
  }
  if (trimmed in nameToToken) return trimmed;
  const lower = trimmed.toLowerCase();
  for (const key of Object.keys(nameToToken)) {
    if (key.toLowerCase() === lower) return key;
  }
  return fallback;
}

function formatColor3Xml(fieldIndent: string, propName: string, rgb: { r: number; g: number; b: number }): string {
  const r = Math.max(0, Math.min(1, rgb.r / 255));
  const g = Math.max(0, Math.min(1, rgb.g / 255));
  const b = Math.max(0, Math.min(1, rgb.b / 255));
  return `${fieldIndent}<Color3 name="${escapeXml(propName)}"><R>${fmtFloat(r, 6)}</R><G>${fmtFloat(g, 6)}</G><B>${fmtFloat(b, 6)}</B></Color3>`;
}

function rgbToHexString(r: number, g: number, b: number): string {
  const cr = Math.max(0, Math.min(255, Math.round(r)));
  const cg = Math.max(0, Math.min(255, Math.round(g)));
  const cb = Math.max(0, Math.min(255, Math.round(b)));
  return `#${((cr << 16) | (cg << 8) | cb).toString(16).padStart(6, '0')}`;
}

function formatContentXml(fieldIndent: string, propName: string, url: string): string {
  const trimmed = url.trim();
  if (trimmed) {
    return `${fieldIndent}<Content name="${escapeXml(propName)}"><url>${escapeXml(trimmed)}</url></Content>`;
  }
  return `${fieldIndent}<Content name="${escapeXml(propName)}"><null></null></Content>`;
}

function parseVec3Override(raw: unknown): { x: number; y: number; z: number } | null {
  if (raw === undefined || raw === null) return null;
  if (Array.isArray(raw) && raw.length >= 3) {
    const x = Number(raw[0]);
    const y = Number(raw[1]);
    const z = Number(raw[2]);
    if (Number.isFinite(x) && Number.isFinite(y) && Number.isFinite(z)) return { x, y, z };
  }
  if (typeof raw === 'object') {
    const o = raw as Record<string, unknown>;
    const x = Number(o.x ?? o.X);
    const y = Number(o.y ?? o.Y);
    const z = Number(o.z ?? o.Z);
    if (Number.isFinite(x) && Number.isFinite(y) && Number.isFinite(z)) return { x, y, z };
  }
  if (typeof raw === 'string') {
    const parts = raw
      .trim()
      .split(/[\s,]+/)
      .filter(Boolean);
    if (parts.length === 3) {
      const x = Number(parts[0]);
      const y = Number(parts[1]);
      const z = Number(parts[2]);
      if (Number.isFinite(x) && Number.isFinite(y) && Number.isFinite(z)) return { x, y, z };
    }
  }
  return null;
}

function formatVector2Xml(fieldIndent: string, propName: string, x: number, y: number): string {
  return `${fieldIndent}<Vector2 name="${escapeXml(propName)}"><X>${fmtFloat(x, 4)}</X><Y>${fmtFloat(y, 4)}</Y></Vector2>`;
}

function parseVec2Override(raw: unknown): { x: number; y: number } | null {
  if (raw === undefined || raw === null) return null;
  if (Array.isArray(raw) && raw.length >= 2) {
    const x = Number(raw[0]);
    const y = Number(raw[1]);
    if (Number.isFinite(x) && Number.isFinite(y)) return { x, y };
  }
  if (typeof raw === 'object' && !Array.isArray(raw)) {
    const o = raw as Record<string, unknown>;
    const x = Number(o.x ?? o.X);
    const y = Number(o.y ?? o.Y);
    if (Number.isFinite(x) && Number.isFinite(y)) return { x, y };
  }
  if (typeof raw === 'string') {
    const parts = raw
      .trim()
      .split(/[\s,]+/)
      .filter(Boolean);
    if (parts.length === 2) {
      const x = Number(parts[0]);
      const y = Number(parts[1]);
      if (Number.isFinite(x) && Number.isFinite(y)) return { x, y };
    }
  }
  return null;
}

function formatVector3Xml(fieldIndent: string, propName: string, v: { x: number; y: number; z: number }): string {
  return `${fieldIndent}<Vector3 name="${escapeXml(propName)}"><X>${fmtFloat(v.x, 4)}</X><Y>${fmtFloat(v.y, 4)}</Y><Z>${fmtFloat(v.z, 4)}</Z></Vector3>`;
}

function parseCFrameOverride(
  raw: unknown,
): { x: number; y: number; z: number; rx: number; ry: number; rz: number } | null {
  if (raw === undefined || raw === null) return null;
  if (Array.isArray(raw) && raw.length >= 3) {
    const x = Number(raw[0]);
    const y = Number(raw[1]);
    const z = Number(raw[2]);
    const rx = raw.length >= 6 ? Number(raw[3]) : 0;
    const ry = raw.length >= 6 ? Number(raw[4]) : 0;
    const rz = raw.length >= 6 ? Number(raw[5]) : 0;
    if (
      Number.isFinite(x) &&
      Number.isFinite(y) &&
      Number.isFinite(z) &&
      Number.isFinite(rx) &&
      Number.isFinite(ry) &&
      Number.isFinite(rz)
    ) {
      return { x, y, z, rx, ry, rz };
    }
  }
  if (typeof raw === 'object') {
    const o = raw as Record<string, unknown>;
    const x = Number(o.x ?? o.X);
    const y = Number(o.y ?? o.Y);
    const z = Number(o.z ?? o.Z);
    const rx = Number(o.rx ?? 0);
    const ry = Number(o.ry ?? 0);
    const rz = Number(o.rz ?? 0);
    if (
      Number.isFinite(x) &&
      Number.isFinite(y) &&
      Number.isFinite(z) &&
      Number.isFinite(rx) &&
      Number.isFinite(ry) &&
      Number.isFinite(rz)
    ) {
      return { x, y, z, rx, ry, rz };
    }
  }
  if (typeof raw === 'string') {
    const parts = raw
      .trim()
      .split(/[\s,]+/)
      .filter(Boolean);
    if (parts.length === 3 || parts.length === 6) {
      const nums = parts.map(Number);
      if (nums.every(Number.isFinite)) {
        return {
          x: nums[0],
          y: nums[1],
          z: nums[2],
          rx: nums[3] ?? 0,
          ry: nums[4] ?? 0,
          rz: nums[5] ?? 0,
        };
      }
    }
  }
  return null;
}

function parseNumberRangeOverride(raw: unknown): [number, number] | null {
  if (raw === undefined || raw === null) return null;
  if (Array.isArray(raw) && raw.length >= 2) {
    const a = Number(raw[0]);
    const b = Number(raw[1]);
    if (Number.isFinite(a) && Number.isFinite(b)) return [a, b];
  }
  if (typeof raw === 'number' && Number.isFinite(raw)) {
    return [raw, raw];
  }
  if (typeof raw === 'string') {
    const parts = raw
      .trim()
      .split(/[\s,]+/)
      .filter(Boolean);
    if (parts.length >= 2) {
      const a = Number(parts[0]);
      const b = Number(parts[1]);
      if (Number.isFinite(a) && Number.isFinite(b)) return [a, b];
    } else if (parts.length === 1) {
      const a = Number(parts[0]);
      if (Number.isFinite(a)) return [a, a];
    }
  }
  return null;
}

function parseUDim2Override(
  raw: unknown,
): { xs: number; xo: number; ys: number; yo: number } | null {
  if (raw === undefined || raw === null) return null;
  if (typeof raw === 'object' && !Array.isArray(raw)) {
    const o = raw as Record<string, unknown>;
    const xs = Number(o.xs ?? o.XS ?? 0);
    const xo = Number(o.xo ?? o.XO ?? 0);
    const ys = Number(o.ys ?? o.YS ?? 0);
    const yo = Number(o.yo ?? o.YO ?? 0);
    if ([xs, xo, ys, yo].every(Number.isFinite)) return { xs, xo, ys, yo };
  }
  if (Array.isArray(raw) && raw.length === 4) {
    const nums = raw.map(Number);
    if (nums.every(Number.isFinite)) {
      return { xs: nums[0], xo: nums[1], ys: nums[2], yo: nums[3] };
    }
  }
  if (typeof raw === 'string') {
    const parts = raw
      .replace(/[{}]/g, ' ')
      .trim()
      .split(/[\s,]+/)
      .filter(Boolean);
    if (parts.length === 4) {
      const nums = parts.map(Number);
      if (nums.every(Number.isFinite)) {
        return { xs: nums[0], xo: nums[1], ys: nums[2], yo: nums[3] };
      }
    } else if (parts.length === 2) {
      const xo = Number(parts[0]);
      const yo = Number(parts[1]);
      if (Number.isFinite(xo) && Number.isFinite(yo)) {
        return { xs: 0, xo, ys: 0, yo };
      }
    }
  }
  return null;
}

function formatNumberRangeXml(fieldIndent: string, propName: string, range: [number, number]): string {
  return `${fieldIndent}<NumberRange name="${escapeXml(propName)}">${fmtFloat(range[0], 4)} ${fmtFloat(range[1], 4)} </NumberRange>`;
}

function parseUDimOverride(raw: unknown): { s: number; o: number } | null {
  if (raw === undefined || raw === null) return null;
  if (typeof raw === 'number' && Number.isFinite(raw)) {
    return { s: 0, o: Math.trunc(raw) };
  }
  if (typeof raw === 'object' && !Array.isArray(raw)) {
    const obj = raw as Record<string, unknown>;
    if ('s' in obj || 'o' in obj || 'S' in obj || 'O' in obj) {
      const s = Number(obj.s ?? obj.S ?? 0);
      const o = Number(obj.o ?? obj.O ?? 0);
      if (Number.isFinite(s) && Number.isFinite(o)) return { s, o: Math.trunc(o) };
    }
  }
  if (Array.isArray(raw) && raw.length === 2) {
    const s = Number(raw[0]);
    const o = Number(raw[1]);
    if (Number.isFinite(s) && Number.isFinite(o)) return { s, o: Math.trunc(o) };
  }
  if (typeof raw === 'string') {
    const parts = raw
      .replace(/[{}]/g, ' ')
      .trim()
      .split(/[\s,]+/)
      .filter(Boolean);
    if (parts.length === 2) {
      const s = Number(parts[0]);
      const o = Number(parts[1]);
      if (Number.isFinite(s) && Number.isFinite(o)) return { s, o: Math.trunc(o) };
    }
  }
  return null;
}

function formatUDimXml(fieldIndent: string, propName: string, u: { s: number; o: number }): string {
  return `${fieldIndent}<UDim name="${escapeXml(propName)}"><S>${fmtFloat(u.s, 6)}</S><O>${Math.trunc(u.o)}</O></UDim>`;
}

function formatUDim2Xml(
  fieldIndent: string,
  propName: string,
  u: { xs: number; xo: number; ys: number; yo: number },
): string {
  return (
    `${fieldIndent}<UDim2 name="${escapeXml(propName)}">` +
    `<XS>${fmtFloat(u.xs, 6)}</XS><XO>${Math.trunc(u.xo)}</XO>` +
    `<YS>${fmtFloat(u.ys, 6)}</YS><YO>${Math.trunc(u.yo)}</YO>` +
    `</UDim2>`
  );
}

const B64_ALPHABET = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';

export function encodeBase64Bytes(bytes: Uint8Array): string {
  let out = '';
  for (let i = 0; i < bytes.length; i += 3) {
    const b0 = bytes[i];
    const has1 = i + 1 < bytes.length;
    const has2 = i + 2 < bytes.length;
    const b1 = has1 ? bytes[i + 1] : 0;
    const b2 = has2 ? bytes[i + 2] : 0;
    out += B64_ALPHABET[b0 >>> 2];
    out += B64_ALPHABET[((b0 & 3) << 4) | (b1 >>> 4)];
    out += has1 ? B64_ALPHABET[((b1 & 0x0f) << 2) | (b2 >>> 6)] : '=';
    out += has2 ? B64_ALPHABET[b2 & 0x3f] : '=';
  }
  return out;
}

export function encodeBase64Utf8(text: string): string {
  return encodeBase64Bytes(new TextEncoder().encode(text));
}

export function decodeBase64ToBytes(b64: string): Uint8Array | null {
  const cleaned = b64.replace(/\s+/g, '');
  if (!cleaned) return new Uint8Array(0);
  if (cleaned.length % 4 === 1) return null;
  const out: number[] = [];
  for (let i = 0; i < cleaned.length; i += 4) {
    const c0 = B64_ALPHABET.indexOf(cleaned[i]);
    const c1 = B64_ALPHABET.indexOf(cleaned[i + 1]);
    const ch2 = cleaned[i + 2];
    const ch3 = cleaned[i + 3];
    const c2 = ch2 === '=' || ch2 === undefined ? -1 : B64_ALPHABET.indexOf(ch2);
    const c3 = ch3 === '=' || ch3 === undefined ? -1 : B64_ALPHABET.indexOf(ch3);
    if (c0 < 0 || c1 < 0 || (ch2 !== '=' && ch2 !== undefined && c2 < 0) || (ch3 !== '=' && ch3 !== undefined && c3 < 0)) {
      return null;
    }
    out.push(((c0 << 2) | (c1 >>> 4)) & 0xff);
    if (c2 >= 0) {
      out.push((((c1 & 0x0f) << 4) | (c2 >>> 2)) & 0xff);
      if (c3 >= 0) {
        out.push((((c2 & 3) << 6) | c3) & 0xff);
      }
    }
  }
  return new Uint8Array(out);
}

export function encodeRbxlxTags(tags: readonly string[]): string {
  const clean = tags
    .map((t) => String(t).replace(/\0/g, '').trim())
    .filter((t) => t.length > 0);
  if (clean.length === 0) return '';
  return encodeBase64Utf8(clean.join('\0'));
}

export function decodeRbxlxTags(raw: string): string[] {
  const trimmed = raw.trim();
  if (!trimmed) return [];
  const bytes = decodeBase64ToBytes(trimmed);
  let decoded: string;
  if (bytes !== null) {
    decoded = new TextDecoder('utf-8', { fatal: false }).decode(bytes);
  } else {
    decoded = trimmed;
  }
  return decoded
    .split('\0')
    .map((t) => t.trim())
    .filter((t) => t.length > 0);
}

/**
 * Encodes a map of Roblox Instance Attributes into the binary format stored in
 * `<BinaryString name="AttributesSerialize">` (Base64-encoded).
 */
export function encodeRbxlxAttributes(attrs: Readonly<Record<string, unknown>>): string {
  const entries = Object.entries(attrs).filter(([, v]) => v !== undefined && v !== null);
  if (entries.length === 0) return '';
  const enc = new TextEncoder();
  const chunks: Uint8Array[] = [];
  const pushU32 = (n: number) => {
    const b = new Uint8Array(4);
    new DataView(b.buffer).setUint32(0, n >>> 0, true);
    chunks.push(b);
  };
  const pushU8 = (n: number) => chunks.push(new Uint8Array([n & 0xff]));
  const pushF64 = (n: number) => {
    const b = new Uint8Array(8);
    new DataView(b.buffer).setFloat64(0, n, true);
    chunks.push(b);
  };
  const pushF32s = (vals: number[]) => {
    const b = new Uint8Array(vals.length * 4);
    const dv = new DataView(b.buffer);
    for (let i = 0; i < vals.length; i++) dv.setFloat32(i * 4, vals[i], true);
    chunks.push(b);
  };

  let count = 0;
  const bodyChunks: Uint8Array[] = [];
  const swapOut = () => {
    const res = chunks.splice(0, chunks.length);
    bodyChunks.push(...res);
  };

  for (const [key, val] of entries) {
    const nameBytes = enc.encode(key);
    if (typeof val === 'string') {
      const valBytes = enc.encode(val);
      pushU32(nameBytes.length);
      chunks.push(nameBytes);
      pushU8(0x02);
      pushU32(valBytes.length);
      chunks.push(valBytes);
      swapOut();
      count++;
    } else if (typeof val === 'boolean') {
      pushU32(nameBytes.length);
      chunks.push(nameBytes);
      pushU8(0x03);
      pushU8(val ? 1 : 0);
      swapOut();
      count++;
    } else if (typeof val === 'number' && Number.isFinite(val)) {
      pushU32(nameBytes.length);
      chunks.push(nameBytes);
      pushU8(0x04);
      pushF64(val);
      swapOut();
      count++;
    } else if (Array.isArray(val) && val.length === 2 && val.every((x) => typeof x === 'number' && Number.isFinite(x))) {
      pushU32(nameBytes.length);
      chunks.push(nameBytes);
      pushU8(0x10); // Vector2
      pushF32s([val[0] as number, val[1] as number]);
      swapOut();
      count++;
    } else if (Array.isArray(val) && val.length === 3 && val.every((x) => typeof x === 'number' && Number.isFinite(x))) {
      pushU32(nameBytes.length);
      chunks.push(nameBytes);
      pushU8(0x11); // Vector3
      pushF32s([val[0] as number, val[1] as number, val[2] as number]);
      swapOut();
      count++;
    } else if (typeof val === 'object' && !Array.isArray(val)) {
      const o = val as Record<string, unknown>;
      if ('xs' in o && 'xo' in o && 'ys' in o && 'yo' in o) {
        const xs = Number(o.xs);
        const xo = Number(o.xo);
        const ys = Number(o.ys);
        const yo = Number(o.yo);
        if ([xs, xo, ys, yo].every(Number.isFinite)) {
          const b = new Uint8Array(16);
          const dv = new DataView(b.buffer);
          dv.setFloat32(0, xs, true);
          dv.setInt32(4, Math.trunc(xo), true);
          dv.setFloat32(8, ys, true);
          dv.setInt32(12, Math.trunc(yo), true);
          pushU32(nameBytes.length);
          chunks.push(nameBytes);
          pushU8(0x0a); // UDim2
          chunks.push(b);
          swapOut();
          count++;
        }
      } else if ('s' in o && 'o' in o) {
        const s = Number(o.s);
        const offVal = Number(o.o);
        if (Number.isFinite(s) && Number.isFinite(offVal)) {
          const b = new Uint8Array(8);
          const dv = new DataView(b.buffer);
          dv.setFloat32(0, s, true);
          dv.setInt32(4, Math.trunc(offVal), true);
          pushU32(nameBytes.length);
          chunks.push(nameBytes);
          pushU8(0x09); // UDim
          chunks.push(b);
          swapOut();
          count++;
        }
      } else if (('r' in o && 'g' in o && 'b' in o) || ('R' in o && 'G' in o && 'B' in o)) {
        const c = parseColorOverrideRgb(o);
        if (c) {
          pushU32(nameBytes.length);
          chunks.push(nameBytes);
          pushU8(0x0f); // Color3
          pushF32s([
            Math.max(0, Math.min(1, c.r / 255)),
            Math.max(0, Math.min(1, c.g / 255)),
            Math.max(0, Math.min(1, c.b / 255)),
          ]);
          swapOut();
          count++;
        }
      } else if ('min' in o && 'max' in o) {
        const mn = Number(o.min);
        const mx = Number(o.max);
        if (Number.isFinite(mn) && Number.isFinite(mx)) {
          pushU32(nameBytes.length);
          chunks.push(nameBytes);
          pushU8(0x1b); // NumberRange
          pushF32s([mn, mx]);
          swapOut();
          count++;
        }
      } else if ('brickColor' in o && Number.isFinite(Number(o.brickColor))) {
        pushU32(nameBytes.length);
        chunks.push(nameBytes);
        pushU8(0x0e); // BrickColor
        pushU32(Math.trunc(Number(o.brickColor)));
        swapOut();
        count++;
      } else if ('x' in o && 'y' in o && 'z' in o && ('rx' in o || 'ry' in o || 'rz' in o)) {
        const cf = parseCFrameOverride(o);
        if (cf) {
          const rot = eulerDegToRotationMatrix(cf.rx, cf.ry, cf.rz);
          pushU32(nameBytes.length);
          chunks.push(nameBytes);
          pushU8(0x12); // CFrame
          pushF32s([cf.x, cf.y, cf.z]);
          pushU8(0); // full 3x3 matrix
          pushF32s([rot.r00, rot.r01, rot.r02, rot.r10, rot.r11, rot.r12, rot.r20, rot.r21, rot.r22]);
          swapOut();
          count++;
        }
      } else if (typeof o.family === 'string' && 'weight' in o) {
        const famBytes = enc.encode(o.family);
        const weight = Number.isFinite(Number(o.weight)) ? Math.trunc(Number(o.weight)) : 400;
        const styleByte = String(o.style || '').toLowerCase() === 'italic' ? 1 : 0;
        const hdr = new Uint8Array(3);
        new DataView(hdr.buffer).setUint16(0, weight & 0xffff, true);
        hdr[2] = styleByte;
        pushU32(nameBytes.length);
        chunks.push(nameBytes);
        pushU8(0x1f); // Font
        chunks.push(hdr);
        pushU32(famBytes.length);
        chunks.push(famBytes);
        pushU32(0); // empty cachedFaceId
        swapOut();
        count++;
      }
    }
  }

  if (count === 0) return '';
  const header = new Uint8Array(4);
  new DataView(header.buffer).setUint32(0, count >>> 0, true);
  let total = header.length;
  for (const c of bodyChunks) total += c.length;
  const out = new Uint8Array(total);
  out.set(header, 0);
  let off = header.length;
  for (const c of bodyChunks) {
    out.set(c, off);
    off += c.length;
  }
  return encodeBase64Bytes(out);
}

/**
 * Decodes Roblox `<BinaryString name="AttributesSerialize">` (Base64) into a
 * plain key/value object. Safely stops on unknown or truncated attribute types.
 */
export function decodeRbxlxAttributes(raw: string): Record<string, unknown> {
  const result: Record<string, unknown> = {};
  const bytes = decodeBase64ToBytes(raw.trim());
  if (!bytes || bytes.length < 4) return result;
  const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const dec = new TextDecoder('utf-8', { fatal: false });
  const count = dv.getUint32(0, true);
  let off = 4;

  for (let i = 0; i < count && off + 5 <= bytes.length; i++) {
    const nameLen = dv.getUint32(off, true);
    off += 4;
    if (off + nameLen + 1 > bytes.length) break;
    const name = dec.decode(bytes.subarray(off, off + nameLen));
    off += nameLen;
    const typeId = bytes[off++];

    if (typeId === 0x02) {
      if (off + 4 > bytes.length) break;
      const vLen = dv.getUint32(off, true);
      off += 4;
      if (off + vLen > bytes.length) break;
      result[name] = dec.decode(bytes.subarray(off, off + vLen));
      off += vLen;
    } else if (typeId === 0x03) {
      if (off + 1 > bytes.length) break;
      result[name] = bytes[off++] !== 0;
    } else if (typeId === 0x04) {
      if (off + 8 > bytes.length) break;
      result[name] = dv.getFloat64(off, true);
      off += 8;
    } else if (typeId === 0x09) {
      if (off + 8 > bytes.length) break;
      result[name] = { s: dv.getFloat32(off, true), o: dv.getInt32(off + 4, true) };
      off += 8;
    } else if (typeId === 0x0a) {
      if (off + 16 > bytes.length) break;
      result[name] = {
        xs: dv.getFloat32(off, true),
        xo: dv.getInt32(off + 4, true),
        ys: dv.getFloat32(off + 8, true),
        yo: dv.getInt32(off + 12, true),
      };
      off += 16;
    } else if (typeId === 0x0e) {
      if (off + 4 > bytes.length) break;
      result[name] = dv.getUint32(off, true);
      off += 4;
    } else if (typeId === 0x0f) {
      if (off + 12 > bytes.length) break;
      const r = Math.max(0, Math.min(255, Math.round(dv.getFloat32(off, true) * 255)));
      const g = Math.max(0, Math.min(255, Math.round(dv.getFloat32(off + 4, true) * 255)));
      const b = Math.max(0, Math.min(255, Math.round(dv.getFloat32(off + 8, true) * 255)));
      result[name] = rgbToHexString(r, g, b);
      off += 12;
    } else if (typeId === 0x10) {
      if (off + 8 > bytes.length) break;
      result[name] = [dv.getFloat32(off, true), dv.getFloat32(off + 4, true)];
      off += 8;
    } else if (typeId === 0x11) {
      if (off + 12 > bytes.length) break;
      result[name] = [
        dv.getFloat32(off, true),
        dv.getFloat32(off + 4, true),
        dv.getFloat32(off + 8, true),
      ];
      off += 12;
    } else if (typeId === 0x12) {
      if (off + 13 > bytes.length) break;
      const x = dv.getFloat32(off, true);
      const y = dv.getFloat32(off + 4, true);
      const z = dv.getFloat32(off + 8, true);
      const orientId = bytes[off + 12];
      off += 13;
      if (orientId === 0) {
        if (off + 36 > bytes.length) break;
        const euler = rotationMatrixToEulerDeg({
          r00: dv.getFloat32(off, true),
          r01: dv.getFloat32(off + 4, true),
          r02: dv.getFloat32(off + 8, true),
          r10: dv.getFloat32(off + 12, true),
          r11: dv.getFloat32(off + 16, true),
          r12: dv.getFloat32(off + 20, true),
          r20: dv.getFloat32(off + 24, true),
          r21: dv.getFloat32(off + 28, true),
          r22: dv.getFloat32(off + 32, true),
        });
        off += 36;
        result[name] = { x, y, z, rx: euler.rx, ry: euler.ry, rz: euler.rz };
      } else {
        result[name] = { x, y, z, rx: 0, ry: 0, rz: 0 };
      }
    } else if (typeId === 0x1b) {
      if (off + 8 > bytes.length) break;
      result[name] = [dv.getFloat32(off, true), dv.getFloat32(off + 4, true)];
      off += 8;
    } else if (typeId === 0x1f) {
      if (off + 7 > bytes.length) break;
      const weight = dv.getUint16(off, true);
      const style = bytes[off + 2] === 1 ? 'Italic' : 'Normal';
      off += 3;
      const famLen = dv.getUint32(off, true);
      off += 4;
      if (off + famLen + 4 > bytes.length) break;
      const family = dec.decode(bytes.subarray(off, off + famLen));
      off += famLen;
      const cacheLen = dv.getUint32(off, true);
      off += 4;
      if (off + cacheLen > bytes.length) break;
      off += cacheLen;
      result[name] = { family, weight, style };
    } else {
      break;
    }
  }
  return result;
}

function formatNumberSequenceXml(
  fieldIndent: string,
  propName: string,
  raw: unknown,
): string | null {
  if (typeof raw === 'number' && Number.isFinite(raw)) {
    const s = fmtFloat(raw, 4);
    return `${fieldIndent}<NumberSequence name="${escapeXml(propName)}">0 ${s} 0 1 ${s} 0 </NumberSequence>`;
  }
  if (Array.isArray(raw) && raw.length > 0) {
    const parts: string[] = [];
    for (const kp of raw) {
      if (kp && typeof kp === 'object') {
        const o = kp as Record<string, unknown>;
        const t = Number(o.time ?? 0);
        const v = Number(o.value ?? 0);
        const e = Number(o.envelope ?? 0);
        if (Number.isFinite(t) && Number.isFinite(v) && Number.isFinite(e)) {
          parts.push(`${fmtFloat(t, 4)} ${fmtFloat(v, 4)} ${fmtFloat(e, 4)}`);
        }
      }
    }
    if (parts.length > 0) {
      return `${fieldIndent}<NumberSequence name="${escapeXml(propName)}">${parts.join(' ')} </NumberSequence>`;
    }
  }
  return null;
}

function formatColorSequenceXml(
  fieldIndent: string,
  propName: string,
  raw: unknown,
): string | null {
  const single = parseColorOverrideRgb(raw);
  if (single) {
    const r = fmtFloat(Math.max(0, Math.min(1, single.r / 255)), 6);
    const g = fmtFloat(Math.max(0, Math.min(1, single.g / 255)), 6);
    const b = fmtFloat(Math.max(0, Math.min(1, single.b / 255)), 6);
    return `${fieldIndent}<ColorSequence name="${escapeXml(propName)}">0 ${r} ${g} ${b} 0 1 ${r} ${g} ${b} 0 </ColorSequence>`;
  }
  if (Array.isArray(raw) && raw.length > 0) {
    const parts: string[] = [];
    for (const kp of raw) {
      if (kp && typeof kp === 'object') {
        const o = kp as Record<string, unknown>;
        const t = Number(o.time ?? 0);
        const c = parseColorOverrideRgb(o.color);
        const e = Number(o.envelope ?? 0);
        if (c && Number.isFinite(t) && Number.isFinite(e)) {
          const r = fmtFloat(Math.max(0, Math.min(1, c.r / 255)), 6);
          const g = fmtFloat(Math.max(0, Math.min(1, c.g / 255)), 6);
          const b = fmtFloat(Math.max(0, Math.min(1, c.b / 255)), 6);
          parts.push(`${fmtFloat(t, 4)} ${r} ${g} ${b} ${fmtFloat(e, 4)}`);
        }
      }
    }
    if (parts.length > 0) {
      return `${fieldIndent}<ColorSequence name="${escapeXml(propName)}">${parts.join(' ')} </ColorSequence>`;
    }
  }
  return null;
}

function formatPhysicalPropertiesXml(
  fieldIndent: string,
  propName: string,
  pp: RbxlxPhysicalProperties,
): string {
  if (!pp.customPhysics) {
    return `${fieldIndent}<PhysicalProperties name="${escapeXml(propName)}"><CustomPhysics>false</CustomPhysics></PhysicalProperties>`;
  }
  const density = Number.isFinite(Number(pp.density)) ? Number(pp.density) : 0.7;
  const friction = Number.isFinite(Number(pp.friction)) ? Number(pp.friction) : 0.3;
  const elasticity = Number.isFinite(Number(pp.elasticity)) ? Number(pp.elasticity) : 0.5;
  const frictionWeight = Number.isFinite(Number(pp.frictionWeight)) ? Number(pp.frictionWeight) : 1;
  const elasticityWeight = Number.isFinite(Number(pp.elasticityWeight)) ? Number(pp.elasticityWeight) : 1;
  return (
    `${fieldIndent}<PhysicalProperties name="${escapeXml(propName)}">` +
    `<CustomPhysics>true</CustomPhysics>` +
    `<Density>${fmtFloat(density, 4)}</Density>` +
    `<Friction>${fmtFloat(friction, 4)}</Friction>` +
    `<Elasticity>${fmtFloat(elasticity, 4)}</Elasticity>` +
    `<FrictionWeight>${fmtFloat(frictionWeight, 4)}</FrictionWeight>` +
    `<ElasticityWeight>${fmtFloat(elasticityWeight, 4)}</ElasticityWeight>` +
    `</PhysicalProperties>`
  );
}

function formatCFrameXml(
  fieldIndent: string,
  propName: string,
  x: number,
  y: number,
  z: number,
  rx: number,
  ry: number,
  rz: number,
): string {
  const rot = eulerDegToRotationMatrix(rx, ry, rz);
  return (
    `${fieldIndent}<CoordinateFrame name="${escapeXml(propName)}">` +
    `<X>${fmtFloat(x, 4)}</X><Y>${fmtFloat(y, 4)}</Y><Z>${fmtFloat(z, 4)}</Z>` +
    `<R00>${fmtFloat(rot.r00)}</R00><R01>${fmtFloat(rot.r01)}</R01><R02>${fmtFloat(rot.r02)}</R02>` +
    `<R10>${fmtFloat(rot.r10)}</R10><R11>${fmtFloat(rot.r11)}</R11><R12>${fmtFloat(rot.r12)}</R12>` +
    `<R20>${fmtFloat(rot.r20)}</R20><R21>${fmtFloat(rot.r21)}</R21><R22>${fmtFloat(rot.r22)}</R22>` +
    `</CoordinateFrame>`
  );
}

function lookupScriptSource(
  id: number,
  scriptSources?: ScriptSourceMap | null,
): string | undefined {
  if (!scriptSources) return undefined;
  if (typeof (scriptSources as ReadonlyMap<number, string>).get === 'function') {
    return (scriptSources as ReadonlyMap<number, string>).get(id);
  }
  const rec = scriptSources as Record<string, string>;
  if (Object.prototype.hasOwnProperty.call(rec, String(id))) {
    return rec[String(id)];
  }
  return undefined;
}

function lookupPropOverride(
  id: number,
  propOverrides?: PropOverrideMap | null,
): Record<string, unknown> | undefined {
  if (!propOverrides) return undefined;
  if (typeof (propOverrides as ReadonlyMap<number, Record<string, unknown>>).get === 'function') {
    return (propOverrides as ReadonlyMap<number, Record<string, unknown>>).get(id);
  }
  const rec = propOverrides as Record<string, Record<string, unknown>>;
  if (Object.prototype.hasOwnProperty.call(rec, String(id))) {
    return rec[String(id)];
  }
  return undefined;
}

function isJointClass(className: string): boolean {
  return JOINT_CLASSES.has(className) || className.endsWith('Constraint');
}

function nodeReferent(node: RbxlxExplorerNode): string {
  if (node.parentId <= 0 && node.className === 'Workspace' && node.id <= 0) {
    return 'RBXWORKSPACE';
  }
  return `RBX${node.id}`;
}

/**
 * Serializes a Roblox Studio place state into a hierarchical Roblox XML (.rbxlx)
 * document preserving services, nested containers, parts, scripts, decals,
 * textures, and joint/constraint references.
 */
export function serializePlaceToRbxlx(
  st: RbxlxPlaceState | null | undefined,
  scriptSources?: ScriptSourceMap | null,
  propOverrides?: PropOverrideMap | null,
): string {
  const explorerList = Array.isArray(st?.explorer) ? st!.explorer : [];
  const partsList = Array.isArray(st?.parts) ? st!.parts : [];

  const nodeById = new Map<number, RbxlxExplorerNode>();
  const childrenByParent = new Map<number, RbxlxExplorerNode[]>();
  const partById = new Map<number, RbxlxPart>();
  const nodeByName = new Map<string, RbxlxExplorerNode>();

  for (const p of partsList) {
    partById.set(p.id, p);
  }

  const allNodes: RbxlxExplorerNode[] = [];
  for (const n of explorerList) {
    if (nodeById.has(n.id)) continue;
    nodeById.set(n.id, n);
    allNodes.push(n);
    if (n.name && !nodeByName.has(n.name)) {
      nodeByName.set(n.name, n);
    }
  }

  // Ensure a Workspace root exists if there are orphan parts or an empty place.
  let workspaceNode: RbxlxExplorerNode | undefined;
  for (const n of allNodes) {
    if (n.parentId <= 0 && n.className === 'Workspace') {
      workspaceNode = n;
      break;
    }
  }

  let nextSyntheticId = 1;
  for (const id of nodeById.keys()) {
    if (id >= nextSyntheticId) nextSyntheticId = id + 1;
  }
  for (const id of partById.keys()) {
    if (id >= nextSyntheticId) nextSyntheticId = id + 1;
  }

  if (!workspaceNode && (allNodes.length === 0 || partsList.some((p) => !nodeById.has(p.id)))) {
    workspaceNode = {
      id: 0,
      parentId: -1,
      name: 'Workspace',
      className: 'Workspace',
    };
    allNodes.unshift(workspaceNode);
    nodeById.set(workspaceNode.id, workspaceNode);
  }

  // Merge any parts that were not already represented in explorerList.
  for (const p of partsList) {
    if (nodeById.has(p.id)) continue;
    const targetParent =
      p.parentId !== undefined && nodeById.has(p.parentId)
        ? p.parentId
        : workspaceNode
          ? workspaceNode.id
          : 0;
    const partId = Number.isFinite(p.id) && p.id > 0 ? p.id : nextSyntheticId++;
    const syntheticNode: RbxlxExplorerNode = {
      id: partId,
      parentId: targetParent,
      name: p.name || 'Part',
      className: p.className || 'Part',
    };
    allNodes.push(syntheticNode);
    nodeById.set(partId, syntheticNode);
    partById.set(partId, p);
    if (syntheticNode.name && !nodeByName.has(syntheticNode.name)) {
      nodeByName.set(syntheticNode.name, syntheticNode);
    }
  }

  const roots: RbxlxExplorerNode[] = [];
  for (const n of allNodes) {
    if (n.parentId <= 0 || n.parentId === n.id || !nodeById.has(n.parentId)) {
      roots.push(n);
      continue;
    }
    let list = childrenByParent.get(n.parentId);
    if (!list) {
      list = [];
      childrenByParent.set(n.parentId, list);
    }
    list.push(n);
  }

  const resolvePartRef = (raw: unknown): { ref: string; label: string } | null => {
    if (raw === undefined || raw === null || raw === '') return null;
    if (typeof raw === 'number' && Number.isFinite(raw)) {
      const target = nodeById.get(raw);
      if (target) return { ref: nodeReferent(target), label: target.name || `RBX${raw}` };
      return { ref: `RBX${raw}`, label: `RBX${raw}` };
    }
    if (typeof raw === 'string') {
      const trimmed = raw.trim();
      if (!trimmed) return null;
      if (trimmed === 'RBXWORKSPACE' && workspaceNode) {
        return { ref: nodeReferent(workspaceNode), label: workspaceNode.name || 'Workspace' };
      }
      const rbxMatch = /^RBX(\d+)$/i.exec(trimmed);
      if (rbxMatch) {
        const refId = Number(rbxMatch[1]);
        const target = nodeById.get(refId);
        if (target) return { ref: nodeReferent(target), label: target.name || trimmed };
      }
      const asNum = Number(trimmed);
      if (Number.isFinite(asNum) && nodeById.has(asNum)) {
        const target = nodeById.get(asNum)!;
        return { ref: nodeReferent(target), label: target.name || trimmed };
      }
      const byName = nodeByName.get(trimmed);
      if (byName) {
        return { ref: nodeReferent(byName), label: byName.name };
      }
      return { ref: 'null', label: trimmed };
    }
    return null;
  };

  const visited = new Set<number>();

  const renderNode = (node: RbxlxExplorerNode, depth: number): string => {
    if (visited.has(node.id) || depth > MAX_RBXLX_DEPTH) return '';
    visited.add(node.id);

    const indent = '  '.repeat(depth);
    const propIndent = '  '.repeat(depth + 1);
    const fieldIndent = '  '.repeat(depth + 2);
    const cls = node.className || 'Instance';
    const ref = nodeReferent(node);
    const override = lookupPropOverride(node.id, propOverrides);
    const part = partById.get(node.id);

    const propLines: string[] = [];
    propLines.push(`${fieldIndent}<string name="Name">${escapeXml(node.name || cls)}</string>`);

    const archivableRaw =
      override?.Archivable ?? part?.archivable ?? node.Archivable ?? node.archivable;
    if (archivableRaw !== undefined) {
      propLines.push(
        `${fieldIndent}<bool name="Archivable">${Boolean(archivableRaw) ? 'true' : 'false'}</bool>`,
      );
    }

    const tagsRaw = override?.Tags ?? part?.tags ?? node.Tags ?? node.tags;
    if (Array.isArray(tagsRaw) && tagsRaw.length > 0) {
      const encodedTags = encodeRbxlxTags(tagsRaw.map(String));
      if (encodedTags) {
        propLines.push(`${fieldIndent}<BinaryString name="Tags">${encodedTags}</BinaryString>`);
      }
    }

    const attrsRaw = (override?.Attributes ?? part?.attributes ?? node.Attributes ?? node.attributes) as
      | Readonly<Record<string, unknown>>
      | undefined;
    if (attrsRaw && typeof attrsRaw === 'object' && !Array.isArray(attrsRaw)) {
      const encodedAttrs = encodeRbxlxAttributes(attrsRaw);
      if (encodedAttrs) {
        propLines.push(
          `${fieldIndent}<BinaryString name="AttributesSerialize">${encodedAttrs}</BinaryString>`,
        );
      }
    }

    if (part || PART_CLASSES.has(cls)) {
      const anchored =
        override?.Anchored !== undefined ? Boolean(override.Anchored) : Boolean(part?.anchored);
      const canCollide =
        override?.CanCollide !== undefined
          ? Boolean(override.CanCollide)
          : part?.canCollide !== undefined
            ? Boolean(part.canCollide)
            : true;
      const canTouch =
        override?.CanTouch !== undefined
          ? Boolean(override.CanTouch)
          : part?.canTouch !== undefined
            ? Boolean(part.canTouch)
            : true;
      const canQuery =
        override?.CanQuery !== undefined
          ? Boolean(override.CanQuery)
          : part?.canQuery !== undefined
            ? Boolean(part.canQuery)
            : true;
      const castShadow =
        override?.CastShadow !== undefined
          ? Boolean(override.CastShadow)
          : part?.castShadow !== undefined
            ? Boolean(part.castShadow)
            : true;
      const locked =
        override?.Locked !== undefined
          ? Boolean(override.Locked)
          : part?.locked !== undefined
            ? Boolean(part.locked)
            : Boolean(node.Locked ?? node.locked ?? false);
      const massless =
        override?.Massless !== undefined
          ? Boolean(override.Massless)
          : part?.massless !== undefined
            ? Boolean(part.massless)
            : false;
      const transparencyRaw =
        override?.Transparency ?? part?.transparency ?? node.Transparency ?? node.transparency ?? 0;
      const transparency = Number.isFinite(Number(transparencyRaw))
        ? Math.max(0, Math.min(1, Number(transparencyRaw)))
        : 0;
      const reflectanceRaw = override?.Reflectance ?? part?.reflectance ?? 0;
      const reflectance = Number.isFinite(Number(reflectanceRaw))
        ? Math.max(0, Math.min(1, Number(reflectanceRaw)))
        : 0;
      const materialToken = resolveMaterialToken(override?.Material ?? part?.material ?? 'Plastic');
      const colorOverride = parseColorOverrideRgb(override?.Color ?? override?.Color3);
      const color3u8 = colorOverride
        ? rgbToColor3uint8(colorOverride.r, colorOverride.g, colorOverride.b)
        : rgbToColor3uint8(part?.r, part?.g, part?.b);
      const collisionGroupRaw = override?.CollisionGroup ?? part?.collisionGroup;
      const collisionGroup =
        typeof collisionGroupRaw === 'string' && collisionGroupRaw.trim()
          ? collisionGroupRaw.trim()
          : undefined;
      const shapeRaw = override?.Shape ?? override?.shape ?? part?.shape;

      const sizeOverride = parseVec3Override(override?.Size ?? override?.size);
      const posOverride = parseVec3Override(override?.Position ?? override?.position);
      const rotOverride = parseVec3Override(override?.Orientation ?? override?.orientation);
      const sx = sizeOverride ? sizeOverride.x : Number.isFinite(Number(part?.sx)) ? Number(part!.sx) : 4;
      const sy = sizeOverride ? sizeOverride.y : Number.isFinite(Number(part?.sy)) ? Number(part!.sy) : 1;
      const sz = sizeOverride ? sizeOverride.z : Number.isFinite(Number(part?.sz)) ? Number(part!.sz) : 2;
      const x = posOverride ? posOverride.x : Number.isFinite(Number(part?.x)) ? Number(part!.x) : 0;
      const y = posOverride ? posOverride.y : Number.isFinite(Number(part?.y)) ? Number(part!.y) : 0;
      const z = posOverride ? posOverride.z : Number.isFinite(Number(part?.z)) ? Number(part!.z) : 0;
      const rx = rotOverride ? rotOverride.x : (part?.rx ?? 0);
      const ry = rotOverride ? rotOverride.y : (part?.ry ?? 0);
      const rz = rotOverride ? rotOverride.z : (part?.rz ?? 0);

      propLines.push(`${fieldIndent}<bool name="Anchored">${anchored ? 'true' : 'false'}</bool>`);
      propLines.push(
        `${fieldIndent}<bool name="CanCollide">${canCollide ? 'true' : 'false'}</bool>`,
      );
      propLines.push(`${fieldIndent}<bool name="CanTouch">${canTouch ? 'true' : 'false'}</bool>`);
      propLines.push(`${fieldIndent}<bool name="CanQuery">${canQuery ? 'true' : 'false'}</bool>`);
      propLines.push(
        `${fieldIndent}<bool name="CastShadow">${castShadow ? 'true' : 'false'}</bool>`,
      );
      propLines.push(`${fieldIndent}<bool name="Locked">${locked ? 'true' : 'false'}</bool>`);
      propLines.push(`${fieldIndent}<bool name="Massless">${massless ? 'true' : 'false'}</bool>`);
      propLines.push(
        `${fieldIndent}<float name="Reflectance">${fmtFloat(reflectance, 4)}</float>`,
      );
      propLines.push(
        `${fieldIndent}<float name="Transparency">${fmtFloat(transparency, 4)}</float>`,
      );
      propLines.push(`${fieldIndent}<token name="Material">${materialToken}</token>`);
      const matVariant =
        override?.MaterialVariant ?? part?.materialVariant ?? node.properties?.MaterialVariant;
      if (typeof matVariant === 'string' && matVariant.trim()) {
        propLines.push(
          `${fieldIndent}<string name="MaterialVariant">${escapeXml(matVariant.trim())}</string>`,
        );
      }
      if (cls === 'Part' || shapeRaw !== undefined) {
        propLines.push(
          `${fieldIndent}<token name="shape">${resolvePartTypeToken(shapeRaw ?? 'Block')}</token>`,
        );
      }
      if (collisionGroup) {
        propLines.push(
          `${fieldIndent}<string name="CollisionGroup">${escapeXml(collisionGroup)}</string>`,
        );
      }
      if (cls === 'MeshPart') {
        const merged = { ...(node.properties || {}), ...(override || {}) };
        const meshIdRaw = merged.MeshId;
        const texIdRaw = merged.TextureID ?? merged.TextureId;
        if (typeof meshIdRaw === 'string') {
          propLines.push(formatContentXml(fieldIndent, 'MeshId', meshIdRaw));
        }
        if (typeof texIdRaw === 'string') {
          propLines.push(formatContentXml(fieldIndent, 'TextureID', texIdRaw));
        }
        if (merged.CollisionFidelity !== undefined) {
          const cfTok = resolveEnumToken(
            merged.CollisionFidelity,
            COLLISION_FIDELITY_TOKENS,
            COLLISION_FIDELITY_TOKENS.Default,
          );
          propLines.push(`${fieldIndent}<token name="CollisionFidelity">${cfTok}</token>`);
        }
        if (merged.RenderFidelity !== undefined) {
          const rfTok = resolveEnumToken(
            merged.RenderFidelity,
            RENDER_FIDELITY_TOKENS,
            RENDER_FIDELITY_TOKENS.Automatic,
          );
          propLines.push(`${fieldIndent}<token name="RenderFidelity">${rfTok}</token>`);
        }
        if (merged.DoubleSided !== undefined) {
          propLines.push(
            `${fieldIndent}<bool name="DoubleSided">${Boolean(merged.DoubleSided) ? 'true' : 'false'}</bool>`,
          );
        }
        const initSz = parseVec3Override(merged.InitialSize);
        if (initSz) propLines.push(formatVector3Xml(fieldIndent, 'InitialSize', initSz));
        for (const ssKey of ['PhysicalConfigData', 'PhysicsData'] as const) {
          if (typeof merged[ssKey] === 'string' && (merged[ssKey] as string).trim()) {
            propLines.push(
              `${fieldIndent}<SharedString name="${ssKey}">${escapeXml((merged[ssKey] as string).trim())}</SharedString>`,
            );
          }
        }
      } else if (
        cls === 'UnionOperation' ||
        cls === 'NegateOperation' ||
        cls === 'IntersectOperation' ||
        cls === 'PartOperation'
      ) {
        const merged = { ...(node.properties || {}), ...(override || {}) };
        if (merged.CollisionFidelity !== undefined) {
          const cfTok = resolveEnumToken(
            merged.CollisionFidelity,
            COLLISION_FIDELITY_TOKENS,
            COLLISION_FIDELITY_TOKENS.Default,
          );
          propLines.push(`${fieldIndent}<token name="CollisionFidelity">${cfTok}</token>`);
        }
        if (merged.RenderFidelity !== undefined) {
          const rfTok = resolveEnumToken(
            merged.RenderFidelity,
            RENDER_FIDELITY_TOKENS,
            RENDER_FIDELITY_TOKENS.Automatic,
          );
          propLines.push(`${fieldIndent}<token name="RenderFidelity">${rfTok}</token>`);
        }
        if (merged.UsePartColor !== undefined) {
          propLines.push(
            `${fieldIndent}<bool name="UsePartColor">${Boolean(merged.UsePartColor) ? 'true' : 'false'}</bool>`,
          );
        }
        if (merged.SmoothingAngle !== undefined && Number.isFinite(Number(merged.SmoothingAngle))) {
          propLines.push(
            `${fieldIndent}<float name="SmoothingAngle">${fmtFloat(Number(merged.SmoothingAngle), 4)}</float>`,
          );
        }
        for (const ssKey of ['PhysicalConfigData', 'PhysicsData', 'MeshData2', 'ChildData2'] as const) {
          if (typeof merged[ssKey] === 'string' && (merged[ssKey] as string).trim()) {
            propLines.push(
              `${fieldIndent}<SharedString name="${ssKey}">${escapeXml((merged[ssKey] as string).trim())}</SharedString>`,
            );
          }
        }
      } else if (cls === 'SpawnLocation') {
        const merged = { ...(node.properties || {}), ...(override || {}) };
        if (merged.AllowTeamChangeOnTouch !== undefined) {
          propLines.push(
            `${fieldIndent}<bool name="AllowTeamChangeOnTouch">${Boolean(merged.AllowTeamChangeOnTouch) ? 'true' : 'false'}</bool>`,
          );
        }
        if (merged.Neutral !== undefined) {
          propLines.push(
            `${fieldIndent}<bool name="Neutral">${Boolean(merged.Neutral) ? 'true' : 'false'}</bool>`,
          );
        }
        if (merged.Enabled !== undefined) {
          propLines.push(
            `${fieldIndent}<bool name="Enabled">${Boolean(merged.Enabled) ? 'true' : 'false'}</bool>`,
          );
        }
        if (merged.Duration !== undefined && Number.isFinite(Number(merged.Duration))) {
          propLines.push(
            `${fieldIndent}<int name="Duration">${Math.trunc(Number(merged.Duration))}</int>`,
          );
        }
        if (merged.TeamColor !== undefined && Number.isFinite(Number(merged.TeamColor))) {
          propLines.push(
            `${fieldIndent}<int name="TeamColor">${Math.trunc(Number(merged.TeamColor))}</int>`,
          );
        }
      } else if (cls === 'Seat' || cls === 'VehicleSeat') {
        const merged = { ...(node.properties || {}), ...(override || {}) };
        const seatDisabled = merged.Disabled ?? node.Disabled ?? node.disabled;
        if (seatDisabled !== undefined) {
          propLines.push(
            `${fieldIndent}<bool name="Disabled">${Boolean(seatDisabled) ? 'true' : 'false'}</bool>`,
          );
        }
        if (cls === 'VehicleSeat') {
          for (const fKey of ['MaxSpeed', 'Torque', 'TurnSpeed'] as const) {
            if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
              propLines.push(
                `${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`,
              );
            }
          }
          if (merged.HeadsUpDisplay !== undefined) {
            propLines.push(
              `${fieldIndent}<bool name="HeadsUpDisplay">${Boolean(merged.HeadsUpDisplay) ? 'true' : 'false'}</bool>`,
            );
          }
        }
      }
      const rootPrio = override?.RootPriority ?? node.properties?.RootPriority;
      if (rootPrio !== undefined && Number.isFinite(Number(rootPrio))) {
        propLines.push(`${fieldIndent}<int name="RootPriority">${Math.trunc(Number(rootPrio))}</int>`);
      }
      for (const vKey of ['AssemblyLinearVelocity', 'AssemblyAngularVelocity'] as const) {
        const v = parseVec3Override(override?.[vKey] ?? node.properties?.[vKey]);
        if (v) propLines.push(formatVector3Xml(fieldIndent, vKey, v));
      }
      propLines.push(`${fieldIndent}<Color3uint8 name="Color3uint8">${color3u8}</Color3uint8>`);
      const cppRaw = (override?.CustomPhysicalProperties ??
        part?.customPhysicalProperties ??
        node.properties?.CustomPhysicalProperties) as RbxlxPhysicalProperties | undefined;
      if (cppRaw && typeof cppRaw === 'object' && 'customPhysics' in cppRaw) {
        propLines.push(formatPhysicalPropertiesXml(fieldIndent, 'CustomPhysicalProperties', cppRaw));
      }
      const pivotOff = parseCFrameOverride(override?.PivotOffset ?? node.properties?.PivotOffset);
      if (pivotOff) {
        propLines.push(
          formatCFrameXml(
            fieldIndent,
            'PivotOffset',
            pivotOff.x,
            pivotOff.y,
            pivotOff.z,
            pivotOff.rx,
            pivotOff.ry,
            pivotOff.rz,
          ),
        );
      }
      for (const sKey of [
        'TopSurface',
        'BottomSurface',
        'FrontSurface',
        'BackSurface',
        'LeftSurface',
        'RightSurface',
      ] as const) {
        const partSurf =
          sKey === 'TopSurface'
            ? part?.topSurface
            : sKey === 'BottomSurface'
              ? part?.bottomSurface
              : undefined;
        const sVal = override?.[sKey] ?? partSurf ?? node.properties?.[sKey];
        if (sVal !== undefined) {
          const sTok = resolveEnumToken(sVal, SURFACE_TYPE_TOKENS, SURFACE_TYPE_TOKENS.Smooth);
          propLines.push(`${fieldIndent}<token name="${sKey}">${sTok}</token>`);
        }
      }
      propLines.push(formatVector3Xml(fieldIndent, 'size', { x: sx, y: sy, z: sz }));
      propLines.push(formatCFrameXml(fieldIndent, 'CFrame', x, y, z, rx, ry, rz));
    } else if (SCRIPT_CLASSES.has(cls)) {
      const source =
        lookupScriptSource(node.id, scriptSources) ??
        (typeof override?.Source === 'string' ? override.Source : undefined) ??
        node.Source ??
        node.source ??
        '';
      propLines.push(`${fieldIndent}<ProtectedString name="Source">${wrapCdata(source)}</ProtectedString>`);
      if (cls !== 'ModuleScript') {
        const disabled =
          override?.Disabled !== undefined
            ? Boolean(override.Disabled)
            : Boolean(node.Disabled ?? node.disabled ?? false);
        propLines.push(`${fieldIndent}<bool name="Disabled">${disabled ? 'true' : 'false'}</bool>`);
      }
      if (cls === 'Script') {
        const rcRaw =
          override?.RunContext ??
          node.RunContext ??
          node.runContext ??
          node.properties?.RunContext;
        if (rcRaw !== undefined) {
          const rcToken = resolveEnumToken(rcRaw, RUN_CONTEXT_TOKENS, RUN_CONTEXT_TOKENS.Legacy);
          propLines.push(`${fieldIndent}<token name="RunContext">${rcToken}</token>`);
        }
      }
    } else if (cls === 'Decal' || cls === 'Texture') {
      const faceToken = resolveNormalIdToken(override?.Face ?? override?.face ?? node.Face ?? node.face);
      const rawTex = override?.Texture ?? override?.texture ?? node.Texture ?? node.texture ?? '';
      const texStr = typeof rawTex === 'string' ? rawTex.trim() : '';
      const transRaw =
        override?.Transparency ?? override?.transparency ?? node.Transparency ?? node.transparency ?? 0;
      const trans = Number.isFinite(Number(transRaw))
        ? Math.max(0, Math.min(1, Number(transRaw)))
        : 0;

      propLines.push(`${fieldIndent}<token name="Face">${faceToken}</token>`);
      propLines.push(formatContentXml(fieldIndent, 'Texture', texStr));
      propLines.push(`${fieldIndent}<float name="Transparency">${fmtFloat(trans, 4)}</float>`);
      const decalColor = parseColorOverrideRgb(override?.Color3 ?? node.properties?.Color3);
      if (decalColor) {
        propLines.push(formatColor3Xml(fieldIndent, 'Color3', decalColor));
      }
      if (cls === 'Texture') {
        const tileU = Number(override?.StudsPerTileU ?? node.StudsPerTileU ?? node.studsPerTileU ?? 2);
        const tileV = Number(override?.StudsPerTileV ?? node.StudsPerTileV ?? node.studsPerTileV ?? 2);
        propLines.push(
          `${fieldIndent}<float name="StudsPerTileU">${fmtFloat(Number.isFinite(tileU) && tileU > 0 ? tileU : 2, 4)}</float>`,
        );
        propLines.push(
          `${fieldIndent}<float name="StudsPerTileV">${fmtFloat(Number.isFinite(tileV) && tileV > 0 ? tileV : 2, 4)}</float>`,
        );
        const offURaw = override?.OffsetStudsU ?? node.OffsetStudsU ?? node.offsetStudsU;
        const offVRaw = override?.OffsetStudsV ?? node.OffsetStudsV ?? node.offsetStudsV;
        if (offURaw !== undefined && Number.isFinite(Number(offURaw))) {
          propLines.push(
            `${fieldIndent}<float name="OffsetStudsU">${fmtFloat(Number(offURaw), 4)}</float>`,
          );
        }
        if (offVRaw !== undefined && Number.isFinite(Number(offVRaw))) {
          propLines.push(
            `${fieldIndent}<float name="OffsetStudsV">${fmtFloat(Number(offVRaw), 4)}</float>`,
          );
        }
      }
    } else if (LIGHT_CLASSES.has(cls)) {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const lightColor = parseColorOverrideRgb(merged.Color);
      if (lightColor) {
        propLines.push(formatColor3Xml(fieldIndent, 'Color', lightColor));
      }
      if (merged.Brightness !== undefined && Number.isFinite(Number(merged.Brightness))) {
        propLines.push(
          `${fieldIndent}<float name="Brightness">${fmtFloat(Number(merged.Brightness), 4)}</float>`,
        );
      }
      if (merged.Range !== undefined && Number.isFinite(Number(merged.Range))) {
        propLines.push(
          `${fieldIndent}<float name="Range">${fmtFloat(Number(merged.Range), 4)}</float>`,
        );
      }
      if (merged.Enabled !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Enabled">${Boolean(merged.Enabled) ? 'true' : 'false'}</bool>`);
      }
      if (merged.Shadows !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Shadows">${Boolean(merged.Shadows) ? 'true' : 'false'}</bool>`);
      }
      if (cls === 'SpotLight' || cls === 'SurfaceLight') {
        if (merged.Angle !== undefined && Number.isFinite(Number(merged.Angle))) {
          propLines.push(
            `${fieldIndent}<float name="Angle">${fmtFloat(Number(merged.Angle), 4)}</float>`,
          );
        }
        if (merged.Face !== undefined || node.Face !== undefined || node.face !== undefined) {
          const faceToken = resolveNormalIdToken(merged.Face ?? node.Face ?? node.face);
          propLines.push(`${fieldIndent}<token name="Face">${faceToken}</token>`);
        }
      }
    } else if (cls === 'Sound') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const rawSoundId = merged.SoundId ?? node.SoundId ?? node.soundId;
      if (rawSoundId !== undefined) {
        propLines.push(
          formatContentXml(fieldIndent, 'SoundId', typeof rawSoundId === 'string' ? rawSoundId : ''),
        );
      }
      if (merged.Volume !== undefined && Number.isFinite(Number(merged.Volume))) {
        propLines.push(
          `${fieldIndent}<float name="Volume">${fmtFloat(Number(merged.Volume), 4)}</float>`,
        );
      }
      if (merged.PlaybackSpeed !== undefined && Number.isFinite(Number(merged.PlaybackSpeed))) {
        propLines.push(
          `${fieldIndent}<float name="PlaybackSpeed">${fmtFloat(Number(merged.PlaybackSpeed), 4)}</float>`,
        );
      }
      if (merged.Looped !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Looped">${Boolean(merged.Looped) ? 'true' : 'false'}</bool>`);
      }
      if (merged.Playing !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Playing">${Boolean(merged.Playing) ? 'true' : 'false'}</bool>`);
      }
      if (merged.RollOffMode !== undefined) {
        const rmToken = resolveEnumToken(
          merged.RollOffMode,
          ROLL_OFF_MODE_TOKENS,
          ROLL_OFF_MODE_TOKENS.Inverse,
        );
        propLines.push(`${fieldIndent}<token name="RollOffMode">${rmToken}</token>`);
      }
      if (merged.RollOffMaxDistance !== undefined && Number.isFinite(Number(merged.RollOffMaxDistance))) {
        propLines.push(
          `${fieldIndent}<float name="RollOffMaxDistance">${fmtFloat(Number(merged.RollOffMaxDistance), 4)}</float>`,
        );
      }
      if (merged.RollOffMinDistance !== undefined && Number.isFinite(Number(merged.RollOffMinDistance))) {
        propLines.push(
          `${fieldIndent}<float name="RollOffMinDistance">${fmtFloat(Number(merged.RollOffMinDistance), 4)}</float>`,
        );
      }
    } else if (cls === 'SoundGroup') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.Volume !== undefined && Number.isFinite(Number(merged.Volume))) {
        propLines.push(
          `${fieldIndent}<float name="Volume">${fmtFloat(Number(merged.Volume), 4)}</float>`,
        );
      }
    } else if (cls === 'AudioEmitter' || cls === 'AudioListener') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (typeof merged.AudioInteractionGroup === 'string') {
        propLines.push(
          `${fieldIndent}<string name="AudioInteractionGroup">${escapeXml(merged.AudioInteractionGroup)}</string>`,
        );
      }
    } else if (cls === 'AudioPlayer') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const assetId = merged.Asset ?? merged.AssetId;
      if (typeof assetId === 'string') {
        propLines.push(formatContentXml(fieldIndent, 'Asset', assetId));
      }
      for (const fKey of ['Volume', 'PlaybackSpeed'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      for (const bKey of ['Looping', 'AutoLoad'] as const) {
        if (merged[bKey] !== undefined) {
          propLines.push(`${fieldIndent}<bool name="${bKey}">${Boolean(merged[bKey]) ? 'true' : 'false'}</bool>`);
        }
      }
    } else if (
      cls === 'AudioFader' ||
      cls === 'AudioEqualizer' ||
      cls === 'AudioCompressor' ||
      cls === 'AudioReverb' ||
      cls === 'AudioChorus' ||
      cls === 'AudioDistortion' ||
      cls === 'AudioEcho' ||
      cls === 'AudioFlanger' ||
      cls === 'AudioPitchShifter'
    ) {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.Bypass !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Bypass">${Boolean(merged.Bypass) ? 'true' : 'false'}</bool>`);
      }
      for (const fKey of [
        'Volume',
        'LowGain',
        'MidGain',
        'HighGain',
        'Threshold',
        'Ratio',
        'Attack',
        'Release',
        'MakeupGain',
        'DecayTime',
        'Density',
        'Diffusion',
        'WetLevel',
        'DryLevel',
        'Depth',
        'Mix',
        'Rate',
        'Level',
        'DelayTime',
        'Feedback',
        'Pitch',
      ] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
    } else if (
      cls === 'ReverbSoundEffect' ||
      cls === 'EchoSoundEffect' ||
      cls === 'EqualizerSoundEffect' ||
      cls === 'CompressorSoundEffect' ||
      cls === 'DistortionSoundEffect' ||
      cls === 'PitchShiftSoundEffect'
    ) {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.Enabled !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Enabled">${Boolean(merged.Enabled) ? 'true' : 'false'}</bool>`);
      }
      if (merged.Priority !== undefined && Number.isFinite(Number(merged.Priority))) {
        propLines.push(`${fieldIndent}<int name="Priority">${Math.trunc(Number(merged.Priority))}</int>`);
      }
      for (const fKey of [
        'DecayTime',
        'Density',
        'Diffusion',
        'DryLevel',
        'WetLevel',
        'Delay',
        'Feedback',
        'HighGain',
        'LowGain',
        'MidGain',
        'Attack',
        'GainMakeup',
        'Ratio',
        'Release',
        'Threshold',
        'Level',
        'Octave',
      ] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
    } else if (cls === 'Wire') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const srcRef = resolvePartRef(merged.SourceInstance);
      const tgtRef = resolvePartRef(merged.TargetInstance);
      if (srcRef) propLines.push(`${fieldIndent}<Ref name="SourceInstance">${escapeXml(srcRef.ref)}</Ref>`);
      if (tgtRef) propLines.push(`${fieldIndent}<Ref name="TargetInstance">${escapeXml(tgtRef.ref)}</Ref>`);
      if (typeof merged.SourceName === 'string') {
        propLines.push(`${fieldIndent}<string name="SourceName">${escapeXml(merged.SourceName)}</string>`);
      }
      if (typeof merged.TargetName === 'string') {
        propLines.push(`${fieldIndent}<string name="TargetName">${escapeXml(merged.TargetName)}</string>`);
      }
    } else if (cls === 'StyleRule') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (typeof merged.Selector === 'string') {
        propLines.push(`${fieldIndent}<string name="Selector">${escapeXml(merged.Selector)}</string>`);
      }
      if (merged.Priority !== undefined && Number.isFinite(Number(merged.Priority))) {
        propLines.push(`${fieldIndent}<int name="Priority">${Math.trunc(Number(merged.Priority))}</int>`);
      }
    } else if (cls === 'StyleDerive' || cls === 'StyleLink') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const sheetRef = resolvePartRef(merged.StyleSheet);
      if (sheetRef) {
        propLines.push(`${fieldIndent}<Ref name="StyleSheet">${escapeXml(sheetRef.ref)}</Ref>`);
      }
      if (cls === 'StyleDerive' && merged.Priority !== undefined && Number.isFinite(Number(merged.Priority))) {
        propLines.push(`${fieldIndent}<int name="Priority">${Math.trunc(Number(merged.Priority))}</int>`);
      }
    } else if (cls === 'MaterialService') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.Use2022Materials !== undefined) {
        propLines.push(
          `${fieldIndent}<bool name="Use2022Materials">${Boolean(merged.Use2022Materials) ? 'true' : 'false'}</bool>`,
        );
      }
      for (const [k, v] of Object.entries(merged)) {
        if (k.endsWith('Name') && typeof v === 'string') {
          propLines.push(`${fieldIndent}<string name="${escapeXml(k)}">${escapeXml(v)}</string>`);
        }
      }
    } else if (cls === 'MaterialVariant') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.BaseMaterial !== undefined) {
        propLines.push(
          `${fieldIndent}<token name="BaseMaterial">${resolveMaterialToken(merged.BaseMaterial)}</token>`,
        );
      }
      for (const mKey of ['ColorMap', 'MetalnessMap', 'NormalMap', 'RoughnessMap'] as const) {
        if (typeof merged[mKey] === 'string') {
          propLines.push(formatContentXml(fieldIndent, mKey, merged[mKey] as string));
        }
      }
      if (merged.StudsPerTile !== undefined && Number.isFinite(Number(merged.StudsPerTile))) {
        propLines.push(
          `${fieldIndent}<float name="StudsPerTile">${fmtFloat(Number(merged.StudsPerTile), 4)}</float>`,
        );
      }
      if (merged.MaterialPattern !== undefined && Number.isFinite(Number(merged.MaterialPattern))) {
        propLines.push(
          `${fieldIndent}<token name="MaterialPattern">${Math.trunc(Number(merged.MaterialPattern))}</token>`,
        );
      }
      if (merged.AlphaMode !== undefined) {
        const am = resolveEnumToken(merged.AlphaMode, ALPHA_MODE_TOKENS, ALPHA_MODE_TOKENS.Opaque);
        propLines.push(`${fieldIndent}<token name="AlphaMode">${am}</token>`);
      }
      const cppRaw = merged.CustomPhysicalProperties as RbxlxPhysicalProperties | undefined;
      if (cppRaw && typeof cppRaw === 'object' && 'customPhysics' in cppRaw) {
        propLines.push(formatPhysicalPropertiesXml(fieldIndent, 'CustomPhysicalProperties', cppRaw));
      }
    } else if (cls === 'Team') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.AutoAssignable !== undefined) {
        propLines.push(
          `${fieldIndent}<bool name="AutoAssignable">${Boolean(merged.AutoAssignable) ? 'true' : 'false'}</bool>`,
        );
      }
      if (merged.TeamColor !== undefined && Number.isFinite(Number(merged.TeamColor))) {
        propLines.push(`${fieldIndent}<int name="TeamColor">${Math.trunc(Number(merged.TeamColor))}</int>`);
      }
    } else if (cls === 'Shirt' || cls === 'Pants' || cls === 'ShirtGraphic') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const cKey = cls === 'Shirt' ? 'ShirtTemplate' : cls === 'Pants' ? 'PantsTemplate' : 'Graphic';
      if (typeof merged[cKey] === 'string') {
        propLines.push(formatContentXml(fieldIndent, cKey, merged[cKey] as string));
      }
    } else if (cls === 'CharacterMesh') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const iKey of ['MeshId', 'BaseTextureId', 'OverlayTextureId'] as const) {
        if (merged[iKey] !== undefined && Number.isFinite(Number(merged[iKey]))) {
          propLines.push(`${fieldIndent}<int64 name="${iKey}">${Math.trunc(Number(merged[iKey]))}</int64>`);
        }
      }
      if (merged.BodyPart !== undefined && Number.isFinite(Number(merged.BodyPart))) {
        propLines.push(`${fieldIndent}<token name="BodyPart">${Math.trunc(Number(merged.BodyPart))}</token>`);
      }
    } else if (cls === 'Lighting') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const cKey of ['Ambient', 'OutdoorAmbient', 'FogColor', 'ColorShift_Bottom', 'ColorShift_Top'] as const) {
        const cRgb = parseColorOverrideRgb(merged[cKey]);
        if (cRgb) propLines.push(formatColor3Xml(fieldIndent, cKey, cRgb));
      }
      for (const fKey of [
        'Brightness',
        'ClockTime',
        'ShadowSoftness',
        'FogStart',
        'FogEnd',
        'ExposureCompensation',
        'GeographicLatitude',
        'EnvironmentDiffuseScale',
        'EnvironmentSpecularScale',
      ] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(
            `${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`,
          );
        }
      }
      if (merged.GlobalShadows !== undefined) {
        propLines.push(
          `${fieldIndent}<bool name="GlobalShadows">${Boolean(merged.GlobalShadows) ? 'true' : 'false'}</bool>`,
        );
      }
      if (merged.Technology !== undefined) {
        const techToken = resolveEnumToken(
          merged.Technology,
          LIGHTING_TECHNOLOGY_TOKENS,
          LIGHTING_TECHNOLOGY_TOKENS.ShadowMap,
        );
        propLines.push(`${fieldIndent}<token name="Technology">${techToken}</token>`);
      }
      if (merged.LightingStyle !== undefined) {
        const lsToken = resolveEnumToken(
          merged.LightingStyle,
          LIGHTING_STYLE_TOKENS,
          LIGHTING_STYLE_TOKENS.Realistic,
        );
        propLines.push(`${fieldIndent}<token name="LightingStyle">${lsToken}</token>`);
      }
      if (merged.PrioritizeLightingQuality !== undefined) {
        propLines.push(
          `${fieldIndent}<bool name="PrioritizeLightingQuality">${Boolean(merged.PrioritizeLightingQuality) ? 'true' : 'false'}</bool>`,
        );
      }
      if (typeof merged.TimeOfDay === 'string' && merged.TimeOfDay.trim()) {
        propLines.push(
          `${fieldIndent}<string name="TimeOfDay">${escapeXml(merged.TimeOfDay.trim())}</string>`,
        );
      }
    } else if (cls === 'Clouds') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const fKey of ['Cover', 'Density'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      const c = parseColorOverrideRgb(merged.Color);
      if (c) propLines.push(formatColor3Xml(fieldIndent, 'Color', c));
      if (merged.Enabled !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Enabled">${Boolean(merged.Enabled) ? 'true' : 'false'}</bool>`);
      }
    } else if (cls === 'SurfaceAppearance') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const mKey of ['ColorMap', 'MetalnessMap', 'NormalMap', 'RoughnessMap'] as const) {
        if (typeof merged[mKey] === 'string') {
          propLines.push(formatContentXml(fieldIndent, mKey, merged[mKey] as string));
        }
      }
      const c = parseColorOverrideRgb(merged.Color);
      if (c) propLines.push(formatColor3Xml(fieldIndent, 'Color', c));
      if (merged.AlphaMode !== undefined) {
        const am = resolveEnumToken(merged.AlphaMode, ALPHA_MODE_TOKENS, ALPHA_MODE_TOKENS.Overlay);
        propLines.push(`${fieldIndent}<token name="AlphaMode">${am}</token>`);
      }
    } else if (cls === 'Animation') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (typeof merged.AnimationId === 'string') {
        propLines.push(formatContentXml(fieldIndent, 'AnimationId', merged.AnimationId));
      }
    } else if (cls === 'KeyframeSequence') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.Loop !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Loop">${Boolean(merged.Loop) ? 'true' : 'false'}</bool>`);
      }
      if (merged.Priority !== undefined) {
        const pr = resolveEnumToken(merged.Priority, ANIMATION_PRIORITY_TOKENS, ANIMATION_PRIORITY_TOKENS.Core);
        propLines.push(`${fieldIndent}<token name="Priority">${pr}</token>`);
      }
    } else if (cls === 'Keyframe') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.Time !== undefined && Number.isFinite(Number(merged.Time))) {
        propLines.push(`${fieldIndent}<float name="Time">${fmtFloat(Number(merged.Time), 6)}</float>`);
      }
    } else if (cls === 'Pose') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const cf = parseCFrameOverride(merged.CFrame);
      if (cf) propLines.push(formatCFrameXml(fieldIndent, 'CFrame', cf.x, cf.y, cf.z, cf.rx, cf.ry, cf.rz));
      if (merged.Weight !== undefined && Number.isFinite(Number(merged.Weight))) {
        propLines.push(`${fieldIndent}<float name="Weight">${fmtFloat(Number(merged.Weight), 4)}</float>`);
      }
    } else if (cls === 'Bone') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const cf = parseCFrameOverride(merged.CFrame);
      if (cf) propLines.push(formatCFrameXml(fieldIndent, 'CFrame', cf.x, cf.y, cf.z, cf.rx, cf.ry, cf.rz));
      const tr = parseCFrameOverride(merged.Transform);
      if (tr) propLines.push(formatCFrameXml(fieldIndent, 'Transform', tr.x, tr.y, tr.z, tr.rx, tr.ry, tr.rz));
      if (merged.Visible !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Visible">${Boolean(merged.Visible) ? 'true' : 'false'}</bool>`);
      }
    } else if (cls === 'TextChatCommand') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (typeof merged.PrimaryAlias === 'string') {
        propLines.push(`${fieldIndent}<string name="PrimaryAlias">${escapeXml(merged.PrimaryAlias)}</string>`);
      }
      if (typeof merged.SecondaryAlias === 'string') {
        propLines.push(`${fieldIndent}<string name="SecondaryAlias">${escapeXml(merged.SecondaryAlias)}</string>`);
      }
      if (merged.Enabled !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Enabled">${Boolean(merged.Enabled) ? 'true' : 'false'}</bool>`);
      }
    } else if (cls === 'TextChatService') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const bKey of ['CreateDefaultCommands', 'CreateDefaultTextChannels'] as const) {
        if (merged[bKey] !== undefined) {
          propLines.push(`${fieldIndent}<bool name="${bKey}">${Boolean(merged[bKey]) ? 'true' : 'false'}</bool>`);
        }
      }
      if (merged.ChatVersion !== undefined && Number.isFinite(Number(merged.ChatVersion))) {
        propLines.push(`${fieldIndent}<token name="ChatVersion">${Math.trunc(Number(merged.ChatVersion))}</token>`);
      }
    } else if (cls === 'Explosion') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const pos = parseVec3Override(merged.Position);
      if (pos) propLines.push(formatVector3Xml(fieldIndent, 'Position', pos));
      for (const fKey of ['BlastPressure', 'BlastRadius', 'DestroyJointRadiusPercent'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      if (merged.Visible !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Visible">${Boolean(merged.Visible) ? 'true' : 'false'}</bool>`);
      }
    } else if (cls === 'ForceField') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.Visible !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Visible">${Boolean(merged.Visible) ? 'true' : 'false'}</bool>`);
      }
    } else if (cls === 'Dialog' || cls === 'DialogChoice') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const sKey of ['InitialPrompt', 'GoodbyeDialog', 'UserDialog', 'ResponseDialog'] as const) {
        if (typeof merged[sKey] === 'string') {
          propLines.push(`${fieldIndent}<string name="${sKey}">${escapeXml(merged[sKey] as string)}</string>`);
        }
      }
      if (merged.ConversationDistance !== undefined && Number.isFinite(Number(merged.ConversationDistance))) {
        propLines.push(
          `${fieldIndent}<float name="ConversationDistance">${fmtFloat(Number(merged.ConversationDistance), 4)}</float>`,
        );
      }
      if (merged.GoodbyeChoiceActive !== undefined) {
        propLines.push(
          `${fieldIndent}<bool name="GoodbyeChoiceActive">${Boolean(merged.GoodbyeChoiceActive) ? 'true' : 'false'}</bool>`,
        );
      }
    } else if (cls === 'StarterPlayer') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const fKey of [
        'CharacterWalkSpeed',
        'CharacterJumpPower',
        'CharacterJumpHeight',
        'CharacterMaxSlopeAngle',
        'CameraMaxZoomDistance',
        'CameraMinZoomDistance',
      ] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      for (const bKey of ['CharacterUseJumpPower', 'AutoJumpEnabled', 'EnableMouseLockOption'] as const) {
        if (merged[bKey] !== undefined) {
          propLines.push(`${fieldIndent}<bool name="${bKey}">${Boolean(merged[bKey]) ? 'true' : 'false'}</bool>`);
        }
      }
    } else if (cls === 'SelectionBox' || cls === 'SelectionSphere' || cls === 'SurfaceSelection') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const adornee = resolvePartRef(merged.Adornee);
      if (adornee) propLines.push(`${fieldIndent}<Ref name="Adornee">${escapeXml(adornee.ref)}</Ref>`);
      for (const cKey of ['Color3', 'SurfaceColor3'] as const) {
        const c = parseColorOverrideRgb(merged[cKey]);
        if (c) propLines.push(formatColor3Xml(fieldIndent, cKey, c));
      }
      for (const fKey of ['Transparency', 'SurfaceTransparency', 'LineThickness'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      if (merged.Visible !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Visible">${Boolean(merged.Visible) ? 'true' : 'false'}</bool>`);
      }
      if (cls === 'SurfaceSelection' && merged.TargetSurface !== undefined) {
        propLines.push(
          `${fieldIndent}<token name="TargetSurface">${resolveNormalIdToken(merged.TargetSurface)}</token>`,
        );
      }
    } else if (cls === 'Accessory') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const ap = parseCFrameOverride(merged.AttachmentPoint);
      if (ap) {
        propLines.push(formatCFrameXml(fieldIndent, 'AttachmentPoint', ap.x, ap.y, ap.z, ap.rx, ap.ry, ap.rz));
      }
      if (merged.AccessoryType !== undefined && Number.isFinite(Number(merged.AccessoryType))) {
        propLines.push(
          `${fieldIndent}<token name="AccessoryType">${Math.trunc(Number(merged.AccessoryType))}</token>`,
        );
      }
    } else if (cls === 'WrapLayer' || cls === 'WrapTarget') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const cKey of ['CageMeshId', 'ReferenceMeshId'] as const) {
        if (typeof merged[cKey] === 'string') {
          propLines.push(formatContentXml(fieldIndent, cKey, merged[cKey] as string));
        }
      }
      for (const cfKey of ['CageOrigin', 'ReferenceOrigin'] as const) {
        const cf = parseCFrameOverride(merged[cfKey]);
        if (cf) propLines.push(formatCFrameXml(fieldIndent, cfKey, cf.x, cf.y, cf.z, cf.rx, cf.ry, cf.rz));
      }
      if (merged.Order !== undefined && Number.isFinite(Number(merged.Order))) {
        propLines.push(`${fieldIndent}<int name="Order">${Math.trunc(Number(merged.Order))}</int>`);
      }
      if (merged.Puffiness !== undefined && Number.isFinite(Number(merged.Puffiness))) {
        propLines.push(`${fieldIndent}<float name="Puffiness">${fmtFloat(Number(merged.Puffiness), 4)}</float>`);
      }
    } else if (cls === 'IKControl') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const rKey of ['ChainRoot', 'EndEffector', 'Target', 'Pole'] as const) {
        const r = resolvePartRef(merged[rKey]);
        if (r) propLines.push(`${fieldIndent}<Ref name="${rKey}">${escapeXml(r.ref)}</Ref>`);
      }
      for (const fKey of ['Weight', 'SmoothTime'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      if (merged.Enabled !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Enabled">${Boolean(merged.Enabled) ? 'true' : 'false'}</bool>`);
      }
    } else if (cls === 'PackageLink') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (typeof merged.PackageIdSerialize === 'string') {
        propLines.push(formatContentXml(fieldIndent, 'PackageIdSerialize', merged.PackageIdSerialize));
      } else if (typeof merged.PackageId === 'string') {
        propLines.push(formatContentXml(fieldIndent, 'PackageIdSerialize', merged.PackageId));
      }
      if (merged.VersionIdSerialize !== undefined && Number.isFinite(Number(merged.VersionIdSerialize))) {
        propLines.push(
          `${fieldIndent}<int64 name="VersionIdSerialize">${Math.trunc(Number(merged.VersionIdSerialize))}</int64>`,
        );
      }
      if (merged.AutoUpdate !== undefined) {
        propLines.push(
          `${fieldIndent}<bool name="AutoUpdate">${Boolean(merged.AutoUpdate) ? 'true' : 'false'}</bool>`,
        );
      }
    } else if (cls === 'ControllerManager') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const rKey of ['RootPart', 'ActiveController', 'GroundSensor', 'ClimbSensor'] as const) {
        const r = resolvePartRef(merged[rKey]);
        if (r) propLines.push(`${fieldIndent}<Ref name="${rKey}">${escapeXml(r.ref)}</Ref>`);
      }
      for (const fKey of ['BaseMoveSpeed', 'BaseTurnSpeed'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      for (const vKey of ['FacingDirection', 'MovingDirection'] as const) {
        const v = parseVec3Override(merged[vKey]);
        if (v) propLines.push(formatVector3Xml(fieldIndent, vKey, v));
      }
    } else if (cls === 'Workspace') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.Gravity !== undefined && Number.isFinite(Number(merged.Gravity))) {
        propLines.push(
          `${fieldIndent}<float name="Gravity">${fmtFloat(Number(merged.Gravity), 4)}</float>`,
        );
      }
      if (
        merged.FallenPartsDestroyHeight !== undefined &&
        Number.isFinite(Number(merged.FallenPartsDestroyHeight))
      ) {
        propLines.push(
          `${fieldIndent}<float name="FallenPartsDestroyHeight">${fmtFloat(Number(merged.FallenPartsDestroyHeight), 4)}</float>`,
        );
      }
      if (merged.StreamingEnabled !== undefined) {
        propLines.push(
          `${fieldIndent}<bool name="StreamingEnabled">${Boolean(merged.StreamingEnabled) ? 'true' : 'false'}</bool>`,
        );
      }
    } else if (cls === 'Terrain') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const wc = parseColorOverrideRgb(merged.WaterColor);
      if (wc) propLines.push(formatColor3Xml(fieldIndent, 'WaterColor', wc));
      for (const fKey of [
        'WaterReflectance',
        'WaterTransparency',
        'WaterWaveSize',
        'WaterWaveSpeed',
        'GrassLength',
      ] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(
            `${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`,
          );
        }
      }
      for (const bKey of ['Decoration', 'ShorelinesUpgraded'] as const) {
        if (merged[bKey] !== undefined) {
          propLines.push(
            `${fieldIndent}<bool name="${bKey}">${Boolean(merged[bKey]) ? 'true' : 'false'}</bool>`,
          );
        }
      }
      for (const binKey of ['SmoothGrid', 'MaterialColors'] as const) {
        if (typeof merged[binKey] === 'string' && (merged[binKey] as string).trim()) {
          propLines.push(
            `${fieldIndent}<BinaryString name="${binKey}">${escapeXml((merged[binKey] as string).trim())}</BinaryString>`,
          );
        }
      }
    } else if (cls === 'Camera') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.FieldOfView !== undefined && Number.isFinite(Number(merged.FieldOfView))) {
        propLines.push(
          `${fieldIndent}<float name="FieldOfView">${fmtFloat(Number(merged.FieldOfView), 4)}</float>`,
        );
      }
      if (merged.CameraType !== undefined) {
        const ct = resolveEnumToken(merged.CameraType, CAMERA_TYPE_TOKENS, CAMERA_TYPE_TOKENS.Custom);
        propLines.push(`${fieldIndent}<token name="CameraType">${ct}</token>`);
      }
      const camCf = parseCFrameOverride(merged.CFrame);
      if (camCf) {
        propLines.push(
          formatCFrameXml(fieldIndent, 'CFrame', camCf.x, camCf.y, camCf.z, camCf.rx, camCf.ry, camCf.rz),
        );
      }
    } else if (cls === 'Attachment') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const attCf = parseCFrameOverride(merged.CFrame);
      if (attCf) {
        propLines.push(
          formatCFrameXml(fieldIndent, 'CFrame', attCf.x, attCf.y, attCf.z, attCf.rx, attCf.ry, attCf.rz),
        );
      }
      if (merged.Visible !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Visible">${Boolean(merged.Visible) ? 'true' : 'false'}</bool>`);
      }
    } else if (cls === 'ParticleEmitter') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (typeof merged.Texture === 'string') {
        propLines.push(formatContentXml(fieldIndent, 'Texture', merged.Texture));
      }
      const lifetime = parseNumberRangeOverride(merged.Lifetime);
      if (lifetime) propLines.push(formatNumberRangeXml(fieldIndent, 'Lifetime', lifetime));
      const speed = parseNumberRangeOverride(merged.Speed);
      if (speed) propLines.push(formatNumberRangeXml(fieldIndent, 'Speed', speed));
      if (merged.Rate !== undefined && Number.isFinite(Number(merged.Rate))) {
        propLines.push(`${fieldIndent}<float name="Rate">${fmtFloat(Number(merged.Rate), 4)}</float>`);
      }
      if (merged.LightEmission !== undefined && Number.isFinite(Number(merged.LightEmission))) {
        propLines.push(
          `${fieldIndent}<float name="LightEmission">${fmtFloat(Number(merged.LightEmission), 4)}</float>`,
        );
      }
      if (merged.Enabled !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Enabled">${Boolean(merged.Enabled) ? 'true' : 'false'}</bool>`);
      }
      const pSize = formatNumberSequenceXml(fieldIndent, 'Size', merged.Size);
      if (pSize) propLines.push(pSize);
      const pTrans = formatNumberSequenceXml(fieldIndent, 'Transparency', merged.Transparency);
      if (pTrans) propLines.push(pTrans);
      const pColor = formatColorSequenceXml(fieldIndent, 'Color', merged.Color);
      if (pColor) propLines.push(pColor);
    } else if (cls === 'Fire' || cls === 'Smoke' || cls === 'Sparkles') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const cKey of ['Color', 'SecondaryColor', 'SparkleColor'] as const) {
        const c = parseColorOverrideRgb(merged[cKey]);
        if (c) propLines.push(formatColor3Xml(fieldIndent, cKey, c));
      }
      for (const fKey of ['Heat', 'Size', 'Opacity', 'RiseVelocity', 'TimeScale'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      if (merged.Enabled !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Enabled">${Boolean(merged.Enabled) ? 'true' : 'false'}</bool>`);
      }
    } else if (cls === 'BodyColors') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const cKey of [
        'HeadColor3',
        'TorsoColor3',
        'LeftArmColor3',
        'RightArmColor3',
        'LeftLegColor3',
        'RightLegColor3',
      ] as const) {
        const c = parseColorOverrideRgb(merged[cKey]);
        if (c) propLines.push(formatColor3Xml(fieldIndent, cKey, c));
      }
    } else if (cls === 'SoundService') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const fKey of ['DistanceFactor', 'DopplerScale', 'RolloffScale'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      if (merged.RespectFilteringEnabled !== undefined) {
        propLines.push(
          `${fieldIndent}<bool name="RespectFilteringEnabled">${Boolean(merged.RespectFilteringEnabled) ? 'true' : 'false'}</bool>`,
        );
      }
    } else if (cls === 'Beam' || cls === 'Trail') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const att0 = resolvePartRef(merged.Attachment0);
      const att1 = resolvePartRef(merged.Attachment1);
      if (att0 || att1) {
        propLines.push(
          `${fieldIndent}<Ref name="Attachment0">${escapeXml(att0 ? att0.ref : 'null')}</Ref>`,
        );
        propLines.push(
          `${fieldIndent}<Ref name="Attachment1">${escapeXml(att1 ? att1.ref : 'null')}</Ref>`,
        );
      }
      if (typeof merged.Texture === 'string') {
        propLines.push(formatContentXml(fieldIndent, 'Texture', merged.Texture));
      }
      const bColor = formatColorSequenceXml(fieldIndent, 'Color', merged.Color);
      if (bColor) propLines.push(bColor);
      const bTrans = formatNumberSequenceXml(fieldIndent, 'Transparency', merged.Transparency);
      if (bTrans) propLines.push(bTrans);
      for (const fKey of ['Width0', 'Width1', 'CurveSize0', 'CurveSize1', 'LightEmission', 'Lifetime', 'MinLength'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      if (merged.Segments !== undefined && Number.isFinite(Number(merged.Segments))) {
        propLines.push(`${fieldIndent}<int name="Segments">${Math.trunc(Number(merged.Segments))}</int>`);
      }
      for (const bKey of ['Enabled', 'FaceCamera'] as const) {
        if (merged[bKey] !== undefined) {
          propLines.push(`${fieldIndent}<bool name="${bKey}">${Boolean(merged[bKey]) ? 'true' : 'false'}</bool>`);
        }
      }
    } else if (cls === 'Sky') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const sKey of ['SkyboxBk', 'SkyboxDn', 'SkyboxFt', 'SkyboxLf', 'SkyboxRt', 'SkyboxUp'] as const) {
        if (typeof merged[sKey] === 'string') {
          propLines.push(formatContentXml(fieldIndent, sKey, merged[sKey] as string));
        }
      }
      if (merged.StarCount !== undefined && Number.isFinite(Number(merged.StarCount))) {
        propLines.push(`${fieldIndent}<int name="StarCount">${Math.trunc(Number(merged.StarCount))}</int>`);
      }
      if (merged.CelestialBodiesShown !== undefined) {
        propLines.push(
          `${fieldIndent}<bool name="CelestialBodiesShown">${Boolean(merged.CelestialBodiesShown) ? 'true' : 'false'}</bool>`,
        );
      }
      for (const fKey of ['SunAngularSize', 'MoonAngularSize'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
    } else if (cls === 'Atmosphere') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const fKey of ['Density', 'Offset', 'Glare', 'Haze'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      for (const cKey of ['Color', 'Decay'] as const) {
        const c = parseColorOverrideRgb(merged[cKey]);
        if (c) propLines.push(formatColor3Xml(fieldIndent, cKey, c));
      }
    } else if (cls === 'BloomEffect') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.Enabled !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Enabled">${Boolean(merged.Enabled) ? 'true' : 'false'}</bool>`);
      }
      for (const fKey of ['Intensity', 'Size', 'Threshold'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
    } else if (cls === 'BlurEffect') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.Enabled !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Enabled">${Boolean(merged.Enabled) ? 'true' : 'false'}</bool>`);
      }
      if (merged.Size !== undefined && Number.isFinite(Number(merged.Size))) {
        propLines.push(`${fieldIndent}<float name="Size">${fmtFloat(Number(merged.Size), 4)}</float>`);
      }
    } else if (cls === 'ColorCorrectionEffect') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.Enabled !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Enabled">${Boolean(merged.Enabled) ? 'true' : 'false'}</bool>`);
      }
      for (const fKey of ['Brightness', 'Contrast', 'Saturation'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      const tint = parseColorOverrideRgb(merged.TintColor);
      if (tint) propLines.push(formatColor3Xml(fieldIndent, 'TintColor', tint));
    } else if (cls === 'DepthOfFieldEffect') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.Enabled !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Enabled">${Boolean(merged.Enabled) ? 'true' : 'false'}</bool>`);
      }
      for (const fKey of ['FarIntensity', 'FocusDistance', 'InFocusRadius', 'NearIntensity'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
    } else if (cls === 'SunRaysEffect') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.Enabled !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Enabled">${Boolean(merged.Enabled) ? 'true' : 'false'}</bool>`);
      }
      for (const fKey of ['Intensity', 'Spread'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
    } else if (cls === 'ColorGradingEffect') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.Enabled !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Enabled">${Boolean(merged.Enabled) ? 'true' : 'false'}</bool>`);
      }
      if (merged.TonemapperPreset !== undefined) {
        const tp = resolveEnumToken(
          merged.TonemapperPreset,
          TONEMAPPER_PRESET_TOKENS,
          TONEMAPPER_PRESET_TOKENS.Default,
        );
        propLines.push(`${fieldIndent}<token name="TonemapperPreset">${tp}</token>`);
      }
    } else if (cls === 'Highlight') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const fill = parseColorOverrideRgb(merged.FillColor);
      if (fill) propLines.push(formatColor3Xml(fieldIndent, 'FillColor', fill));
      const outline = parseColorOverrideRgb(merged.OutlineColor);
      if (outline) propLines.push(formatColor3Xml(fieldIndent, 'OutlineColor', outline));
      for (const fKey of ['FillTransparency', 'OutlineTransparency'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      if (merged.Enabled !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Enabled">${Boolean(merged.Enabled) ? 'true' : 'false'}</bool>`);
      }
      const adornee = resolvePartRef(merged.Adornee);
      if (adornee) {
        propLines.push(`${fieldIndent}<Ref name="Adornee">${escapeXml(adornee.ref)}</Ref>`);
      }
    } else if (cls === 'ProximityPrompt') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (typeof merged.ActionText === 'string') {
        propLines.push(`${fieldIndent}<string name="ActionText">${escapeXml(merged.ActionText)}</string>`);
      }
      if (typeof merged.ObjectText === 'string') {
        propLines.push(`${fieldIndent}<string name="ObjectText">${escapeXml(merged.ObjectText)}</string>`);
      }
      for (const fKey of ['HoldDuration', 'MaxActivationDistance'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      for (const bKey of ['Enabled', 'RequiresLineOfSight', 'ClickablePrompt', 'AutoLocalize'] as const) {
        if (merged[bKey] !== undefined) {
          propLines.push(`${fieldIndent}<bool name="${bKey}">${Boolean(merged[bKey]) ? 'true' : 'false'}</bool>`);
        }
      }
      if (merged.KeyboardKeyCode !== undefined) {
        const kc = resolveEnumToken(merged.KeyboardKeyCode, KEY_CODE_TOKENS, KEY_CODE_TOKENS.E);
        propLines.push(`${fieldIndent}<token name="KeyboardKeyCode">${kc}</token>`);
      }
      if (merged.GamepadKeyCode !== undefined) {
        const gk = resolveEnumToken(merged.GamepadKeyCode, KEY_CODE_TOKENS, KEY_CODE_TOKENS.ButtonX);
        propLines.push(`${fieldIndent}<token name="GamepadKeyCode">${gk}</token>`);
      }
      if (merged.Style !== undefined) {
        const stTok = resolveEnumToken(
          merged.Style,
          PROXIMITY_PROMPT_STYLE_TOKENS,
          PROXIMITY_PROMPT_STYLE_TOKENS.Default,
        );
        propLines.push(`${fieldIndent}<token name="Style">${stTok}</token>`);
      }
      if (merged.Exclusivity !== undefined) {
        const exTok = resolveEnumToken(
          merged.Exclusivity,
          PROXIMITY_PROMPT_EXCLUSIVITY_TOKENS,
          PROXIMITY_PROMPT_EXCLUSIVITY_TOKENS.OnePerButton,
        );
        propLines.push(`${fieldIndent}<token name="Exclusivity">${exTok}</token>`);
      }
      const uiOff = parseVec2Override(merged.UIOffset);
      if (uiOff) propLines.push(formatVector2Xml(fieldIndent, 'UIOffset', uiOff.x, uiOff.y));
    } else if (cls === 'ClickDetector') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.MaxActivationDistance !== undefined && Number.isFinite(Number(merged.MaxActivationDistance))) {
        propLines.push(
          `${fieldIndent}<float name="MaxActivationDistance">${fmtFloat(Number(merged.MaxActivationDistance), 4)}</float>`,
        );
      }
      if (typeof merged.CursorIcon === 'string') {
        propLines.push(formatContentXml(fieldIndent, 'CursorIcon', merged.CursorIcon));
      }
    } else if (cls === 'SpecialMesh' || cls === 'FileMesh') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (typeof merged.MeshId === 'string') {
        propLines.push(formatContentXml(fieldIndent, 'MeshId', merged.MeshId));
      }
      if (typeof merged.TextureId === 'string') {
        propLines.push(formatContentXml(fieldIndent, 'TextureId', merged.TextureId));
      }
      if (cls === 'SpecialMesh' && merged.MeshType !== undefined) {
        const mt = resolveEnumToken(merged.MeshType, MESH_TYPE_TOKENS, MESH_TYPE_TOKENS.Head);
        propLines.push(`${fieldIndent}<token name="MeshType">${mt}</token>`);
      }
      const scale = parseVec3Override(merged.Scale);
      if (scale) propLines.push(formatVector3Xml(fieldIndent, 'Scale', scale));
      const offset = parseVec3Override(merged.Offset);
      if (offset) propLines.push(formatVector3Xml(fieldIndent, 'Offset', offset));
      const vc = parseVec3Override(merged.VertexColor);
      if (vc) propLines.push(formatVector3Xml(fieldIndent, 'VertexColor', vc));
    } else if (cls === 'Model') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const pp = resolvePartRef(merged.PrimaryPart);
      if (pp) {
        propLines.push(`${fieldIndent}<Ref name="PrimaryPart">${escapeXml(pp.ref)}</Ref>`);
      }
      if (merged.Scale !== undefined && Number.isFinite(Number(merged.Scale))) {
        propLines.push(`${fieldIndent}<float name="Scale">${fmtFloat(Number(merged.Scale), 4)}</float>`);
      }
      const wp = parseCFrameOverride(merged.WorldPivotData ?? merged.WorldPivot);
      if (wp) {
        const innerCf = formatCFrameXml('', 'CFrame', wp.x, wp.y, wp.z, wp.rx, wp.ry, wp.rz)
          .replace('<CoordinateFrame name="CFrame">', '<CFrame>')
          .replace('</CoordinateFrame>', '</CFrame>');
        propLines.push(
          `${fieldIndent}<OptionalCoordinateFrame name="WorldPivotData">${innerCf}</OptionalCoordinateFrame>`,
        );
      }
    } else if (cls === 'Humanoid') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const fKey of ['Health', 'MaxHealth', 'WalkSpeed', 'JumpPower', 'JumpHeight', 'HipHeight'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      for (const bKey of ['UseJumpPower', 'AutoRotate'] as const) {
        if (merged[bKey] !== undefined) {
          propLines.push(`${fieldIndent}<bool name="${bKey}">${Boolean(merged[bKey]) ? 'true' : 'false'}</bool>`);
        }
      }
      if (merged.RigType !== undefined) {
        const rt = resolveEnumToken(merged.RigType, RIG_TYPE_TOKENS, RIG_TYPE_TOKENS.R15);
        propLines.push(`${fieldIndent}<token name="RigType">${rt}</token>`);
      }
    } else if (cls === 'HumanoidDescription') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const iKey of [
        'Head',
        'Torso',
        'LeftArm',
        'RightArm',
        'LeftLeg',
        'RightLeg',
        'Shirt',
        'Pants',
        'GraphicTShirt',
        'Face',
        'IdleAnimation',
        'WalkAnimation',
        'RunAnimation',
        'JumpAnimation',
        'FallAnimation',
        'ClimbAnimation',
        'SwimAnimation',
        'MoodAnimation',
      ] as const) {
        if (merged[iKey] !== undefined && Number.isFinite(Number(merged[iKey]))) {
          propLines.push(`${fieldIndent}<int64 name="${iKey}">${Math.trunc(Number(merged[iKey]))}</int64>`);
        }
      }
      for (const cKey of [
        'HeadColor',
        'TorsoColor',
        'LeftArmColor',
        'RightArmColor',
        'LeftLegColor',
        'RightLegColor',
      ] as const) {
        const c = parseColorOverrideRgb(merged[cKey]);
        if (c) propLines.push(formatColor3Xml(fieldIndent, cKey, c));
      }
      for (const fKey of [
        'BodyTypeScale',
        'DepthScale',
        'HeadScale',
        'HeightScale',
        'ProportionScale',
        'WidthScale',
      ] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      for (const sKey of [
        'HatAccessory',
        'HairAccessory',
        'FaceAccessory',
        'NeckAccessory',
        'ShouldersAccessory',
        'FrontAccessory',
        'BackAccessory',
        'WaistAccessory',
      ] as const) {
        if (typeof merged[sKey] === 'string') {
          propLines.push(`${fieldIndent}<string name="${sKey}">${escapeXml(merged[sKey] as string)}</string>`);
        }
      }
    } else if (cls === 'Tool') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const bKey of ['RequiresHandle', 'CanBeDropped', 'ManualActivationOnly'] as const) {
        if (merged[bKey] !== undefined) {
          propLines.push(`${fieldIndent}<bool name="${bKey}">${Boolean(merged[bKey]) ? 'true' : 'false'}</bool>`);
        }
      }
      if (typeof merged.ToolTip === 'string') {
        propLines.push(`${fieldIndent}<string name="ToolTip">${escapeXml(merged.ToolTip)}</string>`);
      }
      if (typeof merged.TextureId === 'string') {
        propLines.push(formatContentXml(fieldIndent, 'TextureId', merged.TextureId));
      }
      const grip = parseCFrameOverride(merged.Grip);
      if (grip) {
        propLines.push(formatCFrameXml(fieldIndent, 'Grip', grip.x, grip.y, grip.z, grip.rx, grip.ry, grip.rz));
      }
    } else if (cls === 'BillboardGui' || cls === 'SurfaceGui') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const bKey of ['Enabled', 'AlwaysOnTop', 'ResetOnSpawn'] as const) {
        if (merged[bKey] !== undefined) {
          propLines.push(`${fieldIndent}<bool name="${bKey}">${Boolean(merged[bKey]) ? 'true' : 'false'}</bool>`);
        }
      }
      const adornee = resolvePartRef(merged.Adornee);
      if (adornee) propLines.push(`${fieldIndent}<Ref name="Adornee">${escapeXml(adornee.ref)}</Ref>`);
      const sz = parseUDim2Override(merged.Size);
      if (sz) propLines.push(formatUDim2Xml(fieldIndent, 'Size', sz));
      for (const fKey of ['MaxDistance', 'PixelsPerStud'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      for (const vKey of ['ExtentsOffset', 'StudsOffset'] as const) {
        const v = parseVec3Override(merged[vKey]);
        if (v) propLines.push(formatVector3Xml(fieldIndent, vKey, v));
      }
      if (cls === 'SurfaceGui' && (merged.Face !== undefined || node.Face !== undefined || node.face !== undefined)) {
        const fTok = resolveNormalIdToken(merged.Face ?? node.Face ?? node.face);
        propLines.push(`${fieldIndent}<token name="Face">${fTok}</token>`);
      }
    } else if (cls === 'UICorner') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const cr = parseUDimOverride(merged.CornerRadius);
      if (cr) propLines.push(formatUDimXml(fieldIndent, 'CornerRadius', cr));
    } else if (cls === 'UIStroke') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const c = parseColorOverrideRgb(merged.Color);
      if (c) propLines.push(formatColor3Xml(fieldIndent, 'Color', c));
      for (const fKey of ['Thickness', 'Transparency'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      if (merged.Enabled !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Enabled">${Boolean(merged.Enabled) ? 'true' : 'false'}</bool>`);
      }
    } else if (cls === 'UIPadding') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const pKey of ['PaddingTop', 'PaddingBottom', 'PaddingLeft', 'PaddingRight'] as const) {
        const u = parseUDimOverride(merged[pKey]);
        if (u) propLines.push(formatUDimXml(fieldIndent, pKey, u));
      }
    } else if (cls === 'UIListLayout') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const pad = parseUDimOverride(merged.Padding);
      if (pad) propLines.push(formatUDimXml(fieldIndent, 'Padding', pad));
      if (merged.FillDirection !== undefined) {
        const fd = resolveEnumToken(merged.FillDirection, FILL_DIRECTION_TOKENS, FILL_DIRECTION_TOKENS.Vertical);
        propLines.push(`${fieldIndent}<token name="FillDirection">${fd}</token>`);
      }
      if (merged.SortOrder !== undefined) {
        const so = resolveEnumToken(merged.SortOrder, SORT_ORDER_TOKENS, SORT_ORDER_TOKENS.LayoutOrder);
        propLines.push(`${fieldIndent}<token name="SortOrder">${so}</token>`);
      }
      if (merged.HorizontalAlignment !== undefined) {
        const ha = resolveEnumToken(
          merged.HorizontalAlignment,
          HORIZONTAL_ALIGNMENT_TOKENS,
          HORIZONTAL_ALIGNMENT_TOKENS.Left,
        );
        propLines.push(`${fieldIndent}<token name="HorizontalAlignment">${ha}</token>`);
      }
      if (merged.VerticalAlignment !== undefined) {
        const va = resolveEnumToken(
          merged.VerticalAlignment,
          VERTICAL_ALIGNMENT_TOKENS,
          VERTICAL_ALIGNMENT_TOKENS.Top,
        );
        propLines.push(`${fieldIndent}<token name="VerticalAlignment">${va}</token>`);
      }
      if (merged.Wraps !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Wraps">${Boolean(merged.Wraps) ? 'true' : 'false'}</bool>`);
      }
    } else if (cls === 'UIGridLayout') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const cp = parseUDim2Override(merged.CellPadding);
      if (cp) propLines.push(formatUDim2Xml(fieldIndent, 'CellPadding', cp));
      const cs = parseUDim2Override(merged.CellSize);
      if (cs) propLines.push(formatUDim2Xml(fieldIndent, 'CellSize', cs));
      if (merged.FillDirection !== undefined) {
        const fd = resolveEnumToken(merged.FillDirection, FILL_DIRECTION_TOKENS, FILL_DIRECTION_TOKENS.Horizontal);
        propLines.push(`${fieldIndent}<token name="FillDirection">${fd}</token>`);
      }
      if (merged.SortOrder !== undefined) {
        const so = resolveEnumToken(merged.SortOrder, SORT_ORDER_TOKENS, SORT_ORDER_TOKENS.LayoutOrder);
        propLines.push(`${fieldIndent}<token name="SortOrder">${so}</token>`);
      }
    } else if (cls === 'UIGradient') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const c = formatColorSequenceXml(fieldIndent, 'Color', merged.Color);
      if (c) propLines.push(c);
      const tr = formatNumberSequenceXml(fieldIndent, 'Transparency', merged.Transparency);
      if (tr) propLines.push(tr);
      const off = parseVec2Override(merged.Offset);
      if (off) propLines.push(formatVector2Xml(fieldIndent, 'Offset', off.x, off.y));
      if (merged.Rotation !== undefined && Number.isFinite(Number(merged.Rotation))) {
        propLines.push(`${fieldIndent}<float name="Rotation">${fmtFloat(Number(merged.Rotation), 4)}</float>`);
      }
      if (merged.Enabled !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Enabled">${Boolean(merged.Enabled) ? 'true' : 'false'}</bool>`);
      }
    } else if (cls === 'UIAspectRatioConstraint') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.AspectRatio !== undefined && Number.isFinite(Number(merged.AspectRatio))) {
        propLines.push(
          `${fieldIndent}<float name="AspectRatio">${fmtFloat(Number(merged.AspectRatio), 4)}</float>`,
        );
      }
      if (merged.AspectType !== undefined) {
        const at = resolveEnumToken(merged.AspectType, ASPECT_TYPE_TOKENS, ASPECT_TYPE_TOKENS.FitWithinMaxSize);
        propLines.push(`${fieldIndent}<token name="AspectType">${at}</token>`);
      }
      if (merged.DominantAxis !== undefined) {
        const da = resolveEnumToken(merged.DominantAxis, DOMINANT_AXIS_TOKENS, DOMINANT_AXIS_TOKENS.Width);
        propLines.push(`${fieldIndent}<token name="DominantAxis">${da}</token>`);
      }
    } else if (cls === 'UISizeConstraint') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const mn = parseVec2Override(merged.MinSize);
      if (mn) propLines.push(formatVector2Xml(fieldIndent, 'MinSize', mn.x, mn.y));
      const mx = parseVec2Override(merged.MaxSize);
      if (mx) propLines.push(formatVector2Xml(fieldIndent, 'MaxSize', mx.x, mx.y));
    } else if (cls === 'UIScale') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.Scale !== undefined && Number.isFinite(Number(merged.Scale))) {
        propLines.push(`${fieldIndent}<float name="Scale">${fmtFloat(Number(merged.Scale), 4)}</float>`);
      }
    } else if (cls === 'UIFlexItem') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const fKey of ['GrowRatio', 'ShrinkRatio'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      if (merged.FlexMode !== undefined) {
        const fm = resolveEnumToken(merged.FlexMode, UI_FLEX_MODE_TOKENS, UI_FLEX_MODE_TOKENS.None);
        propLines.push(`${fieldIndent}<token name="FlexMode">${fm}</token>`);
      }
      if (merged.ItemLineAlignment !== undefined) {
        const ila = resolveEnumToken(
          merged.ItemLineAlignment,
          UI_ITEM_LINE_ALIGNMENT_TOKENS,
          UI_ITEM_LINE_ALIGNMENT_TOKENS.Automatic,
        );
        propLines.push(`${fieldIndent}<token name="ItemLineAlignment">${ila}</token>`);
      }
    } else if (cls === 'UIDragDetector') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.Enabled !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Enabled">${Boolean(merged.Enabled) ? 'true' : 'false'}</bool>`);
      }
      for (const fKey of ['DragRotation', 'MinDragAngle', 'MaxDragAngle'] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      for (const uKey of ['DragUDim2', 'MinDragTranslation', 'MaxDragTranslation'] as const) {
        const u = parseUDim2Override(merged[uKey]);
        if (u) propLines.push(formatUDim2Xml(fieldIndent, uKey, u));
      }
      const dragAxis = parseVec2Override(merged.DragAxis);
      if (dragAxis) propLines.push(formatVector2Xml(fieldIndent, 'DragAxis', dragAxis.x, dragAxis.y));
    } else if (cls === 'DragDetector') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.Enabled !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Enabled">${Boolean(merged.Enabled) ? 'true' : 'false'}</bool>`);
      }
      for (const fKey of [
        'MaxActivationDistance',
        'MaxForce',
        'MaxTorque',
        'MinDragTranslation',
        'MaxDragTranslation',
        'MinDragAngle',
        'MaxDragAngle',
      ] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      const axis = parseVec3Override(merged.Axis);
      if (axis) propLines.push(formatVector3Xml(fieldIndent, 'Axis', axis));
    } else if (cls === 'ScreenGui') {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      if (merged.Enabled !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Enabled">${Boolean(merged.Enabled) ? 'true' : 'false'}</bool>`);
      }
      if (merged.ResetOnSpawn !== undefined) {
        propLines.push(
          `${fieldIndent}<bool name="ResetOnSpawn">${Boolean(merged.ResetOnSpawn) ? 'true' : 'false'}</bool>`,
        );
      }
      if (merged.IgnoreGuiInset !== undefined) {
        propLines.push(
          `${fieldIndent}<bool name="IgnoreGuiInset">${Boolean(merged.IgnoreGuiInset) ? 'true' : 'false'}</bool>`,
        );
      }
      if (merged.DisplayOrder !== undefined && Number.isFinite(Number(merged.DisplayOrder))) {
        propLines.push(
          `${fieldIndent}<int name="DisplayOrder">${Math.trunc(Number(merged.DisplayOrder))}</int>`,
        );
      }
      if (merged.ZIndexBehavior !== undefined) {
        const zb = resolveEnumToken(merged.ZIndexBehavior, ZINDEX_BEHAVIOR_TOKENS, ZINDEX_BEHAVIOR_TOKENS.Sibling);
        propLines.push(`${fieldIndent}<token name="ZIndexBehavior">${zb}</token>`);
      }
    } else if (GUI_OBJECT_CLASSES.has(cls)) {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const bg = parseColorOverrideRgb(merged.BackgroundColor3);
      if (bg) propLines.push(formatColor3Xml(fieldIndent, 'BackgroundColor3', bg));
      if (merged.BackgroundTransparency !== undefined && Number.isFinite(Number(merged.BackgroundTransparency))) {
        propLines.push(
          `${fieldIndent}<float name="BackgroundTransparency">${fmtFloat(Number(merged.BackgroundTransparency), 4)}</float>`,
        );
      }
      const ap = parseVec2Override(merged.AnchorPoint);
      if (ap) propLines.push(formatVector2Xml(fieldIndent, 'AnchorPoint', ap.x, ap.y));
      const guiPos = parseUDim2Override(merged.Position);
      if (guiPos) propLines.push(formatUDim2Xml(fieldIndent, 'Position', guiPos));
      const guiSize = parseUDim2Override(merged.Size);
      if (guiSize) propLines.push(formatUDim2Xml(fieldIndent, 'Size', guiSize));
      if (merged.Visible !== undefined) {
        propLines.push(`${fieldIndent}<bool name="Visible">${Boolean(merged.Visible) ? 'true' : 'false'}</bool>`);
      }
      for (const bKey of ['ClipsDescendants', 'TextScaled', 'TextWrapped', 'RichText'] as const) {
        if (merged[bKey] !== undefined) {
          propLines.push(`${fieldIndent}<bool name="${bKey}">${Boolean(merged[bKey]) ? 'true' : 'false'}</bool>`);
        }
      }
      for (const iKey of ['ZIndex', 'LayoutOrder', 'BorderSizePixel'] as const) {
        if (merged[iKey] !== undefined && Number.isFinite(Number(merged[iKey]))) {
          propLines.push(`${fieldIndent}<int name="${iKey}">${Math.trunc(Number(merged[iKey]))}</int>`);
        }
      }
      if (typeof merged.Text === 'string') {
        propLines.push(`${fieldIndent}<string name="Text">${escapeXml(merged.Text)}</string>`);
      }
      const tc = parseColorOverrideRgb(merged.TextColor3);
      if (tc) propLines.push(formatColor3Xml(fieldIndent, 'TextColor3', tc));
      if (merged.TextSize !== undefined && Number.isFinite(Number(merged.TextSize))) {
        propLines.push(
          `${fieldIndent}<float name="TextSize">${fmtFloat(Number(merged.TextSize), 4)}</float>`,
        );
      }
      if (merged.TextXAlignment !== undefined) {
        const tx = resolveEnumToken(merged.TextXAlignment, TEXT_X_ALIGNMENT_TOKENS, TEXT_X_ALIGNMENT_TOKENS.Center);
        propLines.push(`${fieldIndent}<token name="TextXAlignment">${tx}</token>`);
      }
      if (merged.TextYAlignment !== undefined) {
        const ty = resolveEnumToken(merged.TextYAlignment, TEXT_Y_ALIGNMENT_TOKENS, TEXT_Y_ALIGNMENT_TOKENS.Center);
        propLines.push(`${fieldIndent}<token name="TextYAlignment">${ty}</token>`);
      }
      if (merged.ScaleType !== undefined) {
        const stTok = resolveEnumToken(merged.ScaleType, SCALE_TYPE_TOKENS, SCALE_TYPE_TOKENS.Stretch);
        propLines.push(`${fieldIndent}<token name="ScaleType">${stTok}</token>`);
      }
      if (merged.AutomaticSize !== undefined) {
        const asTok = resolveEnumToken(merged.AutomaticSize, AUTOMATIC_SIZE_TOKENS, AUTOMATIC_SIZE_TOKENS.None);
        propLines.push(`${fieldIndent}<token name="AutomaticSize">${asTok}</token>`);
      }
      if (merged.Font !== undefined) {
        const fTok = resolveEnumToken(merged.Font, FONT_ENUM_TOKENS, FONT_ENUM_TOKENS.SourceSans);
        propLines.push(`${fieldIndent}<token name="Font">${fTok}</token>`);
      }
      if (merged.FontFace && typeof merged.FontFace === 'object' && !Array.isArray(merged.FontFace)) {
        const ff = merged.FontFace as Record<string, unknown>;
        const fam = typeof ff.family === 'string' && ff.family.trim() ? ff.family.trim() : '';
        if (fam) {
          const weight = Number.isFinite(Number(ff.weight)) ? Math.trunc(Number(ff.weight)) : 400;
          const style = typeof ff.style === 'string' && ff.style.trim() ? ff.style.trim() : 'Normal';
          propLines.push(
            `${fieldIndent}<Font name="FontFace"><Family><url>${escapeXml(fam)}</url></Family><Weight>${weight}</Weight><Style>${escapeXml(style)}</Style></Font>`,
          );
        }
      }
      if (typeof merged.Image === 'string') {
        propLines.push(formatContentXml(fieldIndent, 'Image', merged.Image));
      }
      if (cls === 'TextBox') {
        if (typeof merged.PlaceholderText === 'string') {
          propLines.push(
            `${fieldIndent}<string name="PlaceholderText">${escapeXml(merged.PlaceholderText)}</string>`,
          );
        }
        const ptc = parseColorOverrideRgb(merged.PlaceholderColor3);
        if (ptc) propLines.push(formatColor3Xml(fieldIndent, 'PlaceholderColor3', ptc));
        for (const bKey of ['ClearTextOnFocus', 'MultiLine', 'TextEditable'] as const) {
          if (merged[bKey] !== undefined) {
            propLines.push(`${fieldIndent}<bool name="${bKey}">${Boolean(merged[bKey]) ? 'true' : 'false'}</bool>`);
          }
        }
      } else if (cls === 'ScrollingFrame') {
        const cs = parseUDim2Override(merged.CanvasSize);
        if (cs) propLines.push(formatUDim2Xml(fieldIndent, 'CanvasSize', cs));
        if (merged.ScrollBarThickness !== undefined && Number.isFinite(Number(merged.ScrollBarThickness))) {
          propLines.push(
            `${fieldIndent}<int name="ScrollBarThickness">${Math.trunc(Number(merged.ScrollBarThickness))}</int>`,
          );
        }
        const sbColor = parseColorOverrideRgb(merged.ScrollBarImageColor3);
        if (sbColor) propLines.push(formatColor3Xml(fieldIndent, 'ScrollBarImageColor3', sbColor));
        if (merged.ScrollingEnabled !== undefined) {
          propLines.push(
            `${fieldIndent}<bool name="ScrollingEnabled">${Boolean(merged.ScrollingEnabled) ? 'true' : 'false'}</bool>`,
          );
        }
        if (merged.AutomaticCanvasSize !== undefined) {
          const acs = resolveEnumToken(
            merged.AutomaticCanvasSize,
            AUTOMATIC_SIZE_TOKENS,
            AUTOMATIC_SIZE_TOKENS.None,
          );
          propLines.push(`${fieldIndent}<token name="AutomaticCanvasSize">${acs}</token>`);
        }
        if (merged.CanvasPosition !== undefined) {
          const cp = parseVec2Override(merged.CanvasPosition);
          if (cp) propLines.push(formatVector2Xml(fieldIndent, 'CanvasPosition', cp.x, cp.y));
        }
      }
    } else if (VALUE_BASE_CLASSES.has(cls)) {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const val = merged.Value;
      if (val !== undefined) {
        if (cls === 'StringValue') {
          propLines.push(`${fieldIndent}<string name="Value">${escapeXml(String(val))}</string>`);
        } else if (cls === 'NumberValue' && Number.isFinite(Number(val))) {
          propLines.push(`${fieldIndent}<double name="Value">${fmtFloat(Number(val), 8)}</double>`);
        } else if (cls === 'IntValue' && Number.isFinite(Number(val))) {
          propLines.push(`${fieldIndent}<int64 name="Value">${Math.trunc(Number(val))}</int64>`);
        } else if (cls === 'BoolValue') {
          propLines.push(`${fieldIndent}<bool name="Value">${Boolean(val) ? 'true' : 'false'}</bool>`);
        } else if (cls === 'Color3Value') {
          const c = parseColorOverrideRgb(val);
          if (c) propLines.push(formatColor3Xml(fieldIndent, 'Value', c));
        } else if (cls === 'Vector3Value') {
          const v = parseVec3Override(val);
          if (v) propLines.push(formatVector3Xml(fieldIndent, 'Value', v));
        } else if (cls === 'CFrameValue') {
          const cf = parseCFrameOverride(val);
          if (cf) {
            propLines.push(
              formatCFrameXml(fieldIndent, 'Value', cf.x, cf.y, cf.z, cf.rx, cf.ry, cf.rz),
            );
          }
        } else if (cls === 'BrickColorValue' && Number.isFinite(Number(val))) {
          propLines.push(`${fieldIndent}<int name="Value">${Math.trunc(Number(val))}</int>`);
        } else if (cls === 'ObjectValue') {
          const refObj = resolvePartRef(val);
          propLines.push(
            `${fieldIndent}<Ref name="Value">${escapeXml(refObj ? refObj.ref : 'null')}</Ref>`,
          );
        }
      }
    } else if (isJointClass(cls)) {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      const rawPart0 =
        override?.Part0 ??
        node.Part0 ??
        node.part0 ??
        node.part0Id ??
        (partById.has(node.parentId) ? node.parentId : undefined);
      const rawPart1 = override?.Part1 ?? node.Part1 ?? node.part1 ?? node.part1Id;
      const resolved0 = resolvePartRef(rawPart0);
      const resolved1 = resolvePartRef(rawPart1);

      propLines.push(
        `${fieldIndent}<Ref name="Part0">${escapeXml(resolved0 ? resolved0.ref : 'null')}</Ref>`,
      );
      propLines.push(
        `${fieldIndent}<Ref name="Part1">${escapeXml(resolved1 ? resolved1.ref : 'null')}</Ref>`,
      );
      const att0 = resolvePartRef(merged.Attachment0);
      const att1 = resolvePartRef(merged.Attachment1);
      if (att0 || att1) {
        propLines.push(
          `${fieldIndent}<Ref name="Attachment0">${escapeXml(att0 ? att0.ref : 'null')}</Ref>`,
        );
        propLines.push(
          `${fieldIndent}<Ref name="Attachment1">${escapeXml(att1 ? att1.ref : 'null')}</Ref>`,
        );
      }
      const c0 = parseCFrameOverride(merged.C0);
      if (c0) {
        propLines.push(formatCFrameXml(fieldIndent, 'C0', c0.x, c0.y, c0.z, c0.rx, c0.ry, c0.rz));
      }
      const c1 = parseCFrameOverride(merged.C1);
      if (c1) {
        propLines.push(formatCFrameXml(fieldIndent, 'C1', c1.x, c1.y, c1.z, c1.rx, c1.ry, c1.rz));
      }
      if (merged.ActuatorType !== undefined) {
        const at = resolveEnumToken(merged.ActuatorType, ACTUATOR_TYPE_TOKENS, ACTUATOR_TYPE_TOKENS.None);
        propLines.push(`${fieldIndent}<token name="ActuatorType">${at}</token>`);
      }
      for (const bKey of ['Enabled', 'Visible', 'LimitsEnabled', 'WinchEnabled'] as const) {
        if (merged[bKey] !== undefined) {
          propLines.push(`${fieldIndent}<bool name="${bKey}">${Boolean(merged[bKey]) ? 'true' : 'false'}</bool>`);
        }
      }
      for (const fKey of [
        'LowerAngle',
        'UpperAngle',
        'AngularVelocity',
        'MotorMaxTorque',
        'MotorMaxAcceleration',
        'ServoMaxTorque',
        'TargetAngle',
        'Length',
        'Restitution',
        'FreeLength',
        'Stiffness',
        'Damping',
        'MaxForce',
        'MinLength',
        'MaxLength',
        'Thickness',
        'WinchTarget',
      ] as const) {
        if (merged[fKey] !== undefined && Number.isFinite(Number(merged[fKey]))) {
          propLines.push(`${fieldIndent}<float name="${fKey}">${fmtFloat(Number(merged[fKey]), 4)}</float>`);
        }
      }
      if (resolved0 || resolved1) {
        const note0 = sanitizeXmlComment(resolved0 ? resolved0.label : 'nil');
        const note1 = sanitizeXmlComment(resolved1 ? resolved1.label : 'nil');
        propLines.push(`${fieldIndent}<!-- Joint Part0=${note0} Part1=${note1} -->`);
      }
    } else if (override || node.properties) {
      const merged = { ...(node.properties || {}), ...(override || {}) };
      for (const [k, v] of Object.entries(merged)) {
        if (
          !k ||
          k === 'Name' ||
          k === 'ClassName' ||
          k === 'Parent' ||
          k === 'Archivable' ||
          k === 'Tags' ||
          k === 'Attributes' ||
          k === 'UniqueId' ||
          k === 'Capabilities' ||
          v === undefined ||
          v === null
        ) {
          continue;
        }
        if (typeof v === 'boolean') {
          propLines.push(`${fieldIndent}<bool name="${escapeXml(k)}">${v ? 'true' : 'false'}</bool>`);
        } else if (typeof v === 'number' && Number.isFinite(v)) {
          propLines.push(`${fieldIndent}<float name="${escapeXml(k)}">${fmtFloat(v, 4)}</float>`);
        } else if (typeof v === 'string') {
          propLines.push(`${fieldIndent}<string name="${escapeXml(k)}">${escapeXml(v)}</string>`);
        }
      }
    }

    const lines: string[] = [];
    lines.push(`${indent}<Item class="${escapeXml(cls)}" referent="${escapeXml(ref)}">`);
    lines.push(`${propIndent}<Properties>`);
    lines.push(...propLines);
    lines.push(`${propIndent}</Properties>`);

    const kids = childrenByParent.get(node.id) || [];
    for (const child of kids) {
      const rendered = renderNode(child, depth + 1);
      if (rendered) lines.push(rendered);
    }

    lines.push(`${indent}</Item>`);
    return lines.join('\n');
  };

  const renderedRoots = roots
    .map((root) => renderNode(root, 1))
    .filter((block) => block.length > 0);

  // Recover any nodes trapped in a multi-node parent cycle so no instances are silently dropped.
  for (const node of allNodes) {
    if (!visited.has(node.id)) {
      const block = renderNode(node, 1);
      if (block) renderedRoots.push(block);
    }
  }

  const metaLines: string[] = [];
  let hasExplicitAutoJoints = false;
  if (st?.meta) {
    const entries =
      typeof (st.meta as ReadonlyMap<string, string>).entries === 'function'
        ? Array.from((st.meta as ReadonlyMap<string, string>).entries())
        : Object.entries(st.meta as Record<string, string>);
    for (const [mk, mv] of entries) {
      if (!mk) continue;
      if (mk === 'ExplicitAutoJoints') hasExplicitAutoJoints = true;
      metaLines.push(`  <Meta name="${escapeXml(mk)}">${escapeXml(String(mv))}</Meta>`);
    }
  }
  if (!hasExplicitAutoJoints) {
    metaLines.unshift('  <Meta name="ExplicitAutoJoints">true</Meta>');
  }

  const sharedStringLines: string[] = [];
  if (st?.sharedStrings) {
    const entries =
      typeof (st.sharedStrings as ReadonlyMap<string, string>).entries === 'function'
        ? Array.from((st.sharedStrings as ReadonlyMap<string, string>).entries())
        : Object.entries(st.sharedStrings as Record<string, string>);
    const valid = entries.filter(([md5]) => Boolean(md5));
    if (valid.length > 0) {
      sharedStringLines.push('  <SharedStrings>');
      for (const [md5, b64] of valid) {
        sharedStringLines.push(`    <SharedString md5="${escapeXml(md5)}">${escapeXml(String(b64))}</SharedString>`);
      }
      sharedStringLines.push('  </SharedStrings>');
    }
  }

  return [
    '<?xml version="1.0" encoding="utf-8"?>',
    '<roblox xmlns:xmime="http://www.w3.org/2005/05/xmlmime" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" xsi:noNamespaceSchemaLocation="http://www.roblox.com/roblox.xsd" version="4">',
    '  <External>null</External>',
    '  <External>nil</External>',
    ...metaLines,
    ...renderedRoots,
    ...sharedStringLines,
    '</roblox>',
    '',
  ].join('\n');
}

export function unescapeXml(value: string): string {
  const s = String(value);
  if (s.indexOf('&') === -1) return s;
  return s.replace(
    /&(#x[0-9a-fA-F]+|#\d+|amp|lt|gt|quot|apos);/g,
    (match, entity: string) => {
      switch (entity) {
        case 'amp':
          return '&';
        case 'lt':
          return '<';
        case 'gt':
          return '>';
        case 'quot':
          return '"';
        case 'apos':
          return "'";
        default:
          if (entity.startsWith('#x') || entity.startsWith('#X')) {
            const cp = Number.parseInt(entity.slice(2), 16);
            return Number.isFinite(cp) && cp >= 0 && cp <= 0x10ffff ? String.fromCodePoint(cp) : match;
          }
          if (entity.startsWith('#')) {
            const cp = Number.parseInt(entity.slice(1), 10);
            return Number.isFinite(cp) && cp >= 0 && cp <= 0x10ffff ? String.fromCodePoint(cp) : match;
          }
          return match;
      }
    },
  );
}

/**
 * Converts a 3x3 row-major rotation matrix from a Roblox CoordinateFrame back
 * into intrinsic XYZ Euler angles in degrees, inverting eulerDegToRotationMatrix.
 */
export function rotationMatrixToEulerDeg(
  m: RotationMatrix3x3,
): { rx: number; ry: number; rz: number } {
  const radToDeg = 180 / Math.PI;
  const r02 = Math.max(-1, Math.min(1, Number.isFinite(m.r02) ? m.r02 : 0));
  const ry = Math.asin(r02);
  let rx = 0;
  let rz = 0;

  if (Math.abs(r02) < 0.9999999) {
    rx = Math.atan2(cleanZero(-m.r12), cleanZero(m.r22));
    rz = Math.atan2(cleanZero(-m.r01), cleanZero(m.r00));
  } else {
    // Gimbal lock (ry = +/-90 deg): fix rz = 0 and solve rx from r21 / r11.
    rz = 0;
    rx = Math.atan2(cleanZero(m.r21), cleanZero(m.r11));
  }

  return {
    rx: cleanZero(rx * radToDeg),
    ry: cleanZero(ry * radToDeg),
    rz: cleanZero(rz * radToDeg),
  };
}

/**
 * Unpacks Roblox's Color3uint8 unsigned 32-bit integer into 0..255 RGB channels.
 */
export function color3uint8ToRgb(packed: number): { r: number; g: number; b: number } {
  const u = (Number.isFinite(packed) ? packed : 0xffa3a2a5) >>> 0;
  return {
    r: (u >>> 16) & 0xff,
    g: (u >>> 8) & 0xff,
    b: u & 0xff,
  };
}

interface XmlElementNode {
  tag: string;
  attrs: Record<string, string>;
  children: XmlElementNode[];
  textParts: string[];
}

const XML_ATTR_RE = /([A-Za-z_][\w:.-]*)\s*=\s*(?:"([^"]*)"|'([^']*)')/g;

function parseXmlAttrs(raw: string): Record<string, string> {
  const attrs: Record<string, string> = {};
  XML_ATTR_RE.lastIndex = 0;
  let m: RegExpExecArray | null;
  while ((m = XML_ATTR_RE.exec(raw)) !== null) {
    const val = m[2] !== undefined ? m[2] : m[3] || '';
    attrs[m[1]] = val.indexOf('&') === -1 ? val : unescapeXml(val);
  }
  return attrs;
}

function parseXmlDocument(xml: string): XmlElementNode[] {
  const src = xml.charCodeAt(0) === 0xfeff ? xml.slice(1) : xml;
  const len = src.length;
  let pos = 0;

  const roots: XmlElementNode[] = [];
  const stack: XmlElementNode[] = [];

  while (pos < len) {
    const lt = src.indexOf('<', pos);
    if (lt === -1) {
      if (stack.length > 0 && pos < len) {
        const tail = src.slice(pos);
        stack[stack.length - 1].textParts.push(tail.indexOf('&') === -1 ? tail : unescapeXml(tail));
      }
      break;
    }

    if (lt > pos && stack.length > 0) {
      const top = stack[stack.length - 1];
      if (top.tag !== 'Item' && top.tag !== 'Properties' && top.tag !== 'roblox') {
        const seg = src.slice(pos, lt);
        top.textParts.push(seg.indexOf('&') === -1 ? seg : unescapeXml(seg));
      }
    }

    const ch1 = src.charCodeAt(lt + 1);

    if (ch1 === 47) {
      // Closing tag </Tag>
      const gt = src.indexOf('>', lt + 2);
      if (gt === -1) break;
      const closeTag = src.slice(lt + 2, gt).trim();
      for (let i = stack.length - 1; i >= 0; i--) {
        if (stack[i].tag === closeTag) {
          stack.length = i;
          break;
        }
      }
      pos = gt + 1;
      continue;
    }

    if (ch1 === 33) {
      // <! ... > : CDATA, comment, or DOCTYPE
      if (src.startsWith('<![CDATA[', lt)) {
        const end = src.indexOf(']]>', lt + 9);
        if (end === -1) {
          if (stack.length > 0) {
            stack[stack.length - 1].textParts.push(src.slice(lt + 9));
          }
          break;
        }
        if (stack.length > 0) {
          stack[stack.length - 1].textParts.push(src.slice(lt + 9, end));
        }
        pos = end + 3;
        continue;
      }
      if (src.startsWith('<!--', lt)) {
        const end = src.indexOf('-->', lt + 4);
        pos = end === -1 ? len : end + 3;
        continue;
      }
      const end = src.indexOf('>', lt + 2);
      pos = end === -1 ? len : end + 1;
      continue;
    }

    if (ch1 === 63) {
      // <? ... ?> processing instruction
      const end = src.indexOf('?>', lt + 2);
      pos = end === -1 ? len : end + 2;
      continue;
    }

    // Opening or self-closing tag: scan to matching '>' outside quotes.
    let i = lt + 1;
    let quote = 0;
    while (i < len) {
      const ch = src.charCodeAt(i);
      if (quote !== 0) {
        if (ch === quote) quote = 0;
      } else if (ch === 34 || ch === 39) {
        quote = ch;
      } else if (ch === 62) {
        break;
      }
      i++;
    }
    if (i >= len) break;

    let endIdx = i;
    const selfClosing = endIdx > lt + 1 && src.charCodeAt(endIdx - 1) === 47;
    if (selfClosing) endIdx--;

    let startIdx = lt + 1;
    while (startIdx < endIdx && src.charCodeAt(startIdx) <= 32) startIdx++;
    while (endIdx > startIdx && src.charCodeAt(endIdx - 1) <= 32) endIdx--;

    let tagEnd = startIdx;
    while (tagEnd < endIdx && src.charCodeAt(tagEnd) > 32) tagEnd++;
    const tag = src.slice(startIdx, tagEnd);

    if (tag) {
      const el: XmlElementNode = {
        tag,
        attrs: tagEnd < endIdx ? parseXmlAttrs(src.slice(tagEnd, endIdx)) : {},
        children: [],
        textParts: [],
      };
      if (stack.length > 0) {
        stack[stack.length - 1].children.push(el);
      } else {
        roots.push(el);
      }
      if (!selfClosing) {
        stack.push(el);
      }
    }

    pos = i + 1;
  }

  return roots;
}

function getElementText(el: XmlElementNode): string {
  return el.textParts.join('');
}

function getChildFloat(el: XmlElementNode, tagName: string, fallback: number): number {
  for (const child of el.children) {
    if (child.tag === tagName) {
      const n = Number(getElementText(child).trim());
      return Number.isFinite(n) ? n : fallback;
    }
  }
  return fallback;
}

function parseBoolText(raw: string): boolean {
  const s = raw.trim().toLowerCase();
  return s === 'true' || s === '1';
}

function decodeMaterialValue(raw: string): string {
  const trimmed = raw.trim();
  if (!trimmed) return 'Plastic';
  const asNum = Number(trimmed);
  if (Number.isFinite(asNum)) {
    return MATERIAL_TOKEN_TO_NAME[Math.trunc(asNum)] ?? 'Plastic';
  }
  if (trimmed in MATERIAL_ENUM_TOKENS) return trimmed;
  const lower = trimmed.toLowerCase();
  for (const key of Object.keys(MATERIAL_ENUM_TOKENS)) {
    if (key.toLowerCase() === lower) return key;
  }
  return trimmed;
}

function decodeFaceValue(raw: string): string {
  const trimmed = raw.trim();
  if (!trimmed) return 'Front';
  const asNum = Number(trimmed);
  if (Number.isFinite(asNum)) {
    return NORMAL_ID_TOKEN_TO_NAME[Math.trunc(asNum)] ?? 'Front';
  }
  if (trimmed in NORMAL_ID_TOKENS) return trimmed;
  const lower = trimmed.toLowerCase();
  for (const key of Object.keys(NORMAL_ID_TOKENS)) {
    if (key.toLowerCase() === lower) return key;
  }
  return 'Front';
}

function decodePartTypeValue(raw: string): string {
  const trimmed = raw.trim();
  if (!trimmed) return 'Block';
  const asNum = Number(trimmed);
  if (Number.isFinite(asNum)) {
    return PART_TYPE_TOKEN_TO_NAME[Math.trunc(asNum)] ?? 'Block';
  }
  if (trimmed in PART_TYPE_TOKENS) return trimmed;
  const lower = trimmed.toLowerCase();
  if (lower === 'sphere') return 'Ball';
  for (const key of Object.keys(PART_TYPE_TOKENS)) {
    if (key.toLowerCase() === lower) return key;
  }
  return 'Block';
}

function extractContentUrl(prop: XmlElementNode, fallbackText: string): string {
  if (prop.tag === 'Content') {
    const urlEl = prop.children.find((c) => c.tag === 'url' || c.tag === 'uri');
    if (urlEl) return getElementText(urlEl).trim();
    if (prop.children.length === 0) return fallbackText.trim();
    return '';
  }
  return fallbackText.trim();
}

/**
 * Mirrors `Serializer::checkHeaderForXML` (`0x01665c60`): rejects binary
 * `"<roblox!"` streams and detects XML `.rbxlx`/`.rbxmx` payloads.
 */
export function isRbxlxXml(input: string | Uint8Array): boolean {
  if (typeof input === 'string') {
    const trimmed = (input.charCodeAt(0) === 0xfeff ? input.slice(1) : input).trimStart();
    if (trimmed.startsWith('<roblox!')) return false;
    return trimmed.startsWith('<?xml') || /^<roblox[\s>]/i.test(trimmed);
  }
  if (input instanceof Uint8Array) {
    if (
      input.length >= 8 &&
      input[0] === 0x3c &&
      input[1] === 0x72 &&
      input[2] === 0x6f &&
      input[3] === 0x62 &&
      input[4] === 0x6c &&
      input[5] === 0x6f &&
      input[6] === 0x78 &&
      input[7] === 0x21
    ) {
      return false;
    }
    const head = new TextDecoder('utf-8', { fatal: false })
      .decode(input.subarray(0, Math.min(input.length, 256)));
    return isRbxlxXml(head);
  }
  return false;
}

function setParsedProp(item: ParsedRbxlxItem, key: string, value: unknown): void {
  if (!item.properties) item.properties = {};
  item.properties[key] = value;
}

/**
 * Pure TypeScript Roblox XML place (.rbxlx) importer.
 * Parses nested <Item> trees, <Properties>, CFrame rotation matrices,
 * Color3uint8, Material/Face tokens, ProtectedString CDATA scripts,
 * Content URLs, and Part0/Part1 <Ref> references without DOMParser.
 */
export function parseRbxlxToPlace(xml: string): ParsedRbxlxPlace {
  const items: ParsedRbxlxItem[] = [];
  const roots: ParsedRbxlxItem[] = [];
  const scriptSources = new Map<number, string>();
  const serviceMap = new Map<string, ParsedRbxlxItem>();
  const referentMap = new Map<string, ParsedRbxlxItem>();
  const meta = new Map<string, string>();
  const sharedStrings = new Map<string, string>();

  if (typeof xml !== 'string' || !xml.trim()) {
    return { items, roots, scriptSources, serviceMap, referentMap, meta, sharedStrings };
  }

  const docRoots = parseXmlDocument(xml);
  const robloxEl = docRoots.find((el) => el.tag === 'roblox') || docRoots[0];
  if (!robloxEl) {
    return { items, roots, scriptSources, serviceMap, referentMap, meta, sharedStrings };
  }

  if (robloxEl.tag === 'roblox') {
    for (const child of robloxEl.children) {
      if (child.tag === 'Meta' && child.attrs.name) {
        meta.set(child.attrs.name, getElementText(child).trim());
      } else if (child.tag === 'SharedStrings') {
        for (const ss of child.children) {
          if (ss.tag === 'SharedString' && ss.attrs.md5) {
            sharedStrings.set(ss.attrs.md5, getElementText(ss).trim());
          }
        }
      }
    }
  }

  let nextId = 1;

  const walkItem = (el: XmlElementNode, parentId: number, depth = 0): ParsedRbxlxItem => {
    const id = nextId++;
    const className = el.attrs.class || 'Instance';
    const rawRef = (el.attrs.referent || '').trim();
    const referent = rawRef && rawRef !== 'null' && rawRef !== 'nil' ? rawRef : `RBX${id}`;

    const item: ParsedRbxlxItem = {
      id,
      parentId,
      referent,
      className,
      name: className,
      children: [],
    };

    const propsEl = el.children.find((c) => c.tag === 'Properties');
    if (propsEl) {
      let colorPriority = 0; // 0=none, 1=BrickColor, 2=Color3, 3=Color3uint8
      for (const prop of propsEl.children) {
        const propName = prop.attrs.name || '';
        const text = getElementText(prop);

        if (propName === 'Name' && (prop.tag === 'string' || prop.tag === 'ProtectedString')) {
          item.name = text || className;
        } else if (propName === 'CFrame' && prop.tag === 'CoordinateFrame') {
          item.x = getChildFloat(prop, 'X', 0);
          item.y = getChildFloat(prop, 'Y', 0);
          item.z = getChildFloat(prop, 'Z', 0);
          const euler = rotationMatrixToEulerDeg({
            r00: getChildFloat(prop, 'R00', 1),
            r01: getChildFloat(prop, 'R01', 0),
            r02: getChildFloat(prop, 'R02', 0),
            r10: getChildFloat(prop, 'R10', 0),
            r11: getChildFloat(prop, 'R11', 1),
            r12: getChildFloat(prop, 'R12', 0),
            r20: getChildFloat(prop, 'R20', 0),
            r21: getChildFloat(prop, 'R21', 0),
            r22: getChildFloat(prop, 'R22', 1),
          });
          item.rx = euler.rx;
          item.ry = euler.ry;
          item.rz = euler.rz;
        } else if ((propName === 'size' || propName === 'Size') && prop.tag === 'Vector3') {
          item.sx = getChildFloat(prop, 'X', 4);
          item.sy = getChildFloat(prop, 'Y', 1);
          item.sz = getChildFloat(prop, 'Z', 2);
        } else if (propName === 'Color3uint8' && prop.tag === 'Color3uint8') {
          const packed = Number(text.trim());
          if (Number.isFinite(packed)) {
            const rgb = color3uint8ToRgb(packed);
            item.r = rgb.r;
            item.g = rgb.g;
            item.b = rgb.b;
            colorPriority = 3;
          }
        } else if ((propName === 'Color' || propName === 'Color3') && prop.tag === 'Color3') {
          const cr = getChildFloat(prop, 'R', 163 / 255);
          const cg = getChildFloat(prop, 'G', 162 / 255);
          const cb = getChildFloat(prop, 'B', 165 / 255);
          const r8 = Math.max(0, Math.min(255, Math.round(cr * 255)));
          const g8 = Math.max(0, Math.min(255, Math.round(cg * 255)));
          const b8 = Math.max(0, Math.min(255, Math.round(cb * 255)));
          if (colorPriority < 2) {
            item.r = r8;
            item.g = g8;
            item.b = b8;
            colorPriority = 2;
          }
          setParsedProp(item, propName, rgbToHexString(r8, g8, b8));
        } else if (propName === 'BrickColor' && prop.tag === 'int') {
          const bcId = Number(text.trim());
          if (Number.isFinite(bcId)) {
            const idInt = Math.trunc(bcId);
            if (colorPriority < 1) {
              const rgb = BRICK_COLOR_RGB[idInt];
              if (rgb) {
                item.r = rgb[0];
                item.g = rgb[1];
                item.b = rgb[2];
                colorPriority = 1;
              }
            }
            setParsedProp(item, 'BrickColor', idInt);
          }
        } else if (propName === 'Material' && (prop.tag === 'token' || prop.tag === 'string')) {
          item.material = decodeMaterialValue(text);
        } else if (propName === 'BaseMaterial' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(item, 'BaseMaterial', decodeMaterialValue(text));
        } else if (
          (propName === 'shape' || propName === 'Shape') &&
          (prop.tag === 'token' || prop.tag === 'string')
        ) {
          item.shape = decodePartTypeValue(text);
        } else if (propName === 'MaterialVariant' && prop.tag === 'string') {
          const mv = text.trim();
          if (mv) {
            item.materialVariant = mv;
            setParsedProp(item, 'MaterialVariant', mv);
          }
        } else if (propName === 'TargetSurface' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(item, 'TargetSurface', decodeFaceValue(text));
        } else if (propName === 'CollisionGroup' && prop.tag === 'string') {
          const cg = text.trim();
          if (cg) item.collisionGroup = cg;
        } else if (
          propName === 'Transparency' &&
          (prop.tag === 'float' || prop.tag === 'double')
        ) {
          const tr = Number(text.trim());
          if (Number.isFinite(tr)) {
            item.transparency = Math.max(0, Math.min(1, tr));
          }
        } else if (
          propName === 'Reflectance' &&
          (prop.tag === 'float' || prop.tag === 'double')
        ) {
          const rf = Number(text.trim());
          if (Number.isFinite(rf)) {
            item.reflectance = Math.max(0, Math.min(1, rf));
          }
        } else if (propName === 'Anchored' && prop.tag === 'bool') {
          item.anchored = parseBoolText(text);
        } else if (propName === 'CanCollide' && prop.tag === 'bool') {
          item.canCollide = parseBoolText(text);
        } else if (propName === 'CanTouch' && prop.tag === 'bool') {
          item.canTouch = parseBoolText(text);
        } else if (propName === 'CanQuery' && prop.tag === 'bool') {
          item.canQuery = parseBoolText(text);
        } else if (propName === 'CastShadow' && prop.tag === 'bool') {
          item.castShadow = parseBoolText(text);
        } else if (propName === 'Locked' && prop.tag === 'bool') {
          item.locked = parseBoolText(text);
        } else if (propName === 'Massless' && prop.tag === 'bool') {
          item.massless = parseBoolText(text);
        } else if (propName === 'Archivable' && prop.tag === 'bool') {
          item.archivable = parseBoolText(text);
        } else if (propName === 'Disabled' && prop.tag === 'bool') {
          item.disabled = parseBoolText(text);
        } else if (propName === 'RunContext' && (prop.tag === 'token' || prop.tag === 'string')) {
          item.runContext = decodeEnumValue(
            text,
            RUN_CONTEXT_TOKENS,
            RUN_CONTEXT_TOKEN_TO_NAME,
            'Legacy',
          );
          setParsedProp(item, 'RunContext', item.runContext);
        } else if (
          propName === 'Source' &&
          (prop.tag === 'ProtectedString' || prop.tag === 'string')
        ) {
          item.source = text;
        } else if (propName === 'Face' && (prop.tag === 'token' || prop.tag === 'string')) {
          item.face = decodeFaceValue(text);
        } else if (
          (propName === 'Texture' || propName === 'TextureContent') &&
          (prop.tag === 'Content' || prop.tag === 'string')
        ) {
          const url = extractContentUrl(prop, text);
          if (propName === 'Texture' || !item.texture) {
            item.texture = url;
          }
        } else if (
          (propName === 'SoundId' || propName === 'AudioContent') &&
          (prop.tag === 'Content' || prop.tag === 'string')
        ) {
          const url = extractContentUrl(prop, text);
          if (propName === 'SoundId' || !item.soundId) {
            item.soundId = url;
            setParsedProp(item, 'SoundId', url);
          }
        } else if (
          propName === 'StudsPerTileU' &&
          (prop.tag === 'float' || prop.tag === 'double')
        ) {
          const v = Number(text.trim());
          if (Number.isFinite(v)) item.studsPerTileU = v;
        } else if (
          propName === 'StudsPerTileV' &&
          (prop.tag === 'float' || prop.tag === 'double')
        ) {
          const v = Number(text.trim());
          if (Number.isFinite(v)) item.studsPerTileV = v;
        } else if (
          propName === 'OffsetStudsU' &&
          (prop.tag === 'float' || prop.tag === 'double')
        ) {
          const v = Number(text.trim());
          if (Number.isFinite(v)) {
            item.offsetStudsU = v;
            setParsedProp(item, 'OffsetStudsU', v);
          }
        } else if (
          propName === 'OffsetStudsV' &&
          (prop.tag === 'float' || prop.tag === 'double')
        ) {
          const v = Number(text.trim());
          if (Number.isFinite(v)) {
            item.offsetStudsV = v;
            setParsedProp(item, 'OffsetStudsV', v);
          }
        } else if (propName === 'Part0' && prop.tag === 'Ref') {
          const refVal = text.trim();
          if (refVal && refVal !== 'null' && refVal !== 'nil') {
            item.part0Ref = refVal;
          }
        } else if (propName === 'Part1' && prop.tag === 'Ref') {
          const refVal = text.trim();
          if (refVal && refVal !== 'null' && refVal !== 'nil') {
            item.part1Ref = refVal;
          }
        } else if (propName === 'Attachment0' && prop.tag === 'Ref') {
          const refVal = text.trim();
          if (refVal && refVal !== 'null' && refVal !== 'nil') {
            item.attachment0Ref = refVal;
          }
        } else if (propName === 'Attachment1' && prop.tag === 'Ref') {
          const refVal = text.trim();
          if (refVal && refVal !== 'null' && refVal !== 'nil') {
            item.attachment1Ref = refVal;
          }
        } else if (propName === 'PrimaryPart' && prop.tag === 'Ref') {
          const refVal = text.trim();
          if (refVal && refVal !== 'null' && refVal !== 'nil') {
            item.primaryPartRef = refVal;
          }
        } else if (propName === 'MeshId' && (prop.tag === 'Content' || prop.tag === 'string')) {
          const url = extractContentUrl(prop, text);
          item.meshId = url;
          setParsedProp(item, 'MeshId', url);
        } else if (
          (propName === 'TextureID' || propName === 'TextureId' || propName === 'Image') &&
          (prop.tag === 'Content' || prop.tag === 'string')
        ) {
          const url = extractContentUrl(prop, text);
          setParsedProp(item, propName, url);
        } else if (propName === 'RigType' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'RigType',
            decodeEnumValue(text, RIG_TYPE_TOKENS, RIG_TYPE_TOKEN_TO_NAME, 'R15'),
          );
        } else if (propName === 'FillDirection' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'FillDirection',
            decodeEnumValue(text, FILL_DIRECTION_TOKENS, FILL_DIRECTION_TOKEN_TO_NAME, 'Vertical'),
          );
        } else if (propName === 'SortOrder' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'SortOrder',
            decodeEnumValue(text, SORT_ORDER_TOKENS, SORT_ORDER_TOKEN_TO_NAME, 'LayoutOrder'),
          );
        } else if (propName === 'CollisionFidelity' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'CollisionFidelity',
            decodeEnumValue(
              text,
              COLLISION_FIDELITY_TOKENS,
              COLLISION_FIDELITY_TOKEN_TO_NAME,
              'Default',
            ),
          );
        } else if (propName === 'Font' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'Font',
            decodeEnumValue(text, FONT_ENUM_TOKENS, FONT_ENUM_TOKEN_TO_NAME, 'SourceSans'),
          );
        } else if (propName === 'ZIndexBehavior' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'ZIndexBehavior',
            decodeEnumValue(text, ZINDEX_BEHAVIOR_TOKENS, ZINDEX_BEHAVIOR_TOKEN_TO_NAME, 'Sibling'),
          );
        } else if (propName === 'ScaleType' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'ScaleType',
            decodeEnumValue(text, SCALE_TYPE_TOKENS, SCALE_TYPE_TOKEN_TO_NAME, 'Stretch'),
          );
        } else if (propName === 'TextXAlignment' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'TextXAlignment',
            decodeEnumValue(text, TEXT_X_ALIGNMENT_TOKENS, TEXT_X_ALIGNMENT_TOKEN_TO_NAME, 'Center'),
          );
        } else if (propName === 'TextYAlignment' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'TextYAlignment',
            decodeEnumValue(text, TEXT_Y_ALIGNMENT_TOKENS, TEXT_Y_ALIGNMENT_TOKEN_TO_NAME, 'Center'),
          );
        } else if (propName === 'AspectType' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'AspectType',
            decodeEnumValue(text, ASPECT_TYPE_TOKENS, ASPECT_TYPE_TOKEN_TO_NAME, 'FitWithinMaxSize'),
          );
        } else if (propName === 'DominantAxis' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'DominantAxis',
            decodeEnumValue(text, DOMINANT_AXIS_TOKENS, DOMINANT_AXIS_TOKEN_TO_NAME, 'Width'),
          );
        } else if (
          (propName === 'KeyboardKeyCode' || propName === 'GamepadKeyCode') &&
          (prop.tag === 'token' || prop.tag === 'string')
        ) {
          setParsedProp(
            item,
            propName,
            decodeEnumValue(
              text,
              KEY_CODE_TOKENS,
              KEY_CODE_TOKEN_TO_NAME,
              propName === 'KeyboardKeyCode' ? 'E' : 'ButtonX',
            ),
          );
        } else if (
          propName === 'Style' &&
          className === 'ProximityPrompt' &&
          (prop.tag === 'token' || prop.tag === 'string')
        ) {
          setParsedProp(
            item,
            'Style',
            decodeEnumValue(
              text,
              PROXIMITY_PROMPT_STYLE_TOKENS,
              PROXIMITY_PROMPT_STYLE_TOKEN_TO_NAME,
              'Default',
            ),
          );
        } else if (
          propName === 'Exclusivity' &&
          (prop.tag === 'token' || prop.tag === 'string')
        ) {
          setParsedProp(
            item,
            'Exclusivity',
            decodeEnumValue(
              text,
              PROXIMITY_PROMPT_EXCLUSIVITY_TOKENS,
              PROXIMITY_PROMPT_EXCLUSIVITY_TOKEN_TO_NAME,
              'OnePerButton',
            ),
          );
        } else if (propName === 'FlexMode' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'FlexMode',
            decodeEnumValue(text, UI_FLEX_MODE_TOKENS, UI_FLEX_MODE_TOKEN_TO_NAME, 'None'),
          );
        } else if (
          propName === 'ItemLineAlignment' &&
          (prop.tag === 'token' || prop.tag === 'string')
        ) {
          setParsedProp(
            item,
            'ItemLineAlignment',
            decodeEnumValue(
              text,
              UI_ITEM_LINE_ALIGNMENT_TOKENS,
              UI_ITEM_LINE_ALIGNMENT_TOKEN_TO_NAME,
              'Automatic',
            ),
          );
        } else if (
          propName === 'HorizontalAlignment' &&
          (prop.tag === 'token' || prop.tag === 'string')
        ) {
          setParsedProp(
            item,
            'HorizontalAlignment',
            decodeEnumValue(
              text,
              HORIZONTAL_ALIGNMENT_TOKENS,
              HORIZONTAL_ALIGNMENT_TOKEN_TO_NAME,
              'Left',
            ),
          );
        } else if (
          propName === 'VerticalAlignment' &&
          (prop.tag === 'token' || prop.tag === 'string')
        ) {
          setParsedProp(
            item,
            'VerticalAlignment',
            decodeEnumValue(
              text,
              VERTICAL_ALIGNMENT_TOKENS,
              VERTICAL_ALIGNMENT_TOKEN_TO_NAME,
              'Top',
            ),
          );
        } else if (
          (propName === 'AutomaticSize' || propName === 'AutomaticCanvasSize') &&
          (prop.tag === 'token' || prop.tag === 'string')
        ) {
          setParsedProp(
            item,
            propName,
            decodeEnumValue(text, AUTOMATIC_SIZE_TOKENS, AUTOMATIC_SIZE_TOKEN_TO_NAME, 'None'),
          );
        } else if (propName === 'TonemapperPreset' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'TonemapperPreset',
            decodeEnumValue(
              text,
              TONEMAPPER_PRESET_TOKENS,
              TONEMAPPER_PRESET_TOKEN_TO_NAME,
              'Default',
            ),
          );
        } else if (propName === 'ActuatorType' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'ActuatorType',
            decodeEnumValue(text, ACTUATOR_TYPE_TOKENS, ACTUATOR_TYPE_TOKEN_TO_NAME, 'None'),
          );
        } else if (propName === 'AlphaMode' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'AlphaMode',
            decodeEnumValue(text, ALPHA_MODE_TOKENS, ALPHA_MODE_TOKEN_TO_NAME, 'Overlay'),
          );
        } else if (
          propName === 'Priority' &&
          className === 'KeyframeSequence' &&
          (prop.tag === 'token' || prop.tag === 'string')
        ) {
          setParsedProp(
            item,
            'Priority',
            decodeEnumValue(text, ANIMATION_PRIORITY_TOKENS, ANIMATION_PRIORITY_TOKEN_TO_NAME, 'Core'),
          );
        } else if (propName === 'RenderFidelity' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'RenderFidelity',
            decodeEnumValue(text, RENDER_FIDELITY_TOKENS, RENDER_FIDELITY_TOKEN_TO_NAME, 'Automatic'),
          );
        } else if (propName === 'CameraType' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'CameraType',
            decodeEnumValue(text, CAMERA_TYPE_TOKENS, CAMERA_TYPE_TOKEN_TO_NAME, 'Custom'),
          );
        } else if (propName === 'MeshType' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'MeshType',
            decodeEnumValue(text, MESH_TYPE_TOKENS, MESH_TYPE_TOKEN_TO_NAME, 'Head'),
          );
        } else if (propName === 'Technology' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'Technology',
            decodeEnumValue(
              text,
              LIGHTING_TECHNOLOGY_TOKENS,
              LIGHTING_TECHNOLOGY_TOKEN_TO_NAME,
              'ShadowMap',
            ),
          );
        } else if (propName === 'LightingStyle' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'LightingStyle',
            decodeEnumValue(text, LIGHTING_STYLE_TOKENS, LIGHTING_STYLE_TOKEN_TO_NAME, 'Realistic'),
          );
        } else if (propName === 'RollOffMode' && (prop.tag === 'token' || prop.tag === 'string')) {
          setParsedProp(
            item,
            'RollOffMode',
            decodeEnumValue(text, ROLL_OFF_MODE_TOKENS, ROLL_OFF_MODE_TOKEN_TO_NAME, 'Inverse'),
          );
        } else if (
          (propName === 'TopSurface' ||
            propName === 'BottomSurface' ||
            propName === 'FrontSurface' ||
            propName === 'BackSurface' ||
            propName === 'LeftSurface' ||
            propName === 'RightSurface') &&
          (prop.tag === 'token' || prop.tag === 'string')
        ) {
          const decodedSurf = decodeEnumValue(
            text,
            SURFACE_TYPE_TOKENS,
            SURFACE_TYPE_TOKEN_TO_NAME,
            'Smooth',
          );
          if (propName === 'TopSurface') item.topSurface = decodedSurf;
          else if (propName === 'BottomSurface') item.bottomSurface = decodedSurf;
          setParsedProp(item, propName, decodedSurf);
        } else if (prop.tag === 'UniqueId' && propName) {
          const uid = text.trim();
          if (uid) {
            if (propName === 'UniqueId') item.uniqueId = uid;
            setParsedProp(item, propName, uid);
          }
        } else if (prop.tag === 'SecurityCapabilities' && propName) {
          const cap = text.trim();
          if (cap) setParsedProp(item, propName, cap);
        } else if (prop.tag === 'Color3' && propName) {
          const cr = getChildFloat(prop, 'R', 0);
          const cg = getChildFloat(prop, 'G', 0);
          const cb = getChildFloat(prop, 'B', 0);
          const r8 = Math.max(0, Math.min(255, Math.round(cr * 255)));
          const g8 = Math.max(0, Math.min(255, Math.round(cg * 255)));
          const b8 = Math.max(0, Math.min(255, Math.round(cb * 255)));
          setParsedProp(item, propName, rgbToHexString(r8, g8, b8));
        } else if (propName === 'Tags' && prop.tag === 'BinaryString') {
          const decodedTags = decodeRbxlxTags(text);
          if (decodedTags.length > 0) {
            item.tags = decodedTags;
            setParsedProp(item, 'Tags', decodedTags);
          }
        } else if (propName === 'AttributesSerialize' && prop.tag === 'BinaryString') {
          const decodedAttrs = decodeRbxlxAttributes(text);
          if (Object.keys(decodedAttrs).length > 0) {
            item.attributes = decodedAttrs;
            setParsedProp(item, 'Attributes', decodedAttrs);
          }
        } else if (prop.tag === 'BinaryString' && propName) {
          const binVal = text.trim();
          if (binVal) setParsedProp(item, propName, binVal);
        } else if (prop.tag === 'SharedString' && propName) {
          const md5Val = text.trim();
          if (md5Val) setParsedProp(item, propName, md5Val);
        } else if (prop.tag === 'NumberSequence' && propName) {
          const nums = text
            .trim()
            .split(/\s+/)
            .map(Number)
            .filter(Number.isFinite);
          const keypoints: Array<{ time: number; value: number; envelope: number }> = [];
          for (let k = 0; k + 2 < nums.length; k += 3) {
            keypoints.push({ time: nums[k], value: nums[k + 1], envelope: nums[k + 2] });
          }
          if (keypoints.length > 0) setParsedProp(item, propName, keypoints);
        } else if (prop.tag === 'ColorSequence' && propName) {
          const nums = text
            .trim()
            .split(/\s+/)
            .map(Number)
            .filter(Number.isFinite);
          const keypoints: Array<{ time: number; color: string; envelope: number }> = [];
          for (let k = 0; k + 4 < nums.length; k += 5) {
            const r8 = Math.max(0, Math.min(255, Math.round(nums[k + 1] * 255)));
            const g8 = Math.max(0, Math.min(255, Math.round(nums[k + 2] * 255)));
            const b8 = Math.max(0, Math.min(255, Math.round(nums[k + 3] * 255)));
            keypoints.push({
              time: nums[k],
              color: rgbToHexString(r8, g8, b8),
              envelope: nums[k + 4],
            });
          }
          if (keypoints.length > 0) setParsedProp(item, propName, keypoints);
        } else if (prop.tag === 'PhysicalProperties' && propName) {
          const cpEl = prop.children.find((c) => c.tag === 'CustomPhysics');
          const customPhysics = cpEl ? parseBoolText(getElementText(cpEl)) : false;
          const pp: RbxlxPhysicalProperties = customPhysics
            ? {
                customPhysics: true,
                density: getChildFloat(prop, 'Density', 0.7),
                friction: getChildFloat(prop, 'Friction', 0.3),
                elasticity: getChildFloat(prop, 'Elasticity', 0.5),
                frictionWeight: getChildFloat(prop, 'FrictionWeight', 1),
                elasticityWeight: getChildFloat(prop, 'ElasticityWeight', 1),
              }
            : { customPhysics: false };
          if (propName === 'CustomPhysicalProperties') {
            item.customPhysicalProperties = pp;
          }
          setParsedProp(item, propName, pp);
        } else if (prop.tag === 'OptionalCoordinateFrame' && propName) {
          const cfEl = prop.children.find((c) => c.tag === 'CFrame');
          if (cfEl) {
            const euler = rotationMatrixToEulerDeg({
              r00: getChildFloat(cfEl, 'R00', 1),
              r01: getChildFloat(cfEl, 'R01', 0),
              r02: getChildFloat(cfEl, 'R02', 0),
              r10: getChildFloat(cfEl, 'R10', 0),
              r11: getChildFloat(cfEl, 'R11', 1),
              r12: getChildFloat(cfEl, 'R12', 0),
              r20: getChildFloat(cfEl, 'R20', 0),
              r21: getChildFloat(cfEl, 'R21', 0),
              r22: getChildFloat(cfEl, 'R22', 1),
            });
            setParsedProp(item, propName, {
              x: getChildFloat(cfEl, 'X', 0),
              y: getChildFloat(cfEl, 'Y', 0),
              z: getChildFloat(cfEl, 'Z', 0),
              rx: euler.rx,
              ry: euler.ry,
              rz: euler.rz,
            });
          }
        } else if (prop.tag === 'Font' && propName) {
          const famEl = prop.children.find((c) => c.tag === 'Family');
          const urlEl = famEl?.children.find((c) => c.tag === 'url' || c.tag === 'uri');
          const weightEl = prop.children.find((c) => c.tag === 'Weight');
          const styleEl = prop.children.find((c) => c.tag === 'Style');
          const family = urlEl ? getElementText(urlEl).trim() : famEl ? getElementText(famEl).trim() : '';
          const weight = weightEl ? Number(getElementText(weightEl).trim()) : 400;
          const style = styleEl ? getElementText(styleEl).trim() || 'Normal' : 'Normal';
          setParsedProp(item, propName, {
            family,
            weight: Number.isFinite(weight) ? Math.trunc(weight) : 400,
            style,
          });
        } else if (prop.tag === 'Rect2D' && propName) {
          const minEl = prop.children.find((c) => c.tag === 'min');
          const maxEl = prop.children.find((c) => c.tag === 'max');
          setParsedProp(item, propName, {
            min: [
              minEl ? getChildFloat(minEl, 'X', 0) : 0,
              minEl ? getChildFloat(minEl, 'Y', 0) : 0,
            ],
            max: [
              maxEl ? getChildFloat(maxEl, 'X', 0) : 0,
              maxEl ? getChildFloat(maxEl, 'Y', 0) : 0,
            ],
          });
        } else if ((prop.tag === 'Axes' || prop.tag === 'Faces') && propName) {
          const maskTag = prop.tag === 'Axes' ? 'axes' : 'faces';
          const maskEl = prop.children.find((c) => c.tag === maskTag);
          const maskVal = Number((maskEl ? getElementText(maskEl) : text).trim());
          if (Number.isFinite(maskVal)) {
            setParsedProp(item, propName, Math.trunc(maskVal));
          }
        } else if (prop.tag === 'CoordinateFrame' && propName) {
          const euler = rotationMatrixToEulerDeg({
            r00: getChildFloat(prop, 'R00', 1),
            r01: getChildFloat(prop, 'R01', 0),
            r02: getChildFloat(prop, 'R02', 0),
            r10: getChildFloat(prop, 'R10', 0),
            r11: getChildFloat(prop, 'R11', 1),
            r12: getChildFloat(prop, 'R12', 0),
            r20: getChildFloat(prop, 'R20', 0),
            r21: getChildFloat(prop, 'R21', 0),
            r22: getChildFloat(prop, 'R22', 1),
          });
          setParsedProp(item, propName, {
            x: getChildFloat(prop, 'X', 0),
            y: getChildFloat(prop, 'Y', 0),
            z: getChildFloat(prop, 'Z', 0),
            rx: euler.rx,
            ry: euler.ry,
            rz: euler.rz,
          });
        } else if (prop.tag === 'UDim2' && propName) {
          setParsedProp(item, propName, {
            xs: getChildFloat(prop, 'XS', 0),
            xo: Math.trunc(getChildFloat(prop, 'XO', 0)),
            ys: getChildFloat(prop, 'YS', 0),
            yo: Math.trunc(getChildFloat(prop, 'YO', 0)),
          });
        } else if (prop.tag === 'UDim' && propName) {
          setParsedProp(item, propName, {
            s: getChildFloat(prop, 'S', 0),
            o: Math.trunc(getChildFloat(prop, 'O', 0)),
          });
        } else if (prop.tag === 'NumberRange' && propName) {
          const nums = text
            .trim()
            .split(/\s+/)
            .map(Number)
            .filter(Number.isFinite);
          if (nums.length >= 2) {
            setParsedProp(item, propName, [nums[0], nums[1]]);
          } else if (nums.length === 1) {
            setParsedProp(item, propName, [nums[0], nums[0]]);
          }
        } else if (prop.tag === 'Vector3' && propName) {
          setParsedProp(item, propName, [
            getChildFloat(prop, 'X', 0),
            getChildFloat(prop, 'Y', 0),
            getChildFloat(prop, 'Z', 0),
          ]);
        } else if (prop.tag === 'Vector2' && propName) {
          setParsedProp(item, propName, [getChildFloat(prop, 'X', 0), getChildFloat(prop, 'Y', 0)]);
        } else if (prop.tag === 'Vector2int16' && propName) {
          setParsedProp(item, propName, [
            Math.trunc(getChildFloat(prop, 'X', 0)),
            Math.trunc(getChildFloat(prop, 'Y', 0)),
          ]);
        } else if (prop.tag === 'Vector3int16' && propName) {
          setParsedProp(item, propName, [
            Math.trunc(getChildFloat(prop, 'X', 0)),
            Math.trunc(getChildFloat(prop, 'Y', 0)),
            Math.trunc(getChildFloat(prop, 'Z', 0)),
          ]);
        } else if (prop.tag === 'Content' && propName) {
          setParsedProp(item, propName, extractContentUrl(prop, text));
        } else if (prop.tag === 'Ref' && propName) {
          const refVal = text.trim();
          if (refVal && refVal !== 'null' && refVal !== 'nil') {
            setParsedProp(item, propName, refVal);
          }
        } else if (
          (prop.tag === 'float' || prop.tag === 'double' || prop.tag === 'int' || prop.tag === 'int64') &&
          propName
        ) {
          const v = Number(text.trim());
          if (Number.isFinite(v)) setParsedProp(item, propName, v);
        } else if (prop.tag === 'bool' && propName) {
          setParsedProp(item, propName, parseBoolText(text));
        } else if ((prop.tag === 'string' || prop.tag === 'ProtectedString') && propName) {
          setParsedProp(item, propName, text);
        }
      }
      if (
        className === 'Lighting' &&
        item.properties &&
        item.properties.ClockTime === undefined &&
        typeof item.properties.TimeOfDay === 'string'
      ) {
        const tm = /^(\d{1,2}):(\d{2})(?::(\d{2}))?$/.exec(item.properties.TimeOfDay.trim());
        if (tm) {
          const hh = Number(tm[1]);
          const mm = Number(tm[2]);
          const ss = tm[3] ? Number(tm[3]) : 0;
          if (hh >= 0 && hh <= 24 && mm >= 0 && mm < 60 && ss >= 0 && ss < 60) {
            item.properties.ClockTime = Number((hh + mm / 60 + ss / 3600).toFixed(4));
          }
        }
      }
    }

    items.push(item);
    if (referent && !referentMap.has(referent)) {
      referentMap.set(referent, item);
    }
    if (item.source !== undefined) {
      scriptSources.set(item.id, item.source);
    } else if (SCRIPT_CLASSES.has(item.className)) {
      item.source = '';
      scriptSources.set(item.id, '');
    }

    if (depth < MAX_RBXLX_DEPTH) {
      for (const child of el.children) {
        if (child.tag === 'Item') {
          const parsedChild = walkItem(child, item.id, depth + 1);
          item.children.push(parsedChild);
        }
      }
    }

    return item;
  };

  const topItems = robloxEl.tag === 'Item' ? [robloxEl] : robloxEl.children.filter((c) => c.tag === 'Item');
  for (const rootEl of topItems) {
    const parsedRoot = walkItem(rootEl, 0);
    roots.push(parsedRoot);
    if (!serviceMap.has(parsedRoot.className)) {
      serviceMap.set(parsedRoot.className, parsedRoot);
    }
  }

  // Resolve joint/constraint Part0/Part1, Attachment0/Attachment1, and Model PrimaryPart referents.
  for (const item of items) {
    if (item.part0Ref) {
      const target0 = referentMap.get(item.part0Ref);
      if (target0) item.part0Id = target0.id;
    }
    if (item.part1Ref) {
      const target1 = referentMap.get(item.part1Ref);
      if (target1) item.part1Id = target1.id;
    }
    if (item.attachment0Ref) {
      const att0 = referentMap.get(item.attachment0Ref);
      if (att0) item.attachment0Id = att0.id;
    }
    if (item.attachment1Ref) {
      const att1 = referentMap.get(item.attachment1Ref);
      if (att1) item.attachment1Id = att1.id;
    }
    if (item.primaryPartRef) {
      const pp = referentMap.get(item.primaryPartRef);
      if (pp) item.primaryPartId = pp.id;
    }
  }

  return { items, roots, scriptSources, serviceMap, referentMap, meta, sharedStrings };
}

/**
 * Converts a `ParsedRbxlxPlace` back into an `RbxlxPlaceState` suitable for
 * lossless re-serialization via `serializePlaceToRbxlx(state, parsed.scriptSources)`.
 */
export function parsedPlaceToRbxlxState(
  parsed: ParsedRbxlxPlace,
  placeTitle?: string,
): RbxlxPlaceState {
  const explorer: RbxlxExplorerNode[] = [];
  const parts: RbxlxPart[] = [];

  for (const item of parsed.items) {
    const propsCopy: Record<string, unknown> | undefined = item.properties
      ? { ...item.properties }
      : undefined;
    if (item.attachment0Id !== undefined) {
      if (propsCopy) propsCopy.Attachment0 = item.attachment0Id;
    }
    if (item.attachment1Id !== undefined) {
      if (propsCopy) propsCopy.Attachment1 = item.attachment1Id;
    }
    if (item.primaryPartId !== undefined) {
      if (propsCopy) propsCopy.PrimaryPart = item.primaryPartId;
    }
    const extraProps: Record<string, unknown> | undefined =
      propsCopy ||
      (item.attachment0Id !== undefined || item.attachment1Id !== undefined || item.primaryPartId !== undefined
        ? {
            ...(item.attachment0Id !== undefined ? { Attachment0: item.attachment0Id } : {}),
            ...(item.attachment1Id !== undefined ? { Attachment1: item.attachment1Id } : {}),
            ...(item.primaryPartId !== undefined ? { PrimaryPart: item.primaryPartId } : {}),
          }
        : undefined);

    const node: RbxlxExplorerNode = {
      id: item.id,
      parentId: item.parentId,
      name: item.name,
      className: item.className,
      source: item.source,
      face: item.face,
      texture: item.texture,
      transparency: item.transparency,
      locked: item.locked,
      archivable: item.archivable,
      disabled: item.disabled,
      part0Id: item.part0Id,
      part1Id: item.part1Id,
      studsPerTileU: item.studsPerTileU,
      studsPerTileV: item.studsPerTileV,
      offsetStudsU: item.offsetStudsU,
      offsetStudsV: item.offsetStudsV,
      runContext: item.runContext,
      soundId: item.soundId,
      tags: item.tags,
      attributes: item.attributes,
      properties: extraProps,
    };
    explorer.push(node);

    if (PART_CLASSES.has(item.className)) {
      parts.push({
        id: item.id,
        name: item.name,
        className: item.className,
        x: item.x,
        y: item.y,
        z: item.z,
        sx: item.sx,
        sy: item.sy,
        sz: item.sz,
        rx: item.rx,
        ry: item.ry,
        rz: item.rz,
        r: item.r,
        g: item.g,
        b: item.b,
        anchored: item.anchored,
        canCollide: item.canCollide,
        canTouch: item.canTouch,
        canQuery: item.canQuery,
        castShadow: item.castShadow,
        locked: item.locked,
        massless: item.massless,
        archivable: item.archivable,
        material: item.material,
        materialVariant: item.materialVariant,
        shape: item.shape,
        collisionGroup: item.collisionGroup,
        topSurface: item.topSurface,
        bottomSurface: item.bottomSurface,
        transparency: item.transparency,
        reflectance: item.reflectance,
        customPhysicalProperties: item.customPhysicalProperties,
        tags: item.tags,
        attributes: item.attributes,
        parentId: item.parentId,
      });
    }
  }

  return {
    placeTitle,
    explorer,
    parts,
    sharedStrings: parsed.sharedStrings,
    meta: parsed.meta,
  };
}
