// Faithful 1:1 Roblox Studio built-in plugin tool renderers:
//   1. AlignmentTool (AlignmentTool.rbxm)
//   2. RigGenerator (RigGenerator.rbxm)
//   3. DeviceEmulator (DeviceEmulator.rbxm)
//   4. PlayerEmulator (PlayerEmulator.rbxm)
//
// Scoped theme-aware .st-pt-* CSS is injected once into document.head.

import {
  AlignToolEngine,
  add3,
  cframeFromPart,
  cframeVectorToWorld,
  dot3,
  scale3,
  sub3,
  vec3,
  type AlignMode,
  type AlignPreviewPlane,
  type AlignReference,
  type AlignResult,
  type DraggerAxis,
  type DraggerPart,
  type DraggerVec3,
} from './studio-dragger-qol';

export const PLUGIN_TOOLS_STYLE_ID = 'st-pt-styles';

export type AlignSpace = 'World' | 'Local';

export interface AlignmentToolContext {
  getSelectedParts?: () => DraggerPart[];
  getActivePartId?: () => number | null;
  onAlign?: (results: AlignResult[], previewPlanes: AlignPreviewPlane[]) => void;
  onPreviewChange?: (previewPlanes: AlignPreviewPlane[]) => void;
  onStatus?: (message: string, isError?: boolean) => void;
  initialMode?: AlignMode;
  initialSpace?: AlignSpace;
  initialRelativeTo?: AlignReference;
  initialAxes?: Partial<Record<DraggerAxis, boolean>>;
}

export type RigType = 'R15' | 'R6';

export type RigBodyShape =
  | 'Block Avatar'
  | 'Mesh Avatar'
  | 'Skinned Avatar'
  | 'My Avatar'
  | 'Man'
  | 'Woman'
  | 'Boy'
  | 'Girl';

export interface RigPresetDefinition {
  id: RigBodyShape;
  label: string;
  rbxmLabel: string;
  description: string;
  bodyProportion: 'classic' | 'masculine' | 'feminine' | 'youth' | 'skinned' | 'user';
  supportedRigTypes: readonly RigType[];
}

export interface RigPartSpec {
  name: string;
  size: readonly [number, number, number];
  position: readonly [number, number, number];
  transparency: number;
  canCollide: boolean;
}

export interface RigMotor6DSpec {
  name: string;
  part0: string;
  part1: string;
  c0: readonly [number, number, number];
  c1: readonly [number, number, number];
}

export interface RigProportionProfile {
  heightScale: number;
  widthScale: number;
  headScale: number;
  depthScale: number;
  proportionScale: number;
  bodyTypeScale: number;
}

export interface RigInsertPayload {
  rigType: RigType;
  bodyShape: RigBodyShape;
  rbxmLabel: string;
  modelName: string;
  humanoidRigType: 'R15' | 'R6';
  primaryPart?: string;
  partNames?: readonly string[];
  partSpecs?: readonly RigPartSpec[];
  joints?: readonly RigMotor6DSpec[];
  proportions?: RigProportionProfile;
}

export interface RigGeneratorContext {
  onInsertRig?: (payload: RigInsertPayload) => void | Promise<void>;
  onClose?: () => void;
  initialRigType?: RigType;
  initialBodyShape?: RigBodyShape;
  currentUsername?: string;
}

export type DeviceOrientation = 'portrait' | 'landscape';

export type DeviceScalingMode = 'Fit to Window' | 'Actual Resolution' | 'Physical Size';

export type DeviceInputCursorMode = 'touch' | 'mouse' | 'gamepad';

export interface DeviceSafeAreaInsets {
  top: number;
  bottom: number;
  left: number;
  right: number;
  hasNotch: boolean;
  cornerRadius: number;
}

export interface DevicePreset {
  id: string;
  label: string;
  category: 'Phone' | 'Tablet' | 'Display' | 'Console' | 'Window';
  width: number;
  height: number;
  dpi: number;
  rotatable: boolean;
  defaultOrientation: DeviceOrientation;
  platform: 'iOS' | 'Android' | 'Desktop' | 'Console' | 'Window';
  memoryMB?: number;
  touchInput?: boolean;
  safeArea?: DeviceSafeAreaInsets;
}

export interface DeviceEmulatorState {
  presetId: string;
  presetLabel: string;
  orientation: DeviceOrientation;
  width: number;
  height: number;
  dpi: number;
  memoryMB?: number;
  scalePercent: number;
  scalingMode?: DeviceScalingMode;
  multiTouchEnabled: boolean;
  touchCursorEnabled?: boolean;
  inputMode?: DeviceInputCursorMode;
  safeArea?: DeviceSafeAreaInsets;
  showSafeArea?: boolean;
  graphicsQuality: 'Auto' | '1' | '3' | '5' | '7' | '10';
  networkLagSec: number;
}

export interface DeviceEmulatorContext {
  initialPresetId?: string;
  initialOrientation?: DeviceOrientation;
  initialScalingMode?: DeviceScalingMode;
  initialState?: Partial<DeviceEmulatorState>;
  customPresets?: readonly DevicePreset[];
  onChange?: (state: DeviceEmulatorState) => void;
  onClose?: () => void;
}

export interface EmulatedDeviceMetadata {
  deviceForm: DevicePreset['category'];
  deviceId: string;
  deviceName: string;
  dpi: number;
  height: number;
  width: number;
  isCustom: boolean;
  landscapeKeyboardHeight: number;
  portraitKeyboardHeight: number;
  memoryMB: number;
  platform: DevicePreset['platform'];
  tier: 'High' | 'Medium' | 'Low';
}

export interface PlayerEmulatorLocaleOption {
  code: string;
  label: string;
  cloudLabel: string;
}

export interface PlayerEmulatorRegionOption {
  code: string;
  label: string;
}

export interface PlayerEmulatorPolicyState {
  ArePaidRandomItemsRestricted: boolean;
  AreAdsAllowed: boolean;
  IsPaidItemTradingAllowed: boolean;
  IsSubjectToChinaPolicies: boolean;
  IsEligibleToPurchaseSubscription: boolean;
  SocialMediaReferencesAllowed: boolean;
  IsVideoAllowed: boolean;
}

export type ExternalLinkReference =
  | 'Discord'
  | 'YouTube'
  | 'Twitch'
  | 'Facebook'
  | 'X'
  | 'Guilded';

export const ALL_EXTERNAL_LINK_REFERENCES: readonly ExternalLinkReference[] = Object.freeze([
  'Discord',
  'YouTube',
  'Twitch',
  'Facebook',
  'X',
  'Guilded',
]);

export interface PlayerEmulatorPolicyInfo {
  ArePaidRandomItemsRestricted: boolean;
  AreAdsAllowed: boolean;
  IsPaidItemTradingAllowed: boolean;
  IsSubjectToChinaPolicies: boolean;
  IsEligibleToPurchaseSubscription: boolean;
  IsContentSharingAllowed: boolean;
  AllowedExternalLinkReferences: ExternalLinkReference[];
}

export interface PlayerEmulatorState {
  testProfileEnabled: boolean;
  locale: string;
  customLocale: string;
  pseudolocalize: boolean;
  textElongationFactor: number;
  regionCode: string;
  customPoliciesEnabled: boolean;
  policies: PlayerEmulatorPolicyState;
  allowedExternalLinkReferences?: ExternalLinkReference[];
}

export interface PlayerEmulatorContext {
  initialState?: Partial<PlayerEmulatorState>;
  onChange?: (state: PlayerEmulatorState) => void;
  onManage?: () => void;
}

export const RIG_PRESETS: readonly RigPresetDefinition[] = Object.freeze([
  {
    id: 'Block Avatar',
    label: 'Block Avatar',
    rbxmLabel: 'Block Avatar (2012)',
    description: 'Classic blocky rig geometry.',
    bodyProportion: 'classic',
    supportedRigTypes: ['R15', 'R6'],
  },
  {
    id: 'Mesh Avatar',
    label: 'Mesh Avatar',
    rbxmLabel: 'Mesh Avatar (2016)',
    description: 'Beveled mesh body parts.',
    bodyProportion: 'classic',
    supportedRigTypes: ['R15', 'R6'],
  },
  {
    id: 'Skinned Avatar',
    label: 'Skinned Avatar',
    rbxmLabel: 'Skinned Avatar',
    description: 'Single-mesh skinned armature.',
    bodyProportion: 'skinned',
    supportedRigTypes: ['R15'],
  },
  {
    id: 'My Avatar',
    label: 'My Avatar',
    rbxmLabel: 'My Avatar',
    description: 'Uses current Studio user avatar.',
    bodyProportion: 'user',
    supportedRigTypes: ['R15', 'R6'],
  },
  {
    id: 'Man',
    label: 'Man',
    rbxmLabel: 'Masculine',
    description: 'Broad-shoulder masculine package.',
    bodyProportion: 'masculine',
    supportedRigTypes: ['R15', 'R6'],
  },
  {
    id: 'Woman',
    label: 'Woman',
    rbxmLabel: 'Feminine',
    description: 'Tapered feminine package.',
    bodyProportion: 'feminine',
    supportedRigTypes: ['R15', 'R6'],
  },
  {
    id: 'Boy',
    label: 'Boy',
    rbxmLabel: 'Block Avatar (2025)',
    description: 'Compact classic boy bundle.',
    bodyProportion: 'youth',
    supportedRigTypes: ['R15', 'R6'],
  },
  {
    id: 'Girl',
    label: 'Girl',
    rbxmLabel: 'Mannequin',
    description: 'Compact classic girl bundle.',
    bodyProportion: 'youth',
    supportedRigTypes: ['R15', 'R6'],
  },
]);

export const RIG_R6_JOINTS: readonly RigMotor6DSpec[] = Object.freeze([
  { name: 'RootJoint', part0: 'HumanoidRootPart', part1: 'Torso', c0: [0, 0, 0], c1: [0, 0, 0] },
  { name: 'Neck', part0: 'Torso', part1: 'Head', c0: [0, 1, 0], c1: [0, -0.5, 0] },
  { name: 'Left Shoulder', part0: 'Torso', part1: 'Left Arm', c0: [-1, 0.5, 0], c1: [0.5, 0.5, 0] },
  { name: 'Right Shoulder', part0: 'Torso', part1: 'Right Arm', c0: [1, 0.5, 0], c1: [-0.5, 0.5, 0] },
  { name: 'Left Hip', part0: 'Torso', part1: 'Left Leg', c0: [-1, -1, 0], c1: [-0.5, 1, 0] },
  { name: 'Right Hip', part0: 'Torso', part1: 'Right Leg', c0: [1, -1, 0], c1: [0.5, 1, 0] },
]);

export const RIG_R15_JOINTS: readonly RigMotor6DSpec[] = Object.freeze([
  { name: 'Root', part0: 'HumanoidRootPart', part1: 'LowerTorso', c0: [0, -0.2, 0], c1: [0, -0.2, 0] },
  { name: 'Waist', part0: 'LowerTorso', part1: 'UpperTorso', c0: [0, 0.4, 0], c1: [0, -0.6, 0] },
  { name: 'Neck', part0: 'UpperTorso', part1: 'Head', c0: [0, 0.6, 0], c1: [0, -0.6, 0] },
  { name: 'LeftShoulder', part0: 'UpperTorso', part1: 'LeftUpperArm', c0: [-1, 0.4, 0], c1: [0.5, 0.2, 0] },
  { name: 'LeftElbow', part0: 'LeftUpperArm', part1: 'LeftLowerArm', c0: [0, -0.4, 0], c1: [0, 0.4, 0] },
  { name: 'LeftWrist', part0: 'LeftLowerArm', part1: 'LeftHand', c0: [0, -0.4, 0], c1: [0, 0.2, 0] },
  { name: 'RightShoulder', part0: 'UpperTorso', part1: 'RightUpperArm', c0: [1, 0.4, 0], c1: [-0.5, 0.2, 0] },
  { name: 'RightElbow', part0: 'RightUpperArm', part1: 'RightLowerArm', c0: [0, -0.4, 0], c1: [0, 0.4, 0] },
  { name: 'RightWrist', part0: 'RightLowerArm', part1: 'RightHand', c0: [0, -0.4, 0], c1: [0, 0.2, 0] },
  { name: 'LeftHip', part0: 'LowerTorso', part1: 'LeftUpperLeg', c0: [-0.5, -0.4, 0], c1: [0, 0.4, 0] },
  { name: 'LeftKnee', part0: 'LeftUpperLeg', part1: 'LeftLowerLeg', c0: [0, -0.4, 0], c1: [0, 0.4, 0] },
  { name: 'LeftAnkle', part0: 'LeftLowerLeg', part1: 'LeftFoot', c0: [0, -0.4, 0], c1: [0, 0.2, 0] },
  { name: 'RightHip', part0: 'LowerTorso', part1: 'RightUpperLeg', c0: [0.5, -0.4, 0], c1: [0, 0.4, 0] },
  { name: 'RightKnee', part0: 'RightUpperLeg', part1: 'RightLowerLeg', c0: [0, -0.4, 0], c1: [0, 0.4, 0] },
  { name: 'RightAnkle', part0: 'RightLowerLeg', part1: 'RightFoot', c0: [0, -0.4, 0], c1: [0, 0.2, 0] },
]);

export function getRigJointSpecs(rigType: RigType): readonly RigMotor6DSpec[] {
  return rigType === 'R6' ? RIG_R6_JOINTS : RIG_R15_JOINTS;
}

export function getRigBodyPartNames(rigType: RigType): readonly string[] {
  const joints = getRigJointSpecs(rigType);
  const seen = new Set<string>(['HumanoidRootPart']);
  const out: string[] = ['HumanoidRootPart'];
  for (const j of joints) {
    if (!seen.has(j.part1)) {
      seen.add(j.part1);
      out.push(j.part1);
    }
  }
  return out;
}

export const RIG_R6_PARTS: readonly RigPartSpec[] = Object.freeze([
  { name: 'HumanoidRootPart', size: [2, 2, 1], position: [0, 3, 0], transparency: 1, canCollide: false },
  { name: 'Torso', size: [2, 2, 1], position: [0, 3, 0], transparency: 0, canCollide: true },
  { name: 'Head', size: [2, 1, 1], position: [0, 4.5, 0], transparency: 0, canCollide: true },
  { name: 'Left Arm', size: [1, 2, 1], position: [-1.5, 3, 0], transparency: 0, canCollide: false },
  { name: 'Right Arm', size: [1, 2, 1], position: [1.5, 3, 0], transparency: 0, canCollide: false },
  { name: 'Left Leg', size: [1, 2, 1], position: [-0.5, 1, 0], transparency: 0, canCollide: false },
  { name: 'Right Leg', size: [1, 2, 1], position: [0.5, 1, 0], transparency: 0, canCollide: false },
]);

export const RIG_R15_PARTS: readonly RigPartSpec[] = Object.freeze([
  { name: 'HumanoidRootPart', size: [2, 2, 1], position: [0, 3, 0], transparency: 1, canCollide: false },
  { name: 'LowerTorso', size: [2, 0.4, 1], position: [0, 2.2, 0], transparency: 0, canCollide: true },
  { name: 'UpperTorso', size: [2, 1.6, 1], position: [0, 3.2, 0], transparency: 0, canCollide: true },
  { name: 'Head', size: [2, 1, 1], position: [0, 4.5, 0], transparency: 0, canCollide: true },
  { name: 'LeftUpperArm', size: [1, 1.169, 1], position: [-1.5, 3.416, 0], transparency: 0, canCollide: false },
  { name: 'LeftLowerArm', size: [1, 1.052, 1], position: [-1.5, 2.776, 0], transparency: 0, canCollide: false },
  { name: 'LeftHand', size: [1, 0.3, 1], position: [-1.5, 2.15, 0], transparency: 0, canCollide: false },
  { name: 'RightUpperArm', size: [1, 1.169, 1], position: [1.5, 3.416, 0], transparency: 0, canCollide: false },
  { name: 'RightLowerArm', size: [1, 1.052, 1], position: [1.5, 2.776, 0], transparency: 0, canCollide: false },
  { name: 'RightHand', size: [1, 0.3, 1], position: [1.5, 2.15, 0], transparency: 0, canCollide: false },
  { name: 'LeftUpperLeg', size: [1, 1.217, 1], position: [-0.5, 1.492, 0], transparency: 0, canCollide: false },
  { name: 'LeftLowerLeg', size: [1, 1.193, 1], position: [-0.5, 0.75, 0], transparency: 0, canCollide: false },
  { name: 'LeftFoot', size: [1, 0.3, 1], position: [-0.5, 0.15, 0], transparency: 0, canCollide: false },
  { name: 'RightUpperLeg', size: [1, 1.217, 1], position: [0.5, 1.492, 0], transparency: 0, canCollide: false },
  { name: 'RightLowerLeg', size: [1, 1.193, 1], position: [0.5, 0.75, 0], transparency: 0, canCollide: false },
  { name: 'RightFoot', size: [1, 0.3, 1], position: [0.5, 0.15, 0], transparency: 0, canCollide: false },
]);

