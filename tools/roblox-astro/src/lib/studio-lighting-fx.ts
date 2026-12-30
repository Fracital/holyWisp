// Modern Studio Unified Lighting, Atmosphere, Procedural Clouds, and Post-FX resolver.
// Default property names and values match Roblox-Client-Tracker Full-API-Dump.json (0.751).

export type LightingStyle = 'Realistic' | 'Soft';

export type LightingTechnology =
  | 'Legacy'
  | 'Voxel'
  | 'Compatibility'
  | 'ShadowMap'
  | 'Future'
  | 'Unified';

export type TonemapperPreset = 'Default' | 'Retro';

export type HighlightDepthMode = 'AlwaysOnTop' | 'Occluded';

export interface HighlightProps {
  id?: number;
  parentId?: number;
  adorneeId?: number;
  enabled: boolean;
  depthMode: HighlightDepthMode;
  fillColor: Vec3Tuple;
  fillTransparency: number;
  outlineColor: Vec3Tuple;
  outlineTransparency: number;
}

export type NormalId = 'Right' | 'Top' | 'Back' | 'Left' | 'Bottom' | 'Front';

export type SceneLightKind = 'PointLight' | 'SpotLight' | 'SurfaceLight';

export interface SceneLightProps {
  id?: number;
  parentId?: number;
  kind: SceneLightKind;
  enabled: boolean;
  color: Vec3Tuple;
  brightness: number;
  range: number;
  shadows: boolean;
  angle: number;
  face: NormalId;
  direction: Vec3Tuple;
}

export type Vec3Tuple = [number, number, number];

export type Mat3Tuple = [
  number, number, number,
  number, number, number,
  number, number, number,
];

export interface StudioLightingInstanceLike {
  id?: number;
  parentId?: number;
  name?: string;
  className?: string;
  properties?: Record<string, unknown>;
  props?: Record<string, unknown>;
  children?: readonly StudioLightingInstanceLike[];
  [key: string]: unknown;
}

export interface LightingProps {
  technology: LightingTechnology;
  lightingStyle: LightingStyle;
  prioritizeLightingQuality: boolean;
  clockTime: number;
  timeOfDay: string;
  geographicLatitude: number;
  brightness: number;
  ambient: Vec3Tuple;
  outdoorAmbient: Vec3Tuple;
  colorShiftTop: Vec3Tuple;
  colorShiftBottom: Vec3Tuple;
  ambientOcclusionIntensity: number;
  environmentDiffuseScale: number;
  environmentSpecularScale: number;
  exposureCompensation: number;
  fogColor: Vec3Tuple;
  fogStart: number;
  fogEnd: number;
  globalShadows: boolean;
  outlines: boolean;
  shadowSoftness: number;
  shadowColor: Vec3Tuple;
}

export interface AtmosphereProps {
  enabled: boolean;
  density: number;
  offset: number;
  color: Vec3Tuple;
  decay: Vec3Tuple;
  glare: number;
  haze: number;
  height: number;
  startDistance: number;
}

export interface SkyProps {
  celestialBodiesShown: boolean;
  moonAngularSize: number;
  moonTextureId: string;
  skyboxBk: string;
  skyboxDn: string;
  skyboxFt: string;
  skyboxLf: string;
  skyboxRt: string;
  skyboxUp: string;
  skyboxOrientation: Vec3Tuple;
  starCount: number;
  sunAngularSize: number;
  sunTextureId: string;
}

export interface CloudsProps {
  enabled: boolean;
  cover: number;
  density: number;
  color: Vec3Tuple;
}

export interface BloomEffectProps {
  enabled: boolean;
  intensity: number;
  size: number;
  threshold: number;
}

export interface BlurEffectProps {
  enabled: boolean;
  size: number;
}

export interface ColorCorrectionEffectProps {
  enabled: boolean;
  brightness: number;
  contrast: number;
  saturation: number;
  tintColor: Vec3Tuple;
  colorLutIntensity: number;
}

export interface ColorGradingEffectProps {
  enabled: boolean;
  tonemapperPreset: TonemapperPreset;
}

export interface DepthOfFieldEffectProps {
  enabled: boolean;
  focusDistance: number;
  inFocusRadius: number;
  nearIntensity: number;
  farIntensity: number;
}

export interface SunRaysEffectProps {
  enabled: boolean;
  intensity: number;
  spread: number;
}

export interface StudioLightingOverrides {
  lighting?: Partial<LightingProps>;
  atmosphere?: Partial<AtmosphereProps> | null;
  sky?: Partial<SkyProps> | null;
  clouds?: Partial<CloudsProps> | null;
  bloom?: Partial<BloomEffectProps> | null;
  blur?: Partial<BlurEffectProps> | null;
  colorCorrection?: Partial<ColorCorrectionEffectProps> | null;
  colorGrading?: Partial<ColorGradingEffectProps> | null;
  depthOfField?: Partial<DepthOfFieldEffectProps> | null;
  sunRays?: Partial<SunRaysEffectProps> | null;
  darkTheme?: boolean;
}

export interface AtmosphereFogResult {
  density: number;
  haze: number;
  glare: number;
  offset: number;
  height: number;
  startDistance: number;
  color: Vec3Tuple;
  decay: Vec3Tuple;
  aerialMix: number;
  glareFactor: number;
}

export interface AtmosphereSensorSample {
  airDensity: number;
  relativeWindVelocity: Vec3Tuple;
}

export interface WebGLUniformTargetLike {
  uniform1i(location: unknown, x: number): void;
  uniform1f(location: unknown, x: number): void;
  uniform3f(location: unknown, x: number, y: number, z: number): void;
}

export type LightingUniformLocationMap = Partial<Record<keyof LightingUniformValues, unknown>>;
export interface LegacyFogResult {
  active: boolean;
  start: number;
  end: number;
  color: Vec3Tuple;
  factor: number;
}

export interface LightingUniformValues {
  uSunDir: Vec3Tuple;
  uMoonDir: Vec3Tuple;
  uSunColor: Vec3Tuple;
  uAmbientSky: Vec3Tuple;
  uAmbientGround: Vec3Tuple;
  uDiffuseScale: number;
  uSpecularScale: number;
  uExposure: number;
  uBrightness: number;
  uLightingSoft: number;
  uPrioritizeQuality: number;
  uAmbientOcclusion: number;
  uGlobalShadows: number;
  uShadowSoftness: number;
  uShadowColor: Vec3Tuple;
  uLegacyFogActive: number;
  uFogStart: number;
  uFogEnd: number;
  uFogColor: Vec3Tuple;
  uAtmoEnabled: number;
  uAtmoDensity: number;
  uAtmoOffset: number;
  uAtmoColor: Vec3Tuple;
  uAtmoDecay: Vec3Tuple;
  uAtmoGlare: number;
  uAtmoHaze: number;
  uAtmoHeight: number;
  uAtmoStartDist: number;
  uCloudsEnabled: number;
  uCloudsCover: number;
  uCloudsDensity: number;
  uCloudsColor: Vec3Tuple;
  uSkyCelestialShown: number;
  uSunAngularSize: number;
  uMoonAngularSize: number;
  uStarCount: number;
  uSkyboxOrientationRad: Vec3Tuple;
  uSunRaysIntensity: number;
  uSunRaysSpread: number;
  uBloomEnabled: number;
  uBloomIntensity: number;
  uBloomSize: number;
  uBloomThreshold: number;
  uCcEnabled: number;
  uCcBrightness: number;
  uCcContrast: number;
  uCcSaturation: number;
  uCcTintColor: Vec3Tuple;
  uCcLutIntensity: number;
  uTonemapperRetro: number;
  uBlurSize: number;
  uDofEnabled: number;
  uDofFocusDistance: number;
  uDofInFocusRadius: number;
  uDofNearIntensity: number;
  uDofFarIntensity: number;
  uDayFactor: number;
}

export interface ResolvedLightingFxState {
  unifiedLighting: boolean;
  darkTheme: boolean;
  lighting: LightingProps;
  atmosphere: AtmosphereProps;
  sky: SkyProps;
  clouds: CloudsProps;
  bloom: BloomEffectProps;
  blur: BlurEffectProps;
  colorCorrection: ColorCorrectionEffectProps;
  colorGrading: ColorGradingEffectProps;
  depthOfField: DepthOfFieldEffectProps;
  sunRays: SunRaysEffectProps;
  sunDirection: Vec3Tuple;
  moonDirection: Vec3Tuple;
  moonPhase: number;
  sunElevation: number;
  dayFactor: number;
  sunColor: Vec3Tuple;
  ambientSky: Vec3Tuple;
  ambientGround: Vec3Tuple;
  fog: AtmosphereFogResult;
  legacyFog: LegacyFogResult;
  postFxFilter: string;
  uniforms: LightingUniformValues;
}

// Exact defaults for Roblox Studio lighting (globalShadows on, authentic daylight brightness/ambient).
export const API_DEFAULT_LIGHTING: LightingProps = {
  technology: 'Unified',
  lightingStyle: 'Realistic',
  prioritizeLightingQuality: true,
  clockTime: 14.5,
  timeOfDay: '14:30:00',
  geographicLatitude: 41.7332993,
  brightness: 2.0,
  ambient: [0.275, 0.275, 0.275],
  outdoorAmbient: [0.5, 0.5, 0.5],
  colorShiftTop: [0, 0, 0],
  colorShiftBottom: [0, 0, 0],
  ambientOcclusionIntensity: 0,
  environmentDiffuseScale: 0,
  environmentSpecularScale: 0,
  exposureCompensation: 0,
  fogColor: [0.75, 0.75, 0.75],
  fogStart: 0,
  fogEnd: 100000,
  globalShadows: true,
  outlines: false,
  shadowSoftness: 0.2,
  shadowColor: [0.7, 0.7, 0.72],
};

export const API_DEFAULT_ATMOSPHERE: AtmosphereProps = {
  enabled: true,
  density: 0.395000011,
  offset: 0,
  color: [0.7843, 0.6667, 0.4235],
  decay: [0.3608, 0.2353, 0.0549],
  glare: 0,
  haze: 0,
  height: 0,
  startDistance: 0,
};

export const API_DEFAULT_SKY: SkyProps = {
  celestialBodiesShown: true,
  moonAngularSize: 11,
  moonTextureId: 'rbxasset://sky/moon.jpg',
  skyboxBk: 'rbxasset://sky/sky512_bk.tex',
  skyboxDn: 'rbxasset://sky/sky512_dn.tex',
  skyboxFt: 'rbxasset://sky/sky512_ft.tex',
  skyboxLf: 'rbxasset://sky/sky512_lf.tex',
  skyboxRt: 'rbxasset://sky/sky512_rt.tex',
  skyboxUp: 'rbxasset://sky/sky512_up.tex',
  skyboxOrientation: [0, 0, 0],
  starCount: 3000,
  sunAngularSize: 21,
  sunTextureId: 'rbxasset://sky/sun.jpg',
};

export const API_DEFAULT_CLOUDS: CloudsProps = {
  enabled: true,
  cover: 0.5,
  density: 0.699999988,
  color: [1, 1, 1],
};

export const API_DEFAULT_BLOOM: BloomEffectProps = {
  enabled: false,
  intensity: 0.400000006,
  size: 24,
  threshold: 0.949999988,
};

export const API_DEFAULT_BLUR: BlurEffectProps = {
  enabled: false,
  size: 24,
};

export const API_DEFAULT_COLOR_CORRECTION: ColorCorrectionEffectProps = {
  enabled: false,
  brightness: 0,
  contrast: 0,
  saturation: 0,
  tintColor: [1, 1, 1],
  colorLutIntensity: 0,
};

export const API_DEFAULT_COLOR_GRADING: ColorGradingEffectProps = {
  enabled: false,
  tonemapperPreset: 'Default',
};

export const API_DEFAULT_DEPTH_OF_FIELD: DepthOfFieldEffectProps = {
  enabled: false,
  focusDistance: 0.05,
  inFocusRadius: 30,
  nearIntensity: 0.75,
  farIntensity: 0.75,
};

export const API_DEFAULT_SUN_RAYS: SunRaysEffectProps = {
  enabled: false,
  intensity: 0.25,
  spread: 1,
};

export const API_DEFAULT_POINT_LIGHT: Omit<SceneLightProps, 'id' | 'parentId'> = {
  kind: 'PointLight',
  enabled: true,
  color: [1, 1, 1],
  brightness: 1,
  range: 8,
  shadows: false,
  angle: 180,
  face: 'Front',
  direction: [0, 0, -1],
};

export const API_DEFAULT_SPOT_LIGHT: Omit<SceneLightProps, 'id' | 'parentId'> = {
  kind: 'SpotLight',
  enabled: true,
  color: [1, 1, 1],
  brightness: 1,
  range: 16,
  shadows: false,
  angle: 90,
  face: 'Front',
  direction: [0, 0, -1],
};

export const API_DEFAULT_SURFACE_LIGHT: Omit<SceneLightProps, 'id' | 'parentId'> = {
  kind: 'SurfaceLight',
  enabled: true,
  color: [1, 1, 1],
  brightness: 1,
  range: 16,
  shadows: false,
  angle: 90,
  face: 'Front',
  direction: [0, 0, -1],
};

export const API_DEFAULT_HIGHLIGHT: Omit<HighlightProps, 'id' | 'parentId' | 'adorneeId'> = {
  enabled: true,
  depthMode: 'AlwaysOnTop',
  fillColor: [1, 0, 0],
  fillTransparency: 0.5,
  outlineColor: [1, 1, 1],
  outlineTransparency: 0,
};

// Default disabled atmosphere used when no Atmosphere child exists in Lighting.
export const MODERN_SUBTLE_ATMOSPHERE: AtmosphereProps = {
  enabled: false,
  density: 0,
  offset: 0,
  color: [0.76, 0.85, 0.94],
  decay: [0.42, 0.56, 0.76],
  glare: 0,
  haze: 0,
  height: 0,
  startDistance: 0,
};

// Modern Studio subtle default clouds when no Clouds child overrides them.
export const MODERN_DEFAULT_CLOUDS: CloudsProps = {
  enabled: true,
  cover: 0.42,
  density: 0.62,
  color: [1, 1, 1],
};

export interface PropertyRangeSpec {
  readonly min: number;
  readonly max: number;
  readonly ticks?: number;
}

