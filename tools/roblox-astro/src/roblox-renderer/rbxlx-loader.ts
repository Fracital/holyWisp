// Ported from kiemfp-Roblox App/util/BrickColor.cpp and Roblox XML v4 (.rbxlx) format.
// Zero invented defaults beyond real Roblox engine defaults.

export interface Vec2 {
  x: number;
  y: number;
}

export interface Vec3 {
  x: number;
  y: number;
  z: number;
}

export interface Color3 {
  r: number; // 0..1
  g: number; // 0..1
  b: number; // 0..1
}

export interface CFrame {
  x: number;
  y: number;
  z: number;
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

export interface UDim {
  scale: number;
  offset: number;
}

export interface UDim2 {
  x: UDim;
  y: UDim;
}

export type PartClassName = 'Part' | 'WedgePart' | 'SpawnLocation' | 'TrussPart' | 'MeshPart';

export type PartShape = 'Ball' | 'Block' | 'Cylinder' | 'Wedge' | 'CornerWedge';

export interface BrickColorEntry {
  number: number;
  r: number; // 0..255
  g: number; // 0..255
  b: number; // 0..255
  name: string;
}

export interface PartData {
  className: PartClassName;
  name: string;
  referent: string;
  cframe: CFrame;
  size: Vec3;
  color: Color3;
  colorSource: 'Color3uint8' | 'Color3' | 'BrickColor' | 'default';
  brickColor: number;
  transparency: number;
  reflectance: number;
  material: number | string;
  shape: PartShape;
  anchored: boolean;
}

export interface CameraData {
  name: string;
  referent: string;
  coordinateFrame: CFrame;
  focus: CFrame;
  fieldOfView: number;
}

export interface LightingData {
  ambient: Color3;
  outdoorAmbient: Color3;
  brightness: number;
  clockTime: number;
  colorShiftTop: Color3;
  colorShiftBottom: Color3;
  fogColor: Color3;
  fogStart: number;
  fogEnd: number;
}

export interface SkyData {
  name: string;
  skyboxBk: string;
  skyboxDn: string;
  skyboxFt: string;
  skyboxLf: string;
  skyboxRt: string;
  skyboxUp: string;
  sunAngularSize: number;
  moonAngularSize: number;
  starCount: number;
}

export type GuiClassName = 'ScreenGui' | 'Frame' | 'TextLabel' | 'TextButton' | 'ImageLabel';

export type TextXAlignment = 'Left' | 'Center' | 'Right';
export type TextYAlignment = 'Top' | 'Center' | 'Bottom';

export interface GuiElementData {
  className: GuiClassName;
  name: string;
  referent: string;
  position: UDim2;
  size: UDim2;
  anchorPoint: Vec2;
  zIndex: number;
  visible: boolean;
  clipsDescendants: boolean;
  backgroundColor3: Color3;
  backgroundTransparency: number;
  borderSizePixel: number;
  borderColor3: Color3;
  text: string;
  textColor3: Color3;
  textSize: number;
  textXAlignment: TextXAlignment;
  textYAlignment: TextYAlignment;
  image: string;
  children: GuiElementData[];
}

export interface ScriptData {
  className: 'Script' | 'LocalScript' | 'ModuleScript';
  name: string;
  referent: string;
  source: string;
}

export interface RbxlxPlace {
  version: number;
  parts: PartData[];
  camera: CameraData | null;
  lighting: LightingData;
  sky: SkyData | null;
  screenGuis: GuiElementData[];
  scripts: ScriptData[];
}

// Official BrickColor table ported from kiemfp-Roblox/App/util/BrickColor.cpp
export const BRICK_COLORS: Readonly<Record<number, BrickColorEntry>> = {
  1: { number: 1, r: 242, g: 243, b: 243, name: 'White' },
  2: { number: 2, r: 161, g: 165, b: 162, name: 'Grey' },
  3: { number: 3, r: 249, g: 233, b: 153, name: 'Light yellow' },
  5: { number: 5, r: 215, g: 197, b: 154, name: 'Brick yellow' },
  6: { number: 6, r: 194, g: 218, b: 184, name: 'Light green (Mint)' },
  9: { number: 9, r: 232, g: 186, b: 200, name: 'Light reddish violet' },
  11: { number: 11, r: 128, g: 187, b: 219, name: 'Pastel Blue' },
  12: { number: 12, r: 203, g: 132, b: 66, name: 'Light orange brown' },
  18: { number: 18, r: 204, g: 142, b: 105, name: 'Nougat' },
  21: { number: 21, r: 196, g: 40, b: 28, name: 'Bright red' },
  22: { number: 22, r: 196, g: 112, b: 160, name: 'Med. reddish violet' },
  23: { number: 23, r: 13, g: 105, b: 172, name: 'Bright blue' },
  24: { number: 24, r: 245, g: 205, b: 48, name: 'Bright yellow' },
  25: { number: 25, r: 98, g: 71, b: 50, name: 'Earth orange' },
  26: { number: 26, r: 27, g: 42, b: 53, name: 'Black' },
  27: { number: 27, r: 109, g: 110, b: 108, name: 'Dark grey' },
  28: { number: 28, r: 40, g: 127, b: 71, name: 'Dark green' },
  29: { number: 29, r: 161, g: 196, b: 140, name: 'Medium green' },
  36: { number: 36, r: 243, g: 207, b: 155, name: 'Lig. Yellowich orange' },
  37: { number: 37, r: 75, g: 151, b: 75, name: 'Bright green' },
  38: { number: 38, r: 160, g: 95, b: 53, name: 'Dark orange' },
  39: { number: 39, r: 193, g: 202, b: 222, name: 'Light bluish violet' },
  40: { number: 40, r: 236, g: 236, b: 236, name: 'Transparent' },
  41: { number: 41, r: 205, g: 84, b: 75, name: 'Tr. Red' },
  42: { number: 42, r: 193, g: 223, b: 240, name: 'Tr. Lg blue' },
  43: { number: 43, r: 123, g: 182, b: 232, name: 'Tr. Blue' },
  44: { number: 44, r: 247, g: 241, b: 141, name: 'Tr. Yellow' },
  45: { number: 45, r: 180, g: 210, b: 228, name: 'Light blue' },
  47: { number: 47, r: 217, g: 133, b: 108, name: 'Tr. Flu. Reddish orange' },
  48: { number: 48, r: 132, g: 182, b: 141, name: 'Tr. Green' },
  49: { number: 49, r: 248, g: 241, b: 132, name: 'Tr. Flu. Green' },
  50: { number: 50, r: 236, g: 232, b: 222, name: 'Phosph. White' },
  100: { number: 100, r: 238, g: 196, b: 182, name: 'Light red' },
  101: { number: 101, r: 218, g: 134, b: 122, name: 'Medium red' },
  102: { number: 102, r: 110, g: 153, b: 202, name: 'Medium blue' },
  103: { number: 103, r: 199, g: 193, b: 183, name: 'Light grey' },
  104: { number: 104, r: 107, g: 50, b: 124, name: 'Bright violet' },
  105: { number: 105, r: 226, g: 155, b: 64, name: 'Br. yellowish orange' },
  106: { number: 106, r: 218, g: 133, b: 65, name: 'Bright orange' },
  107: { number: 107, r: 0, g: 143, b: 156, name: 'Bright bluish green' },
  108: { number: 108, r: 104, g: 92, b: 67, name: 'Earth yellow' },
  110: { number: 110, r: 67, g: 84, b: 147, name: 'Bright bluish violet' },
  111: { number: 111, r: 191, g: 183, b: 177, name: 'Tr. Brown' },
  112: { number: 112, r: 104, g: 116, b: 172, name: 'Medium bluish violet' },
  113: { number: 113, r: 228, g: 173, b: 200, name: 'Tr. Medi. reddish violet' },
  115: { number: 115, r: 199, g: 210, b: 60, name: 'Med. yellowish green' },
  116: { number: 116, r: 85, g: 165, b: 175, name: 'Med. bluish green' },
  118: { number: 118, r: 183, g: 215, b: 213, name: 'Light bluish green' },
  119: { number: 119, r: 164, g: 189, b: 71, name: 'Br. yellowish green' },
  120: { number: 120, r: 217, g: 228, b: 167, name: 'Lig. yellowish green' },
  121: { number: 121, r: 231, g: 172, b: 88, name: 'Med. yellowish orange' },
  123: { number: 123, r: 211, g: 111, b: 76, name: 'Br. reddish orange' },
  124: { number: 124, r: 146, g: 57, b: 120, name: 'Bright reddish violet' },
  125: { number: 125, r: 234, g: 184, b: 146, name: 'Light orange' },
  126: { number: 126, r: 165, g: 165, b: 203, name: 'Tr. Bright bluish violet' },
  127: { number: 127, r: 220, g: 188, b: 129, name: 'Gold' },
  128: { number: 128, r: 174, g: 122, b: 89, name: 'Dark nougat' },
  131: { number: 131, r: 156, g: 163, b: 168, name: 'Silver' },
  133: { number: 133, r: 213, g: 115, b: 61, name: 'Neon orange' },
  134: { number: 134, r: 216, g: 221, b: 86, name: 'Neon green' },
  135: { number: 135, r: 116, g: 134, b: 157, name: 'Sand blue' },
  136: { number: 136, r: 135, g: 124, b: 144, name: 'Sand violet' },
  137: { number: 137, r: 224, g: 152, b: 100, name: 'Medium orange' },
  138: { number: 138, r: 149, g: 138, b: 115, name: 'Sand yellow' },
  140: { number: 140, r: 32, g: 58, b: 86, name: 'Earth blue' },
  141: { number: 141, r: 39, g: 70, b: 45, name: 'Earth green' },
  143: { number: 143, r: 207, g: 226, b: 247, name: 'Tr. Flu. Blue' },
  145: { number: 145, r: 121, g: 136, b: 161, name: 'Sand blue metallic' },
  146: { number: 146, r: 149, g: 142, b: 163, name: 'Sand violet metallic' },
  147: { number: 147, r: 147, g: 135, b: 103, name: 'Sand yellow metallic' },
  148: { number: 148, r: 87, g: 88, b: 87, name: 'Dark grey metallic' },
  149: { number: 149, r: 22, g: 29, b: 50, name: 'Black metallic' },
  150: { number: 150, r: 171, g: 173, b: 172, name: 'Light grey metallic' },
  151: { number: 151, r: 120, g: 144, b: 130, name: 'Sand green' },
  153: { number: 153, r: 149, g: 121, b: 119, name: 'Sand red' },
  154: { number: 154, r: 123, g: 46, b: 47, name: 'Dark red' },
  157: { number: 157, r: 255, g: 246, b: 123, name: 'Tr. Flu. Yellow' },
  158: { number: 158, r: 225, g: 164, b: 194, name: 'Tr. Flu. Red' },
  168: { number: 168, r: 117, g: 108, b: 98, name: 'Gun metallic' },
  176: { number: 176, r: 151, g: 105, b: 91, name: 'Red flip/flop' },
  178: { number: 178, r: 180, g: 132, b: 85, name: 'Yellow flip/flop' },
  179: { number: 179, r: 137, g: 135, b: 136, name: 'Silver flip/flop' },
  180: { number: 180, r: 215, g: 169, b: 75, name: 'Curry' },
  190: { number: 190, r: 249, g: 214, b: 46, name: 'Fire Yellow' },
  191: { number: 191, r: 232, g: 171, b: 45, name: 'Flame yellowish orange' },
  192: { number: 192, r: 105, g: 64, b: 40, name: 'Reddish brown' },
  193: { number: 193, r: 207, g: 96, b: 36, name: 'Flame reddish orange' },
  194: { number: 194, r: 163, g: 162, b: 165, name: 'Medium stone grey' },
  195: { number: 195, r: 70, g: 103, b: 164, name: 'Royal blue' },
  196: { number: 196, r: 35, g: 71, b: 139, name: 'Dark Royal blue' },
  198: { number: 198, r: 142, g: 66, b: 133, name: 'Bright reddish lilac' },
  199: { number: 199, r: 99, g: 95, b: 98, name: 'Dark stone grey' },
  200: { number: 200, r: 130, g: 138, b: 93, name: 'Lemon metalic' },
  208: { number: 208, r: 229, g: 228, b: 223, name: 'Light stone grey' },
  209: { number: 209, r: 176, g: 142, b: 68, name: 'Dark Curry' },
  210: { number: 210, r: 112, g: 149, b: 120, name: 'Faded green' },
  211: { number: 211, r: 121, g: 181, b: 181, name: 'Turquoise' },
  212: { number: 212, r: 159, g: 195, b: 233, name: 'Light Royal blue' },
  213: { number: 213, r: 108, g: 129, b: 183, name: 'Medium Royal blue' },
  216: { number: 216, r: 143, g: 76, b: 42, name: 'Rust' },
  217: { number: 217, r: 124, g: 92, b: 70, name: 'Brown' },
  218: { number: 218, r: 150, g: 112, b: 159, name: 'Reddish lilac' },
  219: { number: 219, r: 107, g: 98, b: 155, name: 'Lilac' },
  220: { number: 220, r: 167, g: 169, b: 206, name: 'Light lilac' },
  221: { number: 221, r: 205, g: 98, b: 152, name: 'Bright purple' },
  222: { number: 222, r: 228, g: 173, b: 200, name: 'Light purple' },
  223: { number: 223, r: 220, g: 144, b: 149, name: 'Light pink' },
  224: { number: 224, r: 240, g: 213, b: 160, name: 'Light brick yellow' },
  225: { number: 225, r: 235, g: 184, b: 127, name: 'Warm yellowish orange' },
  226: { number: 226, r: 253, g: 234, b: 141, name: 'Cool yellow' },
  232: { number: 232, r: 125, g: 187, b: 221, name: 'Dove blue' },
  268: { number: 268, r: 52, g: 43, b: 117, name: 'Medium lilac' },
  301: { number: 301, r: 80, g: 109, b: 84, name: 'Slime green' },
  302: { number: 302, r: 91, g: 93, b: 105, name: 'Smoky grey' },
  303: { number: 303, r: 0, g: 16, b: 176, name: 'Dark blue' },
  304: { number: 304, r: 44, g: 101, b: 29, name: 'Parsley green' },
  305: { number: 305, r: 82, g: 124, b: 174, name: 'Steel blue' },
  306: { number: 306, r: 51, g: 88, b: 130, name: 'Storm blue' },
  307: { number: 307, r: 16, g: 42, b: 220, name: 'Lapis' },
  308: { number: 308, r: 61, g: 21, b: 133, name: 'Dark indigo' },
  309: { number: 309, r: 52, g: 142, b: 64, name: 'Sea green' },
  310: { number: 310, r: 91, g: 154, b: 76, name: 'Shamrock' },
  311: { number: 311, r: 159, g: 161, b: 172, name: 'Fossil' },
  312: { number: 312, r: 89, g: 34, b: 89, name: 'Mulberry' },
  313: { number: 313, r: 31, g: 128, b: 29, name: 'Forest green' },
  314: { number: 314, r: 159, g: 173, b: 192, name: 'Cadet blue' },
  315: { number: 315, r: 9, g: 137, b: 207, name: 'Electric blue' },
  316: { number: 316, r: 123, g: 0, b: 123, name: 'Eggplant' },
  317: { number: 317, r: 124, g: 156, b: 107, name: 'Moss' },
  318: { number: 318, r: 138, g: 171, b: 133, name: 'Artichoke' },
  319: { number: 319, r: 185, g: 196, b: 177, name: 'Sage green' },
  320: { number: 320, r: 202, g: 203, b: 209, name: 'Ghost grey' },
  321: { number: 321, r: 167, g: 94, b: 155, name: 'Lilac' },
  322: { number: 322, r: 123, g: 47, b: 123, name: 'Plum' },
  323: { number: 323, r: 148, g: 190, b: 129, name: 'Olivine' },
  324: { number: 324, r: 168, g: 189, b: 153, name: 'Laurel green' },
  325: { number: 325, r: 223, g: 223, b: 222, name: 'Quill grey' },
  327: { number: 327, r: 151, g: 0, b: 0, name: 'Crimson' },
  328: { number: 328, r: 177, g: 229, b: 166, name: 'Mint' },
  329: { number: 329, r: 152, g: 194, b: 219, name: 'Baby blue' },
  330: { number: 330, r: 255, g: 152, b: 220, name: 'Carnation pink' },
  331: { number: 331, r: 255, g: 89, b: 89, name: 'Persimmon' },
  332: { number: 332, r: 117, g: 0, b: 0, name: 'Maroon' },
  333: { number: 333, r: 239, g: 184, b: 56, name: 'Gold' },
  334: { number: 334, r: 248, g: 217, b: 109, name: 'Daisy orange' },
  335: { number: 335, r: 231, g: 231, b: 236, name: 'Pearl' },
  336: { number: 336, r: 199, g: 212, b: 228, name: 'Fog' },
  337: { number: 337, r: 255, g: 148, b: 148, name: 'Salmon' },
  338: { number: 338, r: 190, g: 104, b: 98, name: 'Terra Cotta' },
  339: { number: 339, r: 86, g: 36, b: 36, name: 'Cocoa' },
  340: { number: 340, r: 241, g: 231, b: 199, name: 'Wheat' },
  341: { number: 341, r: 254, g: 243, b: 187, name: 'Buttermilk' },
  342: { number: 342, r: 224, g: 178, b: 208, name: 'Mauve' },
  343: { number: 343, r: 212, g: 144, b: 189, name: 'Sunrise' },
  344: { number: 344, r: 150, g: 85, b: 85, name: 'Tawny' },
  345: { number: 345, r: 143, g: 76, b: 42, name: 'Rust' },
  346: { number: 346, r: 211, g: 190, b: 150, name: 'Cashmere' },
  347: { number: 347, r: 226, g: 220, b: 188, name: 'Khaki' },
  348: { number: 348, r: 237, g: 234, b: 234, name: 'Lily white' },
  349: { number: 349, r: 233, g: 218, b: 218, name: 'Seashell' },
  350: { number: 350, r: 136, g: 62, b: 62, name: 'Burgundy' },
  351: { number: 351, r: 188, g: 155, b: 93, name: 'Cork' },
  352: { number: 352, r: 199, g: 172, b: 120, name: 'Burlap' },
  353: { number: 353, r: 202, g: 191, b: 163, name: 'Beige' },
  354: { number: 354, r: 187, g: 179, b: 178, name: 'Oyster' },
  355: { number: 355, r: 108, g: 88, b: 75, name: 'Pine Cone' },
  356: { number: 356, r: 160, g: 132, b: 79, name: 'Fawn brown' },
  357: { number: 357, r: 149, g: 137, b: 136, name: 'Hurricane grey' },
  358: { number: 358, r: 171, g: 168, b: 158, name: 'Cloudy grey' },
  359: { number: 359, r: 175, g: 148, b: 131, name: 'Linen' },
  360: { number: 360, r: 150, g: 103, b: 102, name: 'Copper' },
  361: { number: 361, r: 86, g: 66, b: 54, name: 'Dirt brown' },
  362: { number: 362, r: 126, g: 104, b: 63, name: 'Bronze' },
  363: { number: 363, r: 105, g: 102, b: 92, name: 'Flint' },
  364: { number: 364, r: 90, g: 76, b: 66, name: 'Dark taupe' },
  365: { number: 365, r: 106, g: 57, b: 9, name: 'Burnt Sienna' },
  1001: { number: 1001, r: 248, g: 248, b: 248, name: 'Institutional white' },
  1002: { number: 1002, r: 205, g: 205, b: 205, name: 'Mid gray' },
  1003: { number: 1003, r: 17, g: 17, b: 17, name: 'Really black' },
  1004: { number: 1004, r: 255, g: 0, b: 0, name: 'Really red' },
  1005: { number: 1005, r: 255, g: 175, b: 0, name: 'Deep orange' },
  1006: { number: 1006, r: 180, g: 128, b: 255, name: 'Alder' },
  1007: { number: 1007, r: 163, g: 75, b: 75, name: 'Dusty Rose' },
  1008: { number: 1008, r: 193, g: 190, b: 66, name: 'Olive' },
  1009: { number: 1009, r: 255, g: 255, b: 0, name: 'New Yeller' },
  1010: { number: 1010, r: 0, g: 0, b: 255, name: 'Really blue' },
  1011: { number: 1011, r: 0, g: 32, b: 96, name: 'Navy blue' },
  1012: { number: 1012, r: 33, g: 84, b: 185, name: 'Deep blue' },
  1013: { number: 1013, r: 4, g: 175, b: 236, name: 'Cyan' },
  1014: { number: 1014, r: 170, g: 85, b: 0, name: 'CGA brown' },
  1015: { number: 1015, r: 170, g: 0, b: 170, name: 'Magenta' },
  1016: { number: 1016, r: 255, g: 102, b: 204, name: 'Pink' },
  1017: { number: 1017, r: 255, g: 175, b: 0, name: 'Deep orange' },
  1018: { number: 1018, r: 18, g: 238, b: 212, name: 'Teal' },
  1019: { number: 1019, r: 0, g: 255, b: 255, name: 'Toothpaste' },
  1020: { number: 1020, r: 0, g: 255, b: 0, name: 'Lime green' },
  1021: { number: 1021, r: 58, g: 125, b: 21, name: 'Camo' },
  1022: { number: 1022, r: 127, g: 142, b: 100, name: 'Grime' },
  1023: { number: 1023, r: 140, g: 91, b: 159, name: 'Lavender' },
  1024: { number: 1024, r: 175, g: 221, b: 255, name: 'Pastel light blue' },
  1025: { number: 1025, r: 255, g: 201, b: 201, name: 'Pastel orange' },
  1026: { number: 1026, r: 177, g: 167, b: 255, name: 'Pastel violet' },
  1027: { number: 1027, r: 159, g: 243, b: 233, name: 'Pastel blue-green' },
  1028: { number: 1028, r: 204, g: 255, b: 204, name: 'Pastel green' },
  1029: { number: 1029, r: 255, g: 255, b: 204, name: 'Pastel yellow' },
  1030: { number: 1030, r: 255, g: 204, b: 153, name: 'Pastel brown' },
  1031: { number: 1031, r: 98, g: 37, b: 209, name: 'Royal purple' },
  1032: { number: 1032, r: 255, g: 0, b: 191, name: 'Hot pink' },
};

const DEFAULT_BRICK_COLOR = 194; // Medium stone grey

export function brickColorToColor3(brickColor: number): Color3 {
  const entry = BRICK_COLORS[brickColor] ?? BRICK_COLORS[DEFAULT_BRICK_COLOR];
  return {
    r: entry.r / 255,
    g: entry.g / 255,
    b: entry.b / 255,
  };
}

export function unpackColor3uint8(packed: number): Color3 {
  const u = packed >>> 0;
  return {
    r: ((u >>> 16) & 0xff) / 255,
    g: ((u >>> 8) & 0xff) / 255,
    b: (u & 0xff) / 255,
  };
}

function identityCFrame(): CFrame {
  return {
    x: 0,
    y: 0,
    z: 0,
    r00: 1,
    r01: 0,
    r02: 0,
    r10: 0,
    r11: 1,
    r12: 0,
    r20: 0,
    r21: 0,
    r22: 1,
  };
}

function defaultLighting(): LightingData {
  return {
    ambient: { r: 0.5, g: 0.5, b: 0.5 },
    outdoorAmbient: { r: 0.5, g: 0.5, b: 0.5 },
    brightness: 1,
    clockTime: 14,
    colorShiftTop: { r: 0, g: 0, b: 0 },
    colorShiftBottom: { r: 0, g: 0, b: 0 },
    fogColor: { r: 0.75, g: 0.75, b: 0.75 },
    fogStart: 0,
    fogEnd: 100000,
  };
}

const PART_CLASSES = new Set<PartClassName>([
  'Part',
  'WedgePart',
  'SpawnLocation',
  'TrussPart',
  'MeshPart',
]);

const GUI_CLASSES = new Set<GuiClassName>([
  'ScreenGui',
  'Frame',
  'TextLabel',
  'TextButton',
  'ImageLabel',
]);

const SCRIPT_CLASSES = new Set<ScriptData['className']>([
  'Script',
  'LocalScript',
  'ModuleScript',
]);

const SHAPE_TOKENS: Readonly<Record<number, PartShape>> = {
  0: 'Ball',
  1: 'Block',
  2: 'Cylinder',
  3: 'Wedge',
  4: 'CornerWedge',
};

const TEXT_X_ALIGN_TOKENS: Readonly<Record<number, TextXAlignment>> = {
  0: 'Left',
  1: 'Right',
  2: 'Center',
};

const TEXT_Y_ALIGN_TOKENS: Readonly<Record<number, TextYAlignment>> = {
  0: 'Top',
  1: 'Center',
  2: 'Bottom',
};

function directProperties(itemEl: Element): Map<string, Element> {
  const map = new Map<string, Element>();
  for (let i = 0; i < itemEl.children.length; i++) {
    const child = itemEl.children[i];
    if (child.tagName === 'Properties') {
      for (let j = 0; j < child.children.length; j++) {
        const prop = child.children[j];
        const name = prop.getAttribute('name');
        if (name) {
          map.set(name, prop);
        }
      }
      break;
    }
  }
  return map;
}

function childText(parent: Element, tag: string): string | null {
  for (let i = 0; i < parent.children.length; i++) {
    const child = parent.children[i];
    if (child.tagName === tag) {
      return child.textContent ?? '';
    }
  }
  return null;
}

function parseFloatOr(value: string | null | undefined, fallback: number): number {
  if (value == null) return fallback;
  const n = Number.parseFloat(value.trim());
  return Number.isFinite(n) ? n : fallback;
}

function parseIntOr(value: string | null | undefined, fallback: number): number {
  if (value == null) return fallback;
  const n = Number.parseInt(value.trim(), 10);
  return Number.isFinite(n) ? n : fallback;
}

function readString(props: Map<string, Element>, name: string, fallback = ''): string {
  const el = props.get(name);
  if (!el) return fallback;
  return el.textContent ?? fallback;
}

function readContent(props: Map<string, Element>, name: string, fallback = ''): string {
  const el = props.get(name);
  if (!el) return fallback;
  const url = childText(el, 'url');
  if (url != null) return url.trim();
  return (el.textContent ?? fallback).trim();
}

function readBool(props: Map<string, Element>, name: string, fallback = false): boolean {
  const el = props.get(name);
  if (!el) return fallback;
  const v = (el.textContent ?? '').trim().toLowerCase();
  if (v === 'true' || v === '1') return true;
  if (v === 'false' || v === '0') return false;
  return fallback;
}

function readNumber(props: Map<string, Element>, name: string, fallback = 0): number {
  const el = props.get(name);
  if (!el) return fallback;
  return parseFloatOr(el.textContent, fallback);
}

function readInt(props: Map<string, Element>, name: string, fallback = 0): number {
  const el = props.get(name);
  if (!el) return fallback;
  return parseIntOr(el.textContent, fallback);
}

function readVec2(props: Map<string, Element>, name: string, fallback: Vec2): Vec2 {
  const el = props.get(name);
  if (!el) return { ...fallback };
  return {
    x: parseFloatOr(childText(el, 'X'), fallback.x),
    y: parseFloatOr(childText(el, 'Y'), fallback.y),
  };
}

function readVec3(props: Map<string, Element>, name: string, fallback: Vec3): Vec3 {
  const el = props.get(name);
  if (!el) return { ...fallback };
  return {
    x: parseFloatOr(childText(el, 'X'), fallback.x),
    y: parseFloatOr(childText(el, 'Y'), fallback.y),
    z: parseFloatOr(childText(el, 'Z'), fallback.z),
  };
}

function readCFrame(props: Map<string, Element>, name: string): CFrame {
  const el = props.get(name);
  if (!el) return identityCFrame();
  return {
    x: parseFloatOr(childText(el, 'X'), 0),
    y: parseFloatOr(childText(el, 'Y'), 0),
    z: parseFloatOr(childText(el, 'Z'), 0),
    r00: parseFloatOr(childText(el, 'R00'), 1),
    r01: parseFloatOr(childText(el, 'R01'), 0),
    r02: parseFloatOr(childText(el, 'R02'), 0),
    r10: parseFloatOr(childText(el, 'R10'), 0),
    r11: parseFloatOr(childText(el, 'R11'), 1),
    r12: parseFloatOr(childText(el, 'R12'), 0),
    r20: parseFloatOr(childText(el, 'R20'), 0),
    r21: parseFloatOr(childText(el, 'R21'), 0),
    r22: parseFloatOr(childText(el, 'R22'), 1),
  };
}

function readColor3(props: Map<string, Element>, name: string, fallback: Color3): Color3 {
  const el = props.get(name);
  if (!el) return { ...fallback };
  if (el.tagName === 'Color3uint8') {
    const raw = (el.textContent ?? '').trim();
    if (!raw) return { ...fallback };
    return unpackColor3uint8(Number.parseInt(raw, 10));
  }
  const rText = childText(el, 'R');
  const gText = childText(el, 'G');
  const bText = childText(el, 'B');
  if (rText != null || gText != null || bText != null) {
    return {
      r: parseFloatOr(rText, fallback.r),
      g: parseFloatOr(gText, fallback.g),
      b: parseFloatOr(bText, fallback.b),
    };
  }
  const raw = (el.textContent ?? '').trim();
  if (/^\d+$/.test(raw)) {
    return unpackColor3uint8(Number.parseInt(raw, 10));
  }
  return { ...fallback };
}

function readUDim2(props: Map<string, Element>, name: string, fallback: UDim2): UDim2 {
  const el = props.get(name);
  if (!el) {
    return {
      x: { ...fallback.x },
      y: { ...fallback.y },
    };
  }
  return {
    x: {
      scale: parseFloatOr(childText(el, 'XS'), fallback.x.scale),
      offset: parseFloatOr(childText(el, 'XO'), fallback.x.offset),
    },
    y: {
      scale: parseFloatOr(childText(el, 'YS'), fallback.y.scale),
      offset: parseFloatOr(childText(el, 'YO'), fallback.y.offset),
    },
  };
}

function parsePart(itemEl: Element, className: PartClassName): PartData {
  const props = directProperties(itemEl);
  const brickColor = readInt(props, 'BrickColor', DEFAULT_BRICK_COLOR);

  let color: Color3;
  let colorSource: PartData['colorSource'];

  if (props.has('Color3uint8')) {
    color = readColor3(props, 'Color3uint8', brickColorToColor3(brickColor));
    colorSource = 'Color3uint8';
  } else if (props.has('Color')) {
    color = readColor3(props, 'Color', brickColorToColor3(brickColor));
    colorSource = 'Color3';
  } else if (props.has('BrickColor')) {
    color = brickColorToColor3(brickColor);
    colorSource = 'BrickColor';
  } else {
    color = brickColorToColor3(DEFAULT_BRICK_COLOR);
    colorSource = 'default';
  }

  const shapeEl = props.get('shape') ?? props.get('Shape');
  let shape: PartShape = className === 'WedgePart' ? 'Wedge' : 'Block';
  if (shapeEl) {
    const raw = (shapeEl.textContent ?? '').trim();
    const token = Number.parseInt(raw, 10);
    if (Number.isFinite(token) && SHAPE_TOKENS[token]) {
      shape = SHAPE_TOKENS[token];
    } else if (
      raw === 'Ball' ||
      raw === 'Block' ||
      raw === 'Cylinder' ||
      raw === 'Wedge' ||
      raw === 'CornerWedge'
    ) {
      shape = raw;
    }
  }

  const materialEl = props.get('Material');
  let material: number | string = 'Plastic';
  if (materialEl) {
    const raw = (materialEl.textContent ?? '').trim();
    const asNum = Number.parseInt(raw, 10);
    material = Number.isFinite(asNum) && String(asNum) === raw ? asNum : raw || 'Plastic';
  }

  return {
    className,
    name: readString(props, 'Name', className),
    referent: itemEl.getAttribute('referent') ?? '',
    cframe: readCFrame(props, 'CFrame'),
    size: readVec3(props, 'size', readVec3(props, 'Size', { x: 4, y: 1.2, z: 2 })),
    color,
    colorSource,
    brickColor,
    transparency: readNumber(props, 'Transparency', 0),
    reflectance: readNumber(props, 'Reflectance', 0),
    material,
    shape,
    anchored: readBool(props, 'Anchored', false),
  };
}

function parseCamera(itemEl: Element): CameraData {
  const props = directProperties(itemEl);
  return {
    name: readString(props, 'Name', 'Camera'),
    referent: itemEl.getAttribute('referent') ?? '',
    coordinateFrame: readCFrame(props, 'CoordinateFrame'),
    focus: readCFrame(props, 'Focus'),
    fieldOfView: readNumber(props, 'FieldOfView', 70),
  };
}

function parseLighting(itemEl: Element): LightingData {
  const props = directProperties(itemEl);
  const d = defaultLighting();
  return {
    ambient: readColor3(props, 'Ambient', d.ambient),
    outdoorAmbient: readColor3(props, 'OutdoorAmbient', d.outdoorAmbient),
    brightness: readNumber(props, 'Brightness', d.brightness),
    clockTime: readNumber(props, 'ClockTime', d.clockTime),
    colorShiftTop: readColor3(props, 'ColorShift_Top', d.colorShiftTop),
    colorShiftBottom: readColor3(props, 'ColorShift_Bottom', d.colorShiftBottom),
    fogColor: readColor3(props, 'FogColor', d.fogColor),
    fogStart: readNumber(props, 'FogStart', d.fogStart),
    fogEnd: readNumber(props, 'FogEnd', d.fogEnd),
  };
}

function parseSky(itemEl: Element): SkyData {
  const props = directProperties(itemEl);
  return {
    name: readString(props, 'Name', 'Sky'),
    skyboxBk: readContent(props, 'SkyboxBk'),
    skyboxDn: readContent(props, 'SkyboxDn'),
    skyboxFt: readContent(props, 'SkyboxFt'),
    skyboxLf: readContent(props, 'SkyboxLf'),
    skyboxRt: readContent(props, 'SkyboxRt'),
    skyboxUp: readContent(props, 'SkyboxUp'),
    sunAngularSize: readNumber(props, 'SunAngularSize', 21),
    moonAngularSize: readNumber(props, 'MoonAngularSize', 11),
    starCount: readInt(props, 'StarCount', 3000),
  };
}

function parseGuiElement(itemEl: Element, className: GuiClassName): GuiElementData {
  const props = directProperties(itemEl);
  const textXRaw = readInt(props, 'TextXAlignment', 2);
  const textYRaw = readInt(props, 'TextYAlignment', 1);

  const isScreenGui = className === 'ScreenGui';
  const defaultSize: UDim2 = isScreenGui
    ? { x: { scale: 1, offset: 0 }, y: { scale: 1, offset: 0 } }
    : { x: { scale: 0, offset: 100 }, y: { scale: 0, offset: 100 } };

  const node: GuiElementData = {
    className,
    name: readString(props, 'Name', className),
    referent: itemEl.getAttribute('referent') ?? '',
    position: readUDim2(props, 'Position', {
      x: { scale: 0, offset: 0 },
      y: { scale: 0, offset: 0 },
    }),
    size: readUDim2(props, 'Size', defaultSize),
    anchorPoint: readVec2(props, 'AnchorPoint', { x: 0, y: 0 }),
    zIndex: readInt(props, 'ZIndex', 1),
    visible: readBool(props, isScreenGui ? 'Enabled' : 'Visible', true),
    clipsDescendants: readBool(props, 'ClipsDescendants', false),
    backgroundColor3: readColor3(props, 'BackgroundColor3', { r: 1, g: 1, b: 1 }),
    backgroundTransparency: readNumber(props, 'BackgroundTransparency', isScreenGui ? 1 : 0),
    borderSizePixel: readInt(props, 'BorderSizePixel', 1),
    borderColor3: readColor3(props, 'BorderColor3', {
      r: 27 / 255,
      g: 42 / 255,
      b: 53 / 255,
    }),
    text: readString(props, 'Text', ''),
    textColor3: readColor3(props, 'TextColor3', {
      r: 27 / 255,
      g: 42 / 255,
      b: 53 / 255,
    }),
    textSize: readNumber(props, 'TextSize', 14),
    textXAlignment: TEXT_X_ALIGN_TOKENS[textXRaw] ?? 'Center',
    textYAlignment: TEXT_Y_ALIGN_TOKENS[textYRaw] ?? 'Center',
    image: readContent(props, 'Image'),
    children: [],
  };

  for (let i = 0; i < itemEl.children.length; i++) {
    const child = itemEl.children[i];
    if (child.tagName !== 'Item') continue;
    const childClass = child.getAttribute('class') ?? '';
    if (GUI_CLASSES.has(childClass as GuiClassName)) {
      node.children.push(parseGuiElement(child, childClass as GuiClassName));
    }
  }

  return node;
}

export function parseRbxlx(xml: string, domParser?: DOMParser): RbxlxPlace {
  const parser = domParser ?? new DOMParser();
  const doc = parser.parseFromString(xml, 'application/xml');
  const parseError = doc.querySelector('parsererror');
  if (parseError) {
    throw new Error(`Invalid .rbxlx XML: ${parseError.textContent ?? 'parse error'}`);
  }

  const root = doc.documentElement;
  const place: RbxlxPlace = {
    version: parseIntOr(root.getAttribute('version'), 4),
    parts: [],
    camera: null,
    lighting: defaultLighting(),
    sky: null,
    screenGuis: [],
    scripts: [],
  };

  const visit = (itemEl: Element): void => {
    const cls = itemEl.getAttribute('class') ?? '';

    if (PART_CLASSES.has(cls as PartClassName)) {
      place.parts.push(parsePart(itemEl, cls as PartClassName));
    } else if (cls === 'Camera' && !place.camera) {
      place.camera = parseCamera(itemEl);
    } else if (cls === 'Lighting') {
      place.lighting = parseLighting(itemEl);
    } else if (cls === 'Sky' && !place.sky) {
      place.sky = parseSky(itemEl);
    } else if (cls === 'ScreenGui') {
      place.screenGuis.push(parseGuiElement(itemEl, 'ScreenGui'));
      return;
    } else if (SCRIPT_CLASSES.has(cls as ScriptData['className'])) {
      const props = directProperties(itemEl);
      place.scripts.push({
        className: cls as ScriptData['className'],
        name: readString(props, 'Name', cls),
        referent: itemEl.getAttribute('referent') ?? '',
        source: readString(props, 'Source', ''),
      });
    }

    for (let i = 0; i < itemEl.children.length; i++) {
      const child = itemEl.children[i];
      if (child.tagName === 'Item') {
        visit(child);
      }
    }
  };

  for (let i = 0; i < root.children.length; i++) {
    const child = root.children[i];
    if (child.tagName === 'Item') {
      visit(child);
    }
  }

  return place;
}