/** Returns scaled R6 or R15 part specs using the given HumanoidDescription proportion profile. */
export function getRigPartSpecs(
  rigType: RigType,
  proportions?: RigProportionProfile,
): RigPartSpec[] {
  const base = rigType === 'R6' ? RIG_R6_PARTS : RIG_R15_PARTS;
  const hs = proportions?.heightScale ?? 1;
  const ws = proportions?.widthScale ?? 1;
  const ds = proportions?.depthScale ?? 1;
  const hds = proportions?.headScale ?? 1;
  return base.map((part) => {
    const isHead = part.name === 'Head';
    const sx = isHead ? hds : ws;
    const sy = isHead ? hds : hs;
    const sz = isHead ? hds : ds;
    return {
      ...part,
      size: [
        Math.round(part.size[0] * sx * 1000) / 1000,
        Math.round(part.size[1] * sy * 1000) / 1000,
        Math.round(part.size[2] * sz * 1000) / 1000,
      ],
      position: [
        Math.round(part.position[0] * ws * 1000) / 1000,
        Math.round(part.position[1] * hs * 1000) / 1000,
        Math.round(part.position[2] * ds * 1000) / 1000,
      ],
    };
  });
}

const RIG_PROPORTION_PROFILES: Readonly<
  Record<RigPresetDefinition['bodyProportion'], RigProportionProfile>
> = Object.freeze({
  classic: { heightScale: 1, widthScale: 1, headScale: 1, depthScale: 1, proportionScale: 0, bodyTypeScale: 0 },
  masculine: { heightScale: 1.05, widthScale: 1.05, headScale: 1, depthScale: 1, proportionScale: 0, bodyTypeScale: 0.3 },
  feminine: { heightScale: 1, widthScale: 0.9, headScale: 1, depthScale: 0.9, proportionScale: 0.5, bodyTypeScale: 0.3 },
  youth: { heightScale: 0.95, widthScale: 0.9, headScale: 1, depthScale: 0.9, proportionScale: 0, bodyTypeScale: 0 },
  skinned: { heightScale: 1, widthScale: 1, headScale: 1, depthScale: 1, proportionScale: 1, bodyTypeScale: 1 },
  user: { heightScale: 1, widthScale: 1, headScale: 1, depthScale: 1, proportionScale: 0, bodyTypeScale: 0 },
});

export function getRigProportionProfile(bodyShape: RigBodyShape): RigProportionProfile {
  const preset = RIG_PRESETS.find((p) => p.id === bodyShape) ?? RIG_PRESETS[0];
  return { ...RIG_PROPORTION_PROFILES[preset.bodyProportion] };
}

export const DEVICE_PRESETS: readonly DevicePreset[] = Object.freeze([
  {
    id: 'iphone-14-pro',
    label: 'iPhone 14 Pro',
    category: 'Phone',
    width: 393,
    height: 852,
    dpi: 460,
    rotatable: true,
    defaultOrientation: 'portrait',
    platform: 'iOS',
    memoryMB: 6144,
    touchInput: true,
    safeArea: { top: 59, bottom: 34, left: 0, right: 0, hasNotch: true, cornerRadius: 55 },
  },
  {
    id: 'ipad-pro',
    label: 'iPad Pro',
    category: 'Tablet',
    width: 1024,
    height: 1366,
    dpi: 264,
    rotatable: true,
    defaultOrientation: 'landscape',
    platform: 'iOS',
    memoryMB: 8192,
    touchInput: true,
    safeArea: { top: 24, bottom: 20, left: 0, right: 0, hasNotch: false, cornerRadius: 18 },
  },
  {
    id: 'samsung-galaxy-s23',
    label: 'Samsung Galaxy S23',
    category: 'Phone',
    width: 360,
    height: 780,
    dpi: 425,
    rotatable: true,
    defaultOrientation: 'portrait',
    platform: 'Android',
    memoryMB: 8192,
    touchInput: true,
    safeArea: { top: 36, bottom: 24, left: 0, right: 0, hasNotch: true, cornerRadius: 36 },
  },
  {
    id: 'average-laptop',
    label: 'Average Laptop',
    category: 'Display',
    width: 1366,
    height: 768,
    dpi: 96,
    rotatable: false,
    defaultOrientation: 'landscape',
    platform: 'Desktop',
    memoryMB: 8192,
    touchInput: false,
    safeArea: { top: 0, bottom: 0, left: 0, right: 0, hasNotch: false, cornerRadius: 0 },
  },
  {
    id: '1080p-hd',
    label: '1080p HD',
    category: 'Display',
    width: 1920,
    height: 1080,
    dpi: 96,
    rotatable: false,
    defaultOrientation: 'landscape',
    platform: 'Desktop',
    memoryMB: 16384,
    touchInput: false,
    safeArea: { top: 0, bottom: 0, left: 0, right: 0, hasNotch: false, cornerRadius: 0 },
  },
  {
    id: '720p',
    label: '720p',
    category: 'Display',
    width: 1280,
    height: 720,
    dpi: 96,
    rotatable: false,
    defaultOrientation: 'landscape',
    platform: 'Desktop',
    memoryMB: 8192,
    touchInput: false,
    safeArea: { top: 0, bottom: 0, left: 0, right: 0, hasNotch: false, cornerRadius: 0 },
  },
  {
    id: 'xbox',
    label: 'Xbox',
    category: 'Console',
    width: 1920,
    height: 1080,
    dpi: 96,
    rotatable: false,
    defaultOrientation: 'landscape',
    platform: 'Console',
    memoryMB: 10240,
    touchInput: false,
    safeArea: { top: 0, bottom: 0, left: 0, right: 0, hasNotch: false, cornerRadius: 0 },
  },
  {
    id: 'playstation-5',
    label: 'PlayStation 5',
    category: 'Console',
    width: 1920,
    height: 1080,
    dpi: 96,
    rotatable: false,
    defaultOrientation: 'landscape',
    platform: 'Console',
    memoryMB: 16384,
    touchInput: false,
    safeArea: { top: 0, bottom: 0, left: 0, right: 0, hasNotch: false, cornerRadius: 0 },
  },
  {
    id: 'fit-to-window',
    label: 'Fit to Window',
    category: 'Window',
    width: 0,
    height: 0,
    dpi: 96,
    rotatable: false,
    defaultOrientation: 'landscape',
    platform: 'Window',
    touchInput: false,
    safeArea: { top: 0, bottom: 0, left: 0, right: 0, hasNotch: false, cornerRadius: 0 },
  },
]);

export function computeDeviceSafeAreaInsets(
  preset: DevicePreset,
  orientation: DeviceOrientation,
): DeviceSafeAreaInsets {
  const base = preset.safeArea ?? {
    top: 0,
    bottom: 0,
    left: 0,
    right: 0,
    hasNotch: false,
    cornerRadius: 0,
  };
  if (!preset.rotatable || orientation === 'portrait') {
    return { ...base };
  }
  if (preset.category === 'Phone') {
    const sideInset = Math.max(base.top, base.left, base.right);
    return {
      top: 0,
      bottom: base.bottom > 0 ? Math.min(base.bottom, 21) : 0,
      left: sideInset,
      right: preset.platform === 'iOS' ? sideInset : base.bottom,
      hasNotch: base.hasNotch,
      cornerRadius: base.cornerRadius,
    };
  }
  return { ...base };
}

export function getDeviceInputCursorMode(preset: DevicePreset): DeviceInputCursorMode {
  if (preset.touchInput || preset.category === 'Phone' || preset.category === 'Tablet') {
    return 'touch';
  }
  if (preset.category === 'Console' || preset.platform === 'Console') {
    return 'gamepad';
  }
  return 'mouse';
}

const PLATFORM_MEMORY_TIERS_MB: Readonly<Record<DevicePreset['platform'], readonly number[]>> =
  Object.freeze({
    iOS: Object.freeze([2048, 3072, 4096, 6144, 8192]),
    Android: Object.freeze([2048, 3072, 4096, 6144, 8192, 12288]),
    Desktop: Object.freeze([4096, 8192, 16384, 32768]),
    Console: Object.freeze([10240, 16384]),
    Window: Object.freeze([8192]),
  });

export function serializeDeviceEmulatorState(state: DeviceEmulatorState): string {
  return JSON.stringify({
    presetId: state.presetId,
    orientation: state.orientation,
    scalingMode: state.scalingMode ?? 'Fit to Window',
    multiTouchEnabled: Boolean(state.multiTouchEnabled),
    showSafeArea: state.showSafeArea !== false,
    graphicsQuality: state.graphicsQuality,
    networkLagSec: Number.isFinite(state.networkLagSec)
      ? Math.max(0, Math.min(10, Math.round(state.networkLagSec * 1000) / 1000))
      : 0,
  });
}

export function deserializeDeviceEmulatorState(
  raw: string,
  customPresets?: readonly DevicePreset[],
): Partial<DeviceEmulatorState> | null {
  if (!raw || typeof raw !== 'string') return null;
  let parsed: unknown;
  try {
    parsed = JSON.parse(raw);
  } catch {
    return null;
  }
  if (!parsed || typeof parsed !== 'object') return null;
  const obj = parsed as Record<string, unknown>;
  const all =
    customPresets && customPresets.length > 0
      ? (() => {
          const byId = new Map<string, DevicePreset>();
          for (const p of DEVICE_PRESETS) byId.set(p.id, p);
          for (const p of customPresets) {
            if (p && typeof p.id === 'string' && p.id.trim()) byId.set(p.id, p);
          }
          return Array.from(byId.values());
        })()
      : DEVICE_PRESETS;
  const preset =
    typeof obj.presetId === 'string'
      ? all.find((p) => p.id === obj.presetId)
      : undefined;
  const validOrientations: readonly DeviceOrientation[] = ['portrait', 'landscape'];
  const validScaling: readonly DeviceScalingMode[] = [
    'Fit to Window',
    'Actual Resolution',
    'Physical Size',
  ];
  const validGfx: readonly DeviceEmulatorState['graphicsQuality'][] = [
    'Auto',
    '1',
    '3',
    '5',
    '7',
    '10',
  ];
  const rawLag =
    typeof obj.networkLagSec === 'number' && Number.isFinite(obj.networkLagSec)
      ? Math.max(0, Math.min(10, Math.round(obj.networkLagSec * 1000) / 1000))
      : 0;
  return {
    ...(preset ? { presetId: preset.id, presetLabel: preset.label } : {}),
    ...(typeof obj.orientation === 'string' &&
    validOrientations.includes(obj.orientation as DeviceOrientation)
      ? { orientation: obj.orientation as DeviceOrientation }
      : {}),
    ...(typeof obj.scalingMode === 'string' &&
    validScaling.includes(obj.scalingMode as DeviceScalingMode)
      ? { scalingMode: obj.scalingMode as DeviceScalingMode }
      : {}),
    multiTouchEnabled: Boolean(obj.multiTouchEnabled),
    showSafeArea: obj.showSafeArea !== false,
    graphicsQuality:
      typeof obj.graphicsQuality === 'string' &&
      validGfx.includes(obj.graphicsQuality as DeviceEmulatorState['graphicsQuality'])
        ? (obj.graphicsQuality as DeviceEmulatorState['graphicsQuality'])
        : 'Auto',
    networkLagSec: rawLag,
  };
}

export function getPerformanceSimulationMemoryTiers(
  platform: DevicePreset['platform'],
): readonly number[] {
  return PLATFORM_MEMORY_TIERS_MB[platform] ?? PLATFORM_MEMORY_TIERS_MB.Desktop;
}

export function toEmulatedDeviceMetadata(
  preset: DevicePreset,
  isCustom = false,
): EmulatedDeviceMetadata {
  const memoryMB = preset.memoryMB ?? (preset.category === 'Phone' ? 4096 : 8192);
  const tier: EmulatedDeviceMetadata['tier'] =
    memoryMB >= 8192 ? 'High' : memoryMB >= 4096 ? 'Medium' : 'Low';
  const isTouch = getDeviceInputCursorMode(preset) === 'touch';
  return {
    deviceForm: preset.category,
    deviceId: preset.id,
    deviceName: preset.label,
    dpi: preset.dpi,
    height: preset.height,
    width: preset.width,
    isCustom,
    portraitKeyboardHeight: isTouch ? (preset.category === 'Tablet' ? 320 : 291) : 0,
    landscapeKeyboardHeight: isTouch ? (preset.category === 'Tablet' ? 352 : 216) : 0,
    memoryMB,
    platform: preset.platform,
    tier,
  };
}

export const PLAYER_EMULATOR_LOCALES: readonly PlayerEmulatorLocaleOption[] = Object.freeze([
  { code: 'en-us', label: 'English (en-us)', cloudLabel: 'en-us' },
  { code: 'es-es', label: 'Spanish (es-es)', cloudLabel: 'es-es' },
  { code: 'fr-fr', label: 'French (fr-fr)', cloudLabel: 'fr-fr' },
  { code: 'de-de', label: 'German (de-de)', cloudLabel: 'de-de' },
  { code: 'it-it', label: 'Italian (it-it)', cloudLabel: 'it-it' },
  { code: 'pt-br', label: 'Portuguese (pt-br)', cloudLabel: 'pt-br' },
  { code: 'ja-jp', label: 'Japanese (ja-jp)', cloudLabel: 'ja-jp' },
  { code: 'ko-kr', label: 'Korean (ko-kr)', cloudLabel: 'ko-kr' },
  { code: 'zh-cn', label: 'Chinese Simplified (zh-cn)', cloudLabel: 'zh-cn' },
  { code: 'zh-tw', label: 'Chinese Traditional (zh-tw)', cloudLabel: 'zh-tw' },
  { code: 'ru-ru', label: 'Russian (ru-ru)', cloudLabel: 'ru-ru' },
  { code: 'pl-pl', label: 'Polish (pl-pl)', cloudLabel: 'pl-pl' },
  { code: 'tr-tr', label: 'Turkish (tr-tr)', cloudLabel: 'tr-tr' },
  { code: 'id-id', label: 'Indonesian (id-id)', cloudLabel: 'id-id' },
  { code: 'th-th', label: 'Thai (th-th)', cloudLabel: 'th-th' },
  { code: 'vi-vn', label: 'Vietnamese (vi-vn)', cloudLabel: 'vi-vn' },
  { code: 'ar-001', label: 'Arabic (ar-001)', cloudLabel: 'ar-001' },
  { code: 'custom', label: '(Custom)', cloudLabel: 'custom' },
]);

export const PLAYER_EMULATOR_REGIONS: readonly PlayerEmulatorRegionOption[] = Object.freeze([
  { code: 'US', label: 'United States (US)' },
  { code: 'CA', label: 'Canada (CA)' },
  { code: 'GB', label: 'United Kingdom (GB)' },
  { code: 'DE', label: 'Germany (DE)' },
  { code: 'FR', label: 'France (FR)' },
  { code: 'ES', label: 'Spain (ES)' },
  { code: 'IT', label: 'Italy (IT)' },
  { code: 'BR', label: 'Brazil (BR)' },
  { code: 'MX', label: 'Mexico (MX)' },
  { code: 'JP', label: 'Japan (JP)' },
  { code: 'KR', label: 'South Korea (KR)' },
  { code: 'CN', label: 'China (CN)' },
  { code: 'IN', label: 'India (IN)' },
  { code: 'TR', label: 'Turkey (TR)' },
  { code: 'SA', label: 'Saudi Arabia (SA)' },
  { code: 'NL', label: 'Netherlands (NL)' },
  { code: 'BE', label: 'Belgium (BE)' },
  { code: 'AU', label: 'Australia (AU)' },
]);