// Canonical numeric UI bounds from Roblox Studio 0.751 ReflectionMetadata.xml.
export const LIGHTING_PROPERTY_BOUNDS: Readonly<Record<string, Readonly<Record<string, PropertyRangeSpec>>>> = {
  Lighting: {
    AmbientOcclusionIntensity: { min: 0, max: 1, ticks: 100 },
    Brightness: { min: 0, max: 10, ticks: 1000 },
    ClockTime: { min: 0, max: 24, ticks: 240 },
    EnvironmentDiffuseScale: { min: 0, max: 1, ticks: 1000 },
    EnvironmentSpecularScale: { min: 0, max: 1, ticks: 1000 },
    ExposureCompensation: { min: -3, max: 3, ticks: 600 },
    GeographicLatitude: { min: 0, max: 360, ticks: 360 },
    ShadowSoftness: { min: 0, max: 1, ticks: 100 },
  },
  Atmosphere: {
    Density: { min: 0, max: 1, ticks: 1000 },
    Offset: { min: 0, max: 1, ticks: 1000 },
    StartDistance: { min: 0, max: 10000, ticks: 1000 },
    Height: { min: 0, max: 3, ticks: 1000 },
    Haze: { min: 0, max: 10, ticks: 1000 },
    Glare: { min: 0, max: 10, ticks: 1000 },
  },
  Clouds: {
    Cover: { min: 0, max: 1, ticks: 1000 },
    Density: { min: 0, max: 1, ticks: 1000 },
  },
  Sky: {
    MoonAngularSize: { min: 0, max: 60 },
    SunAngularSize: { min: 0, max: 60 },
    StarCount: { min: 0, max: 5000 },
  },
  BloomEffect: {
    Intensity: { min: 0, max: 1 },
    Size: { min: 0, max: 56, ticks: 56 },
    Threshold: { min: 0.8, max: 4, ticks: 1000 },
  },
  BlurEffect: {
    Size: { min: 0, max: 56, ticks: 56 },
  },
  ColorCorrectionEffect: {
    Brightness: { min: -1, max: 1 },
    Contrast: { min: -1, max: 1 },
    Saturation: { min: -1, max: 1 },
    ColorLutIntensity: { min: 0, max: 1 },
  },
  DepthOfFieldEffect: {
    FocusDistance: { min: 0, max: 200, ticks: 10000 },
    InFocusRadius: { min: 0, max: 50, ticks: 10000 },
    NearIntensity: { min: 0, max: 1, ticks: 10000 },
    FarIntensity: { min: 0, max: 1, ticks: 10000 },
  },
  SunRaysEffect: {
    Intensity: { min: 0, max: 1, ticks: 1000 },
    Spread: { min: 0, max: 1, ticks: 1000 },
  },
  PointLight: {
    Brightness: { min: 0, max: 40, ticks: 2000 },
    Range: { min: 0, max: 120 },
  },
  SpotLight: {
    Brightness: { min: 0, max: 40, ticks: 2000 },
    Range: { min: 0, max: 120 },
    Angle: { min: 0, max: 180 },
  },
  SurfaceLight: {
    Brightness: { min: 0, max: 40, ticks: 2000 },
    Range: { min: 0, max: 120 },
    Angle: { min: 0, max: 180 },
  },
  Highlight: {
    FillTransparency: { min: 0, max: 1, ticks: 100 },
    OutlineTransparency: { min: 0, max: 1, ticks: 100 },
  },
};

function clamp(v: number, lo: number, hi: number): number {
  return Math.max(lo, Math.min(hi, v));
}

function lerp(a: number, b: number, t: number): number {
  return a + (b - a) * t;
}

function lerp3(a: Vec3Tuple, b: Vec3Tuple, t: number): Vec3Tuple {
  return [lerp(a[0], b[0], t), lerp(a[1], b[1], t), lerp(a[2], b[2], t)];
}

function normalize3(v: Vec3Tuple): Vec3Tuple {
  const len = Math.hypot(v[0], v[1], v[2]);
  if (len <= 1e-6) return [0.45, 0.8, 0.4];
  return [v[0] / len, v[1] / len, v[2] / len];
}

function dot3(a: Vec3Tuple, b: Vec3Tuple): number {
  return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

function toFiniteNumber(raw: unknown, fallback: number): number {
  if (typeof raw === 'number' && Number.isFinite(raw)) return raw;
  if (typeof raw === 'string') {
    const parsed = parseFloat(raw.trim());
    if (Number.isFinite(parsed)) return parsed;
  }
  return fallback;
}

function toBool(raw: unknown, fallback: boolean): boolean {
  if (typeof raw === 'boolean') return raw;
  if (typeof raw === 'number' && Number.isFinite(raw)) return raw !== 0;
  if (typeof raw === 'string') {
    const s = raw.trim().toLowerCase();
    if (s === 'true' || s === '1') return true;
    if (s === 'false' || s === '0') return false;
  }
  return fallback;
}

export function srgbToLinear(c: number): number {
  const v = clamp(toFiniteNumber(c, 0), 0, 1);
  return v <= 0.04045 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4);
}

export function linearToSrgb(c: number): number {
  const v = clamp(toFiniteNumber(c, 0), 0, 1);
  return v <= 0.0031308 ? v * 12.92 : 1.055 * Math.pow(v, 1 / 2.4) - 0.055;
}

export function color3SrgbToLinear(rgb: Vec3Tuple): Vec3Tuple {
  return [srgbToLinear(rgb[0]), srgbToLinear(rgb[1]), srgbToLinear(rgb[2])];
}

export function color3LinearToSrgb(rgb: Vec3Tuple): Vec3Tuple {
  return [linearToSrgb(rgb[0]), linearToSrgb(rgb[1]), linearToSrgb(rgb[2])];
}

export function color3ToUint8(rgb: Vec3Tuple): number {
  const r = Math.round(clamp(toFiniteNumber(rgb[0], 0), 0, 1) * 255);
  const g = Math.round(clamp(toFiniteNumber(rgb[1], 0), 0, 1) * 255);
  const b = Math.round(clamp(toFiniteNumber(rgb[2], 0), 0, 1) * 255);
  return ((0xff << 24) | (r << 16) | (g << 8) | b) >>> 0;
}

export function color3ToHex(rgb: Vec3Tuple): string {
  const toHex = (v: number) =>
    Math.round(clamp(toFiniteNumber(v, 0), 0, 1) * 255)
      .toString(16)
      .padStart(2, '0');
  return `#${toHex(rgb[0])}${toHex(rgb[1])}${toHex(rgb[2])}`;
}

export function color3ToCssRgb(rgb: Vec3Tuple): string {
  const r = Math.round(clamp(toFiniteNumber(rgb[0], 0), 0, 1) * 255);
  const g = Math.round(clamp(toFiniteNumber(rgb[1], 0), 0, 1) * 255);
  const b = Math.round(clamp(toFiniteNumber(rgb[2], 0), 0, 1) * 255);
  return `rgb(${r}, ${g}, ${b})`;
}

export function clampPropertyToBounds(className: string, propName: string, value: number, fallback?: number): number {
  const spec = LIGHTING_PROPERTY_BOUNDS[className]?.[propName];
  const safeVal = Number.isFinite(value) ? value : (fallback !== undefined && Number.isFinite(fallback) ? fallback : 0);
  if (!spec) return safeVal;
  return clamp(safeVal, spec.min, spec.max);
}

export function normalizeSkyAssetId(raw: unknown, fallback: string): string {
  if (typeof raw === 'number' && Number.isFinite(raw) && raw > 0) {
    return `rbxassetid://${Math.trunc(raw)}`;
  }
  if (typeof raw !== 'string') return fallback;
  const s = raw.trim();
  if (!s) return fallback;
  if (/^\d+$/.test(s)) return `rbxassetid://${s}`;
  const legacyUrl = s.match(/^https?:\/\/(?:www\.)?roblox\.com\/asset\/\?id=(\d+)/i);
  if (legacyUrl) return `rbxassetid://${legacyUrl[1]}`;
  return s;
}

export function computeSkyboxRotationMatrix(orientationDeg: Vec3Tuple): Mat3Tuple {
  const degToRad = Math.PI / 180;
  const rx = (Number.isFinite(orientationDeg[0]) ? orientationDeg[0] : 0) * degToRad;
  const ry = (Number.isFinite(orientationDeg[1]) ? orientationDeg[1] : 0) * degToRad;
  const rz = (Number.isFinite(orientationDeg[2]) ? orientationDeg[2] : 0) * degToRad;
  const cx = Math.cos(rx);
  const sx = Math.sin(rx);
  const cy = Math.cos(ry);
  const sy = Math.sin(ry);
  const cz = Math.cos(rz);
  const sz = Math.sin(rz);
  // Standard Roblox XYZ Euler composition (R = Rx * Ry * Rz, row-major 3x3).
  return [
    cy * cz,
    -cy * sz,
    sy,
    sx * sy * cz + cx * sz,
    -sx * sy * sz + cx * cz,
    -sx * cy,
    -cx * sy * cz + sx * sz,
    cx * sy * sz + sx * cz,
    cx * cy,
  ];
}

const NUM_RE = '[+-]?(?:\\d+\\.?\\d*|\\.\\d+)(?:[eE][+-]?\\d+)?';
const VEC3_NEW_RE = new RegExp(`^Vector3\\.new\\(\\s*(${NUM_RE})\\s*,\\s*(${NUM_RE})\\s*,\\s*(${NUM_RE})\\s*\\)$`, 'i');
const COLOR3_FROM_RGB_RE = new RegExp(`^Color3\\.fromRGB\\(\\s*(${NUM_RE})\\s*,\\s*(${NUM_RE})\\s*,\\s*(${NUM_RE})\\s*\\)$`, 'i');
const COLOR3_NEW_RE = new RegExp(`^Color3\\.new\\(\\s*(${NUM_RE})\\s*,\\s*(${NUM_RE})\\s*,\\s*(${NUM_RE})\\s*\\)$`, 'i');
const COLOR3_FROM_HSV_RE = new RegExp(`^Color3\\.fromHSV\\(\\s*(${NUM_RE})\\s*,\\s*(${NUM_RE})\\s*,\\s*(${NUM_RE})\\s*\\)$`, 'i');

export function parseVec3Value(raw: unknown, fallback: Vec3Tuple): Vec3Tuple {
  if (Array.isArray(raw) && raw.length >= 3) {
    return [
      toFiniteNumber(raw[0], fallback[0]),
      toFiniteNumber(raw[1], fallback[1]),
      toFiniteNumber(raw[2], fallback[2]),
    ];
  }
  if (raw && typeof raw === 'object') {
    const o = raw as Record<string, unknown>;
    if ('x' in o && 'y' in o && 'z' in o) {
      return [
        toFiniteNumber(o.x, fallback[0]),
        toFiniteNumber(o.y, fallback[1]),
        toFiniteNumber(o.z, fallback[2]),
      ];
    }
    if ('X' in o && 'Y' in o && 'Z' in o) {
      return [
        toFiniteNumber(o.X, fallback[0]),
        toFiniteNumber(o.Y, fallback[1]),
        toFiniteNumber(o.Z, fallback[2]),
      ];
    }
  }
  if (typeof raw === 'string') {
    const s = raw.trim();
    const vecMatch = s.match(VEC3_NEW_RE);
    if (vecMatch) {
      const x = Number(vecMatch[1]);
      const y = Number(vecMatch[2]);
      const z = Number(vecMatch[3]);
      if (Number.isFinite(x) && Number.isFinite(y) && Number.isFinite(z)) {
        return [x, y, z];
      }
    }
    const parts = s.split(',').map((p) => parseFloat(p.trim()));
    if (parts.length >= 3 && parts.every((n) => Number.isFinite(n))) {
      return [parts[0], parts[1], parts[2]];
    }
    const wsParts = s.split(/\s+/).map((p) => Number(p));
    if (wsParts.length === 3 && wsParts.every((n) => Number.isFinite(n))) {
      return [wsParts[0], wsParts[1], wsParts[2]];
    }
  }
  return [fallback[0], fallback[1], fallback[2]];
}

const TECHNOLOGY_BY_INDEX: Record<number, LightingTechnology> = {
  0: 'Legacy',
  1: 'Voxel',
  2: 'Compatibility',
  3: 'ShadowMap',
  4: 'Future',
  5: 'Unified',
};

const TECHNOLOGY_BY_NAME: Record<string, LightingTechnology> = {
  legacy: 'Legacy',
  voxel: 'Voxel',
  compatibility: 'Compatibility',
  shadowmap: 'ShadowMap',
  future: 'Future',
  unified: 'Unified',
};

export function parseLightingTechnology(
  raw: unknown,
  fallback: LightingTechnology = API_DEFAULT_LIGHTING.technology,
): LightingTechnology {
  if (typeof raw === 'number' && Number.isFinite(raw)) {
    return TECHNOLOGY_BY_INDEX[Math.trunc(raw)] ?? fallback;
  }
  if (typeof raw === 'string') {
    const cleaned = raw.trim().replace(/^Enum\.Technology\./i, '').toLowerCase();
    if (cleaned in TECHNOLOGY_BY_NAME) return TECHNOLOGY_BY_NAME[cleaned];
    const asNum = Number(cleaned);
    if (Number.isFinite(asNum) && cleaned !== '') {
      return TECHNOLOGY_BY_INDEX[Math.trunc(asNum)] ?? fallback;
    }
  }
  return fallback;
}

export function parseLightingStyle(
  raw: unknown,
  fallback: LightingStyle = API_DEFAULT_LIGHTING.lightingStyle,
): LightingStyle {
  if (typeof raw === 'number' && Number.isFinite(raw)) {
    if (Math.trunc(raw) === 1) return 'Soft';
    if (Math.trunc(raw) === 0) return 'Realistic';
    return fallback;
  }
  if (typeof raw === 'string') {
    const cleaned = raw.trim().replace(/^Enum\.LightingStyle\./i, '').toLowerCase();
    if (cleaned === 'soft' || cleaned === '1') return 'Soft';
    if (cleaned === 'realistic' || cleaned === '0') return 'Realistic';
  }
  return fallback;
}

export function parseTonemapperPreset(
  raw: unknown,
  fallback: TonemapperPreset = API_DEFAULT_COLOR_GRADING.tonemapperPreset,
): TonemapperPreset {
  if (typeof raw === 'number' && Number.isFinite(raw)) {
    if (Math.trunc(raw) === 1) return 'Retro';
    if (Math.trunc(raw) === 0) return 'Default';
    return fallback;
  }
  if (typeof raw === 'string') {
    const cleaned = raw.trim().replace(/^Enum\.TonemapperPreset\./i, '').toLowerCase();
    if (cleaned === 'retro' || cleaned === '1') return 'Retro';
    if (cleaned === 'default' || cleaned === '0') return 'Default';
  }
  return fallback;
}

const NORMAL_ID_BY_INDEX: Record<number, NormalId> = {
  0: 'Right',
  1: 'Top',
  2: 'Back',
  3: 'Left',
  4: 'Bottom',
  5: 'Front',
};

