/**
 * New Audio API WebAudio node graph engine and curve inspector helpers.
 *
 * Property names and defaults follow Roblox Full-API-Dump.json for:
 * AudioPlayer, AudioEmitter, AudioListener, AudioDeviceOutput, AudioEqualizer,
 * AudioCompressor, AudioReverb, AudioFader, AudioFilter, AudioLimiter, Wire.
 */

export type AudioApiNodeClass =
  | 'AudioPlayer'
  | 'AudioEmitter'
  | 'AudioListener'
  | 'AudioDeviceOutput'
  | 'AudioEqualizer'
  | 'AudioCompressor'
  | 'AudioReverb'
  | 'AudioFader'
  | 'AudioFilter'
  | 'AudioLimiter';

export type AudioApiClass = AudioApiNodeClass | 'Wire';

export type AssetRepresentation = 'FullLength' | 'ShortPreview';

export type DistanceAttenuationMode =
  | 'Custom'
  | 'InverseTapered'
  | 'Linear'
  | 'LinearSquared'
  | 'Inverse';

export type SimulationMode = 'Default' | 'Enabled' | 'Disabled';

export type EmitterPositionType = 'Parent' | 'Instance';

export type ListenerPositionType = 'Parent' | 'Instance';

export type AudioSimulationFidelity = 'None' | 'Automatic';

export type AudioFilterType =
  | 'Peak'
  | 'LowShelf'
  | 'HighShelf'
  | 'Lowpass12dB'
  | 'Lowpass24dB'
  | 'Lowpass48dB'
  | 'Highpass12dB'
  | 'Highpass24dB'
  | 'Highpass48dB'
  | 'Bandpass'
  | 'Notch'
  | 'Lowpass6dB';

export interface NumberRangeLike {
  min: number;
  max: number;
}

export interface AttenuationPoint {
  distance: number;
  gain: number;
}

export interface AudioVec3 {
  x: number;
  y: number;
  z: number;
}

export interface AudioPlayerProps {
  Asset: string;
  AssetId: string;
  AssetRepresentation: AssetRepresentation;
  AudioContent: string;
  AutoLoad: boolean;
  AutoPlay: boolean;
  IsPlaying: boolean;
  IsReady: boolean;
  LoopRegion: NumberRangeLike;
  Looping: boolean;
  PlaybackRegion: NumberRangeLike;
  PlaybackSpeed: number;
  TimeLength: number;
  TimePosition: number;
  Volume: number;
}

export interface AudioEmitterProps {
  AcousticSimulationEnabled: boolean;
  AngleAttenuation: AttenuationPoint[];
  AudioInteractionGroup: string;
  DiffractionEnabled: SimulationMode;
  DistanceAttenuation: AttenuationPoint[];
  DistanceAttenuationBounds: NumberRangeLike;
  DistanceAttenuationMode: DistanceAttenuationMode;
  OcclusionEnabled: SimulationMode;
  PositionInstance: string | null;
  PositionType: EmitterPositionType;
  ReverbEnabled: SimulationMode;
  SimulationFidelity: AudioSimulationFidelity;
}

export interface AudioListenerProps {
  AcousticSimulationEnabled: boolean;
  AngleAttenuation: AttenuationPoint[];
  AudioInteractionGroup: string;
  DiffractionEnabled: SimulationMode;
  DistanceAttenuation: AttenuationPoint[];
  OcclusionEnabled: SimulationMode;
  PositionInstance: string | null;
  PositionType: ListenerPositionType;
  ReverbEnabled: SimulationMode;
  SimulationFidelity: AudioSimulationFidelity;
}

export interface AudioDeviceOutputProps {
  Player: string | null;
}

export interface AudioEqualizerProps {
  Bypass: boolean;
  Editor: boolean;
  HighGain: number;
  LowGain: number;
  MidGain: number;
  MidRange: NumberRangeLike;
}

export interface AudioCompressorProps {
  Attack: number;
  Bypass: boolean;
  Editor: boolean;
  MakeupGain: number;
  Ratio: number;
  Release: number;
  Threshold: number;
}

export interface AudioReverbProps {
  Bypass: boolean;
  DecayRatio: number;
  DecayTime: number;
  Density: number;
  Diffusion: number;
  DryLevel: number;
  EarlyDelayTime: number;
  HighCutFrequency: number;
  LateDelayTime: number;
  LowShelfFrequency: number;
  LowShelfGain: number;
  ReferenceFrequency: number;
  WetLevel: number;
}

export interface AudioFaderProps {
  Bypass: boolean;
  Volume: number;
}

export interface AudioFilterProps {
  Bypass: boolean;
  Editor: boolean;
  FilterType: AudioFilterType;
  Frequency: number;
  Gain: number;
  Q: number;
}

export interface AudioLimiterProps {
  Bypass: boolean;
  Editor: boolean;
  MaxLevel: number;
  Release: number;
}

export interface WireProps {
  Connected: boolean;
  SourceInstance: string | null;
  SourceName: string;
  TargetInstance: string | null;
  TargetName: string;
}

export interface AudioNodePropsMap {
  AudioPlayer: AudioPlayerProps;
  AudioEmitter: AudioEmitterProps;
  AudioListener: AudioListenerProps;
  AudioDeviceOutput: AudioDeviceOutputProps;
  AudioEqualizer: AudioEqualizerProps;
  AudioCompressor: AudioCompressorProps;
  AudioReverb: AudioReverbProps;
  AudioFader: AudioFaderProps;
  AudioFilter: AudioFilterProps;
  AudioLimiter: AudioLimiterProps;
}

export interface AudioApiPropsMap extends AudioNodePropsMap {
  Wire: WireProps;
}

export interface AudioGraphNode<K extends AudioApiNodeClass = AudioApiNodeClass> {
  id: string;
  className: K;
  props: AudioNodePropsMap[K];
  position: AudioVec3;
  forward: AudioVec3;
  up: AudioVec3;
}

export interface AudioGraphWire {
  id: string;
  props: WireProps;
}

export type WireConnectResult =
  | { ok: true; wire: AudioGraphWire }
  | {
      ok: false;
      reason: 'self-loop' | 'cycle' | 'missing-source' | 'missing-target' | 'invalid-endpoints';
      wire: AudioGraphWire;
    };

export interface StudioAudioInstanceSnapshot {
  id: string;
  className: string;
  properties?: Record<string, unknown>;
  props?: Record<string, unknown>;
  position?: Partial<AudioVec3>;
  forward?: Partial<AudioVec3>;
  up?: Partial<AudioVec3>;
}

export interface AudioSyncSummary {
  nodeCount: number;
  wireCount: number;
  connectedWires: number;
  rejectedWires: Array<{ id: string; reason: string }>;
  removedNodes: number;
  removedWires: number;
}

export interface DistanceAttenuationOptions {
  mode?: DistanceAttenuationMode;
  minDistance?: number;
  maxDistance?: number;
  rolloffFactor?: number;
}

export interface AudioApiGraphOptions {
  audioContext?: AudioContext | null;
  contextFactory?: () => AudioContext | null;
  sampleRate?: number;
}

export const AUDIO_API_NODE_CLASSES: readonly AudioApiNodeClass[] = [
  'AudioPlayer',
  'AudioEmitter',
  'AudioListener',
  'AudioDeviceOutput',
  'AudioEqualizer',
  'AudioCompressor',
  'AudioReverb',
  'AudioFader',
  'AudioFilter',
  'AudioLimiter',
] as const;

export const AUDIO_API_CLASSES: readonly AudioApiClass[] = [
  ...AUDIO_API_NODE_CLASSES,
  'Wire',
] as const;

const AUDIO_API_NODE_SET = new Set<string>(AUDIO_API_NODE_CLASSES);

export function isAudioApiNodeClass(className: string): className is AudioApiNodeClass {
  return AUDIO_API_NODE_SET.has(className);
}

export function isAudioApiClass(className: string): className is AudioApiClass {
  return className === 'Wire' || AUDIO_API_NODE_SET.has(className);
}