const POLICY_METADATA: readonly {
  key: keyof PlayerEmulatorPolicyState;
  label: string;
  description: string;
}[] = Object.freeze([
  {
    key: 'ArePaidRandomItemsRestricted',
    label: 'ArePaidRandomItemsRestricted',
    description: 'Restrict paid random items for regional compliance.',
  },
  {
    key: 'AreAdsAllowed',
    label: 'AreAdsAllowed',
    description: 'Allow in-experience advertising surfaces.',
  },
  {
    key: 'IsPaidItemTradingAllowed',
    label: 'IsPaidItemTradingAllowed',
    description: 'Allow trading of paid virtual items.',
  },
  {
    key: 'IsSubjectToChinaPolicies',
    label: 'IsSubjectToChinaPolicies',
    description: 'Apply China regional content and social policies.',
  },
  {
    key: 'IsEligibleToPurchaseSubscription',
    label: 'IsEligibleToPurchaseSubscription',
    description: 'Allow subscription purchase prompts.',
  },
  {
    key: 'SocialMediaReferencesAllowed',
    label: 'SocialMediaReferencesAllowed',
    description: 'Allow external social media links (YouTube, X, Discord).',
  },
  {
    key: 'IsVideoAllowed',
    label: 'IsVideoAllowed',
    description: 'Allow VideoFrame playback in the experience.',
  },
]);

const DEFAULT_POLICIES: PlayerEmulatorPolicyState = {
  ArePaidRandomItemsRestricted: false,
  AreAdsAllowed: true,
  IsPaidItemTradingAllowed: true,
  IsSubjectToChinaPolicies: false,
  IsEligibleToPurchaseSubscription: true,
  SocialMediaReferencesAllowed: true,
  IsVideoAllowed: true,
};

const REGION_POLICY_OVERRIDES: Readonly<Record<string, Partial<PlayerEmulatorPolicyState>>> =
  Object.freeze({
    CN: {
      IsSubjectToChinaPolicies: true,
      AreAdsAllowed: false,
      IsPaidItemTradingAllowed: false,
      IsEligibleToPurchaseSubscription: false,
      SocialMediaReferencesAllowed: false,
      IsVideoAllowed: false,
    },
    NL: {
      ArePaidRandomItemsRestricted: true,
      IsPaidItemTradingAllowed: false,
    },
    BE: {
      ArePaidRandomItemsRestricted: true,
      IsPaidItemTradingAllowed: false,
    },
    GB: {
      ArePaidRandomItemsRestricted: true,
    },
    AU: {
      ArePaidRandomItemsRestricted: true,
    },
    KR: {
      ArePaidRandomItemsRestricted: true,
    },
  });

export function getRegionDefaultPolicies(regionCode: string): PlayerEmulatorPolicyState {
  const code = regionCode.trim().toUpperCase();
  return {
    ...DEFAULT_POLICIES,
    ...(REGION_POLICY_OVERRIDES[code] ?? {}),
  };
}

export function getRegionDefaultExternalLinks(regionCode: string): ExternalLinkReference[] {
  const policies = getRegionDefaultPolicies(regionCode);
  if (policies.IsSubjectToChinaPolicies || !policies.SocialMediaReferencesAllowed) {
    return [];
  }
  return [...ALL_EXTERNAL_LINK_REFERENCES];
}

export function getPolicyInfoForPlayer(state: PlayerEmulatorState): PlayerEmulatorPolicyInfo {
  const p = state.policies;
  const allowLinks = !p.IsSubjectToChinaPolicies && p.SocialMediaReferencesAllowed;
  const rawLinks = state.allowedExternalLinkReferences ?? ALL_EXTERNAL_LINK_REFERENCES;
  const allowedLinks: ExternalLinkReference[] = allowLinks
    ? rawLinks.filter((ref): ref is ExternalLinkReference =>
        ALL_EXTERNAL_LINK_REFERENCES.includes(ref),
      )
    : [];
  return {
    ArePaidRandomItemsRestricted: Boolean(p.ArePaidRandomItemsRestricted),
    AreAdsAllowed: !p.IsSubjectToChinaPolicies && Boolean(p.AreAdsAllowed),
    IsPaidItemTradingAllowed: !p.IsSubjectToChinaPolicies && Boolean(p.IsPaidItemTradingAllowed),
    IsSubjectToChinaPolicies: Boolean(p.IsSubjectToChinaPolicies),
    IsEligibleToPurchaseSubscription:
      !p.IsSubjectToChinaPolicies && Boolean(p.IsEligibleToPurchaseSubscription),
    IsContentSharingAllowed: !p.IsSubjectToChinaPolicies,
    AllowedExternalLinkReferences: allowedLinks,
  };
}

const PSEUDO_CHAR_MAP: Readonly<Record<string, string>> = Object.freeze({
  a: 'å', b: 'ƀ', c: 'ç', d: 'đ', e: 'é', f: 'ƒ', g: 'ĝ', h: 'ĥ',
  i: 'î', j: 'ĵ', k: 'ķ', l: 'ļ', m: 'ɱ', n: 'ñ', o: 'ö', p: 'þ',
  q: 'ǫ', r: 'ŕ', s: 'š', t: 'ţ', u: 'ü', v: 'ṽ', w: 'ŵ', x: 'ẋ',
  y: 'ý', z: 'ž',
  A: 'Å', B: 'Ɓ', C: 'Ç', D: 'Đ', E: 'É', F: 'Ƒ', G: 'Ĝ', H: 'Ĥ',
  I: 'Î', J: 'Ĵ', K: 'Ķ', L: 'Ļ', M: 'M', N: 'Ñ', O: 'Ö', P: 'Þ',
  Q: 'Ǫ', R: 'Ŕ', S: 'Š', T: 'Ţ', U: 'Ü', V: 'Ṽ', W: 'Ŵ', X: 'Ẋ',
  Y: 'Ý', Z: 'Ž',
});

/**
 * Applies Roblox Studio PlayerEmulator pseudolocalization: accents Latin characters,
 * preserves `{Key}` / `%s` format placeholders, and elongates text by `elongationPercent` (0..100).
 */
export function pseudolocalizeText(text: string, elongationPercent = 0): string {
  if (!text) return '';
  const pct = Number.isFinite(elongationPercent)
    ? Math.max(0, Math.min(100, elongationPercent))
    : 0;
  let out = '';
  let i = 0;
  while (i < text.length) {
    if (text[i] === '{') {
      const close = text.indexOf('}', i + 1);
      if (close > i) {
        out += text.slice(i, close + 1);
        i = close + 1;
        continue;
      }
    }
    if (text[i] === '%' && i + 1 < text.length && /[a-zA-Z%]/.test(text[i + 1])) {
      out += text.slice(i, i + 2);
      i += 2;
      continue;
    }
    const ch = text[i];
    out += PSEUDO_CHAR_MAP[ch] ?? ch;
    i++;
  }
  const extraLen = Math.round((text.length * pct) / 100);
  const pad = extraLen > 0 ? ' ' + '~'.repeat(extraLen) : '';
  return `[${out}${pad}]`;
}

const BCP47_LOCALE_RE = /^[a-z]{2,3}(?:-[a-z0-9]{2,8})*$/i;

export function serializePlayerEmulatorState(state: PlayerEmulatorState): string {
  const trimmedCustom = state.customLocale.trim();
  const effectiveLocale =
    state.locale === 'custom'
      ? (BCP47_LOCALE_RE.test(trimmedCustom) ? trimmedCustom : 'en-us')
      : state.locale;
  const policyInfo = getPolicyInfoForPlayer(state);
  return JSON.stringify({
    isEnabled: state.testProfileEnabled,
    emulatedLocale: effectiveLocale,
    pseudolocalize: state.pseudolocalize,
    textElongationFactor: Math.max(0, Math.min(100, Math.round(state.textElongationFactor))),
    countryRegionCode: state.regionCode,
    customPoliciesEnabled: state.customPoliciesEnabled,
    policies: { ...state.policies },
    allowedExternalLinkReferences: policyInfo.AllowedExternalLinkReferences,
  });
}

export function deserializePlayerEmulatorState(raw: string): Partial<PlayerEmulatorState> | null {
  if (!raw || typeof raw !== 'string') return null;
  let parsed: unknown;
  try {
    parsed = JSON.parse(raw);
  } catch {
    return null;
  }
  if (!parsed || typeof parsed !== 'object') return null;
  const obj = parsed as Record<string, unknown>;
  const regionCode =
    typeof obj.countryRegionCode === 'string' && obj.countryRegionCode.trim()
      ? obj.countryRegionCode.trim().toUpperCase()
      : 'US';
  const rawLocale =
    typeof obj.emulatedLocale === 'string' && obj.emulatedLocale.trim()
      ? obj.emulatedLocale.trim()
      : 'en-us';
  const normalizedLocale = rawLocale.toLowerCase();
  const isKnown = PLAYER_EMULATOR_LOCALES.some(
    (l) => l.code === normalizedLocale && l.code !== 'custom',
  );
  const customPoliciesEnabled = Boolean(obj.customPoliciesEnabled);
  const basePolicies = getRegionDefaultPolicies(regionCode);
  const rawPolicies =
    obj.policies && typeof obj.policies === 'object'
      ? (obj.policies as Record<string, unknown>)
      : null;
  const policies: PlayerEmulatorPolicyState = { ...basePolicies };
  if (customPoliciesEnabled && rawPolicies) {
    for (const meta of POLICY_METADATA) {
      if (typeof rawPolicies[meta.key] === 'boolean') {
        policies[meta.key] = rawPolicies[meta.key] as boolean;
      }
    }
  }
  const rawLinks = Array.isArray(obj.allowedExternalLinkReferences)
    ? obj.allowedExternalLinkReferences.filter(
        (x): x is ExternalLinkReference =>
          typeof x === 'string' &&
          ALL_EXTERNAL_LINK_REFERENCES.includes(x as ExternalLinkReference),
      )
    : null;
  const allowedExternalLinkReferences =
    customPoliciesEnabled && rawLinks
      ? rawLinks
      : policies.IsSubjectToChinaPolicies || !policies.SocialMediaReferencesAllowed
        ? []
        : [...ALL_EXTERNAL_LINK_REFERENCES];
  const rawElong =
    typeof obj.textElongationFactor === 'number' && Number.isFinite(obj.textElongationFactor)
      ? Math.max(0, Math.min(100, Math.round(obj.textElongationFactor)))
      : 0;
  return {
    testProfileEnabled: Boolean(obj.isEnabled),
    locale: isKnown ? normalizedLocale : 'custom',
    customLocale: isKnown ? '' : rawLocale,
    pseudolocalize: Boolean(obj.pseudolocalize),
    textElongationFactor: rawElong,
    regionCode,
    customPoliciesEnabled,
    policies,
    allowedExternalLinkReferences,
  };
}