const NORMAL_ID_BY_NAME: Record<string, NormalId> = {
  right: 'Right',
  top: 'Top',
  back: 'Back',
  left: 'Left',
  bottom: 'Bottom',
  front: 'Front',
};

export function parseNormalId(raw: unknown, fallback: NormalId = 'Front'): NormalId {
  if (typeof raw === 'number' && Number.isFinite(raw)) {
    return NORMAL_ID_BY_INDEX[Math.trunc(raw)] ?? fallback;
  }
  if (typeof raw === 'string') {
    const cleaned = raw.trim().replace(/^Enum\.NormalId\./i, '').toLowerCase();
    if (cleaned in NORMAL_ID_BY_NAME) return NORMAL_ID_BY_NAME[cleaned];
    const asNum = Number(cleaned);
    if (Number.isFinite(asNum) && cleaned !== '') {
      return NORMAL_ID_BY_INDEX[Math.trunc(asNum)] ?? fallback;
    }
  }
  return fallback;
}

export function normalIdToDirection(face: NormalId): Vec3Tuple {
  switch (face) {
    case 'Right': return [1, 0, 0];
    case 'Top': return [0, 1, 0];
    case 'Back': return [0, 0, 1];
    case 'Left': return [-1, 0, 0];
    case 'Bottom': return [0, -1, 0];
    case 'Front':
    default:
      return [0, 0, -1];
  }
}

export function resolveSceneLight(node: StudioLightingInstanceLike | undefined): SceneLightProps | null {
  if (!node) return null;
  const kind = node.className;
  if (kind !== 'PointLight' && kind !== 'SpotLight' && kind !== 'SurfaceLight') return null;
  const base =
    kind === 'PointLight'
      ? API_DEFAULT_POINT_LIGHT
      : kind === 'SpotLight'
        ? API_DEFAULT_SPOT_LIGHT
        : API_DEFAULT_SURFACE_LIGHT;
  const face = parseNormalId(readProp(node, 'face', 'Face'), base.face);
  return {
    id: node.id,
    parentId: node.parentId,
    kind,
    enabled: toBool(readProp(node, 'enabled', 'Enabled'), base.enabled),
    color: parseColor3Value(readProp(node, 'color', 'Color'), base.color),
    brightness: clamp(toFiniteNumber(readProp(node, 'brightness', 'Brightness'), base.brightness), 0, 40),
    range: clamp(toFiniteNumber(readProp(node, 'range', 'Range'), base.range), 0, 120),
    shadows: toBool(readProp(node, 'shadows', 'Shadows'), base.shadows),
    angle: kind === 'PointLight'
      ? 180
      : clamp(toFiniteNumber(readProp(node, 'angle', 'Angle'), base.angle), 0, 180),
    face,
    direction: normalIdToDirection(face),
  };
}

function flattenInstanceTree(
  instances?: readonly StudioLightingInstanceLike[],
): readonly StudioLightingInstanceLike[] {
  if (!instances || instances.length === 0) return [];
  let hasChildren = false;
  for (let i = 0; i < instances.length; i++) {
    const c = instances[i]?.children;
    if (Array.isArray(c) && c.length > 0) {
      hasChildren = true;
      break;
    }
  }
  if (!hasChildren) return instances;

  const out: StudioLightingInstanceLike[] = [];
  const seen = new Set<StudioLightingInstanceLike>();
  const visit = (node: StudioLightingInstanceLike | undefined, inheritedParentId: number | undefined): void => {
    if (!node || typeof node !== 'object' || seen.has(node)) return;
    seen.add(node);
    const effectiveNode =
      node.parentId === undefined && inheritedParentId !== undefined
        ? { ...node, parentId: inheritedParentId }
        : node;
    out.push(effectiveNode);
    const kids = node.children;
    if (Array.isArray(kids)) {
      for (let i = 0; i < kids.length; i++) {
        visit(kids[i], node.id);
      }
    }
  };
  for (let i = 0; i < instances.length; i++) {
    visit(instances[i], undefined);
  }
  return out;
}

export function resolveSceneLights(instances?: readonly StudioLightingInstanceLike[]): SceneLightProps[] {
  const flat = flattenInstanceTree(instances);
  if (flat.length === 0) return [];
  const out: SceneLightProps[] = [];
  for (const it of flat) {
    const resolved = resolveSceneLight(it);
    if (resolved) out.push(resolved);
  }
  return out;
}

export function parseHighlightDepthMode(
  raw: unknown,
  fallback: HighlightDepthMode = API_DEFAULT_HIGHLIGHT.depthMode,
): HighlightDepthMode {
  if (typeof raw === 'number' && Number.isFinite(raw)) {
    if (Math.trunc(raw) === 1) return 'Occluded';
    if (Math.trunc(raw) === 0) return 'AlwaysOnTop';
    return fallback;
  }
  if (typeof raw === 'string') {
    const cleaned = raw.trim().replace(/^Enum\.HighlightDepthMode\./i, '').toLowerCase();
    if (cleaned === 'occluded' || cleaned === '1') return 'Occluded';
    if (cleaned === 'alwaysontop' || cleaned === '0') return 'AlwaysOnTop';
  }
  return fallback;
}

export function resolveHighlight(node: StudioLightingInstanceLike | undefined): HighlightProps | null {
  if (!node || node.className !== 'Highlight') return null;
  const rawAdornee = readProp(node, 'adorneeId', 'AdorneeId', 'adornee', 'Adornee');
  const parsedAdornee = toFiniteNumber(rawAdornee, Number.NaN);
  const adorneeId = Number.isFinite(parsedAdornee) ? Math.trunc(parsedAdornee) : node.parentId;
  return {
    id: node.id,
    parentId: node.parentId,
    adorneeId,
    enabled: toBool(readProp(node, 'enabled', 'Enabled'), API_DEFAULT_HIGHLIGHT.enabled),
    depthMode: parseHighlightDepthMode(readProp(node, 'depthMode', 'DepthMode'), API_DEFAULT_HIGHLIGHT.depthMode),
    fillColor: parseColor3Value(readProp(node, 'fillColor', 'FillColor'), API_DEFAULT_HIGHLIGHT.fillColor),
    fillTransparency: clamp(
      toFiniteNumber(readProp(node, 'fillTransparency', 'FillTransparency'), API_DEFAULT_HIGHLIGHT.fillTransparency),
      0,
      1,
    ),
    outlineColor: parseColor3Value(readProp(node, 'outlineColor', 'OutlineColor'), API_DEFAULT_HIGHLIGHT.outlineColor),
    outlineTransparency: clamp(
      toFiniteNumber(
        readProp(node, 'outlineTransparency', 'OutlineTransparency'),
        API_DEFAULT_HIGHLIGHT.outlineTransparency,
      ),
      0,
      1,
    ),
  };
}

export function resolveHighlights(instances?: readonly StudioLightingInstanceLike[]): HighlightProps[] {
  const flat = flattenInstanceTree(instances);
  if (flat.length === 0) return [];
  const out: HighlightProps[] = [];
  for (const it of flat) {
    const resolved = resolveHighlight(it);
    if (resolved) out.push(resolved);
  }
  return out;
}

export function computeLightAttenuation(
  light: Pick<SceneLightProps, 'kind' | 'enabled' | 'brightness' | 'range' | 'angle' | 'direction'>,
  distance: number,
  toTargetDir?: Vec3Tuple,
): number {
  if (!light.enabled || !Number.isFinite(distance) || distance < 0) return 0;
  const range = clamp(toFiniteNumber(light.range, 8), 0, 120);
  const brightness = clamp(toFiniteNumber(light.brightness, 1), 0, 40);
  if (range <= 1e-4 || brightness <= 1e-4 || distance >= range) return 0;
  // Smooth windowed inverse-square falloff reaching 0 cleanly at `range`.
  const ratio = distance / range;
  const windowFactor = Math.pow(1 - ratio * ratio, 2);
  const distAtten = windowFactor / (1 + distance * distance * 0.08);
  let angularFactor = 1;
  if (toTargetDir && (light.kind === 'SpotLight' || light.kind === 'SurfaceLight')) {
    const dir = normalize3(light.direction);
    const target = normalize3(toTargetDir);
    const cosTheta = dot3(dir, target);
    const halfAngleRad = (clamp(toFiniteNumber(light.angle, 90), 0, 180) * 0.5) * (Math.PI / 180);
    const cosOuter = Math.cos(halfAngleRad);
    if (cosTheta <= cosOuter) return 0;
    const cosInner = Math.cos(halfAngleRad * 0.72);
    const denom = Math.max(1e-4, cosInner - cosOuter);
    const coneT = clamp((cosTheta - cosOuter) / denom, 0, 1);
    angularFactor = coneT * coneT * (3 - 2 * coneT);
    if (light.kind === 'SurfaceLight') {
      angularFactor *= Math.max(0, cosTheta);
    }
  }
  return brightness * distAtten * angularFactor;
}

export function normalizeClockTime(clockTime: number): number {
  if (!Number.isFinite(clockTime)) return API_DEFAULT_LIGHTING.clockTime;
  if (clockTime >= 0 && clockTime < 24) return clockTime === 0 ? 0 : clockTime;
  const wrapped = ((clockTime % 24) + 24) % 24;
  return wrapped === 24 ? 0 : wrapped;
}

export function parseTimeOfDay(raw: unknown): number | null {
  if (typeof raw !== 'string') return null;
  const s = raw.trim();
  const match = s.match(/^(\d{1,2}):(\d{1,2})(?::(\d{1,2}(?:\.\d+)?))?$/);
  if (!match) return null;
  const hh = Number(match[1]);
  const mm = Number(match[2]);
  const ss = match[3] !== undefined ? Number(match[3]) : 0;
  if (!Number.isFinite(hh) || !Number.isFinite(mm) || !Number.isFinite(ss)) return null;
  if (hh < 0 || hh > 24 || mm < 0 || mm >= 60 || ss < 0 || ss >= 60) return null;
  if (hh === 24 && (mm > 0 || ss > 0)) return null;
  const hours = hh + mm / 60 + ss / 3600;
  return normalizeClockTime(hours);
}

export function formatTimeOfDay(clockTime: number): string {
  const ct = normalizeClockTime(clockTime);
  const totalSeconds = Math.round(ct * 3600) % 86400;
  const hh = Math.floor(totalSeconds / 3600);
  const mm = Math.floor((totalSeconds % 3600) / 60);
  const ss = totalSeconds % 60;
  const pad2 = (n: number) => (n < 10 ? `0${n}` : `${n}`);
  return `${pad2(hh)}:${pad2(mm)}:${pad2(ss)}`;
}

export function getMinutesAfterMidnight(clockTime: number): number {
  return normalizeClockTime(clockTime) * 60;
}

export function minutesToClockTime(minutes: number): number {
  if (!Number.isFinite(minutes)) return API_DEFAULT_LIGHTING.clockTime;
  return normalizeClockTime(minutes / 60);
}