export const AUDIO_API_DEFAULTS: AudioApiPropsMap = {
  AudioPlayer: {
    Asset: '',
    AssetId: '',
    AssetRepresentation: 'FullLength',
    AudioContent: '',
    AutoLoad: true,
    AutoPlay: false,
    IsPlaying: false,
    IsReady: false,
    LoopRegion: { min: 0, max: 60000 },
    Looping: false,
    PlaybackRegion: { min: 0, max: 60000 },
    PlaybackSpeed: 1,
    TimeLength: 0,
    TimePosition: 0,
    Volume: 1,
  },
  AudioEmitter: {
    AcousticSimulationEnabled: true,
    AngleAttenuation: [],
    AudioInteractionGroup: '',
    DiffractionEnabled: 'Default',
    DistanceAttenuation: [],
    DistanceAttenuationBounds: { min: 4, max: 10000 },
    DistanceAttenuationMode: 'Custom',
    OcclusionEnabled: 'Default',
    PositionInstance: null,
    PositionType: 'Parent',
    ReverbEnabled: 'Default',
    SimulationFidelity: 'Automatic',
  },
  AudioListener: {
    AcousticSimulationEnabled: true,
    AngleAttenuation: [],
    AudioInteractionGroup: '',
    DiffractionEnabled: 'Default',
    DistanceAttenuation: [],
    OcclusionEnabled: 'Default',
    PositionInstance: null,
    PositionType: 'Parent',
    ReverbEnabled: 'Default',
    SimulationFidelity: 'Automatic',
  },
  AudioDeviceOutput: {
    Player: null,
  },
  AudioEqualizer: {
    Bypass: false,
    Editor: false,
    HighGain: 0,
    LowGain: 0,
    MidGain: 0,
    MidRange: { min: 400, max: 4000 },
  },
  AudioCompressor: {
    Attack: 0.100000001,
    Bypass: false,
    Editor: false,
    MakeupGain: 0,
    Ratio: 40,
    Release: 0.100000001,
    Threshold: -40,
  },
  AudioReverb: {
    Bypass: false,
    DecayRatio: 0.5,
    DecayTime: 1.5,
    Density: 1,
    Diffusion: 1,
    DryLevel: 0,
    EarlyDelayTime: 0.0199999996,
    HighCutFrequency: 20000,
    LateDelayTime: 0.0399999991,
    LowShelfFrequency: 250,
    LowShelfGain: 0,
    ReferenceFrequency: 5000,
    WetLevel: -6,
  },
  AudioFader: {
    Bypass: false,
    Volume: 1,
  },
  AudioFilter: {
    Bypass: false,
    Editor: false,
    FilterType: 'Peak',
    Frequency: 2000,
    Gain: 0,
    Q: 0.707000017,
  },
  AudioLimiter: {
    Bypass: false,
    Editor: false,
    MaxLevel: 0,
    Release: 0.00999999978,
  },
  Wire: {
    Connected: false,
    SourceInstance: null,
    SourceName: 'Output',
    TargetInstance: null,
    TargetName: 'Input',
  },
};

function clamp(value: number, min: number, max: number): number {
  if (!Number.isFinite(value)) return min;
  if (value < min) return min;
  if (value > max) return max;
  return value;
}

export function dbToLinear(db: number): number {
  if (!Number.isFinite(db)) return 0;
  return Math.pow(10, db / 20);
}

export function linearToDb(linear: number): number {
  if (!Number.isFinite(linear) || linear <= 1e-12) return -120;
  return 20 * Math.log10(linear);
}

export function normalizeNumberRange(value: unknown, fallback: NumberRangeLike): NumberRangeLike {
  if (value && typeof value === 'object') {
    if (Array.isArray(value) && value.length >= 2) {
      const a = Number(value[0]);
      const b = Number(value[1]);
      if (Number.isFinite(a) && Number.isFinite(b)) {
        return { min: Math.min(a, b), max: Math.max(a, b) };
      }
    }
    const obj = value as Record<string, unknown>;
    const rawMin = obj.min ?? obj.Min;
    const rawMax = obj.max ?? obj.Max;
    const a = Number(rawMin);
    const b = Number(rawMax);
    if (Number.isFinite(a) && Number.isFinite(b)) {
      return { min: Math.min(a, b), max: Math.max(a, b) };
    }
  }
  if (typeof value === 'string') {
    const parts = value.trim().split(/\s+/);
    if (parts.length >= 2) {
      const a = Number(parts[0]);
      const b = Number(parts[1]);
      if (Number.isFinite(a) && Number.isFinite(b)) {
        return { min: Math.min(a, b), max: Math.max(a, b) };
      }
    }
  }
  return { min: fallback.min, max: fallback.max };
}

function normalizeAttenuationCurve(value: unknown): AttenuationPoint[] {
  if (!Array.isArray(value)) return [];
  const points: AttenuationPoint[] = [];
  for (let i = 0; i < value.length; i++) {
    const entry = value[i];
    if (!entry || typeof entry !== 'object') continue;
    const obj = entry as Record<string, unknown>;
    const distance = Number(obj.distance ?? obj.x ?? obj.Distance ?? obj.Time);
    const gain = Number(obj.gain ?? obj.y ?? obj.Gain ?? obj.Value);
    if (Number.isFinite(distance) && Number.isFinite(gain)) {
      points.push({
        distance: Math.max(0, distance),
        gain: clamp(gain, 0, 1),
      });
    }
  }
  points.sort((a, b) => a.distance - b.distance);
  return points;
}

function cloneDefaultProps<K extends AudioApiClass>(className: K): AudioApiPropsMap[K] {
  const base = AUDIO_API_DEFAULTS[className];
  const out: Record<string, unknown> = {};
  for (const [key, val] of Object.entries(base)) {
    if (Array.isArray(val)) {
      out[key] = val.map((item) => (item && typeof item === 'object' ? { ...item } : item));
    } else if (val && typeof val === 'object') {
      out[key] = { ...val };
    } else {
      out[key] = val;
    }
  }
  return out as unknown as AudioApiPropsMap[K];
}

function mergeProps<K extends AudioApiClass>(
  className: K,
  target: AudioApiPropsMap[K],
  patch: Record<string, unknown> | undefined,
): AudioApiPropsMap[K] {
  const next = { ...target } as Record<string, unknown>;
  if (!patch) return next as unknown as AudioApiPropsMap[K];

  const defaults = AUDIO_API_DEFAULTS[className] as unknown as Record<string, unknown>;
  for (const [key, val] of Object.entries(patch)) {
    if (val === undefined) continue;
    if (!(key in defaults)) continue;
    if (
      key === 'LoopRegion' ||
      key === 'PlaybackRegion' ||
      key === 'MidRange' ||
      key === 'DistanceAttenuationBounds'
    ) {
      next[key] = normalizeNumberRange(val, defaults[key] as NumberRangeLike);
    } else if (key === 'DistanceAttenuation' || key === 'AngleAttenuation') {
      next[key] = normalizeAttenuationCurve(val);
    } else {
      next[key] = val;
    }
  }
  return next as unknown as AudioApiPropsMap[K];
}

function normalizeVec3(value: Partial<AudioVec3> | undefined, fallback: AudioVec3): AudioVec3 {
  if (!value) return { ...fallback };
  const x = Number(value.x);
  const y = Number(value.y);
  const z = Number(value.z);
  return {
    x: Number.isFinite(x) ? x : fallback.x,
    y: Number.isFinite(y) ? y : fallback.y,
    z: Number.isFinite(z) ? z : fallback.z,
  };
}

/**
 * Evaluates distance attenuation gain in [0, 1] for a curve or rolloff mode.
 * When `curve` contains points (and `mode` is omitted or `'Custom'`), piecewise
 * linear interpolation is used with clamped endpoints.
 */