function getPluginToolsCss(): string {
  return `
.st-pt-root {
  --st-pt-bg: var(--st-dock-bg, #ffffff);
  --st-pt-surface: var(--st-dock-row-alt, #f5f5f5);
  --st-pt-surface-hover: var(--st-dock-row-hover, #e8f1fc);
  --st-pt-surface-sel: var(--st-dock-row-sel, #cce2ff);
  --st-pt-border: var(--st-ribbon-border, #d4d4d4);
  --st-pt-title-bg: var(--st-dock-title-bg, #e3e3e3);
  --st-pt-fg: var(--st-fg, #1f1f1f);
  --st-pt-muted: var(--st-muted, #61656b);
  --st-pt-input-bg: var(--st-input-bg, #ffffff);
  --st-pt-input-border: var(--st-input-border, #c6c6c6);
  --st-pt-accent: var(--st-collab-bg, #00a2ff);
  --st-pt-accent-hover: #008ce0;
  --st-pt-accent-fg: #ffffff;
  --st-pt-err: #c62828;
  --st-pt-err-bg: rgba(198, 40, 40, 0.1);
  --st-pt-font: var(--st-font, 'Builder Sans', 'Source Sans Pro', 'Segoe UI', Arial, sans-serif);
  --st-pt-mono: var(--st-mono, 'Builder Mono', 'Cascadia Mono', 'Consolas', monospace);

  background: var(--st-pt-bg);
  color: var(--st-pt-fg);
  font-family: var(--st-pt-font);
  font-size: 12px;
  line-height: 1.35;
  box-sizing: border-box;
}

html[data-studio-theme="dark"] .st-pt-root {
  --st-pt-bg: var(--st-dock-bg, #2e2e2e);
  --st-pt-surface: var(--st-dock-row-alt, #252525);
  --st-pt-surface-hover: var(--st-dock-row-hover, #383838);
  --st-pt-surface-sel: var(--st-dock-row-sel, #0b5a9d);
  --st-pt-border: var(--st-ribbon-border, #404040);
  --st-pt-title-bg: var(--st-dock-title-bg, #353535);
  --st-pt-fg: var(--st-fg, #e0e0e0);
  --st-pt-muted: var(--st-muted, #a0a0a0);
  --st-pt-input-bg: var(--st-input-bg, #222222);
  --st-pt-input-border: var(--st-input-border, #4c4c4c);
  --st-pt-accent: var(--st-collab-bg, #00a2ff);
  --st-pt-accent-hover: #1ab0ff;
  --st-pt-accent-fg: #ffffff;
  --st-pt-err: #ef6c6c;
  --st-pt-err-bg: rgba(239, 108, 108, 0.14);
}

.st-pt-root *,
.st-pt-root *::before,
.st-pt-root *::after {
  box-sizing: border-box;
}

/* Panel shell */
.st-pt-panel {
  display: flex;
  flex-direction: column;
  gap: 10px;
  padding: 10px 12px;
  height: 100%;
  min-height: 0;
  overflow-y: auto;
}

.st-pt-section {
  display: flex;
  flex-direction: column;
  gap: 6px;
  padding-bottom: 10px;
  border-bottom: 1px solid var(--st-pt-border);
}

.st-pt-section:last-of-type {
  border-bottom: none;
  padding-bottom: 0;
}

.st-pt-section-title {
  font-size: 11px;
  font-weight: 700;
  color: var(--st-pt-muted);
  text-transform: uppercase;
  letter-spacing: 0.03em;
}

.st-pt-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
}

.st-pt-row-wrap {
  display: flex;
  flex-wrap: wrap;
  align-items: center;
  gap: 6px;
}

.st-pt-label {
  color: var(--st-pt-fg);
  font-size: 12px;
  font-weight: 500;
}

.st-pt-muted {
  color: var(--st-pt-muted);
  font-size: 11px;
}

.st-pt-mono {
  font-family: var(--st-pt-mono);
  font-size: 11px;
}

/* Segmented controls (Mode, Align In, Rig Type) */
.st-pt-seg {
  display: grid;
  grid-auto-flow: column;
  grid-auto-columns: 1fr;
  border: 1px solid var(--st-pt-input-border);
  border-radius: 3px;
  overflow: hidden;
  background: var(--st-pt-input-bg);
}

.st-pt-seg-btn {
  appearance: none;
  border: none;
  border-right: 1px solid var(--st-pt-input-border);
  background: transparent;
  color: var(--st-pt-fg);
  font: inherit;
  font-size: 12px;
  padding: 5px 8px;
  cursor: pointer;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  gap: 5px;
  transition: background-color 0.1s ease;
}

.st-pt-seg-btn:last-child {
  border-right: none;
}

.st-pt-seg-btn:hover:not([aria-pressed="true"]) {
  background: var(--st-pt-surface-hover);
}

.st-pt-seg-btn[aria-pressed="true"] {
  background: var(--st-pt-accent);
  color: var(--st-pt-accent-fg);
  font-weight: 600;
}

/* Checkboxes & Radios */
.st-pt-check-row {
  display: inline-flex;
  align-items: center;
  gap: 6px;
  cursor: pointer;
  user-select: none;
  font-size: 12px;
  padding: 2px 0;
}

.st-pt-check-row input {
  margin: 0;
  accent-color: var(--st-pt-accent);
  cursor: pointer;
}

.st-pt-axes-grid {
  display: grid;
  grid-template-columns: repeat(3, minmax(0, 1fr));
  gap: 6px;
  margin-top: 2px;
}

.st-pt-axis-chip {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  gap: 5px;
  padding: 4px 6px;
  border: 1px solid var(--st-pt-input-border);
  border-radius: 3px;
  background: var(--st-pt-input-bg);
  cursor: pointer;
  user-select: none;
  font-weight: 600;
}

.st-pt-axis-chip input {
  margin: 0;
  accent-color: var(--st-pt-accent);
}

.st-pt-axis-x { color: #d93838; }
.st-pt-axis-y { color: #2e9e44; }
.st-pt-axis-z { color: #2a70d6; }

html[data-studio-theme="dark"] .st-pt-axis-x { color: #ff6b6b; }
html[data-studio-theme="dark"] .st-pt-axis-y { color: #5cd673; }
html[data-studio-theme="dark"] .st-pt-axis-z { color: #5da3ff; }

/* Inputs & Selects */
.st-pt-select,
.st-pt-input {
  width: 100%;
  background: var(--st-pt-input-bg);
  color: var(--st-pt-fg);
  border: 1px solid var(--st-pt-input-border);
  border-radius: 3px;
  padding: 4px 6px;
  font: inherit;
  font-size: 12px;
  outline: none;
}

.st-pt-select:focus,
.st-pt-input:focus {
  border-color: var(--st-pt-accent);
}

.st-pt-select:disabled,
.st-pt-input:disabled {
  opacity: 0.55;
  cursor: not-allowed;
}

/* Buttons */
.st-pt-btn {
  appearance: none;
  border: 1px solid var(--st-pt-input-border);
  background: var(--st-pt-surface);
  color: var(--st-pt-fg);
  border-radius: 3px;
  padding: 5px 10px;
  font: inherit;
  font-size: 12px;
  font-weight: 600;
  cursor: pointer;
  display: inline-flex;
  align-items: center;
  justify-content: center;
  gap: 5px;
  white-space: nowrap;
  flex-shrink: 0;
}

.st-pt-btn:hover:not(:disabled) {
  background: var(--st-pt-surface-hover);
}

.st-pt-btn:disabled {
  opacity: 0.5;
  cursor: not-allowed;
}

.st-pt-btn-primary {
  background: var(--st-pt-accent);
  border-color: var(--st-pt-accent);
  color: var(--st-pt-accent-fg);
}

.st-pt-btn-primary:hover:not(:disabled) {
  background: var(--st-pt-accent-hover);
  border-color: var(--st-pt-accent-hover);
}

.st-pt-btn-block {
  width: 100%;
  padding: 6px 12px;
}

/* Status banner */
.st-pt-status {
  padding: 6px 8px;
  border-radius: 3px;
  background: var(--st-pt-surface);
  border: 1px solid var(--st-pt-border);
  color: var(--st-pt-muted);
  font-size: 11px;
}

.st-pt-status[data-error="true"] {
  background: var(--st-pt-err-bg);
  border-color: var(--st-pt-err);
  color: var(--st-pt-err);
}

/* Toggle switch */
.st-pt-switch {
  position: relative;
  display: inline-flex;
  align-items: center;
  cursor: pointer;
  user-select: none;
}

.st-pt-switch input {
  position: absolute;
  opacity: 0;
  width: 0;
  height: 0;
}

.st-pt-switch-track {
  width: 32px;
  height: 18px;
  border-radius: 999px;
  background: var(--st-pt-input-border);
  position: relative;
  transition: background-color 0.15s ease;
}

.st-pt-switch-track::after {
  content: '';
  position: absolute;
  top: 2px;
  left: 2px;
  width: 14px;
  height: 14px;
  border-radius: 50%;
  background: #ffffff;
  transition: transform 0.15s ease;
}

.st-pt-switch input:checked + .st-pt-switch-track {
  background: var(--st-pt-accent);
}

.st-pt-switch input:checked + .st-pt-switch-track::after {
  transform: translateX(14px);
}

.st-pt-switch input:disabled + .st-pt-switch-track {
  opacity: 0.5;
  cursor: not-allowed;
}

/* Rig Generator cards */
.st-pt-rig-grid {
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 8px;
}

.st-pt-rig-card {
  appearance: none;
  border: 1px solid var(--st-pt-border);
  border-radius: 4px;
  background: var(--st-pt-surface);
  color: var(--st-pt-fg);
  padding: 8px 6px;
  display: flex;
  flex-direction: column;
  align-items: center;
  gap: 4px;
  text-align: center;
  cursor: pointer;
  font: inherit;
  transition: border-color 0.12s ease, background-color 0.12s ease;
}

.st-pt-rig-card:hover:not(:disabled) {
  background: var(--st-pt-surface-hover);
  border-color: var(--st-pt-accent);
}

.st-pt-rig-card[aria-pressed="true"] {
  background: var(--st-pt-surface-sel);
  border-color: var(--st-pt-accent);
}

.st-pt-rig-card:disabled {
  opacity: 0.45;
  cursor: not-allowed;
}

.st-pt-rig-card-title {
  font-size: 12px;
  font-weight: 600;
}

.st-pt-rig-card-sub {
  font-size: 10px;
  color: var(--st-pt-muted);
}

.st-pt-rig-svg {
  width: 48px;
  height: 54px;
  display: block;
}

/* Device Emulator top bar */
.st-pt-devbar {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
  padding: 4px 10px;
  background: var(--st-pt-title-bg);
  border-bottom: 1px solid var(--st-pt-border);
  min-height: 32px;
}

.st-pt-devbar-group {
  display: inline-flex;
  align-items: center;
  gap: 5px;
}

.st-pt-devbar .st-pt-select {
  width: auto;
  min-width: 150px;
  padding: 3px 6px;
}

.st-pt-devbar-readout {
  padding: 2px 7px;
  border-radius: 3px;
  background: var(--st-pt-input-bg);
  border: 1px solid var(--st-pt-input-border);
  font-family: var(--st-pt-mono);
  font-size: 11px;
  color: var(--st-pt-fg);
  white-space: nowrap;
}

.st-pt-devbar-spacer {
  flex: 1 1 auto;
}

.st-pt-devbar-lag {
  width: 58px !important;
  padding: 3px 5px !important;
}

/* Player Emulator policy list */
.st-pt-policy-list {
  display: flex;
  flex-direction: column;
  gap: 6px;
}

.st-pt-policy-item {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  padding: 5px 7px;
  border: 1px solid var(--st-pt-border);
  border-radius: 3px;
  background: var(--st-pt-surface);
}

.st-pt-policy-meta {
  display: flex;
  flex-direction: column;
  gap: 1px;
  min-width: 0;
}

.st-pt-policy-name {
  font-family: var(--st-pt-mono);
  font-size: 11px;
  font-weight: 600;
  color: var(--st-pt-fg);
  overflow: hidden;
  text-overflow: ellipsis;
}

.st-pt-policy-desc {
  font-size: 10px;
  color: var(--st-pt-muted);
}

.st-pt-footer {
  display: flex;
  align-items: center;
  gap: 6px;
  margin-top: auto;
  padding-top: 8px;
  border-top: 1px solid var(--st-pt-border);
}

.st-pt-footer .st-pt-btn-block {
  flex: 1 1 auto;
  width: auto;
}

.st-pt-btn:focus-visible,
.st-pt-seg-btn:focus-visible,
.st-pt-rig-card:focus-visible,
.st-pt-select:focus-visible,
.st-pt-input:focus-visible {
  outline: 2px solid var(--st-pt-accent);
  outline-offset: 1px;
}

.st-pt-switch input:focus-visible + .st-pt-switch-track {
  outline: 2px solid var(--st-pt-accent);
  outline-offset: 2px;
}

.st-pt-muted[data-error="true"] {
  color: var(--st-pt-err);
}
`;
}

export function ensurePluginToolsStyles(doc: Document = document): void {
  if (typeof doc === 'undefined' || !doc?.head) return;
  if (doc.getElementById(PLUGIN_TOOLS_STYLE_ID)) return;
  const style = doc.createElement('style');
  style.id = PLUGIN_TOOLS_STYLE_ID;
  style.textContent = getPluginToolsCss();
  doc.head.appendChild(style);
}

function createElFactory(doc: Document) {
  return <K extends keyof HTMLElementTagNameMap>(
    tag: K,
    className?: string,
    text?: string,
  ): HTMLElementTagNameMap[K] => {
    const node = doc.createElement(tag);
    if (className) node.className = className;
    if (text !== undefined) node.textContent = text;
    return node;
  };
}

function renderRigSilhouetteSvg(
  preset: RigPresetDefinition,
  rigType: RigType,
  doc: Document = document,
): SVGSVGElement {
  const ns = 'http://www.w3.org/2000/svg';
  const svg = doc.createElementNS(ns, 'svg');
  svg.setAttribute('viewBox', '0 0 48 54');
  svg.setAttribute('class', 'st-pt-rig-svg');
  svg.setAttribute('aria-hidden', 'true');

  const isR15 = rigType === 'R15';
  const torsoFill =
    preset.bodyProportion === 'user'
      ? '#00a2ff'
      : preset.bodyProportion === 'skinned'
        ? '#5b7cfa'
        : preset.bodyProportion === 'feminine'
          ? '#c77dff'
          : preset.bodyProportion === 'masculine'
            ? '#3b82f6'
            : preset.bodyProportion === 'youth'
              ? '#34b37e'
              : '#8d96a0';
  const skinFill = preset.bodyProportion === 'skinned' ? '#89a3ff' : '#d8dde3';
  const stroke = 'currentColor';

  const torsoW =
    preset.bodyProportion === 'masculine'
      ? 18
      : preset.bodyProportion === 'feminine'
        ? 12
        : preset.bodyProportion === 'youth'
          ? 14
          : 16;
  const torsoX = 24 - torsoW / 2;
  const headR = preset.id === 'Block Avatar' ? 5 : 6;
  const armW = preset.bodyProportion === 'masculine' ? 6 : 5;
  const legW = preset.bodyProportion === 'feminine' ? 5 : 6;
  const legGap = 2;
  const rx = preset.id === 'Block Avatar' ? '1' : '2.5';

  const addRect = (x: number, y: number, w: number, h: number, fill: string, radius: string): void => {
    const r = doc.createElementNS(ns, 'rect');
    r.setAttribute('x', String(x));
    r.setAttribute('y', String(y));
    r.setAttribute('width', String(w));
    r.setAttribute('height', String(h));
    r.setAttribute('rx', radius);
    r.setAttribute('fill', fill);
    r.setAttribute('stroke', stroke);
    r.setAttribute('stroke-opacity', '0.35');
    r.setAttribute('stroke-width', '1');
    svg.appendChild(r);
  };

  if (preset.id === 'Block Avatar') {
    addRect(24 - headR, 3, headR * 2, headR * 2, skinFill, '1.5');
  } else {
    const head = doc.createElementNS(ns, 'circle');
    head.setAttribute('cx', '24');
    head.setAttribute('cy', '9');
    head.setAttribute('r', String(headR));
    head.setAttribute('fill', skinFill);
    head.setAttribute('stroke', stroke);
    head.setAttribute('stroke-opacity', '0.35');
    head.setAttribute('stroke-width', '1');
    svg.appendChild(head);
  }

  // Torso (split into upper/lower for R15 visual clarity)
  if (isR15) {
    addRect(torsoX, 17, torsoW, 9, torsoFill, rx);
    addRect(torsoX + 1, 26, torsoW - 2, 6, torsoFill, rx);
  } else {
    addRect(torsoX, 17, torsoW, 15, torsoFill, rx);
  }

  // Arms
  const leftArmX = torsoX - armW - 1.5;
  const rightArmX = torsoX + torsoW + 1.5;
  if (isR15) {
    addRect(leftArmX, 17, armW, 7, skinFill, rx);
    addRect(leftArmX, 24.5, armW, 7.5, skinFill, rx);
    addRect(rightArmX, 17, armW, 7, skinFill, rx);
    addRect(rightArmX, 24.5, armW, 7.5, skinFill, rx);
  } else {
    addRect(leftArmX, 17, armW, 15, skinFill, rx);
    addRect(rightArmX, 17, armW, 15, skinFill, rx);
  }

  // Legs
  const leftLegX = 24 - legGap / 2 - legW;
  const rightLegX = 24 + legGap / 2;
  const legFill = '#4b5563';
  if (isR15) {
    addRect(leftLegX, 33, legW, 8.5, legFill, rx);
    addRect(leftLegX, 42, legW, 8.5, legFill, rx);
    addRect(rightLegX, 33, legW, 8.5, legFill, rx);
    addRect(rightLegX, 42, legW, 8.5, legFill, rx);
  } else {
    addRect(leftLegX, 33, legW, 17, legFill, rx);
    addRect(rightLegX, 33, legW, 17, legFill, rx);
  }

  return svg;
}

// ---------------------------------------------------------------------------
// 1. AlignmentTool (AlignmentTool.rbxm)
// ---------------------------------------------------------------------------

function projectPartExtentsOntoAxis(
  part: DraggerPart,
  origin: DraggerVec3,
  unitAxis: DraggerVec3,
): { min: number; max: number; center: number } {
  const cf = cframeFromPart(part);
  const relCenter = sub3(cf.position, origin);
  const center = dot3(relCenter, unitAxis);
  const hx = (Number.isFinite(part.sx) ? Math.abs(part.sx) : 0) * 0.5;
  const hy = (Number.isFinite(part.sy) ? Math.abs(part.sy) : 0) * 0.5;
  const hz = (Number.isFinite(part.sz) ? Math.abs(part.sz) : 0) * 0.5;
  const rx = cframeVectorToWorld(cf, vec3(1, 0, 0));
  const ry = cframeVectorToWorld(cf, vec3(0, 1, 0));
  const rz = cframeVectorToWorld(cf, vec3(0, 0, 1));
  const extent =
    Math.abs(dot3(rx, unitAxis)) * hx +
    Math.abs(dot3(ry, unitAxis)) * hy +
    Math.abs(dot3(rz, unitAxis)) * hz;
  return { min: center - extent, max: center + extent, center };
}

function pickScalarMode(ext: { min: number; max: number; center: number }, mode: AlignMode): number {
  if (mode === 'Min') return ext.min;
  if (mode === 'Max') return ext.max;
  return ext.center;
}