export function parseColor3Value(raw: unknown, fallback: Vec3Tuple): Vec3Tuple {
  // Support Roblox packed Color3uint8 integer (0xAARRGGBB or 0x00RRGGBB).
  if (typeof raw === 'number' && Number.isFinite(raw) && raw >= 0 && Number.isInteger(raw)) {
    const packed = raw >>> 0;
    const r = (packed >>> 16) & 0xff;
    const g = (packed >>> 8) & 0xff;
    const b = packed & 0xff;
    return [r / 255, g / 255, b / 255];
  }
  if (Array.isArray(raw) && raw.length >= 3) {
    const r = toFiniteNumber(raw[0], fallback[0]);
    const g = toFiniteNumber(raw[1], fallback[1]);
    const b = toFiniteNumber(raw[2], fallback[2]);
    const scale = r > 1 || g > 1 || b > 1 ? 1 / 255 : 1;
    return [clamp(r * scale, 0, 1), clamp(g * scale, 0, 1), clamp(b * scale, 0, 1)];
  }
  if (raw && typeof raw === 'object') {
    const o = raw as Record<string, unknown>;
    if ('r' in o && 'g' in o && 'b' in o) {
      return parseColor3Value([o.r, o.g, o.b], fallback);
    }
    if ('R' in o && 'G' in o && 'B' in o) {
      return parseColor3Value([o.R, o.G, o.B], fallback);
    }
  }
  if (typeof raw === 'string') {
    const s = raw.trim();
    if (s.startsWith('#')) {
      const hex = s.slice(1);
      if (hex.length === 3) {
        const r = parseInt(hex[0] + hex[0], 16);
        const g = parseInt(hex[1] + hex[1], 16);
        const b = parseInt(hex[2] + hex[2], 16);
        if (Number.isFinite(r) && Number.isFinite(g) && Number.isFinite(b)) {
          return [r / 255, g / 255, b / 255];
        }
      } else if (hex.length === 6 || hex.length === 8) {
        const r = parseInt(hex.slice(0, 2), 16);
        const g = parseInt(hex.slice(2, 4), 16);
        const b = parseInt(hex.slice(4, 6), 16);
        if (Number.isFinite(r) && Number.isFinite(g) && Number.isFinite(b)) {
          return [r / 255, g / 255, b / 255];
        }
      }
    }
    const fromHexMatch = s.match(/^Color3\.fromHex\(\s*['"]?#?([0-9a-f]{3}|[0-9a-f]{6}|[0-9a-f]{8})['"]?\s*\)$/i);
    if (fromHexMatch) {
      return parseColor3Value(`#${fromHexMatch[1]}`, fallback);
    }
    const fromRgbMatch = s.match(COLOR3_FROM_RGB_RE);
    if (fromRgbMatch) {
      return [
        clamp(Number(fromRgbMatch[1]) / 255, 0, 1),
        clamp(Number(fromRgbMatch[2]) / 255, 0, 1),
        clamp(Number(fromRgbMatch[3]) / 255, 0, 1),
      ];
    }
    const colorNewMatch = s.match(COLOR3_NEW_RE);
    if (colorNewMatch) {
      return [
        clamp(Number(colorNewMatch[1]), 0, 1),
        clamp(Number(colorNewMatch[2]), 0, 1),
        clamp(Number(colorNewMatch[3]), 0, 1),
      ];
    }
    const fromHsvMatch = s.match(COLOR3_FROM_HSV_RE);
    if (fromHsvMatch) {
      const h = ((Number(fromHsvMatch[1]) % 1) + 1) % 1;
      const sat = clamp(Number(fromHsvMatch[2]), 0, 1);
      const val = clamp(Number(fromHsvMatch[3]), 0, 1);
      if (Number.isFinite(h) && Number.isFinite(sat) && Number.isFinite(val)) {
        const i = Math.floor(h * 6);
        const f = h * 6 - i;
        const p = val * (1 - sat);
        const q = val * (1 - f * sat);
        const t = val * (1 - (1 - f) * sat);
        switch (i % 6) {
          case 0: return [val, t, p];
          case 1: return [q, val, p];
          case 2: return [p, val, t];
          case 3: return [p, q, val];
          case 4: return [t, p, val];
          default: return [val, p, q];
        }
      }
    }
    const rgbMatch = s.match(
      /^rgba?\(\s*([+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?)(%)?\s*[,\s]\s*([+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?)(%)?\s*[,\s]\s*([+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?)(%)?(?:\s*[,/]\s*[+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?%?)?\s*\)$/i,
    );
    if (rgbMatch) {
      const rRaw = Number(rgbMatch[1]);
      const gRaw = Number(rgbMatch[3]);
      const bRaw = Number(rgbMatch[5]);
      if (Number.isFinite(rRaw) && Number.isFinite(gRaw) && Number.isFinite(bRaw)) {
        const r = rgbMatch[2] ? rRaw / 100 : rRaw / 255;
        const g = rgbMatch[4] ? gRaw / 100 : gRaw / 255;
        const b = rgbMatch[6] ? bRaw / 100 : bRaw / 255;
        return [clamp(r, 0, 1), clamp(g, 0, 1), clamp(b, 0, 1)];
      }
    }
    const parts = s.split(',').map((p) => parseFloat(p.trim()));
    if (parts.length >= 3 && parts.every((n) => Number.isFinite(n))) {
      return parseColor3Value(parts, fallback);
    }
    const wsParts = s.split(/\s+/).map((p) => Number(p));
    if (wsParts.length === 3 && wsParts.every((n) => Number.isFinite(n))) {
      return parseColor3Value(wsParts, fallback);
    }
  }
  return [fallback[0], fallback[1], fallback[2]];
}

function readProp(item: StudioLightingInstanceLike | undefined, ...names: string[]): unknown {
  if (!item) return undefined;
  const bags = [item.properties, item.props, item];
  for (const bag of bags) {
    if (!bag || typeof bag !== 'object') continue;
    for (const name of names) {
      if (bag[name] !== undefined && bag[name] !== null) return bag[name];
    }
  }
  return undefined;
}

export function computeSunDirection(
  clockTime = API_DEFAULT_LIGHTING.clockTime,
  geographicLatitude = API_DEFAULT_LIGHTING.geographicLatitude,
): Vec3Tuple {
  const ct = normalizeClockTime(clockTime);
  // Map ClockTime 6=sunrise, 12=zenith, 18=sunset, 0/24=nadir.
  const hourAngle = ((ct - 12) / 24) * Math.PI * 2;
  const latDeg = Number.isFinite(geographicLatitude)
    ? ((geographicLatitude % 360) + 360) % 360
    : API_DEFAULT_LIGHTING.geographicLatitude;
  const latRad = latDeg * (Math.PI / 180);
  const decl = 0.22; // Gentle seasonal tilt so noon light has crisp form shading.
  const sinAlt = Math.sin(latRad) * Math.sin(decl) + Math.cos(latRad) * Math.cos(decl) * Math.cos(hourAngle);
  const alt = Math.asin(clamp(sinAlt, -1, 1));
  const cosAlt = Math.cos(alt);
  const x = -Math.sin(hourAngle) * cosAlt;
  const y = Math.sin(alt);
  const z = (Math.sin(latRad) * Math.cos(hourAngle) - Math.cos(latRad) * Math.sin(decl)) * 0.58;
  return normalize3([x, y, z]);
}

export function computeMoonDirection(
  clockTime = API_DEFAULT_LIGHTING.clockTime,
  geographicLatitude = API_DEFAULT_LIGHTING.geographicLatitude,
): Vec3Tuple {
  // In Roblox, the moon lags the sun by ~12h with a slight orbital inclination & phase offset.
  const ct = normalizeClockTime(clockTime);
  const moonClock = normalizeClockTime(ct + 12.0 + 0.65 * Math.sin((ct / 24) * Math.PI * 2));
  const latDeg = Number.isFinite(geographicLatitude)
    ? ((geographicLatitude % 360) + 360) % 360
    : API_DEFAULT_LIGHTING.geographicLatitude;
  const latRad = latDeg * (Math.PI / 180);
  const hourAngle = ((moonClock - 12) / 24) * Math.PI * 2;
  const decl = -0.18;
  const sinAlt = Math.sin(latRad) * Math.sin(decl) + Math.cos(latRad) * Math.cos(decl) * Math.cos(hourAngle);
  const alt = Math.asin(clamp(sinAlt, -1, 1));
  const cosAlt = Math.cos(alt);
  const x = -Math.sin(hourAngle) * cosAlt;
  const y = Math.sin(alt);
  const z = (Math.sin(latRad) * Math.cos(hourAngle) - Math.cos(latRad) * Math.sin(decl)) * 0.58;
  return normalize3([x, y, z]);
}

export function computeMoonPhase(
  clockTime = API_DEFAULT_LIGHTING.clockTime,
  geographicLatitude = API_DEFAULT_LIGHTING.geographicLatitude,
): number {
  const sun = computeSunDirection(clockTime, geographicLatitude);
  const moon = computeMoonDirection(clockTime, geographicLatitude);
  // Phase in [0, 1]: 0 = new moon (aligned with sun), 0.5 = quarter, 1.0 = full moon (opposite sun).
  return clamp((1 - dot3(sun, moon)) * 0.5, 0, 1);
}

export function computeLegacyFog(
  lighting: Pick<LightingProps, 'fogStart' | 'fogEnd' | 'fogColor'>,
  atmosphere: Pick<AtmosphereProps, 'enabled' | 'density'>,
  distance: number,
): LegacyFogResult {
  const atmoActive = Boolean(atmosphere.enabled && Number.isFinite(atmosphere.density) && atmosphere.density > 1e-4);
  const start = Math.max(0, toFiniteNumber(lighting.fogStart, 0));
  const end = Math.max(start, toFiniteNumber(lighting.fogEnd, 100000));
  const safeDist = Number.isFinite(distance) ? Math.max(0, distance) : 0;
  if (atmoActive) {
    return {
      active: false,
      start,
      end,
      color: [lighting.fogColor[0], lighting.fogColor[1], lighting.fogColor[2]],
      factor: 0,
    };
  }
  const span = end - start;
  const factor = span <= 1e-4
    ? (safeDist >= start ? 1 : 0)
    : clamp((safeDist - start) / span, 0, 1);
  return {
    active: true,
    start,
    end,
    color: [lighting.fogColor[0], lighting.fogColor[1], lighting.fogColor[2]],
    factor,
  };
}

export function computeSunColor(sunElevation: number): Vec3Tuple {
  const elev = Number.isFinite(sunElevation) ? sunElevation : 0.5;
  if (elev >= 0.35) {
    return [1.0, 0.98, 0.94];
  }
  if (elev >= 0.0) {
    const t = clamp(elev / 0.35, 0, 1);
    return lerp3([1.0, 0.56, 0.28], [1.0, 0.98, 0.94], t);
  }
  const nightT = clamp((elev + 0.35) / 0.35, 0, 1);
  return lerp3([0.38, 0.48, 0.72], [1.0, 0.56, 0.28], nightT);
}

export function computeAtmosphereFog(
  atmosphere: AtmosphereProps,
  distance: number,
  viewDir?: Vec3Tuple,
  sunDir?: Vec3Tuple,
): AtmosphereFogResult {
  const safeStart = clamp(toFiniteNumber(atmosphere.startDistance, 0), 0, 10000);
  const safeOffset = clamp(toFiniteNumber(atmosphere.offset, 0), 0, 1);
  const safeHeight = clamp(toFiniteNumber(atmosphere.height, 0), 0, 3);
  if (!atmosphere.enabled || !Number.isFinite(atmosphere.density) || atmosphere.density <= 1e-4) {
    return {
      density: 0,
      haze: 0,
      glare: 0,
      offset: safeOffset,
      height: safeHeight,
      startDistance: safeStart,
      color: [atmosphere.color[0], atmosphere.color[1], atmosphere.color[2]],
      decay: [atmosphere.decay[0], atmosphere.decay[1], atmosphere.decay[2]],
      aerialMix: 0,
      glareFactor: 0,
    };
  }
  const safeDist = Number.isFinite(distance) ? Math.max(0, distance) : 0;
  const d = Math.max(0, safeDist - safeStart);
  const safeDensity = clamp(atmosphere.density, 0, 1);
  const safeHaze = clamp(toFiniteNumber(atmosphere.haze, 0), 0, 10);
  const safeGlare = clamp(toFiniteNumber(atmosphere.glare, 0), 0, 10);
  const k = safeDensity * 0.0024 * (1 + safeHaze * 0.14);
  let aerialMix = clamp(1 - Math.exp(-d * k), 0, 0.88);
  let glareFactor = 0;
  if (viewDir) {
    const vNorm = normalize3(viewDir);
    const heightScale = 0.65 - safeOffset * 0.35 + safeHeight * 0.12;
    const heightFade = clamp(1 - Math.abs(vNorm[1]) * heightScale, 0, 1);
    aerialMix *= 0.55 + 0.45 * heightFade;
    if (sunDir) {
      const mu = Math.max(0, dot3(vNorm, normalize3(sunDir)));
      glareFactor = Math.pow(mu, 6) * safeGlare * 0.35 * heightFade;
    }
  }
  return {
    density: safeDensity,
    haze: safeHaze,
    glare: safeGlare,
    offset: safeOffset,
    height: safeHeight,
    startDistance: safeStart,
    color: [atmosphere.color[0], atmosphere.color[1], atmosphere.color[2]],
    decay: [atmosphere.decay[0], atmosphere.decay[1], atmosphere.decay[2]],
    aerialMix,
    glareFactor,
  };
}

export function computeDepthOfFieldCoc(
  dof: DepthOfFieldEffectProps,
  distance: number,
): number {
  if (!dof.enabled || !Number.isFinite(distance) || distance < 0) return 0;
  const focus = clamp(toFiniteNumber(dof.focusDistance, API_DEFAULT_DEPTH_OF_FIELD.focusDistance), 0, 200);
  const radius = clamp(toFiniteNumber(dof.inFocusRadius, API_DEFAULT_DEPTH_OF_FIELD.inFocusRadius), 0, 50);
  const nearPlane = Math.max(0, focus - radius);
  const farPlane = focus + radius;
  if (distance >= nearPlane && distance <= farPlane) return 0;
  if (distance < nearPlane) {
    const nearInt = clamp(toFiniteNumber(dof.nearIntensity, API_DEFAULT_DEPTH_OF_FIELD.nearIntensity), 0, 1);
    const span = Math.max(1, nearPlane);
    return clamp(((nearPlane - distance) / span) * nearInt, 0, nearInt);
  }
  const farInt = clamp(toFiniteNumber(dof.farIntensity, API_DEFAULT_DEPTH_OF_FIELD.farIntensity), 0, 1);
  const farSpan = Math.max(10, focus + radius);
  return clamp(((distance - farPlane) / farSpan) * farInt, 0, farInt);
}

export function applyColorCorrectionToRgb(
  rgb: Vec3Tuple,
  cc: ColorCorrectionEffectProps,
  colorGrading?: ColorGradingEffectProps,
): Vec3Tuple {
  let r = Number.isFinite(rgb[0]) ? rgb[0] : 0;
  let g = Number.isFinite(rgb[1]) ? rgb[1] : 0;
  let b = Number.isFinite(rgb[2]) ? rgb[2] : 0;

  if (cc.enabled) {
    const bright = clamp(toFiniteNumber(cc.brightness, 0), -1, 1);
    const contr = clamp(toFiniteNumber(cc.contrast, 0), -1, 1);
    const sat = clamp(toFiniteNumber(cc.saturation, 0), -1, 1);
    r += bright;
    g += bright;
    b += bright;
    const cScale = 1 + contr;
    r = (r - 0.5) * cScale + 0.5;
    g = (g - 0.5) * cScale + 0.5;
    b = (b - 0.5) * cScale + 0.5;
    const luma = 0.2126 * r + 0.7152 * g + 0.0722 * b;
    const sScale = 1 + sat;
    r = lerp(luma, r, sScale);
    g = lerp(luma, g, sScale);
    b = lerp(luma, b, sScale);
    r *= clamp(toFiniteNumber(cc.tintColor[0], 1), 0, 1);
    g *= clamp(toFiniteNumber(cc.tintColor[1], 1), 0, 1);
    b *= clamp(toFiniteNumber(cc.tintColor[2], 1), 0, 1);
  }

  if (colorGrading?.enabled && colorGrading.tonemapperPreset === 'Retro') {
    r = (r - 0.5) * 1.08 + 0.5;
    g = (g - 0.5) * 1.08 + 0.5;
    b = (b - 0.5) * 1.08 + 0.5;
  }

  return [clamp(r, 0, 1), clamp(g, 0, 1), clamp(b, 0, 1)];
}

export function buildPostFxFilter(
  state: Pick<
    ResolvedLightingFxState,
    'lighting' | 'bloom' | 'colorCorrection' | 'sunRays' | 'sunElevation'
  > & {
    blur?: BlurEffectProps;
    colorGrading?: ColorGradingEffectProps;
    depthOfField?: DepthOfFieldEffectProps;
  },
): string {
  const filters: string[] = [];
  const expComp = clamp(toFiniteNumber(state.lighting.exposureCompensation, 0), -3, 3);
  let brightness = Math.pow(2, expComp * 0.35);
  let contrast = 1;
  let saturate = 1;
  let hueRotate = 0;
  let sepia = 0;
  let blurPx = 0;

  if (state.colorCorrection.enabled) {
    brightness *= clamp(1 + toFiniteNumber(state.colorCorrection.brightness, 0), 0.25, 2.5);
    contrast *= clamp(1 + toFiniteNumber(state.colorCorrection.contrast, 0), 0.25, 2.5);
    saturate *= clamp(1 + toFiniteNumber(state.colorCorrection.saturation, 0), 0, 3);
    const tr = clamp(toFiniteNumber(state.colorCorrection.tintColor?.[0], 1), 0, 1);
    const tg = clamp(toFiniteNumber(state.colorCorrection.tintColor?.[1], 1), 0, 1);
    const tb = clamp(toFiniteNumber(state.colorCorrection.tintColor?.[2], 1), 0, 1);
    // Apply TintColor luminance attenuation and subtle hue/warmth shift when tinted away from white.
    const tintDelta = Math.abs(tr - 1) + Math.abs(tg - 1) + Math.abs(tb - 1);
    if (tintDelta > 0.02) {
      const tintLuma = clamp(0.2126 * tr + 0.7152 * tg + 0.0722 * tb, 0.15, 1);
      brightness *= tintLuma;
      sepia = clamp((tr - tb) * 0.35, 0, 0.35);
      hueRotate = clamp((tg - tr) * 18, -25, 25);
    }
  }

  const bloomIntensity = clamp(toFiniteNumber(state.bloom.intensity, 0), 0, 4);
  const bloomThreshold = clamp(toFiniteNumber(state.bloom.threshold, API_DEFAULT_BLOOM.threshold), 0.8, 4);
  if (state.bloom.enabled && bloomIntensity > 0.01) {
    const glowBoost = clamp(bloomIntensity * (1.15 - bloomThreshold * 0.4), 0, 0.35);
    brightness *= 1 + glowBoost * 0.14;
    contrast *= 1 + glowBoost * 0.08;
    saturate *= 1 + glowBoost * 0.06;
  }

  const rayIntensity = clamp(toFiniteNumber(state.sunRays.intensity, 0), 0, 1);
  const sunElev = toFiniteNumber(state.sunElevation, 0);
  if (state.sunRays.enabled && rayIntensity > 0.01 && sunElev > -0.1) {
    const rayBoost = clamp(rayIntensity * Math.max(0, sunElev + 0.1), 0, 0.4);
    brightness *= 1 + rayBoost * 0.10;
  }

  if (state.colorGrading?.enabled && state.colorGrading.tonemapperPreset === 'Retro') {
    contrast *= 1.08;
    saturate *= 1.06;
  }

  const blurSize = clamp(toFiniteNumber(state.blur?.size, 0), 0, 56);
  if (state.blur?.enabled && blurSize > 0.05) {
    // Map Roblox BlurEffect.Size [0..56] into subtle viewport CSS blur radius [0..14px].
    blurPx += blurSize * 0.25;
  }

  if (Math.abs(brightness - 1) > 0.005) {
    filters.push(`brightness(${brightness.toFixed(3)})`);
  }
  if (Math.abs(contrast - 1) > 0.005) {
    filters.push(`contrast(${contrast.toFixed(3)})`);
  }
  if (Math.abs(saturate - 1) > 0.005) {
    filters.push(`saturate(${saturate.toFixed(3)})`);
  }
  if (sepia > 0.005) {
    filters.push(`sepia(${sepia.toFixed(3)})`);
  }
  if (Math.abs(hueRotate) > 0.5) {
    filters.push(`hue-rotate(${hueRotate.toFixed(1)}deg)`);
  }
  if (blurPx > 0.05) {
    filters.push(`blur(${blurPx.toFixed(2)}px)`);
  }
  return filters.length > 0 ? filters.join(' ') : 'none';
}

function findPreferredEffectNode(
  list: readonly StudioLightingInstanceLike[],
  className: string,
  predicate: (it: StudioLightingInstanceLike) => boolean,
): StudioLightingInstanceLike | undefined {
  let firstMatch: StudioLightingInstanceLike | undefined;
  for (const it of list) {
    if (it.className !== className || !predicate(it)) continue;
    if (!firstMatch) firstMatch = it;
    if (toBool(readProp(it, 'enabled', 'Enabled'), true)) {
      return it;
    }
  }
  return firstMatch;
}

export function resolveStudioLightingFx(
  instances?: readonly StudioLightingInstanceLike[],
  overrides?: StudioLightingOverrides,
): ResolvedLightingFxState {
  const list = flattenInstanceTree(instances);
  const lightingNode = list.find((it) => it.className === 'Lighting');
  const terrainNode = list.find((it) => it.className === 'Terrain');
  const cameraNode = list.find((it) => it.className === 'Camera');
  const lightingId = lightingNode?.id;
  const terrainId = terrainNode?.id;
  const cameraId = cameraNode?.id;

  const isLightingChild = (it: StudioLightingInstanceLike) =>
    lightingId === undefined ? true : it.parentId === lightingId || it.parentId === undefined;
  const isPostEffectParent = (it: StudioLightingInstanceLike) =>
    isLightingChild(it) || (cameraId !== undefined && it.parentId === cameraId);
  const isCloudsParent = (it: StudioLightingInstanceLike) =>
    (terrainId !== undefined && it.parentId === terrainId) || isLightingChild(it);

  const atmoNode = list.find((it) => it.className === 'Atmosphere' && isLightingChild(it));
  const skyNode = list.find((it) => it.className === 'Sky' && isLightingChild(it));
  // In Roblox, Clouds lives under Workspace.Terrain (with Lighting fallback for legacy scenes).
  const cloudsNode =
    list.find((it) => it.className === 'Clouds' && terrainId !== undefined && it.parentId === terrainId) ??
    list.find((it) => it.className === 'Clouds' && isCloudsParent(it));
  const bloomNodes = list.filter((it) => it.className === 'BloomEffect' && isPostEffectParent(it));
  const blurNodes = list.filter((it) => it.className === 'BlurEffect' && isPostEffectParent(it));
  const ccNodes = list.filter((it) => it.className === 'ColorCorrectionEffect' && isPostEffectParent(it));
  const cgNode = findPreferredEffectNode(list, 'ColorGradingEffect', isPostEffectParent);
  const dofNode = findPreferredEffectNode(list, 'DepthOfFieldEffect', isPostEffectParent);
  const raysNodes = list.filter((it) => it.className === 'SunRaysEffect' && isPostEffectParent(it));

  const darkTheme = Boolean(overrides?.darkTheme);

  const technology = parseLightingTechnology(
    overrides?.lighting?.technology ?? readProp(lightingNode, 'technology', 'Technology'),
    API_DEFAULT_LIGHTING.technology,
  );
  const lightingStyle = parseLightingStyle(
    overrides?.lighting?.lightingStyle ?? readProp(lightingNode, 'lightingStyle', 'LightingStyle'),
    API_DEFAULT_LIGHTING.lightingStyle,
  );

  // ClockTime takes precedence if explicitly provided; otherwise derive from TimeOfDay or MinutesAfterMidnight.
  const rawOverrideClock = overrides?.lighting?.clockTime;
  const rawOverrideTod = overrides?.lighting?.timeOfDay;
  const rawNodeClock = readProp(lightingNode, 'clockTime', 'ClockTime');
  const rawNodeTod = readProp(lightingNode, 'timeOfDay', 'TimeOfDay');
  const rawNodeMinutes = readProp(lightingNode, 'minutesAfterMidnight', 'MinutesAfterMidnight');

  let resolvedClockTime: number;
  const parsedNodeClock = toFiniteNumber(rawNodeClock, Number.NaN);
  const parsedNodeMinutes = toFiniteNumber(rawNodeMinutes, Number.NaN);
  if (rawOverrideClock !== undefined && Number.isFinite(rawOverrideClock)) {
    resolvedClockTime = normalizeClockTime(rawOverrideClock);
  } else if (rawOverrideTod !== undefined && parseTimeOfDay(rawOverrideTod) !== null) {
    resolvedClockTime = parseTimeOfDay(rawOverrideTod)!;
  } else if (Number.isFinite(parsedNodeClock)) {
    resolvedClockTime = normalizeClockTime(parsedNodeClock);
  } else if (rawNodeTod !== undefined && parseTimeOfDay(rawNodeTod) !== null) {
    resolvedClockTime = parseTimeOfDay(rawNodeTod)!;
  } else if (Number.isFinite(parsedNodeMinutes)) {
    resolvedClockTime = minutesToClockTime(parsedNodeMinutes);
  } else {
    resolvedClockTime = API_DEFAULT_LIGHTING.clockTime;
  }

  const rawGeoLat =
    overrides?.lighting?.geographicLatitude ??
    readProp(lightingNode, 'geographicLatitude', 'GeographicLatitude');
  const parsedGeoLat = toFiniteNumber(rawGeoLat, API_DEFAULT_LIGHTING.geographicLatitude);
  const geographicLatitude =
    parsedGeoLat >= 0 && parsedGeoLat < 360
      ? (parsedGeoLat === 0 ? 0 : parsedGeoLat)
      : ((parsedGeoLat % 360) + 360) % 360;

  const lighting: LightingProps = {
    technology,
    lightingStyle,
    prioritizeLightingQuality: toBool(
      overrides?.lighting?.prioritizeLightingQuality ??
        readProp(lightingNode, 'prioritizeLightingQuality', 'PrioritizeLightingQuality'),
      API_DEFAULT_LIGHTING.prioritizeLightingQuality,
    ),
    clockTime: resolvedClockTime,
    timeOfDay: formatTimeOfDay(resolvedClockTime),
    geographicLatitude,
    brightness: clamp(
      toFiniteNumber(
        overrides?.lighting?.brightness ?? readProp(lightingNode, 'brightness', 'Brightness'),
        API_DEFAULT_LIGHTING.brightness,
      ),
      0,
      10,
    ),
    ambient: parseColor3Value(
      overrides?.lighting?.ambient ?? readProp(lightingNode, 'ambient', 'Ambient'),
      API_DEFAULT_LIGHTING.ambient,
    ),
    outdoorAmbient: parseColor3Value(
      overrides?.lighting?.outdoorAmbient ?? readProp(lightingNode, 'outdoorAmbient', 'OutdoorAmbient'),
      API_DEFAULT_LIGHTING.outdoorAmbient,
    ),
    colorShiftTop: parseColor3Value(
      overrides?.lighting?.colorShiftTop ?? readProp(lightingNode, 'colorShiftTop', 'ColorShift_Top'),
      API_DEFAULT_LIGHTING.colorShiftTop,
    ),
    colorShiftBottom: parseColor3Value(
      overrides?.lighting?.colorShiftBottom ?? readProp(lightingNode, 'colorShiftBottom', 'ColorShift_Bottom'),
      API_DEFAULT_LIGHTING.colorShiftBottom,
    ),
    ambientOcclusionIntensity: clamp(
      toFiniteNumber(
        overrides?.lighting?.ambientOcclusionIntensity ??
          readProp(lightingNode, 'ambientOcclusionIntensity', 'AmbientOcclusionIntensity'),
        API_DEFAULT_LIGHTING.ambientOcclusionIntensity,
      ),
      0,
      1,
    ),
    environmentDiffuseScale: clamp(
      toFiniteNumber(
        overrides?.lighting?.environmentDiffuseScale ??
          readProp(lightingNode, 'environmentDiffuseScale', 'EnvironmentDiffuseScale'),
        0.45,
      ),
      0,
      1,
    ),
    environmentSpecularScale: clamp(
      toFiniteNumber(
        overrides?.lighting?.environmentSpecularScale ??
          readProp(lightingNode, 'environmentSpecularScale', 'EnvironmentSpecularScale'),
        0.55,
      ),
      0,
      1,
    ),
    exposureCompensation: clamp(
      toFiniteNumber(
        overrides?.lighting?.exposureCompensation ??
          readProp(lightingNode, 'exposureCompensation', 'ExposureCompensation'),
        0,
      ),
      -3,
      3,
    ),
    fogColor: parseColor3Value(
      overrides?.lighting?.fogColor ?? readProp(lightingNode, 'fogColor', 'FogColor'),
      API_DEFAULT_LIGHTING.fogColor,
    ),
    fogStart: Math.max(
      0,
      toFiniteNumber(
        overrides?.lighting?.fogStart ?? readProp(lightingNode, 'fogStart', 'FogStart'),
        API_DEFAULT_LIGHTING.fogStart,
      ),
    ),
    fogEnd: Math.max(
      0,
      toFiniteNumber(
        overrides?.lighting?.fogEnd ?? readProp(lightingNode, 'fogEnd', 'FogEnd'),
        API_DEFAULT_LIGHTING.fogEnd,
      ),
    ),
    globalShadows: toBool(
      overrides?.lighting?.globalShadows ?? readProp(lightingNode, 'globalShadows', 'GlobalShadows'),
      API_DEFAULT_LIGHTING.globalShadows,
    ),
    outlines: toBool(
      overrides?.lighting?.outlines ?? readProp(lightingNode, 'outlines', 'Outlines'),
      API_DEFAULT_LIGHTING.outlines,
    ),
    shadowSoftness: clamp(
      toFiniteNumber(
        overrides?.lighting?.shadowSoftness ?? readProp(lightingNode, 'shadowSoftness', 'ShadowSoftness'),
        API_DEFAULT_LIGHTING.shadowSoftness,
      ),
      0,
      1,
    ),
    shadowColor: parseColor3Value(
      overrides?.lighting?.shadowColor ?? readProp(lightingNode, 'shadowColor', 'ShadowColor'),
      API_DEFAULT_LIGHTING.shadowColor,
    ),
  };

  const atmoBase = atmoNode ? API_DEFAULT_ATMOSPHERE : MODERN_SUBTLE_ATMOSPHERE;
  const overrideAtmoDensity =
    overrides?.atmosphere && overrides.atmosphere !== null && overrides.atmosphere.density !== undefined
      ? clamp(toFiniteNumber(overrides.atmosphere.density, atmoBase.density), 0, 1)
      : undefined;
  const atmosphere: AtmosphereProps = overrides?.atmosphere === null
    ? {
        ...atmoBase,
        color: [atmoBase.color[0], atmoBase.color[1], atmoBase.color[2]],
        decay: [atmoBase.decay[0], atmoBase.decay[1], atmoBase.decay[2]],
        enabled: false,
        density: 0,
      }
    : {
        enabled: toBool(
          overrides?.atmosphere?.enabled ??
            readProp(atmoNode, 'enabled', 'Enabled') ??
            (overrideAtmoDensity !== undefined && overrideAtmoDensity > 1e-4 ? true : undefined),
          atmoBase.enabled,
        ),
        density: clamp(
          toFiniteNumber(overrides?.atmosphere?.density ?? readProp(atmoNode, 'density', 'Density'), atmoBase.density),
          0,
          1,
        ),
        offset: clamp(
          toFiniteNumber(overrides?.atmosphere?.offset ?? readProp(atmoNode, 'offset', 'Offset'), atmoBase.offset),
          0,
          1,
        ),
        color: parseColor3Value(overrides?.atmosphere?.color ?? readProp(atmoNode, 'color', 'Color'), atmoBase.color),
        decay: parseColor3Value(overrides?.atmosphere?.decay ?? readProp(atmoNode, 'decay', 'Decay'), atmoBase.decay),
        glare: clamp(
          toFiniteNumber(overrides?.atmosphere?.glare ?? readProp(atmoNode, 'glare', 'Glare'), atmoBase.glare),
          0,
          10,
        ),
        haze: clamp(
          toFiniteNumber(overrides?.atmosphere?.haze ?? readProp(atmoNode, 'haze', 'Haze'), atmoBase.haze),
          0,
          10,
        ),
        height: clamp(
          toFiniteNumber(overrides?.atmosphere?.height ?? readProp(atmoNode, 'height', 'Height'), atmoBase.height),
          0,
          3,
        ),
        startDistance: clamp(
          toFiniteNumber(
            overrides?.atmosphere?.startDistance ?? readProp(atmoNode, 'startDistance', 'StartDistance'),
            atmoBase.startDistance,
          ),
          0,
          10000,
        ),
      };

  const sky: SkyProps = overrides?.sky === null
    ? {
        ...API_DEFAULT_SKY,
        skyboxOrientation: [
          API_DEFAULT_SKY.skyboxOrientation[0],
          API_DEFAULT_SKY.skyboxOrientation[1],
          API_DEFAULT_SKY.skyboxOrientation[2],
        ],
        celestialBodiesShown: false,
      }
    : {
        celestialBodiesShown: toBool(
          overrides?.sky?.celestialBodiesShown ?? readProp(skyNode, 'celestialBodiesShown', 'CelestialBodiesShown'),
          API_DEFAULT_SKY.celestialBodiesShown,
        ),
        moonAngularSize: clamp(
          toFiniteNumber(
            overrides?.sky?.moonAngularSize ?? readProp(skyNode, 'moonAngularSize', 'MoonAngularSize'),
            API_DEFAULT_SKY.moonAngularSize,
          ),
          0,
          60,
        ),
        moonTextureId: normalizeSkyAssetId(
          overrides?.sky?.moonTextureId ?? readProp(skyNode, 'moonTextureId', 'MoonTextureId'),
          API_DEFAULT_SKY.moonTextureId,
        ),
        skyboxBk: normalizeSkyAssetId(
          overrides?.sky?.skyboxBk ?? readProp(skyNode, 'skyboxBk', 'SkyboxBk'),
          API_DEFAULT_SKY.skyboxBk,
        ),
        skyboxDn: normalizeSkyAssetId(
          overrides?.sky?.skyboxDn ?? readProp(skyNode, 'skyboxDn', 'SkyboxDn'),
          API_DEFAULT_SKY.skyboxDn,
        ),
        skyboxFt: normalizeSkyAssetId(
          overrides?.sky?.skyboxFt ?? readProp(skyNode, 'skyboxFt', 'SkyboxFt'),
          API_DEFAULT_SKY.skyboxFt,
        ),
        skyboxLf: normalizeSkyAssetId(
          overrides?.sky?.skyboxLf ?? readProp(skyNode, 'skyboxLf', 'SkyboxLf'),
          API_DEFAULT_SKY.skyboxLf,
        ),
        skyboxRt: normalizeSkyAssetId(
          overrides?.sky?.skyboxRt ?? readProp(skyNode, 'skyboxRt', 'SkyboxRt'),
          API_DEFAULT_SKY.skyboxRt,
        ),
        skyboxUp: normalizeSkyAssetId(
          overrides?.sky?.skyboxUp ?? readProp(skyNode, 'skyboxUp', 'SkyboxUp'),
          API_DEFAULT_SKY.skyboxUp,
        ),
        skyboxOrientation: parseVec3Value(
          overrides?.sky?.skyboxOrientation ?? readProp(skyNode, 'skyboxOrientation', 'SkyboxOrientation'),
          API_DEFAULT_SKY.skyboxOrientation,
        ),
        starCount: Math.round(
          clamp(
            toFiniteNumber(overrides?.sky?.starCount ?? readProp(skyNode, 'starCount', 'StarCount'), API_DEFAULT_SKY.starCount),
            0,
            5000,
          ),
        ),
        sunAngularSize: clamp(
          toFiniteNumber(
            overrides?.sky?.sunAngularSize ?? readProp(skyNode, 'sunAngularSize', 'SunAngularSize'),
            API_DEFAULT_SKY.sunAngularSize,
          ),
          0,
          60,
        ),
        sunTextureId: normalizeSkyAssetId(
          overrides?.sky?.sunTextureId ?? readProp(skyNode, 'sunTextureId', 'SunTextureId'),
          API_DEFAULT_SKY.sunTextureId,
        ),
      };

  const cloudsBase = cloudsNode ? API_DEFAULT_CLOUDS : MODERN_DEFAULT_CLOUDS;
  const clouds: CloudsProps = overrides?.clouds === null
    ? {
        ...cloudsBase,
        color: [cloudsBase.color[0], cloudsBase.color[1], cloudsBase.color[2]],
        enabled: false,
      }
    : {
        enabled: toBool(
          overrides?.clouds?.enabled ?? readProp(cloudsNode, 'enabled', 'Enabled'),
          cloudsBase.enabled,
        ),
        cover: clamp(
          toFiniteNumber(overrides?.clouds?.cover ?? readProp(cloudsNode, 'cover', 'Cover'), cloudsBase.cover),
          0,
          1,
        ),
        density: clamp(
          toFiniteNumber(overrides?.clouds?.density ?? readProp(cloudsNode, 'density', 'Density'), cloudsBase.density),
          0,
          1,
        ),
        color: parseColor3Value(overrides?.clouds?.color ?? readProp(cloudsNode, 'color', 'Color'), cloudsBase.color),
      };

  const enabledBloomNodes = bloomNodes.filter((it) => toBool(readProp(it, 'enabled', 'Enabled'), true));
  const firstBloomNode = bloomNodes[0];
  let stackedBloomIntensity = 0;
  let stackedBloomSize = 0;
  let stackedBloomThreshold = 4;
  for (const it of enabledBloomNodes) {
    stackedBloomIntensity += clamp(
      toFiniteNumber(readProp(it, 'intensity', 'Intensity'), API_DEFAULT_BLOOM.intensity),
      0,
      4,
    );
    stackedBloomSize = Math.max(
      stackedBloomSize,
      clamp(toFiniteNumber(readProp(it, 'size', 'Size'), API_DEFAULT_BLOOM.size), 0, 56),
    );
    stackedBloomThreshold = Math.min(
      stackedBloomThreshold,
      clamp(toFiniteNumber(readProp(it, 'threshold', 'Threshold'), API_DEFAULT_BLOOM.threshold), 0.8, 4),
    );
  }
  const bloom: BloomEffectProps = overrides?.bloom === null
    ? { ...API_DEFAULT_BLOOM, enabled: false }
    : {
        enabled: toBool(
          overrides?.bloom?.enabled ?? (enabledBloomNodes.length > 0 ? true : false),
          enabledBloomNodes.length > 0,
        ),
        intensity: clamp(
          toFiniteNumber(
            overrides?.bloom?.intensity ??
              (enabledBloomNodes.length > 0 ? stackedBloomIntensity : readProp(firstBloomNode, 'intensity', 'Intensity')),
            API_DEFAULT_BLOOM.intensity,
          ),
          0,
          4,
        ),
        size: clamp(
          toFiniteNumber(
            overrides?.bloom?.size ??
              (enabledBloomNodes.length > 0 ? stackedBloomSize : readProp(firstBloomNode, 'size', 'Size')),
            API_DEFAULT_BLOOM.size,
          ),
          0,
          56,
        ),
        threshold: clamp(
          toFiniteNumber(
            overrides?.bloom?.threshold ??
              (enabledBloomNodes.length > 0 ? stackedBloomThreshold : readProp(firstBloomNode, 'threshold', 'Threshold')),
            API_DEFAULT_BLOOM.threshold,
          ),
          0.8,
          4,
        ),
      };

  const enabledBlurNodes = blurNodes.filter((it) => toBool(readProp(it, 'enabled', 'Enabled'), true));
  const stackedBlurSize = enabledBlurNodes.reduce(
    (maxSize, it) =>
      Math.max(maxSize, clamp(toFiniteNumber(readProp(it, 'size', 'Size'), API_DEFAULT_BLUR.size), 0, 56)),
    0,
  );
  const firstBlurNode = blurNodes[0];
  const blur: BlurEffectProps = overrides?.blur === null
    ? { ...API_DEFAULT_BLUR, enabled: false }
    : {
        enabled: toBool(
          overrides?.blur?.enabled ?? (enabledBlurNodes.length > 0 ? true : false),
          enabledBlurNodes.length > 0,
        ),
        size: clamp(
          toFiniteNumber(
            overrides?.blur?.size ??
              (enabledBlurNodes.length > 0
                ? stackedBlurSize
                : readProp(firstBlurNode, 'size', 'Size')),
            API_DEFAULT_BLUR.size,
          ),
          0,
          56,
        ),
      };

  const enabledCcNodes = ccNodes.filter((it) => toBool(readProp(it, 'enabled', 'Enabled'), true));
  let stackedCcBrightness = 0;
  let stackedCcContrast = 0;
  let stackedCcSaturation = 0;
  let stackedCcTint: Vec3Tuple = [1, 1, 1];
  let stackedCcLut = 0;
  for (const it of enabledCcNodes) {
    stackedCcBrightness += clamp(
      toFiniteNumber(readProp(it, 'brightness', 'Brightness'), API_DEFAULT_COLOR_CORRECTION.brightness),
      -1,
      1,
    );
    stackedCcContrast += clamp(
      toFiniteNumber(readProp(it, 'contrast', 'Contrast'), API_DEFAULT_COLOR_CORRECTION.contrast),
      -1,
      1,
    );
    stackedCcSaturation += clamp(
      toFiniteNumber(readProp(it, 'saturation', 'Saturation'), API_DEFAULT_COLOR_CORRECTION.saturation),
      -1,
      1,
    );
    const tint = parseColor3Value(readProp(it, 'tintColor', 'TintColor'), API_DEFAULT_COLOR_CORRECTION.tintColor);
    stackedCcTint = [
      clamp(stackedCcTint[0] * tint[0], 0, 1),
      clamp(stackedCcTint[1] * tint[1], 0, 1),
      clamp(stackedCcTint[2] * tint[2], 0, 1),
    ];
    stackedCcLut = Math.max(
      stackedCcLut,
      clamp(
        toFiniteNumber(readProp(it, 'colorLutIntensity', 'ColorLutIntensity'), API_DEFAULT_COLOR_CORRECTION.colorLutIntensity),
        0,
        1,
      ),
    );
  }
  const firstCcNode = ccNodes[0];
  const colorCorrection: ColorCorrectionEffectProps = overrides?.colorCorrection === null
    ? {
        ...API_DEFAULT_COLOR_CORRECTION,
        tintColor: [
          API_DEFAULT_COLOR_CORRECTION.tintColor[0],
          API_DEFAULT_COLOR_CORRECTION.tintColor[1],
          API_DEFAULT_COLOR_CORRECTION.tintColor[2],
        ],
        enabled: false,
      }
    : {
        enabled: toBool(
          overrides?.colorCorrection?.enabled ?? (enabledCcNodes.length > 0 ? true : false),
          enabledCcNodes.length > 0,
        ),
        brightness: clamp(
          toFiniteNumber(
            overrides?.colorCorrection?.brightness ??
              (enabledCcNodes.length > 0 ? stackedCcBrightness : readProp(firstCcNode, 'brightness', 'Brightness')),
            API_DEFAULT_COLOR_CORRECTION.brightness,
          ),
          -1,
          1,
        ),
        contrast: clamp(
          toFiniteNumber(
            overrides?.colorCorrection?.contrast ??
              (enabledCcNodes.length > 0 ? stackedCcContrast : readProp(firstCcNode, 'contrast', 'Contrast')),
            API_DEFAULT_COLOR_CORRECTION.contrast,
          ),
          -1,
          1,
        ),
        saturation: clamp(
          toFiniteNumber(
            overrides?.colorCorrection?.saturation ??
              (enabledCcNodes.length > 0 ? stackedCcSaturation : readProp(firstCcNode, 'saturation', 'Saturation')),
            API_DEFAULT_COLOR_CORRECTION.saturation,
          ),
          -1,
          1,
        ),
        tintColor: parseColor3Value(
          overrides?.colorCorrection?.tintColor ??
            (enabledCcNodes.length > 0 ? stackedCcTint : readProp(firstCcNode, 'tintColor', 'TintColor')),
          API_DEFAULT_COLOR_CORRECTION.tintColor,
        ),
        colorLutIntensity: clamp(
          toFiniteNumber(
            overrides?.colorCorrection?.colorLutIntensity ??
              (enabledCcNodes.length > 0
                ? stackedCcLut
                : readProp(firstCcNode, 'colorLutIntensity', 'ColorLutIntensity')),
            API_DEFAULT_COLOR_CORRECTION.colorLutIntensity,
          ),
          0,
          1,
        ),
      };

  const colorGrading: ColorGradingEffectProps = overrides?.colorGrading === null
    ? { ...API_DEFAULT_COLOR_GRADING, enabled: false }
    : {
        enabled: toBool(
          overrides?.colorGrading?.enabled ??
            (cgNode ? readProp(cgNode, 'enabled', 'Enabled') ?? true : API_DEFAULT_COLOR_GRADING.enabled),
          cgNode ? true : API_DEFAULT_COLOR_GRADING.enabled,
        ),
        tonemapperPreset: parseTonemapperPreset(
          overrides?.colorGrading?.tonemapperPreset ??
            readProp(cgNode, 'tonemapperPreset', 'TonemapperPreset'),
          API_DEFAULT_COLOR_GRADING.tonemapperPreset,
        ),
      };

  const depthOfField: DepthOfFieldEffectProps = overrides?.depthOfField === null
    ? { ...API_DEFAULT_DEPTH_OF_FIELD, enabled: false }
    : {
        enabled: toBool(
          overrides?.depthOfField?.enabled ?? (dofNode ? readProp(dofNode, 'enabled', 'Enabled') ?? true : API_DEFAULT_DEPTH_OF_FIELD.enabled),
          dofNode ? true : API_DEFAULT_DEPTH_OF_FIELD.enabled,
        ),
        focusDistance: clamp(
          toFiniteNumber(
            overrides?.depthOfField?.focusDistance ?? readProp(dofNode, 'focusDistance', 'FocusDistance'),
            API_DEFAULT_DEPTH_OF_FIELD.focusDistance,
          ),
          0,
          200,
        ),
        inFocusRadius: clamp(
          toFiniteNumber(
            overrides?.depthOfField?.inFocusRadius ?? readProp(dofNode, 'inFocusRadius', 'InFocusRadius'),
            API_DEFAULT_DEPTH_OF_FIELD.inFocusRadius,
          ),
          0,
          50,
        ),
        nearIntensity: clamp(
          toFiniteNumber(
            overrides?.depthOfField?.nearIntensity ?? readProp(dofNode, 'nearIntensity', 'NearIntensity'),
            API_DEFAULT_DEPTH_OF_FIELD.nearIntensity,
          ),
          0,
          1,
        ),
        farIntensity: clamp(
          toFiniteNumber(
            overrides?.depthOfField?.farIntensity ?? readProp(dofNode, 'farIntensity', 'FarIntensity'),
            API_DEFAULT_DEPTH_OF_FIELD.farIntensity,
          ),
          0,
          1,
        ),
      };

  const enabledRaysNodes = raysNodes.filter((it) => toBool(readProp(it, 'enabled', 'Enabled'), true));
  const firstRaysNode = raysNodes[0];
  let stackedRaysIntensity = 0;
  let stackedRaysSpread = 0;
  for (const it of enabledRaysNodes) {
    stackedRaysIntensity = Math.max(
      stackedRaysIntensity,
      clamp(toFiniteNumber(readProp(it, 'intensity', 'Intensity'), API_DEFAULT_SUN_RAYS.intensity), 0, 1),
    );
    stackedRaysSpread = Math.max(
      stackedRaysSpread,
      clamp(toFiniteNumber(readProp(it, 'spread', 'Spread'), API_DEFAULT_SUN_RAYS.spread), 0, 1),
    );
  }
  const sunRays: SunRaysEffectProps = overrides?.sunRays === null
    ? { ...API_DEFAULT_SUN_RAYS, enabled: false }
    : {
        enabled: toBool(
          overrides?.sunRays?.enabled ?? (enabledRaysNodes.length > 0 ? true : false),
          enabledRaysNodes.length > 0,
        ),
        intensity: clamp(
          toFiniteNumber(
            overrides?.sunRays?.intensity ??
              (enabledRaysNodes.length > 0 ? stackedRaysIntensity : readProp(firstRaysNode, 'intensity', 'Intensity')),
            API_DEFAULT_SUN_RAYS.intensity,
          ),
          0,
          1,
        ),
        spread: clamp(
          toFiniteNumber(
            overrides?.sunRays?.spread ??
              (enabledRaysNodes.length > 0 ? stackedRaysSpread : readProp(firstRaysNode, 'spread', 'Spread')),
            API_DEFAULT_SUN_RAYS.spread,
          ),
          0,
          1,
        ),
      };

  const sunDirection = computeSunDirection(lighting.clockTime, lighting.geographicLatitude);
  const moonDirection = computeMoonDirection(lighting.clockTime, lighting.geographicLatitude);
  const moonPhase = computeMoonPhase(lighting.clockTime, lighting.geographicLatitude);
  const sunElevation = sunDirection[1];
  const dayFactor = clamp((sunElevation + 0.15) / 0.55, 0, 1);
  // Dark UI theme only styles Studio chrome; never darken the 3D scene.
  const sunColor = computeSunColor(sunElevation);

  // Only ShadowMap, Future, and Unified technologies support PBR environment IBL scales.
  const supportsIbl =
    lighting.technology === 'Unified' ||
    lighting.technology === 'Future' ||
    lighting.technology === 'ShadowMap';
  const effectiveDiffuseScale = supportsIbl ? lighting.environmentDiffuseScale : 0;
  const effectiveSpecularScale = supportsIbl ? lighting.environmentSpecularScale : 0;

  // Unified Lighting blends Ambient + OutdoorAmbient with EnvironmentDiffuseScale,
  // plus Roblox ColorShift_Top (sky bounce), ColorShift_Bottom (ground bounce),
  // and soft/unshadowed ambient lift when LightingStyle == 'Soft' or GlobalShadows == false.
  const ambMix = lerp3(lighting.ambient, lighting.outdoorAmbient, 0.5 + effectiveDiffuseScale * 0.35);
  const shiftBot = lighting.colorShiftBottom;
  const shiftTop = lighting.colorShiftTop;
  const softLift = (lighting.lightingStyle === 'Soft' ? 0.05 : 0) + (lighting.globalShadows ? 0 : 0.04);
  const ambientGround: Vec3Tuple = [
    clamp((ambMix[0] * 0.72 + 0.06 + softLift + shiftBot[0] * 0.28) * lerp(0.55, 1.0, dayFactor), 0.05, 1.0),
    clamp((ambMix[1] * 0.74 + 0.07 + softLift + shiftBot[1] * 0.28) * lerp(0.58, 1.0, dayFactor), 0.06, 1.0),
    clamp((ambMix[2] * 0.78 + 0.09 + softLift + shiftBot[2] * 0.28) * lerp(0.68, 1.0, dayFactor), 0.08, 1.0),
  ];
  const ambientSky: Vec3Tuple = [
    clamp((lerp(ambientGround[0], atmosphere.color[0] * 0.85, 0.38) + shiftTop[0] * 0.32) * lerp(0.62, 1.05, dayFactor), 0.08, 1.0),
    clamp((lerp(ambientGround[1], atmosphere.color[1] * 0.88, 0.42) + shiftTop[1] * 0.32) * lerp(0.66, 1.06, dayFactor), 0.10, 1.0),
    clamp((lerp(ambientGround[2], atmosphere.color[2] * 0.94, 0.46) + shiftTop[2] * 0.32) * lerp(0.76, 1.08, dayFactor), 0.14, 1.0),
  ];

  const fog = computeAtmosphereFog(atmosphere, 420);
  const legacyFog = computeLegacyFog(lighting, atmosphere, 420);
  const postFxFilter = buildPostFxFilter({
    lighting,
    bloom,
    blur,
    colorCorrection,
    colorGrading,
    depthOfField,
    sunRays,
    sunElevation,
  });

  const uniforms: LightingUniformValues = {
    uSunDir: sunDirection,
    uMoonDir: moonDirection,
    uSunColor: sunColor,
    uAmbientSky: ambientSky,
    uAmbientGround: ambientGround,
    uDiffuseScale: effectiveDiffuseScale,
    uSpecularScale: effectiveSpecularScale,
    uExposure: Math.pow(2, lighting.exposureCompensation * 0.35),
    uBrightness: clamp(lighting.brightness, 0, 10),
    uLightingSoft: lighting.lightingStyle === 'Soft' ? 1 : 0,
    uPrioritizeQuality: lighting.prioritizeLightingQuality ? 1 : 0,
    uAmbientOcclusion: lighting.ambientOcclusionIntensity,
    uGlobalShadows: lighting.globalShadows ? 1 : 0,
    uShadowSoftness: lighting.shadowSoftness,
    uShadowColor: lighting.shadowColor,
    uLegacyFogActive: legacyFog.active ? 1 : 0,
    uFogStart: legacyFog.start,
    uFogEnd: legacyFog.end,
    uFogColor: legacyFog.color,
    uAtmoEnabled: atmosphere.enabled && atmosphere.density > 1e-4 ? 1 : 0,
    uAtmoDensity: atmosphere.density,
    uAtmoOffset: atmosphere.offset,
    uAtmoColor: atmosphere.color,
    uAtmoDecay: atmosphere.decay,
    uAtmoGlare: atmosphere.glare,
    uAtmoHaze: atmosphere.haze,
    uAtmoHeight: atmosphere.height,
    uAtmoStartDist: atmosphere.startDistance,
    uCloudsEnabled: clouds.enabled ? 1 : 0,
    uCloudsCover: clouds.cover,
    uCloudsDensity: clouds.density,
    uCloudsColor: clouds.color,
    uSkyCelestialShown: sky.celestialBodiesShown ? 1 : 0,
    uSunAngularSize: sky.sunAngularSize,
    uMoonAngularSize: sky.moonAngularSize,
    uStarCount: sky.starCount,
    uSkyboxOrientationRad: [
      sky.skyboxOrientation[0] * (Math.PI / 180),
      sky.skyboxOrientation[1] * (Math.PI / 180),
      sky.skyboxOrientation[2] * (Math.PI / 180),
    ],
    uSunRaysIntensity: sunRays.enabled ? sunRays.intensity : 0,
    uSunRaysSpread: sunRays.spread,
    uBloomEnabled: bloom.enabled ? 1 : 0,
    uBloomIntensity: bloom.enabled ? bloom.intensity : 0,
    uBloomSize: bloom.size,
    uBloomThreshold: bloom.threshold,
    uCcEnabled: colorCorrection.enabled ? 1 : 0,
    uCcBrightness: colorCorrection.enabled ? colorCorrection.brightness : 0,
    uCcContrast: colorCorrection.enabled ? colorCorrection.contrast : 0,
    uCcSaturation: colorCorrection.enabled ? colorCorrection.saturation : 0,
    uCcTintColor: colorCorrection.enabled
      ? [colorCorrection.tintColor[0], colorCorrection.tintColor[1], colorCorrection.tintColor[2]]
      : [1, 1, 1],
    uCcLutIntensity: colorCorrection.enabled ? colorCorrection.colorLutIntensity : 0,
    uTonemapperRetro: colorGrading.enabled && colorGrading.tonemapperPreset === 'Retro' ? 1 : 0,
    uBlurSize: blur.enabled ? blur.size : 0,
    uDofEnabled: depthOfField.enabled ? 1 : 0,
    uDofFocusDistance: depthOfField.focusDistance,
    uDofInFocusRadius: depthOfField.inFocusRadius,
    uDofNearIntensity: depthOfField.nearIntensity,
    uDofFarIntensity: depthOfField.farIntensity,
    uDayFactor: dayFactor,
  };

  return {
    unifiedLighting: lighting.technology === 'Unified',
    darkTheme,
    lighting,
    atmosphere,
    sky,
    clouds,
    bloom,
    blur,
    colorCorrection,
    colorGrading,
    depthOfField,
    sunRays,
    sunDirection,
    moonDirection,
    moonPhase,
    sunElevation,
    dayFactor,
    sunColor,
    ambientSky,
    ambientGround,
    fog,
    legacyFog,
    postFxFilter,
    uniforms,
  };
}

export function evaluateAtmosphereSensor(
  atmosphere: Pick<AtmosphereProps, 'enabled' | 'density' | 'height'>,
  altitudeStuds = 0,
  globalWind: Vec3Tuple = [0, 0, 0],
  partVelocity: Vec3Tuple = [0, 0, 0],
): AtmosphereSensorSample {
  const safeAlt = Number.isFinite(altitudeStuds) ? Math.max(0, altitudeStuds) : 0;
  const baseDensity = atmosphere.enabled
    ? clamp(toFiniteNumber(atmosphere.density, 0), 0, 1)
    : 0;
  // Scale air density smoothly with altitude and Atmosphere.Height (0..3).
  const scaleHeight = 1200 * (1 + clamp(toFiniteNumber(atmosphere.height, 0), 0, 3) * 0.5);
  const airDensity = baseDensity * Math.exp(-safeAlt / scaleHeight);
  return {
    airDensity,
    relativeWindVelocity: [
      toFiniteNumber(globalWind[0], 0) - toFiniteNumber(partVelocity[0], 0),
      toFiniteNumber(globalWind[1], 0) - toFiniteNumber(partVelocity[1], 0),
      toFiniteNumber(globalWind[2], 0) - toFiniteNumber(partVelocity[2], 0),
    ],
  };
}

const INT_UNIFORM_KEYS = new Set<keyof LightingUniformValues>([
  'uLightingSoft',
  'uPrioritizeQuality',
  'uGlobalShadows',
  'uLegacyFogActive',
  'uAtmoEnabled',
  'uCloudsEnabled',
  'uSkyCelestialShown',
  'uStarCount',
  'uBloomEnabled',
  'uCcEnabled',
  'uTonemapperRetro',
  'uDofEnabled',
]);

export function applyLightingUniformsToWebGL(
  gl: WebGLUniformTargetLike,
  locations: LightingUniformLocationMap,
  uniforms: LightingUniformValues,
): number {
  let uploaded = 0;
  for (const key of Object.keys(locations) as (keyof LightingUniformValues)[]) {
    const loc = locations[key];
    if (loc === null || loc === undefined) continue;
    const val = uniforms[key];
    if (Array.isArray(val)) {
      gl.uniform3f(loc, val[0], val[1], val[2]);
      uploaded++;
    } else if (typeof val === 'number' && Number.isFinite(val)) {
      if (INT_UNIFORM_KEYS.has(key)) {
        gl.uniform1i(loc, Math.trunc(val));
      } else {
        gl.uniform1f(loc, val);
      }
      uploaded++;
    }
  }
  return uploaded;
}

export function buildAtmosphereUniformSnippet(): string {
  return `
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform int uAtmoEnabled;
uniform float uAtmoDensity;
uniform float uAtmoOffset;
uniform vec3 uAtmoColor;
uniform vec3 uAtmoDecay;
uniform float uAtmoGlare;
uniform float uAtmoHaze;
uniform float uAtmoHeight;
uniform float uAtmoStartDist;

vec3 hwApplyAtmosphereFog(vec3 baseCol, float dist, vec3 viewDir) {
  if (uAtmoEnabled == 0 || uAtmoDensity <= 0.0005) return baseCol;
  float d = max(0.0, dist - max(0.0, uAtmoStartDist));
  float k = clamp(uAtmoDensity, 0.0, 1.0) * 0.0024 * (1.0 + clamp(uAtmoHaze, 0.0, 10.0) * 0.14);
  float fogAmt = clamp(1.0 - exp(-d * k), 0.0, 0.88);
  vec3 vNorm = length(viewDir) > 1e-5 ? normalize(viewDir) : vec3(0.0, 0.0, -1.0);
  vec3 sNorm = length(uSunDir) > 1e-5 ? normalize(uSunDir) : vec3(0.45, 0.8, 0.4);
  float mu = max(dot(vNorm, sNorm), 0.0);
  float mie = pow(mu, 6.0) * (0.15 + clamp(uAtmoGlare, 0.0, 10.0) * 0.25);
  float heightScale = 0.65 - clamp(uAtmoOffset, 0.0, 1.0) * 0.35 + clamp(uAtmoHeight, 0.0, 3.0) * 0.12;
  float heightFade = clamp(1.0 - abs(vNorm.y) * heightScale, 0.0, 1.0);
  vec3 scatterCol = mix(uAtmoDecay, uAtmoColor, clamp(0.45 + heightFade * 0.55, 0.0, 1.0));
  scatterCol += uSunColor * mie * heightFade;
  return mix(baseCol, scatterCol, fogAmt * (0.55 + 0.45 * heightFade));
}`;
}

export function buildLegacyFogUniformSnippet(): string {
  return `
uniform int uLegacyFogActive;
uniform float uFogStart;
uniform float uFogEnd;
uniform vec3 uFogColor;

vec3 hwApplyLegacyFog(vec3 baseCol, float dist) {
  if (uLegacyFogActive == 0) return baseCol;
  float startD = max(0.0, uFogStart);
  float endD = max(startD, uFogEnd);
  float span = endD - startD;
  float f = span <= 1e-4 ? (dist >= startD ? 1.0 : 0.0) : clamp((dist - startD) / span, 0.0, 1.0);
  return mix(baseCol, uFogColor, f);
}`;
}

export function buildPostFxUniformSnippet(): string {
  return `
uniform int uCcEnabled;
uniform float uCcBrightness;
uniform float uCcContrast;
uniform float uCcSaturation;
uniform vec3 uCcTintColor;
uniform int uTonemapperRetro;

vec3 hwApplyTonemap(vec3 hdr) {
  vec3 x = max(hdr, vec3(0.0));
  if (uTonemapperRetro == 1) {
    // Retro Roblox curve: punchy Reinhard with slight contrast lift.
    vec3 r = x / (1.0 + x);
    return clamp((r - 0.5) * 1.08 + 0.5, 0.0, 1.0);
  }
  // Studio Default ACES Filmic approximation.
  const float a = 2.51;
  const float b = 0.03;
  const float c = 2.43;
  const float d = 0.59;
  const float e = 0.14;
  return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

vec3 hwApplyColorCorrection(vec3 col) {
  if (uCcEnabled == 0) return col;
  vec3 c = col + vec3(clamp(uCcBrightness, -1.0, 1.0));
  c = (c - 0.5) * (1.0 + clamp(uCcContrast, -1.0, 1.0)) + 0.5;
  float luma = dot(c, vec3(0.2126, 0.7152, 0.0722));
  c = mix(vec3(luma), c, 1.0 + clamp(uCcSaturation, -1.0, 1.0));
  c *= clamp(uCcTintColor, vec3(0.0), vec3(1.0));
  return clamp(c, 0.0, 1.0);
}`;
}

export function buildDepthOfFieldUniformSnippet(): string {
  return `
uniform int uDofEnabled;
uniform float uDofFocusDistance;
uniform float uDofInFocusRadius;
uniform float uDofNearIntensity;
uniform float uDofFarIntensity;

float hwComputeDofCoc(float dist) {
  if (uDofEnabled == 0 || dist < 0.0) return 0.0;
  float focus = clamp(uDofFocusDistance, 0.0, 200.0);
  float radius = clamp(uDofInFocusRadius, 0.0, 50.0);
  float nearPlane = max(0.0, focus - radius);
  float farPlane = focus + radius;
  if (dist >= nearPlane && dist <= farPlane) return 0.0;
  if (dist < nearPlane) {
    float nearInt = clamp(uDofNearIntensity, 0.0, 1.0);
    return clamp(((nearPlane - dist) / max(1.0, nearPlane)) * nearInt, 0.0, nearInt);
  }
  float farInt = clamp(uDofFarIntensity, 0.0, 1.0);
  return clamp(((dist - farPlane) / max(10.0, farPlane)) * farInt, 0.0, farInt);
}`;
}

export function computeHemisphereAmbient(
  normal: Vec3Tuple,
  ambientSky: Vec3Tuple,
  ambientGround: Vec3Tuple,
  aoIntensity = 0,
  aoOcclusion = 0,
): Vec3Tuple {
  const n = normalize3(normal);
  const up = clamp(n[1] * 0.5 + 0.5, 0, 1);
  const aoFactor = 1 - clamp(toFiniteNumber(aoIntensity, 0), 0, 1) * clamp(toFiniteNumber(aoOcclusion, 0), 0, 1);
  return [
    clamp(lerp(ambientGround[0], ambientSky[0], up) * aoFactor, 0, 1),
    clamp(lerp(ambientGround[1], ambientSky[1], up) * aoFactor, 0, 1),
    clamp(lerp(ambientGround[2], ambientSky[2], up) * aoFactor, 0, 1),
  ];
}

export function computeShadowTint(
  litFactor: number,
  shadowColor: Vec3Tuple,
): Vec3Tuple {
  const t = clamp(toFiniteNumber(litFactor, 1), 0, 1);
  const sr = clamp(toFiniteNumber(shadowColor[0], 0.7), 0, 1);
  const sg = clamp(toFiniteNumber(shadowColor[1], 0.7), 0, 1);
  const sb = clamp(toFiniteNumber(shadowColor[2], 0.72), 0, 1);
  return [lerp(sr, 1, t), lerp(sg, 1, t), lerp(sb, 1, t)];
}

export function computeSunElevationDeg(
  clockTime = API_DEFAULT_LIGHTING.clockTime,
  geographicLatitude = API_DEFAULT_LIGHTING.geographicLatitude,
): number {
  const sun = computeSunDirection(clockTime, geographicLatitude);
  return Math.asin(clamp(sun[1], -1, 1)) * (180 / Math.PI);
}

export function isDaytime(
  clockTime = API_DEFAULT_LIGHTING.clockTime,
  geographicLatitude = API_DEFAULT_LIGHTING.geographicLatitude,
): boolean {
  return computeSunDirection(clockTime, geographicLatitude)[1] >= 0;
}

export function computeColorTemperatureRgb(kelvin: number): Vec3Tuple {
  const temp = clamp(toFiniteNumber(kelvin, 6500), 1000, 40000) / 100;
  let r: number;
  let g: number;
  let b: number;
  if (temp <= 66) {
    r = 255;
    g = 99.4708025861 * Math.log(temp) - 161.1195681661;
    b = temp <= 19 ? 0 : 138.5177312231 * Math.log(temp - 10) - 305.0447927307;
  } else {
    r = 329.698727446 * Math.pow(temp - 60, -0.1332047592);
    g = 288.1221695283 * Math.pow(temp - 60, -0.0755148492);
    b = 255;
  }
  return [clamp(r / 255, 0, 1), clamp(g / 255, 0, 1), clamp(b / 255, 0, 1)];
}

export function computeSkyGradientColor(
  dir: Vec3Tuple,
  state: Pick<
    ResolvedLightingFxState,
    'dayFactor' | 'sunDirection' | 'sunColor' | 'atmosphere' | 'sunRays' | 'sky' | 'lighting'
  >,
): Vec3Tuple {
  const d = normalize3(dir);
  const h = clamp(d[1] * 0.5 + 0.5, 0, 1);
  const tRaw = clamp((h - 0.42) / (0.95 - 0.42), 0, 1);
  const t = tRaw * tRaw * (3 - 2 * tRaw);
  const top = lerp3([0.09, 0.14, 0.26], [0.36, 0.62, 0.92], state.dayFactor);
  const bot = lerp3([0.24, 0.28, 0.38], [0.84, 0.91, 0.97], state.dayFactor);
  let col = lerp3(bot, top, t);
  const sDir = normalize3(state.sunDirection);
  const mu = Math.max(0, dot3(d, sDir));
  if (state.atmosphere.enabled && state.atmosphere.density > 0.0005) {
    const horizonMask = Math.pow(1 - clamp(Math.abs(d[1]), 0, 1), 3 + clamp(state.atmosphere.haze, 0, 4) * 0.35);
    const mie = Math.pow(mu, 6) * (0.12 + clamp(state.atmosphere.glare, 0, 10) * 0.28);
    const atmoTint = lerp3(
      state.atmosphere.decay,
      state.atmosphere.color,
      clamp(0.5 + d[1] * 0.5 + clamp(state.atmosphere.offset, 0, 1) * 0.3, 0, 1),
    );
    const blendAmt = clamp(state.atmosphere.density * 0.72, 0, 0.78) * horizonMask;
    col = lerp3(col, atmoTint, blendAmt);
    const addMie = mie * 0.85 * state.dayFactor;
    col = [
      col[0] + state.sunColor[0] * addMie,
      col[1] + state.sunColor[1] * addMie,
      col[2] + state.sunColor[2] * addMie,
    ];
  }
  if (state.sky.celestialBodiesShown && state.dayFactor > 0.05) {
    const raySpread = lerp(32, 8, state.sunRays.enabled ? clamp(state.sunRays.spread, 0, 1) : 1);
    const halo = state.sunRays.enabled ? Math.pow(mu, raySpread) * clamp(state.sunRays.intensity, 0, 1) * 0.65 : 0;
    const discRaw = clamp((mu - 0.9985) / (0.9996 - 0.9985), 0, 1);
    const disc = discRaw * discRaw * (3 - 2 * discRaw) * 0.9;
    const sunAdd = (halo + disc) * state.dayFactor;
    col = [
      col[0] + state.sunColor[0] * sunAdd,
      col[1] + state.sunColor[1] * sunAdd,
      col[2] + state.sunColor[2] * sunAdd,
    ];
  }
  const expGain = Math.pow(2, clamp(state.lighting.exposureCompensation, -3, 3) * 0.35);
  const scale = lerp(0.85, 1.15, clamp(expGain * 0.5 + 0.5, 0, 1));
  return [clamp(col[0] * scale, 0, 1), clamp(col[1] * scale, 0, 1), clamp(col[2] * scale, 0, 1)];
}

export function buildSceneLightsUniformSnippet(): string {
  return `
float hwEvalLightFalloff(float dist, float range) {
  float safeRange = clamp(range, 0.0, 120.0);
  if (safeRange <= 1e-4 || dist < 0.0 || dist >= safeRange) return 0.0;
  float ratio = dist / safeRange;
  float win = 1.0 - ratio * ratio;
  return (win * win) / (1.0 + dist * dist * 0.08);
}

float hwEvalPointLight(float dist, float brightness, float range) {
  return clamp(brightness, 0.0, 40.0) * hwEvalLightFalloff(dist, range);
}

float hwEvalSpotLight(vec3 toTargetDir, vec3 lightDir, float dist, float brightness, float range, float angleDeg) {
  float att = hwEvalPointLight(dist, brightness, range);
  if (att <= 1e-5) return 0.0;
  vec3 t = length(toTargetDir) > 1e-5 ? normalize(toTargetDir) : vec3(0.0, 0.0, -1.0);
  vec3 d = length(lightDir) > 1e-5 ? normalize(lightDir) : vec3(0.0, 0.0, -1.0);
  float cosTheta = dot(d, t);
  float halfRad = clamp(angleDeg, 0.0, 180.0) * 0.5 * 0.0174532925;
  float cosOuter = cos(halfRad);
  if (cosTheta <= cosOuter) return 0.0;
  float cosInner = cos(halfRad * 0.72);
  float coneT = clamp((cosTheta - cosOuter) / max(1e-4, cosInner - cosOuter), 0.0, 1.0);
  return att * coneT * coneT * (3.0 - 2.0 * coneT);
}

float hwEvalSurfaceLight(vec3 toTargetDir, vec3 faceDir, float dist, float brightness, float range, float angleDeg) {
  float spot = hwEvalSpotLight(toTargetDir, faceDir, dist, brightness, range, angleDeg);
  if (spot <= 1e-5) return 0.0;
  vec3 t = length(toTargetDir) > 1e-5 ? normalize(toTargetDir) : vec3(0.0, 0.0, -1.0);
  vec3 d = length(faceDir) > 1e-5 ? normalize(faceDir) : vec3(0.0, 0.0, -1.0);
  return spot * max(0.0, dot(d, t));
}`;
}

export function buildHighlightUniformSnippet(): string {
  return `
uniform int uHighlightEnabled;
uniform vec3 uHighlightFillColor;
uniform float uHighlightFillTransparency;
uniform vec3 uHighlightOutlineColor;
uniform float uHighlightOutlineTransparency;

vec3 hwApplyHighlight(vec3 baseCol, float edgeMask) {
  if (uHighlightEnabled == 0) return baseCol;
  float fillAlpha = clamp(1.0 - uHighlightFillTransparency, 0.0, 1.0);
  float outlineAlpha = clamp(1.0 - uHighlightOutlineTransparency, 0.0, 1.0);
  vec3 col = mix(baseCol, uHighlightFillColor, fillAlpha);
  return mix(col, uHighlightOutlineColor, clamp(edgeMask, 0.0, 1.0) * outlineAlpha);
}`;
}

export function buildCloudsUniformSnippet(): string {
  return `
uniform int uCloudsEnabled;
uniform float uCloudsCover;
uniform float uCloudsDensity;
uniform vec3 uCloudsColor;
uniform float uTime;

float hwCloudHash(vec2 p) {
  p = fract(p * vec2(123.34, 456.21));
  p += dot(p, p + 45.32);
  return fract(p.x * p.y);
}

float hwCloudNoise(vec2 p) {
  vec2 i = floor(p);
  vec2 f = fract(p);
  f = f * f * (3.0 - 2.0 * f);
  float a = hwCloudHash(i);
  float b = hwCloudHash(i + vec2(1.0, 0.0));
  float c = hwCloudHash(i + vec2(0.0, 1.0));
  float d = hwCloudHash(i + vec2(1.0, 1.0));
  return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

float hwCloudFbm(vec2 p) {
  float v = 0.0;
  float amp = 0.5;
  mat2 r = mat2(0.80, -0.60, 0.60, 0.80);
  for (int i = 0; i < 4; i++) {
    v += amp * hwCloudNoise(p);
    p = r * p * 2.02 + vec2(11.3, 27.1);
    amp *= 0.5;
  }
  return v;
}

vec4 hwEvalClouds(vec3 dir, vec3 sunDir, vec3 sunColor, float dayFactor) {
  if (uCloudsEnabled == 0 || dir.y <= 0.02 || uCloudsCover <= 0.01) {
    return vec4(0.0);
  }
  vec2 uv = (dir.xz / (dir.y + 0.16)) * 1.15;
  vec2 drift = vec2(uTime * 0.018, uTime * 0.008);
  float n = hwCloudFbm(uv + drift);
  float detail = hwCloudNoise(uv * 2.7 - drift * 1.4);
  float field = mix(n, detail, 0.25);
  float threshold = mix(0.82, 0.18, clamp(uCloudsCover, 0.0, 1.0));
  float alpha = smoothstep(threshold - 0.14, threshold + 0.22, field);
  float horizonFade = smoothstep(0.02, 0.24, dir.y);
  alpha *= horizonFade * clamp(uCloudsDensity, 0.0, 1.0) * 0.88;
  vec3 sNorm = length(sunDir) > 1e-5 ? normalize(sunDir) : vec3(0.45, 0.8, 0.4);
  float mu = max(dot(dir, sNorm), 0.0);
  float silverLining = pow(mu, 8.0) * (1.0 - alpha * 0.45) * 0.55;
  vec3 lit = uCloudsColor * mix(vec3(0.28, 0.34, 0.46), vec3(0.96, 0.97, 0.99), dayFactor);
  lit += sunColor * silverLining * dayFactor;
  return vec4(lit, alpha);
}`;
}