export function computeDistanceAttenuation(
  curve: readonly AttenuationPoint[] | null | undefined,
  distance: number,
  options?: DistanceAttenuationOptions,
): number {
  const d = Math.max(0, Number.isFinite(distance) ? distance : 0);
  const mode = options?.mode;
  const minDist = Math.max(0.001, options?.minDistance ?? 4);
  const maxDist = Math.max(minDist + 0.001, options?.maxDistance ?? 10000);
  const rolloff = Math.max(0, options?.rolloffFactor ?? 1);

  if (mode && mode !== 'Custom') {
    if (d <= minDist) return 1;
    if (d >= maxDist) return 0;
    const span = maxDist - minDist;
    const t = clamp((d - minDist) / span, 0, 1);
    switch (mode) {
      case 'Linear':
        return clamp(1 - t, 0, 1);
      case 'LinearSquared': {
        const inv = 1 - t;
        return clamp(inv * inv, 0, 1);
      }
      case 'Inverse': {
        const denom = minDist + rolloff * (d - minDist);
        return clamp(minDist / denom, 0, 1);
      }
      case 'InverseTapered': {
        const raw = minDist / (minDist + rolloff * (d - minDist));
        const taper = 1 - t * t;
        return clamp(raw * taper, 0, 1);
      }
    }
  }

  if (!curve || curve.length === 0) {
    if (d <= minDist) return 1;
    if (d >= maxDist) return 0;
    const raw = minDist / (minDist + rolloff * (d - minDist));
    const t = clamp((d - minDist) / (maxDist - minDist), 0, 1);
    return clamp(raw * (1 - t * t), 0, 1);
  }

  const sorted =
    curve.length > 1
      ? [...curve].sort((a, b) => a.distance - b.distance)
      : [curve[0]];

  if (d <= sorted[0].distance) return clamp(sorted[0].gain, 0, 1);
  const last = sorted[sorted.length - 1];
  if (d >= last.distance) return clamp(last.gain, 0, 1);

  for (let i = 0; i < sorted.length - 1; i++) {
    const a = sorted[i];
    const b = sorted[i + 1];
    if (d >= a.distance && d <= b.distance) {
      const span = b.distance - a.distance;
      if (span <= 0) return clamp(b.gain, 0, 1);
      const t = (d - a.distance) / span;
      return clamp(a.gain + (b.gain - a.gain) * t, 0, 1);
    }
  }

  return clamp(last.gain, 0, 1);
}

export function sampleDistanceAttenuationCurve(
  curve: readonly AttenuationPoint[] | null | undefined,
  distances: readonly number[],
  options?: DistanceAttenuationOptions,
): number[] {
  return distances.map((d) => computeDistanceAttenuation(curve, d, options));
}

interface BiquadCoeffs {
  b0: number;
  b1: number;
  b2: number;
  a0: number;
  a1: number;
  a2: number;
}

function makeBiquadCoeffs(
  type: 'lowshelf' | 'highshelf' | 'peaking' | 'lowpass' | 'highpass' | 'bandpass' | 'notch',
  freq: number,
  q: number,
  gainDb: number,
  sampleRate: number,
): BiquadCoeffs {
  const sr = Math.max(8000, sampleRate);
  const f = clamp(freq, 10, sr * 0.49);
  const safeQ = clamp(q, 0.05, 50);
  const w0 = (2 * Math.PI * f) / sr;
  const cosW0 = Math.cos(w0);
  const sinW0 = Math.sin(w0);
  const alpha = sinW0 / (2 * safeQ);
  const A = Math.pow(10, gainDb / 40);

  switch (type) {
    case 'lowshelf': {
      const sqrtA2Alpha = 2 * Math.sqrt(A) * (sinW0 / Math.SQRT2);
      return {
        b0: A * (A + 1 - (A - 1) * cosW0 + sqrtA2Alpha),
        b1: 2 * A * (A - 1 - (A + 1) * cosW0),
        b2: A * (A + 1 - (A - 1) * cosW0 - sqrtA2Alpha),
        a0: A + 1 + (A - 1) * cosW0 + sqrtA2Alpha,
        a1: -2 * (A - 1 + (A + 1) * cosW0),
        a2: A + 1 + (A - 1) * cosW0 - sqrtA2Alpha,
      };
    }
    case 'highshelf': {
      const sqrtA2Alpha = 2 * Math.sqrt(A) * (sinW0 / Math.SQRT2);
      return {
        b0: A * (A + 1 + (A - 1) * cosW0 + sqrtA2Alpha),
        b1: -2 * A * (A - 1 + (A + 1) * cosW0),
        b2: A * (A + 1 + (A - 1) * cosW0 - sqrtA2Alpha),
        a0: A + 1 - (A - 1) * cosW0 + sqrtA2Alpha,
        a1: 2 * (A - 1 - (A + 1) * cosW0),
        a2: A + 1 - (A - 1) * cosW0 - sqrtA2Alpha,
      };
    }
    case 'peaking':
      return {
        b0: 1 + alpha * A,
        b1: -2 * cosW0,
        b2: 1 - alpha * A,
        a0: 1 + alpha / A,
        a1: -2 * cosW0,
        a2: 1 - alpha / A,
      };
    case 'lowpass':
      return {
        b0: (1 - cosW0) / 2,
        b1: 1 - cosW0,
        b2: (1 - cosW0) / 2,
        a0: 1 + alpha,
        a1: -2 * cosW0,
        a2: 1 - alpha,
      };
    case 'highpass':
      return {
        b0: (1 + cosW0) / 2,
        b1: -(1 + cosW0),
        b2: (1 + cosW0) / 2,
        a0: 1 + alpha,
        a1: -2 * cosW0,
        a2: 1 - alpha,
      };
    case 'bandpass':
      return {
        b0: alpha,
        b1: 0,
        b2: -alpha,
        a0: 1 + alpha,
        a1: -2 * cosW0,
        a2: 1 - alpha,
      };
    case 'notch':
      return {
        b0: 1,
        b1: -2 * cosW0,
        b2: 1,
        a0: 1 + alpha,
        a1: -2 * cosW0,
        a2: 1 - alpha,
      };
  }
}

function evalBiquadMagnitudeSq(c: BiquadCoeffs, freq: number, sampleRate: number): number {
  const sr = Math.max(8000, sampleRate);
  const f = clamp(freq, 0.001, sr * 0.499);
  const w = (2 * Math.PI * f) / sr;
  const cos1 = Math.cos(w);
  const sin1 = Math.sin(w);
  const cos2 = Math.cos(2 * w);
  const sin2 = Math.sin(2 * w);

  const numRe = c.b0 + c.b1 * cos1 + c.b2 * cos2;
  const numIm = -c.b1 * sin1 - c.b2 * sin2;
  const denRe = c.a0 + c.a1 * cos1 + c.a2 * cos2;
  const denIm = -c.a1 * sin1 - c.a2 * sin2;

  const numMagSq = numRe * numRe + numIm * numIm;
  const denMagSq = denRe * denRe + denIm * denIm;
  if (denMagSq <= 1e-18) return 1;
  return numMagSq / denMagSq;
}

/**
 * Samples the 3-band AudioEqualizer frequency response in decibels.
 */
export function sampleEqResponse(
  eq: Partial<AudioEqualizerProps>,
  freqs: readonly number[],
  sampleRate = 48000,
): number[] {
  if (eq.Bypass) return freqs.map(() => 0);

  const lowGain = clamp(eq.LowGain ?? AUDIO_API_DEFAULTS.AudioEqualizer.LowGain, -80, 24);
  const midGain = clamp(eq.MidGain ?? AUDIO_API_DEFAULTS.AudioEqualizer.MidGain, -80, 24);
  const highGain = clamp(eq.HighGain ?? AUDIO_API_DEFAULTS.AudioEqualizer.HighGain, -80, 24);
  const midRange = normalizeNumberRange(eq.MidRange, AUDIO_API_DEFAULTS.AudioEqualizer.MidRange);
  const lowFreq = clamp(midRange.min, 20, sampleRate * 0.45);
  const highFreq = clamp(Math.max(lowFreq + 10, midRange.max), 40, sampleRate * 0.48);
  const midCenter = Math.sqrt(lowFreq * highFreq);
  const octaves = Math.max(0.25, Math.log2(highFreq / lowFreq));
  const midQ = clamp(Math.SQRT2 / (Math.pow(2, octaves / 2) - Math.pow(2, -octaves / 2)), 0.2, 8);

  const low = makeBiquadCoeffs('lowshelf', lowFreq, Math.SQRT1_2, lowGain, sampleRate);
  const mid = makeBiquadCoeffs('peaking', midCenter, midQ, midGain, sampleRate);
  const high = makeBiquadCoeffs('highshelf', highFreq, Math.SQRT1_2, highGain, sampleRate);

  return freqs.map((f) => {
    const magSq =
      evalBiquadMagnitudeSq(low, f, sampleRate) *
      evalBiquadMagnitudeSq(mid, f, sampleRate) *
      evalBiquadMagnitudeSq(high, f, sampleRate);
    return 10 * Math.log10(Math.max(1e-12, magSq));
  });
}