export function computeAlignmentForSpace(
  parts: readonly DraggerPart[],
  axis: DraggerAxis,
  mode: AlignMode,
  space: AlignSpace,
  options?: { reference?: AlignReference; activePartId?: number | null; padding?: number },
): { result: AlignResult; plane: AlignPreviewPlane | null } {
  if (space === 'World' || parts.length === 0) {
    return {
      result: AlignToolEngine.computeAlignmentDeltas(parts, axis, mode, options),
      plane: AlignToolEngine.buildAlignPreviewPlane(parts, axis, mode, options),
    };
  }

  const activePart =
    options?.reference === 'Active' && options.activePartId != null
      ? parts.find((p) => p.id === options.activePartId)
      : undefined;
  const basisPart = activePart ?? parts[0];
  const basisCf = cframeFromPart(basisPart);
  const origin = basisCf.position;

  const uX = cframeVectorToWorld(basisCf, vec3(1, 0, 0));
  const uY = cframeVectorToWorld(basisCf, vec3(0, 1, 0));
  const uZ = cframeVectorToWorld(basisCf, vec3(0, 0, 1));
  const axisVec = axis === 'X' ? uX : axis === 'Y' ? uY : uZ;

  let minX = Infinity;
  let maxX = -Infinity;
  let minY = Infinity;
  let maxY = -Infinity;
  let minZ = Infinity;
  let maxZ = -Infinity;

  const partAxisExtents = parts.map((p) => {
    const ex = projectPartExtentsOntoAxis(p, origin, uX);
    const ey = projectPartExtentsOntoAxis(p, origin, uY);
    const ez = projectPartExtentsOntoAxis(p, origin, uZ);
    if (ex.min < minX) minX = ex.min;
    if (ex.max > maxX) maxX = ex.max;
    if (ey.min < minY) minY = ey.min;
    if (ey.max > maxY) maxY = ey.max;
    if (ez.min < minZ) minZ = ez.min;
    if (ez.max > maxZ) maxZ = ez.max;
    return axis === 'X' ? ex : axis === 'Y' ? ey : ez;
  });

  const combinedAxisExt =
    axis === 'X'
      ? { min: minX, max: maxX, center: (minX + maxX) * 0.5 }
      : axis === 'Y'
        ? { min: minY, max: maxY, center: (minY + maxY) * 0.5 }
        : { min: minZ, max: maxZ, center: (minZ + maxZ) * 0.5 };

  const refExt = activePart
    ? projectPartExtentsOntoAxis(activePart, origin, axisVec)
    : combinedAxisExt;
  const targetCoord = pickScalarMode(refExt, mode);

  const deltas = parts.map((p, idx) => {
    const shift = targetCoord - pickScalarMode(partAxisExtents[idx], mode);
    const delta = scale3(axisVec, shift);
    return {
      id: p.id,
      delta,
      newPosition: add3(vec3(p.x, p.y, p.z), delta),
    };
  });

  const worldBounds = AlignToolEngine.computeAlignmentDeltas(parts, axis, mode, options).bounds;
  const padding = Math.max(0, options?.padding ?? 1.5);
  const color: readonly [number, number, number] =
    axis === 'X'
      ? [0.95, 0.28, 0.28]
      : axis === 'Y'
        ? [0.28, 0.88, 0.36]
        : [0.28, 0.56, 0.98];

  const [t1Vec, t2Vec, c1, c2, h1, h2]: [DraggerVec3, DraggerVec3, number, number, number, number] =
    axis === 'X'
      ? [uY, uZ, (minY + maxY) * 0.5, (minZ + maxZ) * 0.5, (maxY - minY) * 0.5 + padding, (maxZ - minZ) * 0.5 + padding]
      : axis === 'Y'
        ? [uX, uZ, (minX + maxX) * 0.5, (minZ + maxZ) * 0.5, (maxX - minX) * 0.5 + padding, (maxZ - minZ) * 0.5 + padding]
        : [uX, uY, (minX + maxX) * 0.5, (minY + maxY) * 0.5, (maxX - minX) * 0.5 + padding, (maxY - minY) * 0.5 + padding];

  const planeCenter = add3(
    add3(origin, scale3(axisVec, targetCoord)),
    add3(scale3(t1Vec, c1), scale3(t2Vec, c2)),
  );
  const v1 = scale3(t1Vec, h1);
  const v2 = scale3(t2Vec, h2);
  const corners: readonly [DraggerVec3, DraggerVec3, DraggerVec3, DraggerVec3] = [
    sub3(sub3(planeCenter, v1), v2),
    sub3(add3(planeCenter, v1), v2),
    add3(add3(planeCenter, v1), v2),
    add3(sub3(planeCenter, v1), v2),
  ];

  const result: AlignResult = {
    axis,
    mode,
    targetValue: targetCoord,
    deltas,
    bounds: worldBounds,
  };
  const plane: AlignPreviewPlane = {
    axis,
    mode,
    coord: targetCoord,
    center: planeCenter,
    normal: axisVec,
    halfExtents: [h1, h2],
    corners,
    color,
  };

  return { result, plane };
}

/** Combines multi-axis AlignResult[] into one net delta & newPosition per part ID. */
export function combineAlignmentDeltas(
  parts: readonly DraggerPart[],
  results: readonly AlignResult[],
): { id: number; delta: DraggerVec3; newPosition: DraggerVec3; moved: boolean }[] {
  const byId = new Map<number, { x: number; y: number; z: number }>();
  for (const res of results) {
    for (const d of res.deltas) {
      const acc = byId.get(d.id) ?? { x: 0, y: 0, z: 0 };
      acc.x += d.delta.x;
      acc.y += d.delta.y;
      acc.z += d.delta.z;
      byId.set(d.id, acc);
    }
  }
  return parts.map((p) => {
    const acc = byId.get(p.id) ?? { x: 0, y: 0, z: 0 };
    const delta = vec3(acc.x, acc.y, acc.z);
    const moved = Math.hypot(delta.x, delta.y, delta.z) > 1e-4;
    return {
      id: p.id,
      delta,
      newPosition: add3(vec3(p.x, p.y, p.z), delta),
      moved,
    };
  });
}

/**
 * Evenly distributes 3+ parts along a World or Local axis between the two outermost
 * part centers while leaving the outermost two parts fixed.
 */
export function computeDistributionForSpace(
  parts: readonly DraggerPart[],
  axis: DraggerAxis,
  space: AlignSpace,
  basisPart?: DraggerPart,
): { id: number; delta: DraggerVec3; newPosition: DraggerVec3; moved: boolean }[] {
  if (parts.length < 3) {
    return parts.map((p) => ({
      id: p.id,
      delta: vec3(0, 0, 0),
      newPosition: vec3(p.x, p.y, p.z),
      moved: false,
    }));
  }
  const ref = basisPart ?? parts[0];
  const refCf = cframeFromPart(ref);
  const origin = space === 'Local' ? refCf.position : vec3(0, 0, 0);
  const unitAxis =
    space === 'Local'
      ? cframeVectorToWorld(
          refCf,
          axis === 'X' ? vec3(1, 0, 0) : axis === 'Y' ? vec3(0, 1, 0) : vec3(0, 0, 1),
        )
      : axis === 'X'
        ? vec3(1, 0, 0)
        : axis === 'Y'
          ? vec3(0, 1, 0)
          : vec3(0, 0, 1);

  const projected = parts.map((p, index) => ({
    part: p,
    index,
    coord: dot3(sub3(vec3(p.x, p.y, p.z), origin), unitAxis),
  }));
  const sorted = [...projected].sort((a, b) => a.coord - b.coord || a.index - b.index);
  const firstCoord = sorted[0].coord;
  const lastCoord = sorted[sorted.length - 1].coord;
  const step = (lastCoord - firstCoord) / (sorted.length - 1);

  const deltaById = new Map<number, DraggerVec3>();
  for (let i = 0; i < sorted.length; i++) {
    const target = firstCoord + step * i;
    const shift = target - sorted[i].coord;
    deltaById.set(sorted[i].part.id, scale3(unitAxis, shift));
  }

  return parts.map((p) => {
    const delta = deltaById.get(p.id) ?? vec3(0, 0, 0);
    return {
      id: p.id,
      delta,
      newPosition: add3(vec3(p.x, p.y, p.z), delta),
      moved: Math.hypot(delta.x, delta.y, delta.z) > 1e-4,
    };
  });
}

interface AlignmentToolPersistedState {
  mode: AlignMode;
  space: AlignSpace;
  relativeTo: AlignReference;
  axes: Record<DraggerAxis, boolean>;
}

interface RigGeneratorPersistedState {
  rigType: RigType;
  bodyShape: RigBodyShape;
}

const alignmentStateByContainer = new WeakMap<HTMLElement, AlignmentToolPersistedState>();
const rigGeneratorStateByContainer = new WeakMap<HTMLElement, RigGeneratorPersistedState>();
const deviceEmulatorStateByContainer = new WeakMap<HTMLElement, DeviceEmulatorState>();
const playerEmulatorStateByContainer = new WeakMap<HTMLElement, PlayerEmulatorState>();

export function resetPluginToolState(container: HTMLElement): void {
  alignmentStateByContainer.delete(container);
  rigGeneratorStateByContainer.delete(container);
  deviceEmulatorStateByContainer.delete(container);
  playerEmulatorStateByContainer.delete(container);
}

function isImeComposingEvent(ev: KeyboardEvent): boolean {
  return Boolean(ev.isComposing || ev.keyCode === 229 || ev.key === 'Process' || ev.key === 'Dead');
}

function bindSegmentedKeyNav<T extends string>(
  segEl: HTMLElement,
  order: readonly T[],
  btns: Map<T, HTMLButtonElement>,
  getCurrent: () => T,
  onSelect: (next: T) => void,
): void {
  segEl.addEventListener('keydown', (ev: KeyboardEvent) => {
    if (typeof ev.key !== 'string' || isImeComposingEvent(ev)) return;
    const idx = order.indexOf(getCurrent());
    if (idx < 0) return;
    let nextIdx = idx;
    if (ev.key === 'ArrowRight') nextIdx = (idx + 1) % order.length;
    else if (ev.key === 'ArrowLeft') nextIdx = (idx - 1 + order.length) % order.length;
    else if (ev.key === 'Home') nextIdx = 0;
    else if (ev.key === 'End') nextIdx = order.length - 1;
    else return;
    ev.preventDefault();
    const nextVal = order[nextIdx];
    onSelect(nextVal);
    btns.get(nextVal)?.focus();
  });
}

export function renderAlignmentToolView(
  container: HTMLElement,
  ctx: AlignmentToolContext = {},
): () => void {
  const doc = container.ownerDocument ?? document;
  const el = createElFactory(doc);
  ensurePluginToolsStyles(doc);

  const prev = alignmentStateByContainer.get(container);
  let mode: AlignMode = ctx.initialMode ?? prev?.mode ?? 'Center';
  let space: AlignSpace = ctx.initialSpace ?? prev?.space ?? 'World';
  let relativeTo: AlignReference = ctx.initialRelativeTo ?? prev?.relativeTo ?? 'Selection';
  const axes: Record<DraggerAxis, boolean> = {
    X: ctx.initialAxes?.X ?? prev?.axes.X ?? false,
    Y: ctx.initialAxes?.Y ?? prev?.axes.Y ?? true,
    Z: ctx.initialAxes?.Z ?? prev?.axes.Z ?? false,
  };
  const persistAlignState = (): void => {
    alignmentStateByContainer.set(container, {
      mode,
      space,
      relativeTo,
      axes: { ...axes },
    });
  };
  persistAlignState();

  container.innerHTML = '';
  const root = el('div', 'st-pt-root st-pt-panel');
  root.setAttribute('data-plugin', 'AlignmentTool');

  // Mode section (Center, Min, Max)
  const modeSection = el('div', 'st-pt-section');
  modeSection.appendChild(el('div', 'st-pt-section-title', 'Mode'));
  const modeSeg = el('div', 'st-pt-seg');
  modeSeg.setAttribute('role', 'group');
  modeSeg.setAttribute('aria-label', 'Alignment Mode');
  const modes: readonly AlignMode[] = ['Min', 'Center', 'Max'];
  const modeBtns = new Map<AlignMode, HTMLButtonElement>();
  const modeTitles: Record<AlignMode, string> = {
    Min: 'Align minimum bounds',
    Center: 'Align centers',
    Max: 'Align maximum bounds',
  };
  for (const m of modes) {
    const btn = el('button', 'st-pt-seg-btn', m);
    btn.type = 'button';
    btn.title = modeTitles[m];
    btn.setAttribute('aria-pressed', String(mode === m));
    btn.addEventListener('click', () => {
      mode = m;
      persistAlignState();
      for (const [key, b] of modeBtns) b.setAttribute('aria-pressed', String(key === mode));
      updatePreview();
    });
    modeBtns.set(m, btn);
    modeSeg.appendChild(btn);
  }
  modeSection.appendChild(modeSeg);
  bindSegmentedKeyNav(modeSeg, modes, modeBtns, () => mode, (next) => {
    mode = next;
    persistAlignState();
    for (const [key, b] of modeBtns) b.setAttribute('aria-pressed', String(key === mode));
    updatePreview();
  });
  root.appendChild(modeSection);

  // Align In section (World / Local + X/Y/Z checkboxes)
  const axesSection = el('div', 'st-pt-section');
  axesSection.appendChild(el('div', 'st-pt-section-title', 'Align In'));

  const spaceSeg = el('div', 'st-pt-seg');
  spaceSeg.setAttribute('role', 'group');
  spaceSeg.setAttribute('aria-label', 'Align In');
  const spaces: readonly AlignSpace[] = ['World', 'Local'];
  const spaceBtns = new Map<AlignSpace, HTMLButtonElement>();
  const axisLabels = new Map<DraggerAxis, HTMLSpanElement>();

  const syncAxisLabels = (): void => {
    for (const axis of ['X', 'Y', 'Z'] as const) {
      const span = axisLabels.get(axis);
      if (span) span.textContent = space === 'World' ? `World ${axis}` : axis;
    }
  };

  const spaceTitles: Record<AlignSpace, string> = {
    World: 'Align along World X, Y, Z axes',
    Local: 'Align along Local object axes',
  };
  for (const sp of spaces) {
    const btn = el('button', 'st-pt-seg-btn', sp);
    btn.type = 'button';
    btn.title = spaceTitles[sp];
    btn.setAttribute('aria-pressed', String(space === sp));
    btn.addEventListener('click', () => {
      space = sp;
      persistAlignState();
      for (const [key, b] of spaceBtns) b.setAttribute('aria-pressed', String(key === space));
      syncAxisLabels();
      updatePreview();
    });
    spaceBtns.set(sp, btn);
    spaceSeg.appendChild(btn);
  }
  axesSection.appendChild(spaceSeg);
  bindSegmentedKeyNav(spaceSeg, spaces, spaceBtns, () => space, (next) => {
    space = next;
    persistAlignState();
    for (const [key, b] of spaceBtns) b.setAttribute('aria-pressed', String(key === space));
    syncAxisLabels();
    updatePreview();
  });

  const axesGrid = el('div', 'st-pt-axes-grid');
  for (const axis of ['X', 'Y', 'Z'] as const) {
    const chip = el('label', `st-pt-axis-chip st-pt-axis-${axis.toLowerCase()}`);
    const cb = doc.createElement('input');
    cb.type = 'checkbox';
    cb.checked = axes[axis];
    cb.setAttribute('aria-label', `Align ${axis} axis`);
    cb.addEventListener('change', () => {
      axes[axis] = cb.checked;
      persistAlignState();
      updatePreview();
    });
    const text = el('span', undefined, space === 'World' ? `World ${axis}` : axis);
    axisLabels.set(axis, text);
    chip.append(cb, text);
    axesGrid.appendChild(chip);
  }
  axesSection.appendChild(axesGrid);
  root.appendChild(axesSection);

  // Relative To section (Selection / Active Object)
  const relSection = el('div', 'st-pt-section');
  relSection.appendChild(el('div', 'st-pt-section-title', 'Relative To'));

  const radioName = `st-pt-align-rel-${Math.random().toString(36).slice(2, 8)}`;
  const relOptions: readonly { value: AlignReference; label: string; title: string }[] = [
    {
      value: 'Selection',
      label: 'Selection',
      title: 'Align objects relative to the combined Selection Bounds.',
    },
    {
      value: 'Active',
      label: 'Active Object',
      title:
        'Align objects relative to the most recently selected object. Click on a selected object to switch the active object.',
    },
  ];
  for (const opt of relOptions) {
    const row = el('label', 'st-pt-check-row');
    row.title = opt.title;
    const radio = doc.createElement('input');
    radio.type = 'radio';
    radio.name = radioName;
    radio.value = opt.value;
    radio.checked = relativeTo === opt.value;
    radio.addEventListener('change', () => {
      if (radio.checked) {
        relativeTo = opt.value;
        persistAlignState();
        updatePreview();
      }
    });
    row.append(radio, el('span', undefined, opt.label));
    relSection.appendChild(row);
  }
  root.appendChild(relSection);

  // Callout + live status
  const statusEl = el(
    'div',
    'st-pt-status',
    'Choose Min, Center or Max mode with Align In and Relative To options, then click Align button to align selected objects.',
  );
  statusEl.setAttribute('role', 'status');
  statusEl.setAttribute('aria-live', 'polite');
  root.appendChild(statusEl);

  // Footer with primary blue Align button + optional Distribute button (3+ objects)
  const footer = el('div', 'st-pt-footer');
  const alignBtn = el('button', 'st-pt-btn st-pt-btn-primary st-pt-btn-block', 'Align');
  alignBtn.type = 'button';
  const distributeBtn = el('button', 'st-pt-btn', 'Distribute');
  distributeBtn.type = 'button';
  distributeBtn.title = 'Evenly distribute 3 or more selected objects along enabled axes';
  footer.append(alignBtn, distributeBtn);
  root.appendChild(footer);

  const getEnabledAxes = (): DraggerAxis[] =>
    (['X', 'Y', 'Z'] as const).filter((axis) => axes[axis]);

  const computeCurrent = (): {
    parts: DraggerPart[];
    enabledAxes: DraggerAxis[];
    results: AlignResult[];
    planes: AlignPreviewPlane[];
    error: string | null;
  } => {
    const parts = ctx.getSelectedParts ? ctx.getSelectedParts() : [];
    const enabledAxes = getEnabledAxes();
    if (parts.length < 2) {
      return { parts, enabledAxes, results: [], planes: [], error: null };
    }
    if (enabledAxes.length === 0) {
      return { parts, enabledAxes, results: [], planes: [], error: null };
    }
    const rawActivePartId = ctx.getActivePartId ? ctx.getActivePartId() : null;
    if (relativeTo === 'Active' && rawActivePartId != null) {
      const exists = parts.some((p) => p.id === rawActivePartId);
      if (!exists) {
        return {
          parts,
          enabledAxes,
          results: [],
          planes: [],
          error: `Align to object ${rawActivePartId} is not supported.`,
        };
      }
    }
    const effectiveActivePartId =
      relativeTo === 'Active'
        ? (rawActivePartId ?? parts[parts.length - 1]?.id ?? null)
        : null;

    const opts = { reference: relativeTo, activePartId: effectiveActivePartId };
    const results: AlignResult[] = [];
    const planes: AlignPreviewPlane[] = [];
    for (const axis of enabledAxes) {
      const { result, plane } = computeAlignmentForSpace(parts, axis, mode, space, opts);
      results.push(result);
      if (plane) planes.push(plane);
    }
    return { parts, enabledAxes, results, planes, error: null };
  };

  const updatePreview = (): void => {
    const { parts, enabledAxes, results, planes, error } = computeCurrent();
    if (error) {
      statusEl.setAttribute('data-error', 'true');
      statusEl.textContent = error;
      alignBtn.disabled = true;
      distributeBtn.disabled = true;
      ctx.onPreviewChange?.([]);
      return;
    }
    statusEl.removeAttribute('data-error');
    alignBtn.disabled = enabledAxes.length === 0 || parts.length < 2;
    distributeBtn.disabled = enabledAxes.length === 0 || parts.length < 3;
    if (parts.length === 0) {
      statusEl.textContent =
        'Choose Min, Center or Max mode with Align In and Relative To options, then click Align button to align selected objects.';
    } else if (parts.length < 2) {
      statusEl.textContent = 'Select at least two objects to align.';
    } else if (enabledAxes.length === 0) {
      statusEl.textContent = 'Select at least one axis (X, Y, or Z).';
    } else {
      const movedCount = combineAlignmentDeltas(parts, results).filter((c) => c.moved).length;
      const relLabel = relativeTo === 'Active' ? 'Active Object' : 'Selection Bounds';
      statusEl.textContent =
        movedCount === 0
          ? `Already aligned: ${parts.length} object(s) along ${enabledAxes.join(', ')} (${space}).`
          : `Ready: ${parts.length} object(s), ${mode} in ${space} (${enabledAxes.join(', ')}) relative to ${relLabel}.`;
    }
    ctx.onPreviewChange?.(planes);
  };

  alignBtn.addEventListener('click', () => {
    const { parts, enabledAxes, results, planes, error } = computeCurrent();
    if (error) {
      statusEl.setAttribute('data-error', 'true');
      statusEl.textContent = error;
      ctx.onStatus?.(error, true);
      return;
    }
    if (parts.length < 2 || enabledAxes.length === 0) {
      const msg =
        enabledAxes.length === 0
          ? 'Select at least one axis (X, Y, or Z).'
          : 'Select at least two objects to align.';
      statusEl.setAttribute('data-error', 'true');
      statusEl.textContent = msg;
      ctx.onStatus?.(msg, true);
      return;
    }
    const combined = combineAlignmentDeltas(parts, results);
    const movedCount = combined.filter((c) => c.moved).length;
    ctx.onAlign?.(results, planes);
    const refreshed = computeCurrent();
    ctx.onPreviewChange?.(refreshed.error ? [] : refreshed.planes);
    const doneMsg =
      movedCount === 0
        ? `Already aligned along ${enabledAxes.join(', ')} (${space}).`
        : `Aligned ${movedCount} of ${parts.length} object(s) to ${mode} along ${enabledAxes.join(', ')} (${space}).`;
    statusEl.removeAttribute('data-error');
    statusEl.textContent = doneMsg;
    ctx.onStatus?.(doneMsg, false);
  });

  distributeBtn.addEventListener('click', () => {
    const parts = ctx.getSelectedParts ? ctx.getSelectedParts() : [];
    const enabledAxes = getEnabledAxes();
    if (parts.length < 3 || enabledAxes.length === 0) {
      const msg =
        enabledAxes.length === 0
          ? 'Select at least one axis (X, Y, or Z).'
          : 'Select at least three objects to distribute.';
      statusEl.setAttribute('data-error', 'true');
      statusEl.textContent = msg;
      ctx.onStatus?.(msg, true);
      return;
    }
    const rawActivePartId = ctx.getActivePartId ? ctx.getActivePartId() : null;
    const basisPart =
      (rawActivePartId != null ? parts.find((p) => p.id === rawActivePartId) : undefined) ??
      parts[0];
    const results: AlignResult[] = enabledAxes.map((axis) => {
      const dist = computeDistributionForSpace(parts, axis, space, basisPart);
      const baseBounds = AlignToolEngine.computeAlignmentDeltas(parts, axis, mode).bounds;
      return {
        axis,
        mode: 'Center',
        targetValue: 0,
        deltas: dist.map((d) => ({ id: d.id, delta: d.delta, newPosition: d.newPosition })),
        bounds: baseBounds,
      };
    });
    const movedCount = combineAlignmentDeltas(parts, results).filter((c) => c.moved).length;
    ctx.onAlign?.(results, []);
    const refreshed = computeCurrent();
    ctx.onPreviewChange?.(refreshed.error ? [] : refreshed.planes);
    const doneMsg =
      movedCount === 0
        ? `Already evenly distributed along ${enabledAxes.join(', ')} (${space}).`
        : `Distributed ${parts.length} object(s) along ${enabledAxes.join(', ')} (${space}).`;
    statusEl.removeAttribute('data-error');
    statusEl.textContent = doneMsg;
    ctx.onStatus?.(doneMsg, false);
  });

  root.addEventListener('keydown', (ev: KeyboardEvent) => {
    if (typeof ev.key !== 'string' || isImeComposingEvent(ev)) return;
    if ((ev.ctrlKey || ev.metaKey) && ev.key === 'Enter' && !alignBtn.disabled) {
      ev.preventDefault();
      alignBtn.click();
    }
  });

  container.appendChild(root);
  updatePreview();

  return () => {
    ctx.onPreviewChange?.([]);
    container.innerHTML = '';
  };
}

