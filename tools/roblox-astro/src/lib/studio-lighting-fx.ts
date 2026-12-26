// Modern Studio Unified Lighting, Atmosphere, Procedural Clouds, and Post-FX resolver.
// Default property names and values match Roblox-Client-Tracker Full-API-Dump.json (0.751).

export type LightingStyle = 'Realistic' | 'Soft';

export type Vec3Tuple = [number, number, number];

export interface StudioLightingInstanceLike {
  id?: number;
  parentId?: number;
  name?: string;
  className?: string;
  properties?: Record<string, unknown>;
  props?: Record<string, unknown>;
  [key: string]: unknown;
}

export interface LightingProps {
  lightingStyle: LightingStyle;
  prioritizeLightingQuality: boolean;
  clockTime: number;
  geographicLatitude: number;
  brightness: number;
  ambient: Vec3Tuple;
  outdoorAmbient: Vec3Tuple;
  environmentDiffuseScale: number;
  environmentSpecularScale: number;
  exposureCompensation: number;
  fogColor: Vec3Tuple;
  fogStart: number;
  fogEnd: number;
  globalShadows: boolean;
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
  startDistance: number;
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

export interface ColorCorrectionEffectProps {
  enabled: boolean;
  brightness: number;
  contrast: number;
  saturation: number;
  tintColor: Vec3Tuple;
}

export interface SunRaysEffectProps {
  enabled: boolean;
  intensity: number;
  spread: number;
}

export interface StudioLightingOverrides {
  lighting?: Partial<LightingProps>;
  atmosphere?: Partial<AtmosphereProps> | null;
  clouds?: Partial<CloudsProps> | null;
  bloom?: Partial<BloomEffectProps> | null;
  colorCorrection?: Partial<ColorCorrectionEffectProps> | null;
  sunRays?: Partial<SunRaysEffectProps> | null;
  darkTheme?: boolean;
}

export interface AtmosphereFogResult {
  density: number;
  haze: number;
  glare: number;
  offset: number;
  startDistance: number;
  color: Vec3Tuple;
  decay: Vec3Tuple;
  aerialMix: number;
  glareFactor: number;
}

export interface LightingUniformValues {
  uSunDir: Vec3Tuple;
  uSunColor: Vec3Tuple;
  uAmbientSky: Vec3Tuple;
  uAmbientGround: Vec3Tuple;
  uDiffuseScale: number;
  uSpecularScale: number;
  uExposure: number;
  uBrightness: number;
  uLightingSoft: number;
  uAtmoEnabled: number;
  uAtmoDensity: number;
  uAtmoOffset: number;
  uAtmoColor: Vec3Tuple;
  uAtmoDecay: Vec3Tuple;
  uAtmoGlare: number;
  uAtmoHaze: number;
  uAtmoStartDist: number;
  uCloudsEnabled: number;
  uCloudsCover: number;
  uCloudsDensity: number;
  uCloudsColor: Vec3Tuple;
  uSunRaysIntensity: number;
  uSunRaysSpread: number;
  uDayFactor: number;
}

export interface ResolvedLightingFxState {
  unifiedLighting: boolean;
  darkTheme: boolean;
  lighting: LightingProps;
  atmosphere: AtmosphereProps;
  clouds: CloudsProps;
  bloom: BloomEffectProps;
  colorCorrection: ColorCorrectionEffectProps;
  sunRays: SunRaysEffectProps;
  sunDirection: Vec3Tuple;
  sunElevation: number;
  dayFactor: number;
  sunColor: Vec3Tuple;
  ambientSky: Vec3Tuple;
  ambientGround: Vec3Tuple;
  fog: AtmosphereFogResult;
  postFxFilter: string;
  uniforms: LightingUniformValues;
}

// Exact defaults for Roblox Studio lighting (globalShadows on, authentic daylight brightness/ambient).
export const API_DEFAULT_LIGHTING: LightingProps = {
  lightingStyle: 'Realistic',
  prioritizeLightingQuality: true,
  clockTime: 14.5,
  geographicLatitude: 41.7332993,
  brightness: 2.0,
  ambient: [0.275, 0.275, 0.275],
  outdoorAmbient: [0.5, 0.5, 0.5],
  environmentDiffuseScale: 0,
  environmentSpecularScale: 0,
  exposureCompensation: 0,
  fogColor: [0.75, 0.75, 0.75],
  fogStart: 0,
  fogEnd: 100000,
  globalShadows: true,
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
  startDistance: 0,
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

export const API_DEFAULT_COLOR_CORRECTION: ColorCorrectionEffectProps = {
  enabled: false,
  brightness: 0,
  contrast: 0,
  saturation: 0,
  tintColor: [1, 1, 1],
};

export const API_DEFAULT_SUN_RAYS: SunRaysEffectProps = {
  enabled: false,
  intensity: 0.25,
  spread: 1,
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
  startDistance: 0,
};

// Modern Studio subtle default clouds when no Clouds child overrides them.
export const MODERN_DEFAULT_CLOUDS: CloudsProps = {
  enabled: true,
  cover: 0.42,
  density: 0.62,
  color: [1, 1, 1],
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
  if (typeof raw === 'string') {
    const s = raw.trim().toLowerCase();
    if (s === 'true' || s === '1') return true;
    if (s === 'false' || s === '0') return false;
  }
  return fallback;
}

export function parseColor3Value(raw: unknown, fallback: Vec3Tuple): Vec3Tuple {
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
    const rgbMatch = s.match(/^rgba?\(\s*([\d.]+)\s*[,\s]\s*([\d.]+)\s*[,\s]\s*([\d.]+)/i);
    if (rgbMatch) {
      return [
        clamp(Number(rgbMatch[1]) / 255, 0, 1),
        clamp(Number(rgbMatch[2]) / 255, 0, 1),
        clamp(Number(rgbMatch[3]) / 255, 0, 1),
      ];
    }
    const parts = s.split(',').map((p) => parseFloat(p.trim()));
    if (parts.length >= 3 && parts.every((n) => Number.isFinite(n))) {
      return parseColor3Value(parts, fallback);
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
      if (bag[name] !== undefined) return bag[name];
    }
  }
  return undefined;
}

export function computeSunDirection(
  clockTime = API_DEFAULT_LIGHTING.clockTime,
  geographicLatitude = API_DEFAULT_LIGHTING.geographicLatitude,
): Vec3Tuple {
  const ct = ((Number.isFinite(clockTime) ? clockTime : 14) % 24 + 24) % 24;
  // Map ClockTime 6=sunrise, 12=zenith, 18=sunset, 0/24=nadir.
  const hourAngle = ((ct - 12) / 24) * Math.PI * 2;
  const latRad = clamp(geographicLatitude, -89, 89) * (Math.PI / 180);
  const decl = 0.22; // Gentle seasonal tilt so noon light has crisp form shading.
  const sinAlt = Math.sin(latRad) * Math.sin(decl) + Math.cos(latRad) * Math.cos(decl) * Math.cos(hourAngle);
  const alt = Math.asin(clamp(sinAlt, -1, 1));
  const cosAlt = Math.cos(alt);
  const x = -Math.sin(hourAngle) * cosAlt;
  const y = Math.sin(alt);
  const z = (Math.sin(latRad) * Math.cos(hourAngle) - Math.cos(latRad) * Math.sin(decl)) * 0.58;
  return normalize3([x, Math.max(y, -0.35), z]);
}

export function computeSunColor(sunElevation: number): Vec3Tuple {
  if (sunElevation >= 0.35) {
    return [1.0, 0.98, 0.94];
  }
  if (sunElevation >= 0.0) {
    const t = clamp(sunElevation / 0.35, 0, 1);
    return lerp3([1.0, 0.56, 0.28], [1.0, 0.98, 0.94], t);
  }
  const nightT = clamp((sunElevation + 0.35) / 0.35, 0, 1);
  return lerp3([0.38, 0.48, 0.72], [1.0, 0.56, 0.28], nightT);
}

export function computeAtmosphereFog(
  atmosphere: AtmosphereProps,
  distance: number,
  viewDir?: Vec3Tuple,
  sunDir?: Vec3Tuple,
): AtmosphereFogResult {
  if (!atmosphere.enabled || atmosphere.density <= 1e-4) {
    return {
      density: 0,
      haze: 0,
      glare: 0,
      offset: atmosphere.offset,
      startDistance: atmosphere.startDistance,
      color: atmosphere.color,
      decay: atmosphere.decay,
      aerialMix: 0,
      glareFactor: 0,
    };
  }
  const d = Math.max(0, distance - Math.max(0, atmosphere.startDistance));
  const k = clamp(atmosphere.density, 0, 1) * 0.0028 * (1 + clamp(atmosphere.haze, 0, 10) * 0.14);
  const aerialMix = clamp(1 - Math.exp(-d * k), 0, 0.92);
  let glareFactor = 0;
  if (viewDir && sunDir) {
    const mu = Math.max(0, dot3(normalize3(viewDir), normalize3(sunDir)));
    glareFactor = Math.pow(mu, 6) * clamp(atmosphere.glare, 0, 10) * 0.35;
  }
  return {
    density: clamp(atmosphere.density, 0, 1),
    haze: clamp(atmosphere.haze, 0, 10),
    glare: clamp(atmosphere.glare, 0, 10),
    offset: clamp(atmosphere.offset, -1, 1),
    startDistance: Math.max(0, atmosphere.startDistance),
    color: atmosphere.color,
    decay: atmosphere.decay,
    aerialMix,
    glareFactor,
  };
}

export function buildPostFxFilter(
  state: Pick<
    ResolvedLightingFxState,
    'lighting' | 'bloom' | 'colorCorrection' | 'sunRays' | 'sunElevation'
  >,
): string {
  const filters: string[] = [];
  const expComp = clamp(state.lighting.exposureCompensation, -3, 3);
  let brightness = Math.pow(2, expComp * 0.35);
  let contrast = 1;
  let saturate = 1;
  let hueRotate = 0;
  let sepia = 0;

  if (state.colorCorrection.enabled) {
    brightness *= clamp(1 + state.colorCorrection.brightness, 0.25, 2.5);
    contrast *= clamp(1 + state.colorCorrection.contrast, 0.25, 2.5);
    saturate *= clamp(1 + state.colorCorrection.saturation, 0, 3);
    const [tr, tg, tb] = state.colorCorrection.tintColor;
    // Approximate TintColor shift subtly via sepia/hue-rotate when tinted away from white.
    const tintDelta = Math.abs(tr - 1) + Math.abs(tg - 1) + Math.abs(tb - 1);
    if (tintDelta > 0.02) {
      sepia = clamp((tr - tb) * 0.35, 0, 0.35);
      hueRotate = clamp((tg - tr) * 18, -25, 25);
    }
  }

  if (state.bloom.enabled && state.bloom.intensity > 0.01) {
    const glowBoost = clamp(state.bloom.intensity * (1.15 - clamp(state.bloom.threshold, 0, 1.5) * 0.4), 0, 0.35);
    brightness *= 1 + glowBoost * 0.14;
    contrast *= 1 + glowBoost * 0.08;
    saturate *= 1 + glowBoost * 0.06;
  }

  if (state.sunRays.enabled && state.sunRays.intensity > 0.01 && state.sunElevation > -0.1) {
    const rayBoost = clamp(state.sunRays.intensity * Math.max(0, state.sunElevation + 0.1), 0, 0.4);
    brightness *= 1 + rayBoost * 0.10;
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
  return filters.length > 0 ? filters.join(' ') : 'none';
}

export function resolveStudioLightingFx(
  instances?: readonly StudioLightingInstanceLike[],
  overrides?: StudioLightingOverrides,
): ResolvedLightingFxState {
  const list = instances || [];
  const lightingNode = list.find((it) => it.className === 'Lighting');
  const lightingId = lightingNode?.id;
  const isLightingChild = (it: StudioLightingInstanceLike) =>
    lightingId === undefined ? true : it.parentId === lightingId || it.parentId === undefined;

  const atmoNode = list.find((it) => it.className === 'Atmosphere' && isLightingChild(it));
  const cloudsNode = list.find((it) => it.className === 'Clouds' && isLightingChild(it));
  const bloomNode = list.find((it) => it.className === 'BloomEffect' && isLightingChild(it));
  const ccNode = list.find((it) => it.className === 'ColorCorrectionEffect' && isLightingChild(it));
  const raysNode = list.find((it) => it.className === 'SunRaysEffect' && isLightingChild(it));

  const darkTheme = Boolean(overrides?.darkTheme);

  const rawStyle = readProp(lightingNode, 'lightingStyle', 'LightingStyle');
  const lightingStyle: LightingStyle = rawStyle === 'Soft' ? 'Soft' : 'Realistic';

  const lighting: LightingProps = {
    lightingStyle: overrides?.lighting?.lightingStyle ?? lightingStyle,
    prioritizeLightingQuality:
      overrides?.lighting?.prioritizeLightingQuality ??
      toBool(readProp(lightingNode, 'prioritizeLightingQuality', 'PrioritizeLightingQuality'), API_DEFAULT_LIGHTING.prioritizeLightingQuality),
    clockTime:
      overrides?.lighting?.clockTime ??
      toFiniteNumber(readProp(lightingNode, 'clockTime', 'ClockTime'), API_DEFAULT_LIGHTING.clockTime),
    geographicLatitude:
      overrides?.lighting?.geographicLatitude ??
      toFiniteNumber(readProp(lightingNode, 'geographicLatitude', 'GeographicLatitude'), API_DEFAULT_LIGHTING.geographicLatitude),
    brightness:
      overrides?.lighting?.brightness ??
      clamp(toFiniteNumber(readProp(lightingNode, 'brightness', 'Brightness'), API_DEFAULT_LIGHTING.brightness), 0, 10),
    ambient:
      overrides?.lighting?.ambient ??
      parseColor3Value(readProp(lightingNode, 'ambient', 'Ambient'), API_DEFAULT_LIGHTING.ambient),
    outdoorAmbient:
      overrides?.lighting?.outdoorAmbient ??
      parseColor3Value(readProp(lightingNode, 'outdoorAmbient', 'OutdoorAmbient'), API_DEFAULT_LIGHTING.outdoorAmbient),
    environmentDiffuseScale:
      overrides?.lighting?.environmentDiffuseScale ??
      clamp(toFiniteNumber(readProp(lightingNode, 'environmentDiffuseScale', 'EnvironmentDiffuseScale'), 0.45), 0, 1),
    environmentSpecularScale:
      overrides?.lighting?.environmentSpecularScale ??
      clamp(toFiniteNumber(readProp(lightingNode, 'environmentSpecularScale', 'EnvironmentSpecularScale'), 0.55), 0, 1),
    exposureCompensation:
      overrides?.lighting?.exposureCompensation ??
      clamp(toFiniteNumber(readProp(lightingNode, 'exposureCompensation', 'ExposureCompensation'), 0), -3, 3),
    fogColor:
      overrides?.lighting?.fogColor ??
      parseColor3Value(readProp(lightingNode, 'fogColor', 'FogColor'), API_DEFAULT_LIGHTING.fogColor),
    fogStart:
      overrides?.lighting?.fogStart ??
      Math.max(0, toFiniteNumber(readProp(lightingNode, 'fogStart', 'FogStart'), API_DEFAULT_LIGHTING.fogStart)),
    fogEnd:
      overrides?.lighting?.fogEnd ??
      Math.max(0, toFiniteNumber(readProp(lightingNode, 'fogEnd', 'FogEnd'), API_DEFAULT_LIGHTING.fogEnd)),
    globalShadows:
      overrides?.lighting?.globalShadows ??
      toBool(readProp(lightingNode, 'globalShadows', 'GlobalShadows'), API_DEFAULT_LIGHTING.globalShadows),
    shadowSoftness:
      overrides?.lighting?.shadowSoftness ??
      clamp(toFiniteNumber(readProp(lightingNode, 'shadowSoftness', 'ShadowSoftness'), API_DEFAULT_LIGHTING.shadowSoftness), 0, 1),
    shadowColor:
      overrides?.lighting?.shadowColor ??
      parseColor3Value(readProp(lightingNode, 'shadowColor', 'ShadowColor'), API_DEFAULT_LIGHTING.shadowColor),
  };

  const atmoBase = atmoNode ? API_DEFAULT_ATMOSPHERE : MODERN_SUBTLE_ATMOSPHERE;
  const atmosphere: AtmosphereProps = overrides?.atmosphere === null
    ? { ...atmoBase, enabled: false, density: 0 }
    : {
        enabled: overrides?.atmosphere?.enabled ?? toBool(readProp(atmoNode, 'enabled', 'Enabled'), atmoBase.enabled),
        density: overrides?.atmosphere?.density ?? clamp(toFiniteNumber(readProp(atmoNode, 'density', 'Density'), atmoBase.density), 0, 1),
        offset: overrides?.atmosphere?.offset ?? clamp(toFiniteNumber(readProp(atmoNode, 'offset', 'Offset'), atmoBase.offset), -1, 1),
        color: overrides?.atmosphere?.color ?? parseColor3Value(readProp(atmoNode, 'color', 'Color'), atmoBase.color),
        decay: overrides?.atmosphere?.decay ?? parseColor3Value(readProp(atmoNode, 'decay', 'Decay'), atmoBase.decay),
        glare: overrides?.atmosphere?.glare ?? clamp(toFiniteNumber(readProp(atmoNode, 'glare', 'Glare'), atmoBase.glare), 0, 10),
        haze: overrides?.atmosphere?.haze ?? clamp(toFiniteNumber(readProp(atmoNode, 'haze', 'Haze'), atmoBase.haze), 0, 10),
        startDistance: overrides?.atmosphere?.startDistance ?? Math.max(0, toFiniteNumber(readProp(atmoNode, 'startDistance', 'StartDistance'), atmoBase.startDistance)),
      };

  const cloudsBase = cloudsNode ? API_DEFAULT_CLOUDS : MODERN_DEFAULT_CLOUDS;
  const clouds: CloudsProps = overrides?.clouds === null
    ? { ...cloudsBase, enabled: false }
    : {
        enabled: overrides?.clouds?.enabled ?? toBool(readProp(cloudsNode, 'enabled', 'Enabled'), cloudsBase.enabled),
        cover: overrides?.clouds?.cover ?? clamp(toFiniteNumber(readProp(cloudsNode, 'cover', 'Cover'), cloudsBase.cover), 0, 1),
        density: overrides?.clouds?.density ?? clamp(toFiniteNumber(readProp(cloudsNode, 'density', 'Density'), cloudsBase.density), 0, 1),
        color: overrides?.clouds?.color ?? parseColor3Value(readProp(cloudsNode, 'color', 'Color'), cloudsBase.color),
      };

  const bloom: BloomEffectProps = overrides?.bloom === null
    ? { ...API_DEFAULT_BLOOM, enabled: false }
    : {
        enabled: overrides?.bloom?.enabled ?? (bloomNode ? toBool(readProp(bloomNode, 'enabled', 'Enabled'), true) : API_DEFAULT_BLOOM.enabled),
        intensity: overrides?.bloom?.intensity ?? clamp(toFiniteNumber(readProp(bloomNode, 'intensity', 'Intensity'), API_DEFAULT_BLOOM.intensity), 0, 4),
        size: overrides?.bloom?.size ?? clamp(toFiniteNumber(readProp(bloomNode, 'size', 'Size'), API_DEFAULT_BLOOM.size), 0, 64),
        threshold: overrides?.bloom?.threshold ?? clamp(toFiniteNumber(readProp(bloomNode, 'threshold', 'Threshold'), API_DEFAULT_BLOOM.threshold), 0, 4),
      };

  const colorCorrection: ColorCorrectionEffectProps = overrides?.colorCorrection === null
    ? { ...API_DEFAULT_COLOR_CORRECTION, enabled: false }
    : {
        enabled: overrides?.colorCorrection?.enabled ?? (ccNode ? toBool(readProp(ccNode, 'enabled', 'Enabled'), true) : API_DEFAULT_COLOR_CORRECTION.enabled),
        brightness: overrides?.colorCorrection?.brightness ?? clamp(toFiniteNumber(readProp(ccNode, 'brightness', 'Brightness'), API_DEFAULT_COLOR_CORRECTION.brightness), -1, 1),
        contrast: overrides?.colorCorrection?.contrast ?? clamp(toFiniteNumber(readProp(ccNode, 'contrast', 'Contrast'), API_DEFAULT_COLOR_CORRECTION.contrast), -1, 1),
        saturation: overrides?.colorCorrection?.saturation ?? clamp(toFiniteNumber(readProp(ccNode, 'saturation', 'Saturation'), API_DEFAULT_COLOR_CORRECTION.saturation), -1, 1),
        tintColor: overrides?.colorCorrection?.tintColor ?? parseColor3Value(readProp(ccNode, 'tintColor', 'TintColor'), API_DEFAULT_COLOR_CORRECTION.tintColor),
      };

  const sunRays: SunRaysEffectProps = overrides?.sunRays === null
    ? { ...API_DEFAULT_SUN_RAYS, enabled: false }
    : {
        enabled: overrides?.sunRays?.enabled ?? (raysNode ? toBool(readProp(raysNode, 'enabled', 'Enabled'), true) : API_DEFAULT_SUN_RAYS.enabled),
        intensity: overrides?.sunRays?.intensity ?? clamp(toFiniteNumber(readProp(raysNode, 'intensity', 'Intensity'), API_DEFAULT_SUN_RAYS.intensity), 0, 1),
        spread: overrides?.sunRays?.spread ?? clamp(toFiniteNumber(readProp(raysNode, 'spread', 'Spread'), API_DEFAULT_SUN_RAYS.spread), 0, 1),
      };

  const sunDirection = computeSunDirection(lighting.clockTime, lighting.geographicLatitude);
  const sunElevation = sunDirection[1];
  const dayFactor = clamp((sunElevation + 0.15) / 0.55, 0, 1);
  // Dark UI theme only styles Studio chrome; never darken the 3D scene.
  const sunColor = computeSunColor(sunElevation);

  // Unified Lighting blends Ambient + OutdoorAmbient with EnvironmentDiffuseScale.
  const ambMix = lerp3(lighting.ambient, lighting.outdoorAmbient, 0.5 + lighting.environmentDiffuseScale * 0.35);
  const ambientGround: Vec3Tuple = [
    clamp((ambMix[0] * 0.72 + 0.06) * lerp(0.55, 1.0, dayFactor), 0.05, 1.0),
    clamp((ambMix[1] * 0.74 + 0.07) * lerp(0.58, 1.0, dayFactor), 0.06, 1.0),
    clamp((ambMix[2] * 0.78 + 0.09) * lerp(0.68, 1.0, dayFactor), 0.08, 1.0),
  ];
  const ambientSky: Vec3Tuple = [
    clamp(lerp(ambientGround[0], atmosphere.color[0] * 0.85, 0.38) * lerp(0.62, 1.05, dayFactor), 0.08, 1.0),
    clamp(lerp(ambientGround[1], atmosphere.color[1] * 0.88, 0.42) * lerp(0.66, 1.06, dayFactor), 0.10, 1.0),
    clamp(lerp(ambientGround[2], atmosphere.color[2] * 0.94, 0.46) * lerp(0.76, 1.08, dayFactor), 0.14, 1.0),
  ];

  const fog = computeAtmosphereFog(atmosphere, 420);
  const postFxFilter = buildPostFxFilter({
    lighting,
    bloom,
    colorCorrection,
    sunRays,
    sunElevation,
  });

  const uniforms: LightingUniformValues = {
    uSunDir: sunDirection,
    uSunColor: sunColor,
    uAmbientSky: ambientSky,
    uAmbientGround: ambientGround,
    uDiffuseScale: lighting.environmentDiffuseScale,
    uSpecularScale: lighting.environmentSpecularScale,
    uExposure: Math.pow(2, lighting.exposureCompensation * 0.35),
    uBrightness: clamp(lighting.brightness, 0, 10),
    uLightingSoft: lighting.lightingStyle === 'Soft' ? 1 : 0,
    uAtmoEnabled: atmosphere.enabled ? 1 : 0,
    uAtmoDensity: atmosphere.density,
    uAtmoOffset: atmosphere.offset,
    uAtmoColor: atmosphere.color,
    uAtmoDecay: atmosphere.decay,
    uAtmoGlare: atmosphere.glare,
    uAtmoHaze: atmosphere.haze,
    uAtmoStartDist: atmosphere.startDistance,
    uCloudsEnabled: clouds.enabled ? 1 : 0,
    uCloudsCover: clouds.cover,
    uCloudsDensity: clouds.density,
    uCloudsColor: clouds.color,
    uSunRaysIntensity: sunRays.enabled ? sunRays.intensity : 0,
    uSunRaysSpread: sunRays.spread,
    uDayFactor: dayFactor,
  };

  return {
    unifiedLighting: true,
    darkTheme,
    lighting,
    atmosphere,
    clouds,
    bloom,
    colorCorrection,
    sunRays,
    sunDirection,
    sunElevation,
    dayFactor,
    sunColor,
    ambientSky,
    ambientGround,
    fog,
    postFxFilter,
    uniforms,
  };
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
uniform float uAtmoStartDist;

vec3 hwApplyAtmosphereFog(vec3 baseCol, float dist, vec3 viewDir) {
  if (uAtmoEnabled == 0 || uAtmoDensity <= 0.0005) return baseCol;
  float d = max(0.0, dist - uAtmoStartDist);
  float k = uAtmoDensity * 0.0024 * (1.0 + uAtmoHaze * 0.14);
  float fogAmt = clamp(1.0 - exp(-d * k), 0.0, 0.88);
  float mu = max(dot(normalize(viewDir), normalize(uSunDir)), 0.0);
  float mie = pow(mu, 6.0) * (0.15 + uAtmoGlare * 0.25);
  float heightFade = clamp(1.0 - abs(viewDir.y) * (0.65 - uAtmoOffset * 0.35), 0.0, 1.0);
  vec3 scatterCol = mix(uAtmoDecay, uAtmoColor, clamp(0.45 + heightFade * 0.55, 0.0, 1.0));
  scatterCol += uSunColor * mie * heightFade;
  return mix(baseCol, scatterCol, fogAmt * (0.55 + 0.45 * heightFade));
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
  float mu = max(dot(dir, normalize(sunDir)), 0.0);
  float silverLining = pow(mu, 8.0) * (1.0 - alpha * 0.45) * 0.55;
  vec3 lit = uCloudsColor * mix(vec3(0.28, 0.34, 0.46), vec3(0.96, 0.97, 0.99), dayFactor);
  lit += sunColor * silverLining * dayFactor;
  return vec4(lit, alpha);
}`;
}