function resolveFilterSpec(filterType: AudioFilterType): {
  webType: BiquadFilterType;
  calcType: 'lowshelf' | 'highshelf' | 'peaking' | 'lowpass' | 'highpass' | 'bandpass' | 'notch';
  stages: number;
  isOnePole: boolean;
} {
  switch (filterType) {
    case 'Peak':
      return { webType: 'peaking', calcType: 'peaking', stages: 1, isOnePole: false };
    case 'LowShelf':
      return { webType: 'lowshelf', calcType: 'lowshelf', stages: 1, isOnePole: false };
    case 'HighShelf':
      return { webType: 'highshelf', calcType: 'highshelf', stages: 1, isOnePole: false };
    case 'Lowpass6dB':
      return { webType: 'lowpass', calcType: 'lowpass', stages: 1, isOnePole: true };
    case 'Lowpass12dB':
      return { webType: 'lowpass', calcType: 'lowpass', stages: 1, isOnePole: false };
    case 'Lowpass24dB':
      return { webType: 'lowpass', calcType: 'lowpass', stages: 2, isOnePole: false };
    case 'Lowpass48dB':
      return { webType: 'lowpass', calcType: 'lowpass', stages: 4, isOnePole: false };
    case 'Highpass12dB':
      return { webType: 'highpass', calcType: 'highpass', stages: 1, isOnePole: false };
    case 'Highpass24dB':
      return { webType: 'highpass', calcType: 'highpass', stages: 2, isOnePole: false };
    case 'Highpass48dB':
      return { webType: 'highpass', calcType: 'highpass', stages: 4, isOnePole: false };
    case 'Bandpass':
      return { webType: 'bandpass', calcType: 'bandpass', stages: 1, isOnePole: false };
    case 'Notch':
      return { webType: 'notch', calcType: 'notch', stages: 1, isOnePole: false };
  }
}

/**
 * Samples an AudioFilter frequency response in decibels across all 12 Roblox filter types.
 */
export function sampleFilterResponse(
  filter: Partial<AudioFilterProps>,
  freqs: readonly number[],
  sampleRate = 48000,
): number[] {
  if (filter.Bypass) return freqs.map(() => 0);

  const filterType = filter.FilterType ?? AUDIO_API_DEFAULTS.AudioFilter.FilterType;
  const freq = clamp(filter.Frequency ?? AUDIO_API_DEFAULTS.AudioFilter.Frequency, 10, sampleRate * 0.49);
  const q = clamp(filter.Q ?? AUDIO_API_DEFAULTS.AudioFilter.Q, 0.05, 50);
  const gain = clamp(filter.Gain ?? AUDIO_API_DEFAULTS.AudioFilter.Gain, -80, 24);
  const spec = resolveFilterSpec(filterType);

  if (spec.isOnePole) {
    return freqs.map((f) => {
      const ratio = Math.max(0, f) / freq;
      return -10 * Math.log10(1 + ratio * ratio);
    });
  }

  const stage = makeBiquadCoeffs(spec.calcType, freq, q, gain, sampleRate);
  return freqs.map((f) => {
    const single = evalBiquadMagnitudeSq(stage, f, sampleRate);
    return spec.stages * 10 * Math.log10(Math.max(1e-12, single));
  });
}

function evalCompressorDb(
  threshold: number,
  ratio: number,
  makeupGain: number,
  bypass: boolean,
  x: number,
): number {
  if (bypass) return x;
  if (x <= threshold) return x + makeupGain;
  return threshold + (x - threshold) / ratio + makeupGain;
}

/**
 * Samples the static AudioCompressor transfer curve (input dB -> output dB).
 * Accepts either a single input dB value or an array of input dB values.
 */
export function sampleCompressorCurve(
  comp: Partial<AudioCompressorProps>,
  inputDb: number,
): number;
export function sampleCompressorCurve(
  comp: Partial<AudioCompressorProps>,
  inputDb: readonly number[],
): number[];
export function sampleCompressorCurve(
  comp: Partial<AudioCompressorProps>,
  inputDb: number | readonly number[],
): number | number[] {
  const threshold = clamp(comp.Threshold ?? AUDIO_API_DEFAULTS.AudioCompressor.Threshold, -100, 0);
  const ratio = Math.max(1, comp.Ratio ?? AUDIO_API_DEFAULTS.AudioCompressor.Ratio);
  const makeupGain = clamp(comp.MakeupGain ?? AUDIO_API_DEFAULTS.AudioCompressor.MakeupGain, -40, 40);
  const bypass = Boolean(comp.Bypass);

  if (Array.isArray(inputDb)) {
    return inputDb.map((x) => evalCompressorDb(threshold, ratio, makeupGain, bypass, x));
  }
  return evalCompressorDb(threshold, ratio, makeupGain, bypass, inputDb as number);
}

/**
 * Samples the static AudioLimiter transfer curve (brickwall ceiling at MaxLevel).
 */
export function sampleLimiterCurve(
  limiter: Partial<AudioLimiterProps>,
  inputDb: number,
): number;
export function sampleLimiterCurve(
  limiter: Partial<AudioLimiterProps>,
  inputDb: readonly number[],
): number[];
export function sampleLimiterCurve(
  limiter: Partial<AudioLimiterProps>,
  inputDb: number | readonly number[],
): number | number[] {
  const maxLevel = clamp(limiter.MaxLevel ?? AUDIO_API_DEFAULTS.AudioLimiter.MaxLevel, -80, 12);
  const bypass = Boolean(limiter.Bypass);

  if (Array.isArray(inputDb)) {
    return inputDb.map((x) => (bypass ? x : Math.min(x, maxLevel)));
  }
  return bypass ? (inputDb as number) : Math.min(inputDb as number, maxLevel);
}