// ---------------------------------------------------------------------------
// 2. RigGenerator (RigGenerator.rbxm)
// ---------------------------------------------------------------------------

export function renderRigGeneratorDialog(
  container: HTMLElement,
  ctx: RigGeneratorContext = {},
): () => void {
  const doc = container.ownerDocument ?? document;
  const el = createElFactory(doc);
  ensurePluginToolsStyles(doc);

  const prevRig = rigGeneratorStateByContainer.get(container);
  let rigType: RigType = ctx.initialRigType ?? prevRig?.rigType ?? 'R15';
  let bodyShape: RigBodyShape = ctx.initialBodyShape ?? prevRig?.bodyShape ?? 'Block Avatar';
  const persistRigState = (): void => {
    rigGeneratorStateByContainer.set(container, { rigType, bodyShape });
  };

  container.innerHTML = '';
  const root = el('div', 'st-pt-root st-pt-panel');
  root.setAttribute('data-plugin', 'RigGenerator');

  // Rig Type section (R15 / R6)
  const rigTypeSection = el('div', 'st-pt-section');
  rigTypeSection.appendChild(el('div', 'st-pt-section-title', 'Rig Type'));
  const rigSeg = el('div', 'st-pt-seg');
  rigSeg.setAttribute('role', 'group');
  rigSeg.setAttribute('aria-label', 'Rig Type');
  const rigTypeBtns = new Map<RigType, HTMLButtonElement>();
  const cardButtons = new Map<RigBodyShape, HTMLButtonElement>();
  const cardSvgs = new Map<RigBodyShape, HTMLDivElement>();

  const rigSummaryEl = el('div', 'st-pt-muted');

  const syncCards = (): void => {
    const activePreset = RIG_PRESETS.find((p) => p.id === bodyShape);
    if (!activePreset || !activePreset.supportedRigTypes.includes(rigType)) {
      bodyShape = RIG_PRESETS.find((p) => p.supportedRigTypes.includes(rigType))?.id ?? 'Block Avatar';
    }
    const joints = getRigJointSpecs(rigType);
    const partNames = getRigBodyPartNames(rigType);
    rigSummaryEl.textContent = `${rigType} | ${partNames.length} parts | ${joints.length} Motor6D joints`;
    for (const preset of RIG_PRESETS) {
      const btn = cardButtons.get(preset.id);
      const svgSlot = cardSvgs.get(preset.id);
      if (!btn || !svgSlot) continue;
      const supported = preset.supportedRigTypes.includes(rigType);
      btn.disabled = !supported;
      btn.setAttribute('aria-pressed', String(bodyShape === preset.id));
      svgSlot.innerHTML = '';
      svgSlot.appendChild(renderRigSilhouetteSvg(preset, rigType, doc));
    }
    persistRigState();
  };

  for (const rt of ['R15', 'R6'] as const) {
    const btn = el('button', 'st-pt-seg-btn', rt);
    btn.type = 'button';
    btn.setAttribute('aria-pressed', String(rigType === rt));
    btn.addEventListener('click', () => {
      rigType = rt;
      for (const [k, b] of rigTypeBtns) b.setAttribute('aria-pressed', String(k === rigType));
      syncCards();
    });
    rigTypeBtns.set(rt, btn);
    rigSeg.appendChild(btn);
  }
  rigTypeSection.appendChild(rigSeg);
  rigTypeSection.appendChild(rigSummaryEl);
  bindSegmentedKeyNav(rigSeg, ['R15', 'R6'] as const, rigTypeBtns, () => rigType, (next) => {
    rigType = next;
    for (const [k, b] of rigTypeBtns) b.setAttribute('aria-pressed', String(k === rigType));
    syncCards();
  });
  root.appendChild(rigTypeSection);

  // Body Shape section
  const shapeSection = el('div', 'st-pt-section');
  shapeSection.appendChild(el('div', 'st-pt-section-title', 'Body Shape'));
  const grid = el('div', 'st-pt-rig-grid');

  const insertSelected = (): void => {
    const selected = RIG_PRESETS.find((p) => p.id === bodyShape);
    const preset =
      selected && selected.supportedRigTypes.includes(rigType)
        ? selected
        : (RIG_PRESETS.find((p) => p.supportedRigTypes.includes(rigType)) ?? RIG_PRESETS[0]);
    const trimmedUser = ctx.currentUsername?.trim();
    const safeModelName =
      preset.id === 'My Avatar' && trimmedUser
        ? trimmedUser
        : `Rig (${rigType} ${preset.id})`;
    const joints = getRigJointSpecs(rigType);
    const partNames = getRigBodyPartNames(rigType);
    const proportions = getRigProportionProfile(preset.id);
    const partSpecs = getRigPartSpecs(rigType, proportions);
    Promise.resolve(
      ctx.onInsertRig?.({
        rigType,
        bodyShape: preset.id,
        rbxmLabel: preset.rbxmLabel,
        modelName: safeModelName,
        humanoidRigType: rigType,
        primaryPart: 'HumanoidRootPart',
        partNames,
        partSpecs,
        joints,
        proportions,
      }),
    ).catch(() => {
      // Prevent unhandled rejection if caller's async onInsertRig rejects.
    });
  };

  const trimmedUser = ctx.currentUsername?.trim();
  for (const preset of RIG_PRESETS) {
    const card = el('button', 'st-pt-rig-card');
    card.type = 'button';
    const subLabel =
      preset.id === 'My Avatar' && trimmedUser ? `@${trimmedUser}` : preset.rbxmLabel;
    card.title = `${preset.rbxmLabel}: ${preset.description}`;
    card.setAttribute('aria-pressed', String(bodyShape === preset.id));

    const svgSlot = el('div');
    svgSlot.appendChild(renderRigSilhouetteSvg(preset, rigType, doc));
    cardSvgs.set(preset.id, svgSlot);

    card.append(
      svgSlot,
      el('div', 'st-pt-rig-card-title', preset.label),
      el('div', 'st-pt-rig-card-sub', subLabel),
    );
    card.addEventListener('click', () => {
      if (card.disabled) return;
      bodyShape = preset.id;
      persistRigState();
      for (const [k, b] of cardButtons) b.setAttribute('aria-pressed', String(k === bodyShape));
    });
    card.addEventListener('dblclick', () => {
      if (!card.disabled) {
        bodyShape = preset.id;
        persistRigState();
        insertSelected();
      }
    });
    cardButtons.set(preset.id, card);
    grid.appendChild(card);
  }

  root.addEventListener('keydown', (ev: KeyboardEvent) => {
    if (typeof ev.key !== 'string' || isImeComposingEvent(ev)) return;
    if ((ev.ctrlKey || ev.metaKey) && ev.key === 'Enter') {
      ev.preventDefault();
      insertSelected();
    }
  });
  grid.addEventListener('keydown', (ev: KeyboardEvent) => {
    if (typeof ev.key !== 'string' || isImeComposingEvent(ev)) return;
    const enabledPresets = RIG_PRESETS.filter((p) => p.supportedRigTypes.includes(rigType));
    if (enabledPresets.length === 0) return;
    const curIdx = Math.max(
      0,
      enabledPresets.findIndex((p) => p.id === bodyShape),
    );
    let nextIdx = curIdx;
    if (ev.key === 'ArrowRight') nextIdx = (curIdx + 1) % enabledPresets.length;
    else if (ev.key === 'ArrowLeft') nextIdx = (curIdx - 1 + enabledPresets.length) % enabledPresets.length;
    else if (ev.key === 'ArrowDown') nextIdx = Math.min(enabledPresets.length - 1, curIdx + 2);
    else if (ev.key === 'ArrowUp') nextIdx = Math.max(0, curIdx - 2);
    else if (ev.key === 'Home') nextIdx = 0;
    else if (ev.key === 'End') nextIdx = enabledPresets.length - 1;
    else return;
    ev.preventDefault();
    bodyShape = enabledPresets[nextIdx].id;
    persistRigState();
    for (const [k, b] of cardButtons) b.setAttribute('aria-pressed', String(k === bodyShape));
    cardButtons.get(bodyShape)?.focus();
  });

  if (ctx.onClose) {
    distributeBtn.addEventListener('click', () => {
    const parts = ctx.getSelectedParts ? ctx.getSelectedParts() : [];
    const enabledAxes = getEnabledAxes();
    if (parts.length < 3 || enabledAxes.length === 0) {
      const msg =
        enabledAxes.length === 0
          ? 'Select at least one axis (X, Y, or Z).'
          : 'Select at least three objects to distribute.';
      statusEl.setAttribute('data-error', 'true');
      statusEl.textContent = msg;
      ctx.onStatus?.(msg, true);
      return;
    }
    const rawActivePartId = ctx.getActivePartId ? ctx.getActivePartId() : null;
    const basisPart =
      (rawActivePartId != null ? parts.find((p) => p.id === rawActivePartId) : undefined) ??
      parts[0];
    const results: AlignResult[] = enabledAxes.map((axis) => {
      const dist = computeDistributionForSpace(parts, axis, space, basisPart);
      const baseBounds = AlignToolEngine.computeAlignmentDeltas(parts, axis, mode).bounds;
      return {
        axis,
        mode: 'Center',
        targetValue: 0,
        deltas: dist.map((d) => ({ id: d.id, delta: d.delta, newPosition: d.newPosition })),
        bounds: baseBounds,
      };
    });
    const movedCount = combineAlignmentDeltas(parts, results).filter((c) => c.moved).length;
    ctx.onAlign?.(results, []);
    const refreshed = computeCurrent();
    ctx.onPreviewChange?.(refreshed.error ? [] : refreshed.planes);
    const doneMsg =
      movedCount === 0
        ? `Already evenly distributed along ${enabledAxes.join(', ')} (${space}).`
        : `Distributed ${parts.length} object(s) along ${enabledAxes.join(', ')} (${space}).`;
    statusEl.removeAttribute('data-error');
    statusEl.textContent = doneMsg;
    ctx.onStatus?.(doneMsg, false);
  });

  root.addEventListener('keydown', (ev: KeyboardEvent) => {
      if (typeof ev.key === 'string' && !isImeComposingEvent(ev) && ev.key === 'Escape') {
        ev.preventDefault();
        ctx.onClose?.();
      }
    });
  }

  shapeSection.appendChild(grid);
  root.appendChild(shapeSection);

  // Footer actions
  const footer = el('div', 'st-pt-footer');
  const insertBtn = el('button', 'st-pt-btn st-pt-btn-primary st-pt-btn-block', 'Generate Rig');
  insertBtn.type = 'button';
  insertBtn.addEventListener('click', insertSelected);
  footer.appendChild(insertBtn);
  if (ctx.onClose) {
    const closeBtn = el('button', 'st-pt-btn', 'Close');
    closeBtn.type = 'button';
    closeBtn.addEventListener('click', () => ctx.onClose?.());
    footer.appendChild(closeBtn);
  }
  root.appendChild(footer);

  container.appendChild(root);
  syncCards();

  return () => {
    container.innerHTML = '';
  };
}