function mulberry32(seed: number): () => number {
  let a = seed >>> 0;
  return () => {
    a = (a + 0x6d2b79f5) >>> 0;
    let t = Math.imul(a ^ (a >>> 15), 1 | a);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

/**
 * Generates deterministic algorithmic impulse response samples for AudioReverb.
 */
export function generateReverbImpulseData(
  props: Partial<AudioReverbProps>,
  sampleRate = 48000,
  channels = 2,
): Float32Array[] {
  const sr = Math.max(8000, sampleRate);
  const decayTime = clamp(props.DecayTime ?? AUDIO_API_DEFAULTS.AudioReverb.DecayTime, 0.05, 12);
  const decayRatio = clamp(props.DecayRatio ?? AUDIO_API_DEFAULTS.AudioReverb.DecayRatio, 0.05, 1);
  const density = clamp(props.Density ?? AUDIO_API_DEFAULTS.AudioReverb.Density, 0.1, 1);
  const diffusion = clamp(props.Diffusion ?? AUDIO_API_DEFAULTS.AudioReverb.Diffusion, 0.1, 1);
  const earlyDelay = clamp(props.EarlyDelayTime ?? AUDIO_API_DEFAULTS.AudioReverb.EarlyDelayTime, 0, 0.25);
  const lateDelay = clamp(props.LateDelayTime ?? AUDIO_API_DEFAULTS.AudioReverb.LateDelayTime, 0, 0.5);
  const highCut = clamp(props.HighCutFrequency ?? AUDIO_API_DEFAULTS.AudioReverb.HighCutFrequency, 200, sr * 0.48);

  const totalSamples = Math.max(64, Math.min(sr * 12, Math.round((earlyDelay + lateDelay + decayTime) * sr)));
  const earlyOffset = Math.round(earlyDelay * sr);
  const lateOffset = Math.min(totalSamples - 1, earlyOffset + Math.round(lateDelay * sr));
  const lpAlpha = clamp(1 - Math.exp((-2 * Math.PI * highCut) / sr), 0.02, 1);

  const chCount = Math.max(1, channels);
  const out: Float32Array[] = [];
  for (let ch = 0; ch < chCount; ch++) {
    const buf = new Float32Array(totalSamples);
    const rng = mulberry32(0x52455642 + ch * 1013);
    let lpState = 0;

    // Sparse early reflections scaled by density.
    const earlyTapCount = Math.max(2, Math.round(8 * density));
    for (let t = 0; t < earlyTapCount; t++) {
      const frac = (t + 1) / earlyTapCount;
      const idx = Math.min(totalSamples - 1, earlyOffset + Math.round(frac * Math.max(1, lateOffset - earlyOffset)));
      buf[idx] += (rng() * 2 - 1) * (0.45 * (1 - 0.35 * frac));
    }

    // Exponentially decaying diffused tail.
    const tailLen = Math.max(1, totalSamples - lateOffset);
    for (let i = lateOffset; i < totalSamples; i++) {
      const dt = (i - lateOffset) / sr;
      const env = Math.pow(10, (-3 * dt) / (decayTime * (0.5 + 0.5 * decayRatio)));
      const gate = rng() <= density ? 1 : 0.25;
      const noise = (rng() * 2 - 1) * env * gate * (0.5 + 0.5 * diffusion);
      lpState += lpAlpha * (noise - lpState);
      const blend = 1 - 0.5 * (i - lateOffset) / tailLen;
      buf[i] += lpState * blend;
    }

    out.push(buf);
  }
  return out;
}

interface AudioNodeHandle {
  input: AudioNode;
  output: AudioNode;
  dispose: () => void;
  update: (props: Record<string, unknown>, node: AudioGraphNode) => void;
}

function getGlobalAudioContextCtor(): (new () => AudioContext) | null {
  const g = globalThis as unknown as {
    AudioContext?: new () => AudioContext;
    webkitAudioContext?: new () => AudioContext;
  };
  return g.AudioContext ?? g.webkitAudioContext ?? null;
}

function setParamSmooth(param: AudioParam, value: number, ctx: AudioContext): void {
  if (!Number.isFinite(value)) return;
  try {
    if (typeof param.setTargetAtTime === 'function') {
      param.setTargetAtTime(value, ctx.currentTime, 0.01);
    } else {
      param.value = value;
    }
  } catch {
    param.value = value;
  }
}

function safeDisconnect(node: AudioNode | null | undefined): void {
  if (!node) return;
  try {
    node.disconnect();
  } catch {
    // Ignore nodes already disconnected or disposed.
  }
}

function safeConnect(source: AudioNode, target: AudioNode): void {
  try {
    source.connect(target);
  } catch {
    // Ignore duplicate or unsupported connections in mock/limited contexts.
  }
}

export class AudioApiGraph {
  private readonly nodes = new Map<string, AudioGraphNode>();
  private readonly wires = new Map<string, AudioGraphWire>();
  private readonly handles = new Map<string, AudioNodeHandle>();
  private readonly wireConnections = new Map<string, { sourceId: string; targetId: string }>();
  private readonly contextFactory: (() => AudioContext | null) | null;
  private context: AudioContext | null;
  private contextInitAttempted: boolean;
  private readonly fallbackSampleRate: number;

  constructor(options?: AudioApiGraphOptions) {
    this.context = options?.audioContext ?? null;
    this.contextFactory = options?.contextFactory ?? null;
    this.contextInitAttempted = options?.audioContext !== undefined;
    this.fallbackSampleRate = options?.sampleRate ?? 48000;
  }

  /**
   * Lazily resolves or initializes AudioContext. Returns null in headless Node
   * without throwing when WebAudio is unavailable.
   */
  public ensureContext(): AudioContext | null {
    if (this.context) return this.context;
    if (this.contextInitAttempted) return null;
    this.contextInitAttempted = true;

    try {
      if (this.contextFactory) {
        this.context = this.contextFactory();
      } else {
        const Ctor = getGlobalAudioContextCtor();
        this.context = Ctor ? new Ctor() : null;
      }
    } catch {
      this.context = null;
    }

    if (this.context) {
      this.materializeAllNodes();
      this.materializeAllWires();
    }
    return this.context;
  }

  public getContext(): AudioContext | null {
    return this.context;
  }

  public getSampleRate(): number {
    return this.context?.sampleRate ?? this.fallbackSampleRate;
  }

  public hasNode(id: string): boolean {
    return this.nodes.has(id);
  }

  public getNode(id: string): AudioGraphNode | undefined {
    return this.nodes.get(id);
  }

  public getNodes(): AudioGraphNode[] {
    return Array.from(this.nodes.values());
  }

  public getNodesByClass<K extends AudioApiNodeClass>(className: K): Array<AudioGraphNode<K>> {
    const out: Array<AudioGraphNode<K>> = [];
    for (const node of this.nodes.values()) {
      if (node.className === className) out.push(node as AudioGraphNode<K>);
    }
    return out;
  }

  public getWire(id: string): AudioGraphWire | undefined {
    return this.wires.get(id);
  }

  public getWires(): AudioGraphWire[] {
    return Array.from(this.wires.values());
  }

  public getIncomingWires(nodeId: string): AudioGraphWire[] {
    const out: AudioGraphWire[] = [];
    for (const wire of this.wires.values()) {
      if (wire.props.Connected && wire.props.TargetInstance === nodeId) {
        out.push(wire);
      }
    }
    return out;
  }

  public getOutgoingWires(nodeId: string): AudioGraphWire[] {
    const out: AudioGraphWire[] = [];
    for (const wire of this.wires.values()) {
      if (wire.props.Connected && wire.props.SourceInstance === nodeId) {
        out.push(wire);
      }
    }
    return out;
  }

  public getWebAudioNode(id: string): { input: AudioNode; output: AudioNode } | null {
    const h = this.handles.get(id);
    if (!h) return null;
    return { input: h.input, output: h.output };
  }

  public addNode<K extends AudioApiNodeClass>(
    id: string,
    className: K,
    props?: Partial<AudioNodePropsMap[K]>,
  ): AudioGraphNode<K> {
    if (this.nodes.has(id)) {
      this.removeNode(id);
    }
    const defaultProps = cloneDefaultProps(className);
    const merged = mergeProps(className, defaultProps, props as Record<string, unknown> | undefined);
    const node: AudioGraphNode<K> = {
      id,
      className,
      props: merged,
      position: { x: 0, y: 0, z: 0 },
      forward: { x: 0, y: 0, z: -1 },
      up: { x: 0, y: 1, z: 0 },
    };
    this.nodes.set(id, node);
    if (this.context) {
      this.createHandleForNode(node);
    }
    return node;
  }

  public upsertNode<K extends AudioApiNodeClass>(
    id: string,
    className: K,
    props?: Partial<AudioNodePropsMap[K]>,
  ): AudioGraphNode<K> {
    const existing = this.nodes.get(id);
    if (existing && existing.className === className) {
      this.updateNodeProps(id, props ?? {});
      return existing as AudioGraphNode<K>;
    }
    return this.addNode(id, className, props);
  }

  public updateNodeProps(id: string, partialProps: Record<string, unknown>): AudioGraphNode | undefined {
    const node = this.nodes.get(id);
    if (!node) return undefined;
    node.props = mergeProps(node.className, node.props, partialProps);
    const handle = this.handles.get(id);
    if (handle) {
      handle.update(node.props as unknown as Record<string, unknown>, node);
    }
    return node;
  }

  public removeNode(id: string): boolean {
    const node = this.nodes.get(id);
    if (!node) return false;

    for (const [wireId, wire] of this.wires.entries()) {
      if (wire.props.SourceInstance === id || wire.props.TargetInstance === id) {
        this.detachWireAudio(wireId);
        wire.props.Connected = false;
      }
    }

    const handle = this.handles.get(id);
    if (handle) {
      handle.dispose();
      this.handles.delete(id);
    }
    return this.nodes.delete(id);
  }

  public setNodeTransform(
    id: string,
    position: Partial<AudioVec3>,
    forward?: Partial<AudioVec3>,
    up?: Partial<AudioVec3>,
  ): boolean {
    const node = this.nodes.get(id);
    if (!node) return false;
    node.position = normalizeVec3(position, node.position);
    if (forward) node.forward = normalizeVec3(forward, node.forward);
    if (up) node.up = normalizeVec3(up, node.up);

    const handle = this.handles.get(id);
    if (handle) {
      handle.update(node.props as unknown as Record<string, unknown>, node);
    }
    return true;
  }

  public computeEmitterGain(emitterId: string, listenerId: string): number {
    const emitter = this.nodes.get(emitterId);
    const listener = this.nodes.get(listenerId);
    if (!emitter || emitter.className !== 'AudioEmitter' || !listener || listener.className !== 'AudioListener') {
      return 0;
    }
    const dx = emitter.position.x - listener.position.x;
    const dy = emitter.position.y - listener.position.y;
    const dz = emitter.position.z - listener.position.z;
    const distance = Math.sqrt(dx * dx + dy * dy + dz * dz);
    const props = emitter.props as AudioEmitterProps;
    return computeDistanceAttenuation(props.DistanceAttenuation, distance, {
      mode: props.DistanceAttenuationMode,
      minDistance: props.DistanceAttenuationBounds.min,
      maxDistance: props.DistanceAttenuationBounds.max,
    });
  }

  /**
   * Returns true if adding a directed edge sourceId -> targetId would introduce a cycle.
   */
  public wouldCreateCycle(sourceId: string, targetId: string, ignoreWireId?: string): boolean {
    if (sourceId === targetId) return true;
    const visited = new Set<string>();
    const stack: string[] = [targetId];
    while (stack.length > 0) {
      const current = stack.pop()!;
      if (current === sourceId) return true;
      if (visited.has(current)) continue;
      visited.add(current);

      for (const [wireId, wire] of this.wires.entries()) {
        if (ignoreWireId && wireId === ignoreWireId) continue;
        if (!wire.props.Connected) continue;
        if (wire.props.SourceInstance === current && wire.props.TargetInstance) {
          if (!visited.has(wire.props.TargetInstance)) {
            stack.push(wire.props.TargetInstance);
          }
        }
      }
    }
    return false;
  }

  public connectWire(wireId: string, props?: Partial<WireProps>): WireConnectResult {
    const existing = this.wires.get(wireId);
    if (existing) {
      this.detachWireAudio(wireId);
      existing.props.Connected = false;
    }

    const base = existing ? existing.props : cloneDefaultProps('Wire');
    const merged = mergeProps('Wire', base, props as Record<string, unknown> | undefined);
    merged.Connected = false;

    const wire: AudioGraphWire = { id: wireId, props: merged };
    this.wires.set(wireId, wire);

    const src = merged.SourceInstance;
    const dst = merged.TargetInstance;
    if (!src || !dst) {
      return { ok: false, reason: 'invalid-endpoints', wire };
    }
    if (!this.nodes.has(src)) {
      return { ok: false, reason: 'missing-source', wire };
    }
    if (!this.nodes.has(dst)) {
      return { ok: false, reason: 'missing-target', wire };
    }
    if (src === dst) {
      return { ok: false, reason: 'self-loop', wire };
    }
    if (this.wouldCreateCycle(src, dst, wireId)) {
      return { ok: false, reason: 'cycle', wire };
    }

    wire.props.Connected = true;
    if (this.context) {
      this.attachWireAudio(wireId, src, dst);
    }
    return { ok: true, wire };
  }

  public disconnectWire(wireId: string): boolean {
    const wire = this.wires.get(wireId);
    if (!wire) return false;
    this.detachWireAudio(wireId);
    wire.props.Connected = false;
    return this.wires.delete(wireId);
  }

  /**
   * Returns a topological ordering of connected graph nodes (sources before targets).
   */
  public getTopologicalOrder(): string[] {
    const inDegree = new Map<string, number>();
    const adj = new Map<string, string[]>();

    for (const id of this.nodes.keys()) {
      inDegree.set(id, 0);
      adj.set(id, []);
    }

    for (const wire of this.wires.values()) {
      if (!wire.props.Connected) continue;
      const src = wire.props.SourceInstance;
      const dst = wire.props.TargetInstance;
      if (!src || !dst || !this.nodes.has(src) || !this.nodes.has(dst)) continue;
      adj.get(src)!.push(dst);
      inDegree.set(dst, (inDegree.get(dst) ?? 0) + 1);
    }

    const queue: string[] = [];
    for (const [id, deg] of inDegree.entries()) {
      if (deg === 0) queue.push(id);
    }

    const order: string[] = [];
    while (queue.length > 0) {
      const current = queue.shift()!;
      order.push(current);
      const nextList = adj.get(current)!;
      for (let i = 0; i < nextList.length; i++) {
        const next = nextList[i];
        const nextDeg = (inDegree.get(next) ?? 0) - 1;
        inDegree.set(next, nextDeg);
        if (nextDeg === 0) queue.push(next);
      }
    }
    return order;
  }

  /**
   * Synchronizes the graph state from a flat list of Studio instances.
   * Nodes are reconciled before wires so order in the snapshot does not matter.
   */
  public syncFromInstances(instances: readonly StudioAudioInstanceSnapshot[]): AudioSyncSummary {
    const seenNodes = new Set<string>();
    const wireSnapshots: StudioAudioInstanceSnapshot[] = [];

    for (let i = 0; i < instances.length; i++) {
      const inst = instances[i];
      if (!inst || typeof inst.id !== 'string') continue;
      if (inst.className === 'Wire') {
        wireSnapshots.push(inst);
        continue;
      }
      if (!isAudioApiNodeClass(inst.className)) continue;
      const props = (inst.properties ?? inst.props ?? {}) as Partial<AudioNodePropsMap[typeof inst.className]>;
      this.upsertNode(inst.id, inst.className, props);
      if (inst.position || inst.forward || inst.up) {
        this.setNodeTransform(inst.id, inst.position ?? {}, inst.forward, inst.up);
      }
      seenNodes.add(inst.id);
    }

    let removedNodes = 0;
    for (const existingId of Array.from(this.nodes.keys())) {
      if (!seenNodes.has(existingId)) {
        this.removeNode(existingId);
        removedNodes++;
      }
    }

    const seenWires = new Set<string>();
    const rejectedWires: Array<{ id: string; reason: string }> = [];
    let connectedWires = 0;

    // Disconnect old wires first so changed topology cannot cause spurious cycles.
    for (const wireId of Array.from(this.wires.keys())) {
      this.detachWireAudio(wireId);
      const wire = this.wires.get(wireId);
      if (wire) wire.props.Connected = false;
    }

    for (let i = 0; i < wireSnapshots.length; i++) {
      const inst = wireSnapshots[i];
      seenWires.add(inst.id);
      const props = (inst.properties ?? inst.props ?? {}) as Partial<WireProps>;
      const result = this.connectWire(inst.id, props);
      if (result.ok) {
        connectedWires++;
      } else {
        rejectedWires.push({ id: inst.id, reason: result.reason });
      }
    }

    let removedWires = 0;
    for (const existingWireId of Array.from(this.wires.keys())) {
      if (!seenWires.has(existingWireId)) {
        this.disconnectWire(existingWireId);
        removedWires++;
      }
    }

    return {
      nodeCount: this.nodes.size,
      wireCount: this.wires.size,
      connectedWires,
      rejectedWires,
      removedNodes,
      removedWires,
    };
  }

  public dispose(): void {
    for (const wireId of Array.from(this.wireConnections.keys())) {
      this.detachWireAudio(wireId);
    }
    for (const handle of this.handles.values()) {
      handle.dispose();
    }
    this.handles.clear();
    this.wires.clear();
    this.nodes.clear();
    this.wireConnections.clear();
  }

  private materializeAllNodes(): void {
    for (const node of this.nodes.values()) {
      if (!this.handles.has(node.id)) {
        this.createHandleForNode(node);
      }
    }
  }

  private materializeAllWires(): void {
    for (const wire of this.wires.values()) {
      if (wire.props.Connected && wire.props.SourceInstance && wire.props.TargetInstance) {
        this.attachWireAudio(wire.id, wire.props.SourceInstance, wire.props.TargetInstance);
      }
    }
  }

  private attachWireAudio(wireId: string, sourceId: string, targetId: string): void {
    const srcHandle = this.handles.get(sourceId);
    const dstHandle = this.handles.get(targetId);
    if (!srcHandle || !dstHandle) return;
    safeConnect(srcHandle.output, dstHandle.input);
    this.wireConnections.set(wireId, { sourceId, targetId });
  }

  private detachWireAudio(wireId: string): void {
    const conn = this.wireConnections.get(wireId);
    if (!conn) return;
    const srcHandle = this.handles.get(conn.sourceId);
    const dstHandle = this.handles.get(conn.targetId);
    if (srcHandle && dstHandle) {
      try {
        srcHandle.output.disconnect(dstHandle.input);
      } catch {
        // Ignore if already disconnected.
      }
    }
    this.wireConnections.delete(wireId);
  }

  private createHandleForNode(node: AudioGraphNode): void {
    const ctx = this.context;
    if (!ctx) return;

    let handle: AudioNodeHandle;
    switch (node.className) {
      case 'AudioPlayer':
        handle = this.buildPlayerHandle(ctx, node.props as AudioPlayerProps);
        break;
      case 'AudioFader':
        handle = this.buildFaderHandle(ctx, node.props as AudioFaderProps);
        break;
      case 'AudioEqualizer':
        handle = this.buildEqualizerHandle(ctx, node.props as AudioEqualizerProps);
        break;
      case 'AudioFilter':
        handle = this.buildFilterHandle(ctx, node.props as AudioFilterProps);
        break;
      case 'AudioCompressor':
        handle = this.buildCompressorHandle(ctx, node.props as AudioCompressorProps);
        break;
      case 'AudioLimiter':
        handle = this.buildLimiterHandle(ctx, node.props as AudioLimiterProps);
        break;
      case 'AudioReverb':
        handle = this.buildReverbHandle(ctx, node.props as AudioReverbProps);
        break;
      case 'AudioEmitter':
        handle = this.buildEmitterHandle(ctx, node as AudioGraphNode<'AudioEmitter'>);
        break;
      case 'AudioListener':
        handle = this.buildListenerHandle(ctx, node as AudioGraphNode<'AudioListener'>);
        break;
      case 'AudioDeviceOutput':
        handle = this.buildDeviceOutputHandle(ctx);
        break;
    }

    this.handles.set(node.id, handle);
  }

  private buildPlayerHandle(ctx: AudioContext, initial: AudioPlayerProps): AudioNodeHandle {
    const gain = ctx.createGain();
    setParamSmooth(gain.gain, Math.max(0, initial.Volume), ctx);
    return {
      input: gain,
      output: gain,
      update: (props) => {
        const p = props as unknown as AudioPlayerProps;
        setParamSmooth(gain.gain, Math.max(0, p.Volume), ctx);
      },
      dispose: () => safeDisconnect(gain),
    };
  }

  private buildFaderHandle(ctx: AudioContext, initial: AudioFaderProps): AudioNodeHandle {
    const gain = ctx.createGain();
    setParamSmooth(gain.gain, initial.Bypass ? 1 : Math.max(0, initial.Volume), ctx);
    return {
      input: gain,
      output: gain,
      update: (props) => {
        const p = props as unknown as AudioFaderProps;
        setParamSmooth(gain.gain, p.Bypass ? 1 : Math.max(0, p.Volume), ctx);
      },
      dispose: () => safeDisconnect(gain),
    };
  }

  private buildEqualizerHandle(ctx: AudioContext, initial: AudioEqualizerProps): AudioNodeHandle {
    const low = ctx.createBiquadFilter();
    const mid = ctx.createBiquadFilter();
    const high = ctx.createBiquadFilter();
    low.type = 'lowshelf';
    mid.type = 'peaking';
    high.type = 'highshelf';
    safeConnect(low, mid);
    safeConnect(mid, high);

    const apply = (p: AudioEqualizerProps) => {
      const range = normalizeNumberRange(p.MidRange, AUDIO_API_DEFAULTS.AudioEqualizer.MidRange);
      const lowFreq = clamp(range.min, 20, ctx.sampleRate * 0.45);
      const highFreq = clamp(Math.max(lowFreq + 10, range.max), 40, ctx.sampleRate * 0.48);
      const midCenter = Math.sqrt(lowFreq * highFreq);
      const octaves = Math.max(0.25, Math.log2(highFreq / lowFreq));
      const midQ = clamp(Math.SQRT2 / (Math.pow(2, octaves / 2) - Math.pow(2, -octaves / 2)), 0.2, 8);

      setParamSmooth(low.frequency, lowFreq, ctx);
      setParamSmooth(mid.frequency, midCenter, ctx);
      setParamSmooth(mid.Q, midQ, ctx);
      setParamSmooth(high.frequency, highFreq, ctx);

      setParamSmooth(low.gain, p.Bypass ? 0 : clamp(p.LowGain, -80, 24), ctx);
      setParamSmooth(mid.gain, p.Bypass ? 0 : clamp(p.MidGain, -80, 24), ctx);
      setParamSmooth(high.gain, p.Bypass ? 0 : clamp(p.HighGain, -80, 24), ctx);
    };

    apply(initial);
    return {
      input: low,
      output: high,
      update: (props) => apply(props as unknown as AudioEqualizerProps),
      dispose: () => {
        safeDisconnect(low);
        safeDisconnect(mid);
        safeDisconnect(high);
      },
    };
  }

  private buildFilterHandle(ctx: AudioContext, initial: AudioFilterProps): AudioNodeHandle {
    const input = ctx.createGain();
    const output = ctx.createGain();
    let stages: BiquadFilterNode[] = [];

    const rebuildStages = (p: AudioFilterProps) => {
      for (let i = 0; i < stages.length; i++) safeDisconnect(stages[i]);
      safeDisconnect(input);
      stages = [];

      if (p.Bypass) {
        safeConnect(input, output);
        return;
      }

      const spec = resolveFilterSpec(p.FilterType);
      for (let i = 0; i < spec.stages; i++) {
        const bq = ctx.createBiquadFilter();
        bq.type = spec.webType;
        setParamSmooth(bq.frequency, clamp(p.Frequency, 10, ctx.sampleRate * 0.49), ctx);
        setParamSmooth(bq.Q, clamp(p.Q, 0.05, 50), ctx);
        setParamSmooth(bq.gain, clamp(p.Gain, -80, 24), ctx);
        stages.push(bq);
      }

      safeConnect(input, stages[0]);
      for (let i = 0; i < stages.length - 1; i++) {
        safeConnect(stages[i], stages[i + 1]);
      }
      safeConnect(stages[stages.length - 1], output);
    };

    rebuildStages(initial);
    return {
      input,
      output,
      update: (props) => rebuildStages(props as unknown as AudioFilterProps),
      dispose: () => {
        safeDisconnect(input);
        for (let i = 0; i < stages.length; i++) safeDisconnect(stages[i]);
        safeDisconnect(output);
      },
    };
  }

  private buildCompressorHandle(ctx: AudioContext, initial: AudioCompressorProps): AudioNodeHandle {
    const input = ctx.createGain();
    const comp = ctx.createDynamicsCompressor();
    const makeup = ctx.createGain();
    const output = ctx.createGain();

    const apply = (p: AudioCompressorProps) => {
      safeDisconnect(input);
      safeDisconnect(comp);
      safeDisconnect(makeup);
      if (p.Bypass) {
        safeConnect(input, output);
        return;
      }
      setParamSmooth(comp.threshold, clamp(p.Threshold, -100, 0), ctx);
      setParamSmooth(comp.ratio, clamp(p.Ratio, 1, 20), ctx);
      setParamSmooth(comp.attack, clamp(p.Attack, 0, 1), ctx);
      setParamSmooth(comp.release, clamp(p.Release, 0, 1), ctx);
      setParamSmooth(makeup.gain, dbToLinear(clamp(p.MakeupGain, -40, 40)), ctx);
      safeConnect(input, comp);
      safeConnect(comp, makeup);
      safeConnect(makeup, output);
    };

    apply(initial);
    return {
      input,
      output,
      update: (props) => apply(props as unknown as AudioCompressorProps),
      dispose: () => {
        safeDisconnect(input);
        safeDisconnect(comp);
        safeDisconnect(makeup);
        safeDisconnect(output);
      },
    };
  }

  private buildLimiterHandle(ctx: AudioContext, initial: AudioLimiterProps): AudioNodeHandle {
    const input = ctx.createGain();
    const comp = ctx.createDynamicsCompressor();
    const output = ctx.createGain();

    const apply = (p: AudioLimiterProps) => {
      safeDisconnect(input);
      safeDisconnect(comp);
      if (p.Bypass) {
        safeConnect(input, output);
        return;
      }
      setParamSmooth(comp.threshold, clamp(p.MaxLevel, -100, 0), ctx);
      setParamSmooth(comp.ratio, 20, ctx);
      setParamSmooth(comp.knee, 0, ctx);
      setParamSmooth(comp.attack, 0.001, ctx);
      setParamSmooth(comp.release, clamp(p.Release, 0.001, 1), ctx);
      safeConnect(input, comp);
      safeConnect(comp, output);
    };

    apply(initial);
    return {
      input,
      output,
      update: (props) => apply(props as unknown as AudioLimiterProps),
      dispose: () => {
        safeDisconnect(input);
        safeDisconnect(comp);
        safeDisconnect(output);
      },
    };
  }

  private buildReverbHandle(ctx: AudioContext, initial: AudioReverbProps): AudioNodeHandle {
    const input = ctx.createGain();
    const dry = ctx.createGain();
    const wet = ctx.createGain();
    const convolver = ctx.createConvolver();
    const output = ctx.createGain();

    safeConnect(input, dry);
    safeConnect(dry, output);
    safeConnect(input, convolver);
    safeConnect(convolver, wet);
    safeConnect(wet, output);

    const applyImpulse = (p: AudioReverbProps) => {
      if (typeof ctx.createBuffer !== 'function') return;
      const channels = generateReverbImpulseData(p, ctx.sampleRate, 2);
      const buffer = ctx.createBuffer(channels.length, channels[0].length, ctx.sampleRate);
      for (let ch = 0; ch < channels.length; ch++) {
        buffer.copyToChannel(channels[ch], ch);
      }
      convolver.buffer = buffer;
    };

    const apply = (p: AudioReverbProps) => {
      setParamSmooth(dry.gain, p.Bypass ? 1 : dbToLinear(p.DryLevel), ctx);
      setParamSmooth(wet.gain, p.Bypass ? 0 : dbToLinear(p.WetLevel), ctx);
      if (!p.Bypass) applyImpulse(p);
    };

    apply(initial);
    return {
      input,
      output,
      update: (props) => apply(props as unknown as AudioReverbProps),
      dispose: () => {
        safeDisconnect(input);
        safeDisconnect(dry);
        safeDisconnect(convolver);
        safeDisconnect(wet);
        safeDisconnect(output);
      },
    };
  }

  private buildEmitterHandle(ctx: AudioContext, node: AudioGraphNode<'AudioEmitter'>): AudioNodeHandle {
    const panner = ctx.createPanner();
    panner.panningModel = 'HRTF';

    const apply = (p: AudioEmitterProps, gNode: AudioGraphNode) => {
      const bounds = normalizeNumberRange(
        p.DistanceAttenuationBounds,
        AUDIO_API_DEFAULTS.AudioEmitter.DistanceAttenuationBounds,
      );
      panner.refDistance = Math.max(0.01, bounds.min);
      panner.maxDistance = Math.max(panner.refDistance + 0.01, bounds.max);
      panner.distanceModel =
        p.DistanceAttenuationMode === 'Linear' || p.DistanceAttenuationMode === 'LinearSquared'
          ? 'linear'
          : 'inverse';

      if (panner.positionX && panner.positionY && panner.positionZ) {
        setParamSmooth(panner.positionX, gNode.position.x, ctx);
        setParamSmooth(panner.positionY, gNode.position.y, ctx);
        setParamSmooth(panner.positionZ, gNode.position.z, ctx);
      } else if (typeof panner.setPosition === 'function') {
        panner.setPosition(gNode.position.x, gNode.position.y, gNode.position.z);
      }
      if (panner.orientationX && panner.orientationY && panner.orientationZ) {
        setParamSmooth(panner.orientationX, gNode.forward.x, ctx);
        setParamSmooth(panner.orientationY, gNode.forward.y, ctx);
        setParamSmooth(panner.orientationZ, gNode.forward.z, ctx);
      } else if (typeof panner.setOrientation === 'function') {
        panner.setOrientation(gNode.forward.x, gNode.forward.y, gNode.forward.z);
      }
    };

    apply(node.props, node);
    return {
      input: panner,
      output: panner,
      update: (props, gNode) => apply(props as unknown as AudioEmitterProps, gNode),
      dispose: () => safeDisconnect(panner),
    };
  }

  private buildListenerHandle(ctx: AudioContext, node: AudioGraphNode<'AudioListener'>): AudioNodeHandle {
    const gain = ctx.createGain();
    const apply = (gNode: AudioGraphNode) => {
      const listener = ctx.listener;
      if (!listener) return;
      if (listener.positionX && listener.positionY && listener.positionZ) {
        setParamSmooth(listener.positionX, gNode.position.x, ctx);
        setParamSmooth(listener.positionY, gNode.position.y, ctx);
        setParamSmooth(listener.positionZ, gNode.position.z, ctx);
      } else if (typeof listener.setPosition === 'function') {
        listener.setPosition(gNode.position.x, gNode.position.y, gNode.position.z);
      }
      if (listener.forwardX && listener.forwardY && listener.forwardZ) {
        setParamSmooth(listener.forwardX, gNode.forward.x, ctx);
        setParamSmooth(listener.forwardY, gNode.forward.y, ctx);
        setParamSmooth(listener.forwardZ, gNode.forward.z, ctx);
        if (listener.upX && listener.upY && listener.upZ) {
          setParamSmooth(listener.upX, gNode.up.x, ctx);
          setParamSmooth(listener.upY, gNode.up.y, ctx);
          setParamSmooth(listener.upZ, gNode.up.z, ctx);
        }
      } else if (typeof listener.setOrientation === 'function') {
        listener.setOrientation(
          gNode.forward.x,
          gNode.forward.y,
          gNode.forward.z,
          gNode.up.x,
          gNode.up.y,
          gNode.up.z,
        );
      }
    };

    apply(node);
    return {
      input: gain,
      output: gain,
      update: (_props, gNode) => apply(gNode),
      dispose: () => safeDisconnect(gain),
    };
  }

  private buildDeviceOutputHandle(ctx: AudioContext): AudioNodeHandle {
    const gain = ctx.createGain();
    if (ctx.destination) {
      safeConnect(gain, ctx.destination);
    }
    return {
      input: gain,
      output: gain,
      update: () => {
        // AudioDeviceOutput only routes into destination.
      },
      dispose: () => safeDisconnect(gain),
    };
  }
}