// ---------------------------------------------------------------------------
// 3. DeviceEmulator (DeviceEmulator.rbxm)
// ---------------------------------------------------------------------------

export function renderDeviceEmulatorBar(
  container: HTMLElement,
  ctx: DeviceEmulatorContext = {},
): () => void {
  const doc = container.ownerDocument ?? document;
  const el = createElFactory(doc);
  ensurePluginToolsStyles(doc);

  const allPresets: readonly DevicePreset[] = (() => {
    if (!ctx.customPresets || ctx.customPresets.length === 0) return DEVICE_PRESETS;
    const byId = new Map<string, DevicePreset>();
    for (const p of DEVICE_PRESETS) byId.set(p.id, p);
    for (const p of ctx.customPresets) {
      if (p && typeof p.id === 'string' && p.id.trim()) byId.set(p.id, p);
    }
    return Array.from(byId.values());
  })();
  const prevDev = deviceEmulatorStateByContainer.get(container);
  const seedDev = ctx.initialState ?? prevDev;
  const targetPresetId = ctx.initialPresetId ?? seedDev?.presetId;
  let currentPreset: DevicePreset =
    allPresets.find((p) => p.id === targetPresetId) ?? allPresets[0];
  let orientation: DeviceOrientation = currentPreset.rotatable
    ? (ctx.initialOrientation ??
        (ctx.initialPresetId ? currentPreset.defaultOrientation : seedDev?.orientation) ??
        currentPreset.defaultOrientation)
    : currentPreset.defaultOrientation;
  const VALID_SCALING_MODES: readonly DeviceScalingMode[] = [
    'Fit to Window',
    'Actual Resolution',
    'Physical Size',
  ];
  const rawScalingMode = ctx.initialScalingMode ?? seedDev?.scalingMode ?? 'Fit to Window';
  let scalingMode: DeviceScalingMode = VALID_SCALING_MODES.includes(rawScalingMode)
    ? rawScalingMode
    : 'Fit to Window';
  let multiTouchEnabled = seedDev?.multiTouchEnabled ?? false;
  let showSafeArea = seedDev?.showSafeArea ?? true;
  const VALID_GFX: readonly DeviceEmulatorState['graphicsQuality'][] = [
    'Auto',
    '1',
    '3',
    '5',
    '7',
    '10',
  ];
  const rawGfx = seedDev?.graphicsQuality ?? 'Auto';
  let graphicsQuality: DeviceEmulatorState['graphicsQuality'] = VALID_GFX.includes(rawGfx)
    ? rawGfx
    : 'Auto';
  const rawLag = seedDev?.networkLagSec ?? 0;
  let networkLagSec = Number.isFinite(rawLag)
    ? Math.max(0, Math.min(10, Math.round(rawLag * 1000) / 1000))
    : 0;

  container.innerHTML = '';
  const root = el('div', 'st-pt-root st-pt-devbar');
  root.setAttribute('data-plugin', 'DeviceEmulator');
  root.setAttribute('role', 'toolbar');
  root.setAttribute('aria-label', 'Device Emulator');

  // Device selector grouped by Studio category (Phone, Tablet, Display, Console, Window)
  const deviceGroup = el('div', 'st-pt-devbar-group');
  const deviceLabel = el('span', 'st-pt-label', 'Device:');
  const deviceSelect = el('select', 'st-pt-select');
  deviceSelect.setAttribute('aria-label', 'Device Emulator preset');
  const categories: readonly DevicePreset['category'][] = [
    'Phone',
    'Tablet',
    'Display',
    'Console',
    'Window',
  ];
  for (const cat of categories) {
    const groupPresets = allPresets.filter((p) => p.category === cat);
    if (groupPresets.length === 0) continue;
    const optgroup = doc.createElement('optgroup');
    optgroup.label = cat;
    for (const preset of groupPresets) {
      const opt = doc.createElement('option');
      opt.value = preset.id;
      opt.textContent = preset.label;
      opt.selected = preset.id === currentPreset.id;
      optgroup.appendChild(opt);
    }
    deviceSelect.appendChild(optgroup);
  }
  deviceGroup.append(deviceLabel, deviceSelect);
  root.appendChild(deviceGroup);

  // Orientation rotate toggle
  const rotateBtn = el('button', 'st-pt-btn', 'Rotate');
  rotateBtn.type = 'button';
  rotateBtn.title = 'Toggle Portrait / Landscape orientation';
  root.appendChild(rotateBtn);

  // Scaling Mode selector (Enum.DeviceSimulatorScalingMode)
  const scaleGroup = el('div', 'st-pt-devbar-group');
  scaleGroup.appendChild(el('span', 'st-pt-muted', 'Scale:'));
  const scaleSelect = el('select', 'st-pt-select');
  scaleSelect.style.minWidth = '112px';
  scaleSelect.setAttribute('aria-label', 'Device scaling mode');
  scaleSelect.title = 'Device Simulator Scaling Mode';
  for (const modeOpt of ['Fit to Window', 'Actual Resolution', 'Physical Size'] as const) {
    const opt = doc.createElement('option');
    opt.value = modeOpt;
    opt.textContent = modeOpt;
    opt.selected = modeOpt === scalingMode;
    scaleSelect.appendChild(opt);
  }
  scaleGroup.appendChild(scaleSelect);
  root.appendChild(scaleGroup);

  // Resolution / DPI readout
  const readout = el('span', 'st-pt-devbar-readout');
  readout.setAttribute('aria-live', 'polite');
  root.appendChild(readout);

  // Multi-Touch Emulation checkbox (authentic DeviceEmulator.rbxm control)
  const mtLabel = el('label', 'st-pt-check-row');
  mtLabel.title = 'Hold to simulate multi-touch gestures (rotate/pinch) in Device Emulator';
  const mtCb = doc.createElement('input');
  mtCb.type = 'checkbox';
  mtCb.checked = multiTouchEnabled;
  mtLabel.append(mtCb, el('span', undefined, 'Multi-Touch'));
  root.appendChild(mtLabel);

  // Safe Area / Notch overlay toggle
  const safeLabel = el('label', 'st-pt-check-row');
  safeLabel.title = 'Show device notch and safe-area screen insets';
  const safeCb = doc.createElement('input');
  safeCb.type = 'checkbox';
  safeCb.checked = showSafeArea;
  safeLabel.append(safeCb, el('span', undefined, 'Safe Area'));
  root.appendChild(safeLabel);

  // Graphics Quality select
  const gfxGroup = el('div', 'st-pt-devbar-group');
  gfxGroup.appendChild(el('span', 'st-pt-muted', 'Graphics:'));
  const gfxSelect = el('select', 'st-pt-select');
  gfxSelect.style.minWidth = '74px';
  gfxSelect.title = 'Automatic Graphics Quality';
  for (const level of ['Auto', '1', '3', '5', '7', '10'] as const) {
    const opt = doc.createElement('option');
    opt.value = level;
    opt.textContent = level === 'Auto' ? 'Auto' : `Level ${level}`;
    opt.selected = level === graphicsQuality;
    gfxSelect.appendChild(opt);
  }
  gfxGroup.appendChild(gfxSelect);
  root.appendChild(gfxGroup);

  // Network Replication Lag (seconds)
  const lagGroup = el('div', 'st-pt-devbar-group');
  lagGroup.appendChild(el('span', 'st-pt-muted', 'Lag (s):'));
  const lagInput = el('input', 'st-pt-input st-pt-devbar-lag');
  lagInput.type = 'number';
  lagInput.min = '0';
  lagInput.max = '10';
  lagInput.step = '0.05';
  lagInput.placeholder = '0.5';
  lagInput.title = 'Network Replication Lag (seconds)';
  lagInput.value = String(networkLagSec);
  lagGroup.appendChild(lagInput);
  root.appendChild(lagGroup);

  root.appendChild(el('div', 'st-pt-devbar-spacer'));

  if (ctx.onClose) {
    const closeBtn = el('button', 'st-pt-btn', 'Close');
    closeBtn.type = 'button';
    closeBtn.addEventListener('click', () => ctx.onClose?.());
    root.appendChild(closeBtn);
  }

  const isTouchPreset = (preset: DevicePreset): boolean =>
    getDeviceInputCursorMode(preset) === 'touch';

  const hasSafeAreaInsets = (insets: DeviceSafeAreaInsets): boolean =>
    insets.top > 0 || insets.bottom > 0 || insets.left > 0 || insets.right > 0 || insets.hasNotch;

  const getEffectiveState = (): DeviceEmulatorState => {
    const effectiveOrientation: DeviceOrientation = currentPreset.rotatable
      ? orientation
      : currentPreset.defaultOrientation;
    let width = currentPreset.width;
    let height = currentPreset.height;
    if (currentPreset.rotatable && width > 0 && height > 0) {
      const shortSide = Math.min(width, height);
      const longSide = Math.max(width, height);
      if (effectiveOrientation === 'portrait') {
        width = shortSide;
        height = longSide;
      } else {
        width = longSide;
        height = shortSide;
      }
    }
    const effectiveScalingMode: DeviceScalingMode =
      currentPreset.id === 'fit-to-window' ? 'Fit to Window' : scalingMode;
    const scalePercent =
      effectiveScalingMode === 'Physical Size' && currentPreset.dpi > 0
        ? Math.max(10, Math.min(400, Math.round((96 / currentPreset.dpi) * 100)))
        : 100;
    const inputMode = getDeviceInputCursorMode(currentPreset);
    const touchCapable = inputMode === 'touch';
    const safeArea = computeDeviceSafeAreaInsets(currentPreset, effectiveOrientation);
    const safeCapable = hasSafeAreaInsets(safeArea);
    return {
      presetId: currentPreset.id,
      presetLabel: currentPreset.label,
      orientation: effectiveOrientation,
      width,
      height,
      dpi: currentPreset.dpi,
      memoryMB: currentPreset.memoryMB,
      scalePercent,
      scalingMode: effectiveScalingMode,
      multiTouchEnabled: touchCapable ? multiTouchEnabled : false,
      touchCursorEnabled: touchCapable,
      inputMode,
      safeArea,
      showSafeArea: safeCapable ? showSafeArea : false,
      graphicsQuality,
      networkLagSec,
    };
  };

  const syncUi = (emit: boolean): void => {
    const state = getEffectiveState();
    const touchCapable = isTouchPreset(currentPreset);
    const safeArea = state.safeArea ?? computeDeviceSafeAreaInsets(currentPreset, state.orientation);
    const safeCapable = hasSafeAreaInsets(safeArea);
    rotateBtn.disabled = !currentPreset.rotatable;
    rotateBtn.textContent = currentPreset.rotatable
      ? state.orientation === 'portrait'
        ? 'Portrait'
        : 'Landscape'
      : 'Fixed';
    rotateBtn.setAttribute(
      'aria-label',
      currentPreset.rotatable
        ? `Orientation: ${state.orientation} (click to rotate)`
        : 'Orientation fixed for this device',
    );
    mtCb.disabled = !touchCapable;
    mtCb.checked = touchCapable && multiTouchEnabled;
    safeCb.disabled = !safeCapable;
    safeCb.checked = safeCapable && showSafeArea;
    scaleSelect.disabled = currentPreset.id === 'fit-to-window';
    scaleSelect.value = state.scalingMode ?? 'Fit to Window';
    const metaParts: string[] = [currentPreset.platform, `Input: ${state.inputMode ?? 'mouse'}`];
    if (currentPreset.memoryMB) metaParts.push(`${currentPreset.memoryMB} MB RAM`);
    if (safeCapable) {
      metaParts.push(
        `Safe Area T:${safeArea.top} B:${safeArea.bottom} L:${safeArea.left} R:${safeArea.right}`,
      );
    }
    const metaTitle = metaParts.join(' | ');
    if (currentPreset.id === 'fit-to-window') {
      readout.textContent = `Fit to Window | ${state.dpi} DPI`;
      readout.title = 'Viewport fills available window bounds';
    } else if (state.scalingMode === 'Physical Size') {
      readout.textContent = `${state.width} x ${state.height} px | ${state.dpi} DPI | ${state.scalePercent}%`;
      readout.title = metaTitle;
    } else {
      readout.textContent = `${state.width} x ${state.height} px | ${state.dpi} DPI`;
      readout.title = metaTitle;
    }
    deviceEmulatorStateByContainer.set(container, { ...state });
    if (emit) ctx.onChange?.(state);
  };

  deviceSelect.addEventListener('change', () => {
    const next = allPresets.find((p) => p.id === deviceSelect.value);
    if (!next) return;
    currentPreset = next;
    orientation = next.defaultOrientation;
    syncUi(true);
  });

  rotateBtn.addEventListener('click', () => {
    if (!currentPreset.rotatable) return;
    orientation = orientation === 'portrait' ? 'landscape' : 'portrait';
    syncUi(true);
  });

  scaleSelect.addEventListener('change', () => {
    scalingMode = scaleSelect.value as DeviceScalingMode;
    syncUi(true);
  });

  mtCb.addEventListener('change', () => {
    multiTouchEnabled = mtCb.checked;
    syncUi(true);
  });

  safeCb.addEventListener('change', () => {
    showSafeArea = safeCb.checked;
    syncUi(true);
  });

  gfxSelect.addEventListener('change', () => {
    graphicsQuality = gfxSelect.value as DeviceEmulatorState['graphicsQuality'];
    syncUi(true);
  });

  lagInput.addEventListener('change', () => {
    const parsed = Number.parseFloat(lagInput.value);
    const clamped = Number.isFinite(parsed) ? Math.min(10, Math.max(0, parsed)) : 0;
    networkLagSec = Math.round(clamped * 1000) / 1000;
    lagInput.value = String(networkLagSec);
    syncUi(true);
  });

  container.appendChild(root);
  syncUi(false);

  return () => {
    container.innerHTML = '';
  };
}

// ---------------------------------------------------------------------------
// 4. PlayerEmulator (PlayerEmulator.rbxm)
// ---------------------------------------------------------------------------

function createToggleSwitch(
  checked: boolean,
  disabled: boolean,
  ariaLabel: string,
  onToggle: (next: boolean) => void,
  doc: Document = document,
): { wrapper: HTMLLabelElement; input: HTMLInputElement } {
  const el = createElFactory(doc);
  const wrapper = el('label', 'st-pt-switch');
  const input = doc.createElement('input');
  input.type = 'checkbox';
  input.checked = checked;
  input.disabled = disabled;
  input.setAttribute('aria-label', ariaLabel);
  input.addEventListener('change', () => onToggle(input.checked));
  const track = el('span', 'st-pt-switch-track');
  wrapper.append(input, track);
  return { wrapper, input };
}

export function renderPlayerEmulatorView(
  container: HTMLElement,
  ctx: PlayerEmulatorContext = {},
): () => void {
  const doc = container.ownerDocument ?? document;
  const el = createElFactory(doc);
  ensurePluginToolsStyles(doc);

  const prevState = ctx.initialState ? undefined : playerEmulatorStateByContainer.get(container);
  const seed = ctx.initialState ?? prevState;
  const initialRegion = (seed?.regionCode ?? 'US').trim().toUpperCase() || 'US';
  const rawInitialLocale = (seed?.locale ?? 'en-us').trim();
  const normalizedInitialLocale = rawInitialLocale.toLowerCase();
  const isKnownLocale = PLAYER_EMULATOR_LOCALES.some((l) => l.code === normalizedInitialLocale);
  const initialCustomPolicies = seed?.customPoliciesEnabled ?? false;

  const initialPolicies = initialCustomPolicies
    ? {
        ...getRegionDefaultPolicies(initialRegion),
        ...(seed?.policies ?? {}),
      }
    : getRegionDefaultPolicies(initialRegion);

  const state: PlayerEmulatorState = {
    testProfileEnabled: seed?.testProfileEnabled ?? false,
    locale: isKnownLocale ? normalizedInitialLocale : 'custom',
    customLocale: isKnownLocale
      ? (seed?.customLocale ?? '')
      : (seed?.customLocale || rawInitialLocale),
    pseudolocalize: seed?.pseudolocalize ?? false,
    textElongationFactor: Math.max(
      0,
      Math.min(100, seed?.textElongationFactor ?? 0),
    ),
    regionCode: initialRegion,
    customPoliciesEnabled: initialCustomPolicies,
    policies: initialPolicies,
    allowedExternalLinkReferences:
      initialCustomPolicies && Array.isArray(seed?.allowedExternalLinkReferences)
        ? seed.allowedExternalLinkReferences.filter((r) => ALL_EXTERNAL_LINK_REFERENCES.includes(r))
        : getRegionDefaultExternalLinks(initialRegion),
  };

  const persistPlayerState = (): void => {
    playerEmulatorStateByContainer.set(container, {
      ...state,
      policies: { ...state.policies },
      allowedExternalLinkReferences: [...(state.allowedExternalLinkReferences ?? [])],
    });
  };
  persistPlayerState();

  container.innerHTML = '';
  const root = el('div', 'st-pt-root st-pt-panel');
  root.setAttribute('data-plugin', 'PlayerEmulator');

  const emitChange = (): void => {
    persistPlayerState();
    ctx.onChange?.({
      ...state,
      policies: { ...state.policies },
      allowedExternalLinkReferences: [...(state.allowedExternalLinkReferences ?? [])],
    });
  };

  const dependentInputs: Array<HTMLInputElement | HTMLSelectElement> = [];
  const policySwitches = new Map<keyof PlayerEmulatorPolicyState, HTMLInputElement>();
  const extLinkCheckboxes = new Map<ExternalLinkReference, HTMLInputElement>();

  // Main switch section
  const mainSection = el('div', 'st-pt-section');
  const mainRow = el('div', 'st-pt-row');
  mainRow.appendChild(el('span', 'st-pt-label', 'Enable Test Profile'));
  const mainToggle = createToggleSwitch(
    state.testProfileEnabled,
    false,
    'Enable Test Profile',
    (next) => {
      state.testProfileEnabled = next;
      syncEnabledState();
      emitChange();
    },
    doc,
  );
  mainRow.appendChild(mainToggle.wrapper);
  mainSection.appendChild(mainRow);
  root.appendChild(mainSection);

  // Language / Locale section
  const langSection = el('div', 'st-pt-section');
  langSection.appendChild(el('div', 'st-pt-section-title', 'Locale'));

  const localeSelect = el('select', 'st-pt-select');
  localeSelect.setAttribute('aria-label', 'Locale');
  for (const loc of PLAYER_EMULATOR_LOCALES) {
    const opt = doc.createElement('option');
    opt.value = loc.code;
    opt.textContent = loc.label;
    opt.selected = loc.code === state.locale;
    localeSelect.appendChild(opt);
  }
  dependentInputs.push(localeSelect);
  langSection.appendChild(localeSelect);

  const customLocaleInput = el('input', 'st-pt-input');
  customLocaleInput.type = 'text';
  customLocaleInput.placeholder = 'Custom locale (e.g. en-gb)';
  customLocaleInput.value = state.customLocale;
  customLocaleInput.style.display = state.locale === 'custom' ? '' : 'none';
  dependentInputs.push(customLocaleInput);
  langSection.appendChild(customLocaleInput);

  const localeHint = el('div', 'st-pt-muted');
  localeHint.setAttribute('aria-live', 'polite');
  langSection.appendChild(localeHint);

  const pseudoRow = el('div', 'st-pt-row');
  pseudoRow.appendChild(el('span', 'st-pt-label', 'Pseudolocalize'));
  const pseudoToggle = createToggleSwitch(
    state.pseudolocalize,
    !state.testProfileEnabled,
    'Pseudolocalize',
    (next) => {
      state.pseudolocalize = next;
      syncEnabledState();
      emitChange();
    },
    doc,
  );
  dependentInputs.push(pseudoToggle.input);
  pseudoRow.appendChild(pseudoToggle.wrapper);
  langSection.appendChild(pseudoRow);

  const elongRow = el('div', 'st-pt-row');
  elongRow.appendChild(el('span', 'st-pt-muted', 'Text Elongation Factor'));
  const elongVal = el('span', 'st-pt-mono', `${state.textElongationFactor}%`);
  elongRow.appendChild(elongVal);
  langSection.appendChild(elongRow);

  const elongSlider = el('input');
  elongSlider.type = 'range';
  elongSlider.min = '0';
  elongSlider.max = '100';
  elongSlider.step = '5';
  elongSlider.value = String(state.textElongationFactor);
  elongSlider.style.width = '100%';
  elongSlider.style.accentColor = 'var(--st-pt-accent)';
  const pseudoPreview = el('div', 'st-pt-muted st-pt-mono');
  const syncPseudoPreview = (): void => {
    if (state.pseudolocalize) {
      pseudoPreview.style.display = '';
      pseudoPreview.textContent = `Preview: ${pseudolocalizeText('Play Game', state.textElongationFactor)}`;
    } else {
      pseudoPreview.style.display = 'none';
    }
  };
  elongSlider.addEventListener('input', () => {
    state.textElongationFactor = Number.parseInt(elongSlider.value, 10) || 0;
    elongVal.textContent = `${state.textElongationFactor}%`;
    syncPseudoPreview();
    emitChange();
  });
  langSection.appendChild(elongSlider);
  langSection.appendChild(pseudoPreview);

  root.appendChild(langSection);

  // Country/Region section
  const regionSection = el('div', 'st-pt-section');
  regionSection.appendChild(el('div', 'st-pt-section-title', 'Country/Region'));
  const regionRow = el('div', 'st-pt-row');
  regionRow.appendChild(el('span', 'st-pt-label', 'Region'));
  const regionSelect = el('select', 'st-pt-select');
  regionSelect.setAttribute('aria-label', 'Country/Region');
  const hasKnownRegion = PLAYER_EMULATOR_REGIONS.some((r) => r.code === state.regionCode);
  for (const reg of PLAYER_EMULATOR_REGIONS) {
    const opt = doc.createElement('option');
    opt.value = reg.code;
    opt.textContent = reg.label;
    opt.selected = reg.code === state.regionCode;
    regionSelect.appendChild(opt);
  }
  if (!hasKnownRegion && state.regionCode.trim()) {
    const customOpt = doc.createElement('option');
    customOpt.value = state.regionCode;
    customOpt.textContent = `${state.regionCode} (Custom)`;
    customOpt.selected = true;
    regionSelect.appendChild(customOpt);
  }
  dependentInputs.push(regionSelect);
  regionRow.appendChild(regionSelect);
  regionSection.appendChild(regionRow);
  root.appendChild(regionSection);

  // Policy section
  const policySection = el('div', 'st-pt-section');
  const policyHeader = el('div', 'st-pt-row');
  policyHeader.appendChild(el('span', 'st-pt-label', 'Enable Custom Policies'));
  const syncPolicySwitches = (): void => {
    for (const [key, sw] of policySwitches) {
      sw.checked = state.policies[key];
    }
    const activeLinks = new Set(state.allowedExternalLinkReferences ?? []);
    const linksAllowed =
      !state.policies.IsSubjectToChinaPolicies && state.policies.SocialMediaReferencesAllowed;
    for (const [ref, cb] of extLinkCheckboxes) {
      cb.checked = linksAllowed && activeLinks.has(ref);
    }
  };

  const customPolicyToggle = createToggleSwitch(
    state.customPoliciesEnabled,
    !state.testProfileEnabled,
    'Enable Custom Policies',
    (next) => {
      state.customPoliciesEnabled = next;
      if (!next) {
        state.policies = getRegionDefaultPolicies(state.regionCode);
        state.allowedExternalLinkReferences = getRegionDefaultExternalLinks(state.regionCode);
        syncPolicySwitches();
      }
      syncEnabledState();
      emitChange();
    },
    doc,
  );
  dependentInputs.push(customPolicyToggle.input);
  policyHeader.appendChild(customPolicyToggle.wrapper);
  policySection.appendChild(policyHeader);

  const policyList = el('div', 'st-pt-policy-list');
  for (const item of POLICY_METADATA) {
    const row = el('div', 'st-pt-policy-item');
    row.title = item.description;
    const meta = el('div', 'st-pt-policy-meta');
    meta.append(
      el('div', 'st-pt-policy-name', item.label),
      el('div', 'st-pt-policy-desc', item.description),
    );
    const sw = createToggleSwitch(
      state.policies[item.key],
      !state.testProfileEnabled || !state.customPoliciesEnabled,
      item.label,
      (next) => {
        state.policies[item.key] = next;
        if (item.key === 'IsSubjectToChinaPolicies' && next) {
          state.policies.SocialMediaReferencesAllowed = false;
          state.allowedExternalLinkReferences = [];
          syncPolicySwitches();
        } else if (item.key === 'SocialMediaReferencesAllowed') {
          state.allowedExternalLinkReferences = next ? [...ALL_EXTERNAL_LINK_REFERENCES] : [];
          syncPolicySwitches();
        }
        syncEnabledState();
        emitChange();
      },
      doc,
    );
    policySwitches.set(item.key, sw.input);
    row.append(meta, sw.wrapper);
    policyList.appendChild(row);
  }
  policySection.appendChild(policyList);

  // AllowedExternalLinkReferences checklist (PolicyService:GetPolicyInfoForPlayerAsync)
  const extLinksHeader = el('div', 'st-pt-muted', 'AllowedExternalLinkReferences');
  extLinksHeader.style.marginTop = '4px';
  policySection.appendChild(extLinksHeader);
  const extLinksWrap = el('div', 'st-pt-row-wrap');
  for (const ref of ALL_EXTERNAL_LINK_REFERENCES) {
    const chip = el('label', 'st-pt-check-row');
    chip.title = `Allow ${ref} external link references`;
    const cb = doc.createElement('input');
    cb.type = 'checkbox';
    cb.checked = (state.allowedExternalLinkReferences ?? []).includes(ref);
    cb.setAttribute('aria-label', `Allow ${ref} external links`);
    cb.addEventListener('change', () => {
      const nextSet = new Set(state.allowedExternalLinkReferences ?? []);
      if (cb.checked) nextSet.add(ref);
      else nextSet.delete(ref);
      state.allowedExternalLinkReferences = ALL_EXTERNAL_LINK_REFERENCES.filter((r) =>
        nextSet.has(r),
      );
      emitChange();
    });
    extLinkCheckboxes.set(ref, cb);
    chip.append(cb, el('span', undefined, ref));
    extLinksWrap.appendChild(chip);
  }
  policySection.appendChild(extLinksWrap);
  root.appendChild(policySection);

  // Footer
  const footer = el('div', 'st-pt-footer');
  const resetBtn = el('button', 'st-pt-btn', 'Reset');
  resetBtn.type = 'button';
  resetBtn.title = 'Reset Player Emulator settings to Studio defaults';
  resetBtn.addEventListener('click', () => {
    state.locale = 'en-us';
    state.customLocale = '';
    state.pseudolocalize = false;
    state.textElongationFactor = 0;
    state.regionCode = 'US';
    state.customPoliciesEnabled = false;
    state.policies = getRegionDefaultPolicies('US');
    state.allowedExternalLinkReferences = getRegionDefaultExternalLinks('US');
    localeSelect.value = state.locale;
    customLocaleInput.value = '';
    customLocaleInput.style.display = 'none';
    pseudoToggle.input.checked = false;
    elongSlider.value = '0';
    elongVal.textContent = '0%';
    regionSelect.value = 'US';
    customPolicyToggle.input.checked = false;
    syncPolicySwitches();
    syncEnabledState();
    emitChange();
  });
  footer.appendChild(resetBtn);
  if (ctx.onManage) {
    const manageBtn = el('button', 'st-pt-btn st-pt-btn-block', 'Manage');
    manageBtn.type = 'button';
    manageBtn.addEventListener('click', () => ctx.onManage?.());
    footer.appendChild(manageBtn);
  } else {
    resetBtn.classList.add('st-pt-btn-block');
  }
  root.appendChild(footer);

  const syncLocaleHint = (): void => {
    if (state.locale === 'custom') {
      const customCode = state.customLocale.trim();
      if (!customCode) {
        localeHint.removeAttribute('data-error');
        customLocaleInput.removeAttribute('aria-invalid');
        localeHint.textContent = 'Enter a custom BCP-47 locale tag (e.g. en-gb).';
      } else if (!BCP47_LOCALE_RE.test(customCode)) {
        localeHint.setAttribute('data-error', 'true');
        customLocaleInput.setAttribute('aria-invalid', 'true');
        localeHint.textContent = `Invalid locale tag "${customCode}" (expected BCP-47, e.g. en-gb).`;
      } else {
        localeHint.removeAttribute('data-error');
        customLocaleInput.removeAttribute('aria-invalid');
        localeHint.textContent = `Cloud table will fetch translations for custom locale: ${customCode}`;
      }
      return;
    }
    localeHint.removeAttribute('data-error');
    customLocaleInput.removeAttribute('aria-invalid');
    const match = PLAYER_EMULATOR_LOCALES.find((l) => l.code === state.locale);
    const label = match ? match.label : state.locale;
    localeHint.textContent = `Cloud table will fetch translations for ${label}`;
  };

  const syncEnabledState = (): void => {
    const enabled = state.testProfileEnabled;
    for (const input of dependentInputs) {
      input.disabled = !enabled;
    }
    elongSlider.disabled = !enabled || !state.pseudolocalize;
    resetBtn.disabled = !enabled;
    const policyEnabled = enabled && state.customPoliciesEnabled;
    for (const sw of policySwitches.values()) {
      sw.disabled = !policyEnabled;
    }
    const extLinksEnabled =
      policyEnabled &&
      !state.policies.IsSubjectToChinaPolicies &&
      state.policies.SocialMediaReferencesAllowed;
    for (const cb of extLinkCheckboxes.values()) {
      cb.disabled = !extLinksEnabled;
    }
    syncLocaleHint();
    syncPseudoPreview();
  };

  localeSelect.addEventListener('change', () => {
    state.locale = localeSelect.value;
    customLocaleInput.style.display = state.locale === 'custom' ? '' : 'none';
    syncLocaleHint();
    emitChange();
  });

  customLocaleInput.addEventListener('input', () => {
    state.customLocale = customLocaleInput.value;
    syncLocaleHint();
    emitChange();
  });

  regionSelect.addEventListener('change', () => {
    state.regionCode = regionSelect.value;
    if (!state.customPoliciesEnabled) {
      state.policies = getRegionDefaultPolicies(state.regionCode);
      state.allowedExternalLinkReferences = getRegionDefaultExternalLinks(state.regionCode);
      syncPolicySwitches();
      syncEnabledState();
    }
    emitChange();
  });

  container.appendChild(root);
  syncEnabledState();

  return () => {
    container.innerHTML = '';
  };
}
