/**
 * New Audio API & Legacy Sound WebAudio node graph engine and curve inspector helpers.
 *
 * Property names, ranges, and defaults follow Roblox Studio 0.751 ReflectionMetadata.xml
 * and Full-API-Dump.json for:
 * Sound, SoundGroup, AudioPlayer, AudioEmitter, AudioListener, AudioDeviceOutput,
 * AudioDeviceInput, AudioEqualizer, AudioCompressor, AudioReverb, AudioFader,
 * AudioFilter, AudioLimiter, AudioChorus, AudioDistortion, AudioEcho, AudioFlanger,
 * AudioPitchShifter, Wire.
 */

export type AudioApiNodeClass =
  | 'Sound'
  | 'SoundGroup'
  | 'AudioPlayer'
  | 'AudioEmitter'
  | 'AudioListener'
  | 'AudioDeviceOutput'
  | 'AudioDeviceInput'
  | 'AudioEqualizer'
  | 'AudioCompressor'
  | 'AudioReverb'
  | 'AudioFDNReverb'
  | 'AudioFader'
  | 'AudioFilter'
  | 'AudioLimiter'
  | 'AudioGate'
  | 'AudioChorus'
  | 'AudioDistortion'
  | 'AudioEcho'
  | 'AudioFlanger'
  | 'AudioPitchShifter'
  | 'AudioTremolo'
  | 'AudioAnalyzer'
  | 'AudioChannelMixer'
  | 'AudioChannelSplitter'
  | 'AudioTextToSpeech'
  | 'AudioWindSynthesizer'
  | 'AudioRecorder'
  | 'AudioSpeechToText'
  | 'ChorusSoundEffect'
  | 'CompressorSoundEffect'
  | 'DistortionSoundEffect'
  | 'EchoSoundEffect'
  | 'EqualizerSoundEffect'
  | 'FlangeSoundEffect'
  | 'PitchShiftSoundEffect'
  | 'ReverbSoundEffect'
  | 'TremoloSoundEffect';

export type AudioApiClass = AudioApiNodeClass | 'Wire';

export type RollOffMode = 'Inverse' | 'InverseTapered' | 'Linear' | 'LinearSquared';

export type AccessModifierType = 'Allow' | 'Deny';

export type AudioWindowSize = 'Small' | 'Medium' | 'Large' | 'VeryLarge';

export type AudioChannelLayout =
  | 'Mono'
  | 'Stereo'
  | 'Quad'
  | 'Surround_5'
  | 'Surround_5_1'
  | 'Surround_7_1'
  | 'Surround_7_1_4';

export type AmbientReverbType =
  | 'NoReverb'
  | 'GenericReverb'
  | 'PaddedCell'
  | 'Room'
  | 'Bathroom'
  | 'LivingRoom'
  | 'StoneRoom'
  | 'Auditorium'
  | 'ConcertHall'
  | 'Cave'
  | 'Arena'
  | 'Hangar'
  | 'CarpettedHallway'
  | 'Hallway'
  | 'StoneCorridor'
  | 'Alley'
  | 'Forest'
  | 'City'
  | 'Mountains'
  | 'Quarry'
  | 'Plain'
  | 'ParkingLot'
  | 'SewerPipe'
  | 'UnderWater';

export type VolumetricAudioType = 'Disabled' | 'Automatic' | 'Enabled';

export interface SoundServiceConfig {
  AmbientReverb: AmbientReverbType;
  DistanceFactor: number;
  DopplerScale: number;
  RespectFilteringEnabled: boolean;
  RolloffScale: number;
  VolumetricAudio: VolumetricAudioType;
}

export interface SpatialAudioLink {
  emitterId: string;
  listenerId: string;
  distance: number;
  gain: number;
  group: string;
}

export interface StereoPanResult {
  pan: number;
  leftGain: number;
  rightGain: number;
  attenuation: number;
}

export interface AudioPropertyRangeSpec {
  min: number;
  max: number;
  numTicks: number;
  scaling?: 'Linear' | 'Square';
}

export interface AudioPinLayout {
  inputs: readonly string[];
  outputs: readonly string[];
}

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

export interface SoundProps {
  EmitterSize: number;
  IsLoaded: boolean;
  IsPaused: boolean;
  IsPlaying: boolean;
  LoopRegion: NumberRangeLike;
  Looped: boolean;
  MaxDistance: number;
  PlayOnRemove: boolean;
  PlaybackRegion: NumberRangeLike;
  PlaybackRegionsEnabled: boolean;
  PlaybackSpeed: number;
  Playing: boolean;
  RollOffMaxDistance: number;
  RollOffMinDistance: number;
  RollOffMode: RollOffMode;
  SoundGroup: string | null;
  SoundId: string;
  TimeLength: number;
  TimePosition: number;
  Volume: number;
}

export interface SoundGroupProps {
  Volume: number;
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

export interface AudioDeviceInputProps {
  AccessType: AccessModifierType;
  Active: boolean;
  IsReady: boolean;
  Muted: boolean;
  Player: string | null;
  Volume: number;
}

export interface AudioChorusProps {
  Bypass: boolean;
  Depth: number;
  Mix: number;
  Rate: number;
}

export interface AudioDistortionProps {
  Bypass: boolean;
  Level: number;
}

export interface AudioEchoProps {
  Bypass: boolean;
  DelayTime: number;
  DryLevel: number;
  Feedback: number;
  WetLevel: number;
}

export interface AudioFlangerProps {
  Bypass: boolean;
  Depth: number;
  Mix: number;
  Rate: number;
}

export interface AudioPitchShifterProps {
  Bypass: boolean;
  Pitch: number;
  WindowSize: AudioWindowSize;
}

export interface AudioGateProps {
  Attack: number;
  Bypass: boolean;
  Release: number;
  Threshold: number;
}

export interface AudioTremoloProps {
  Bypass: boolean;
  Depth: number;
  Duty: number;
  Frequency: number;
  Shape: number;
  Skew: number;
  Square: number;
}

export interface AudioAnalyzerProps {
  PeakLevel: number;
  RmsLevel: number;
  SpectrumEnabled: boolean;
  WindowSize: AudioWindowSize;
}

export interface AudioChannelMixerProps {
  Layout: AudioChannelLayout;
}

export interface AudioChannelSplitterProps {
  Layout: AudioChannelLayout;
}

export interface AudioFDNReverbProps {
  Bypass: boolean;
  Dry: number;
  RoomSize: number;
  Wet: number;
}

export interface AudioTextToSpeechProps {
  IsLoaded: boolean;
  IsPlaying: boolean;
  Looping: boolean;
  Pitch: number;
  PlaybackSpeed: number;
  Speed: number;
  Text: string;
  TimeLength: number;
  TimePosition: number;
  VoiceId: string;
  Volume: number;
}

export interface AudioWindSynthesizerProps {
  Gustiness: number;
  Intensity: number;
  IsPlaying: boolean;
  Pitch: number;
  Volume: number;
}

export interface AudioRecorderProps {
  IsRecording: boolean;
}

export interface AudioSpeechToTextProps {
  Enabled: boolean;
  Text: string;
}

export interface ChorusSoundEffectProps {
  Depth: number;
  Enabled: boolean;
  Mix: number;
  Priority: number;
  Rate: number;
}

export interface CompressorSoundEffectProps {
  Attack: number;
  Enabled: boolean;
  GainMakeup: number;
  Priority: number;
  Ratio: number;
  Release: number;
  SideChain: string | null;
  Threshold: number;
}

export interface DistortionSoundEffectProps {
  Enabled: boolean;
  Level: number;
  Priority: number;
}

export interface EchoSoundEffectProps {
  Delay: number;
  DryLevel: number;
  Enabled: boolean;
  Feedback: number;
  Priority: number;
  WetLevel: number;
}

export interface EqualizerSoundEffectProps {
  Enabled: boolean;
  HighGain: number;
  LowGain: number;
  MidGain: number;
  Priority: number;
}

export interface FlangeSoundEffectProps {
  Depth: number;
  Enabled: boolean;
  Mix: number;
  Priority: number;
  Rate: number;
}

export interface PitchShiftSoundEffectProps {
  Enabled: boolean;
  Octave: number;
  Priority: number;
}

export interface ReverbSoundEffectProps {
  DecayTime: number;
  Density: number;
  Diffusion: number;
  DryLevel: number;
  Enabled: boolean;
  Priority: number;
  WetLevel: number;
}

export interface TremoloSoundEffectProps {
  Depth: number;
  Duty: number;
  Enabled: boolean;
  Frequency: number;
  Priority: number;
}

export type AudioTransportEventType =
  | 'Played'
  | 'Paused'
  | 'Stopped'
  | 'Ended'
  | 'Loaded'
  | 'LoadFailed';

export interface AudioTransportEvent {
  type: AudioTransportEventType;
  nodeId: string;
  className: 'AudioPlayer' | 'Sound';
  timePosition: number;
  timeLength: number;
  url?: string;
  error?: string;
}

export interface LoadNodeAudioOptions {
  basePath?: string;
  fetchFn?: typeof fetch;
  signal?: AbortSignal;
  forceReload?: boolean;
}

export interface AudioGraphStats {
  nodeCount: number;
  wireCount: number;
  connectedWireCount: number;
  spatialLinkCount: number;
  activeSourceCount: number;
  masterMuted: boolean;
  contextState: AudioContextState | 'headless';
}

export type AudioClassCategory =
  | 'Source'
  | 'Spatial'
  | 'Effect'
  | 'Routing'
  | 'Output'
  | 'Analysis'
  | 'Legacy';

export interface AudioGraphDiagnostic {
  severity: 'warning' | 'error';
  code:
    | 'disconnected-wire'
    | 'invalid-pins'
    | 'self-loop'
    | 'dangling-ref'
    | 'unmatched-emitter'
    | 'unmatched-listener'
    | 'empty-asset';
  targetId: string;
  message: string;
}

export interface AudioAnalyzerMetrics {
  peakLevel: number;
  rmsLevel: number;
  spectrum: Float32Array;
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
  Sound: SoundProps;
  SoundGroup: SoundGroupProps;
  AudioPlayer: AudioPlayerProps;
  AudioEmitter: AudioEmitterProps;
  AudioListener: AudioListenerProps;
  AudioDeviceOutput: AudioDeviceOutputProps;
  AudioDeviceInput: AudioDeviceInputProps;
  AudioEqualizer: AudioEqualizerProps;
  AudioCompressor: AudioCompressorProps;
  AudioReverb: AudioReverbProps;
  AudioFDNReverb: AudioFDNReverbProps;
  AudioFader: AudioFaderProps;
  AudioFilter: AudioFilterProps;
  AudioLimiter: AudioLimiterProps;
  AudioGate: AudioGateProps;
  AudioChorus: AudioChorusProps;
  AudioDistortion: AudioDistortionProps;
  AudioEcho: AudioEchoProps;
  AudioFlanger: AudioFlangerProps;
  AudioPitchShifter: AudioPitchShifterProps;
  AudioTremolo: AudioTremoloProps;
  AudioAnalyzer: AudioAnalyzerProps;
  AudioChannelMixer: AudioChannelMixerProps;
  AudioChannelSplitter: AudioChannelSplitterProps;
  AudioTextToSpeech: AudioTextToSpeechProps;
  AudioWindSynthesizer: AudioWindSynthesizerProps;
  AudioRecorder: AudioRecorderProps;
  AudioSpeechToText: AudioSpeechToTextProps;
  ChorusSoundEffect: ChorusSoundEffectProps;
  CompressorSoundEffect: CompressorSoundEffectProps;
  DistortionSoundEffect: DistortionSoundEffectProps;
  EchoSoundEffect: EchoSoundEffectProps;
  EqualizerSoundEffect: EqualizerSoundEffectProps;
  FlangeSoundEffect: FlangeSoundEffectProps;
  PitchShiftSoundEffect: PitchShiftSoundEffectProps;
  ReverbSoundEffect: ReverbSoundEffectProps;
  TremoloSoundEffect: TremoloSoundEffectProps;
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
      reason:
        | 'self-loop'
        | 'cycle'
        | 'missing-source'
        | 'missing-target'
        | 'invalid-endpoints'
        | 'invalid-pins';
      wire: AudioGraphWire;
    };

export interface WireConnectOptions {
  validatePins?: boolean;
}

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
  'Sound',
  'SoundGroup',
  'AudioPlayer',
  'AudioEmitter',
  'AudioListener',
  'AudioDeviceOutput',
  'AudioDeviceInput',
  'AudioEqualizer',
  'AudioCompressor',
  'AudioReverb',
  'AudioFDNReverb',
  'AudioFader',
  'AudioFilter',
  'AudioLimiter',
  'AudioGate',
  'AudioChorus',
  'AudioDistortion',
  'AudioEcho',
  'AudioFlanger',
  'AudioPitchShifter',
  'AudioTremolo',
  'AudioAnalyzer',
  'AudioChannelMixer',
  'AudioChannelSplitter',
  'AudioTextToSpeech',
  'AudioWindSynthesizer',
  'AudioRecorder',
  'AudioSpeechToText',
  'ChorusSoundEffect',
  'CompressorSoundEffect',
  'DistortionSoundEffect',
  'EchoSoundEffect',
  'EqualizerSoundEffect',
  'FlangeSoundEffect',
  'PitchShiftSoundEffect',
  'ReverbSoundEffect',
  'TremoloSoundEffect',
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

export type LegacySoundEffectClass =
  | 'ChorusSoundEffect'
  | 'CompressorSoundEffect'
  | 'DistortionSoundEffect'
  | 'EchoSoundEffect'
  | 'EqualizerSoundEffect'
  | 'FlangeSoundEffect'
  | 'PitchShiftSoundEffect'
  | 'ReverbSoundEffect'
  | 'TremoloSoundEffect';

const LEGACY_SOUND_EFFECT_SET = new Set<string>([
  'ChorusSoundEffect',
  'CompressorSoundEffect',
  'DistortionSoundEffect',
  'EchoSoundEffect',
  'EqualizerSoundEffect',
  'FlangeSoundEffect',
  'PitchShiftSoundEffect',
  'ReverbSoundEffect',
  'TremoloSoundEffect',
]);

export function isLegacySoundEffectClass(className: string): className is LegacySoundEffectClass {
  return LEGACY_SOUND_EFFECT_SET.has(className);
}

export function getAudioClassCategory(className: AudioApiClass): AudioClassCategory {
  if (className === 'Wire' || className === 'AudioChannelMixer' || className === 'AudioChannelSplitter') {
    return 'Routing';
  }
  if (className === 'Sound' || className === 'SoundGroup' || isLegacySoundEffectClass(className)) {
    return 'Legacy';
  }
  if (
    className === 'AudioPlayer' ||
    className === 'AudioDeviceInput' ||
    className === 'AudioTextToSpeech' ||
    className === 'AudioWindSynthesizer'
  ) {
    return 'Source';
  }
  if (className === 'AudioEmitter' || className === 'AudioListener') {
    return 'Spatial';
  }
  if (className === 'AudioDeviceOutput') {
    return 'Output';
  }
  if (className === 'AudioAnalyzer' || className === 'AudioRecorder' || className === 'AudioSpeechToText') {
    return 'Analysis';
  }
  return 'Effect';
}

export function getAudioPropertyRange(
  className: AudioApiNodeClass,
  propertyName: string,
): AudioPropertyRangeSpec | null {
  const table = AUDIO_API_PROPERTY_RANGES[className];
  if (!table || !Object.prototype.hasOwnProperty.call(table, propertyName)) return null;
  return table[propertyName];
}

/**
 * Converts a normalized slider position `t` in [0, 1] into a property value using
 * Roblox Studio 0.751 `ReflectionMetadata.xml` `SliderScaling` (`Linear` or `Square`).
 */
export function sliderPositionToPropertyValue(range: AudioPropertyRangeSpec, t: number): number {
  const u = clamp(t, 0, 1);
  const scaled = range.scaling === 'Square' ? u * u : u;
  return range.min + (range.max - range.min) * scaled;
}

/**
 * Converts a property value into a normalized slider position `t` in [0, 1] using
 * Roblox Studio 0.751 `ReflectionMetadata.xml` `SliderScaling` (`Linear` or `Square`).
 */
export function propertyValueToSliderPosition(range: AudioPropertyRangeSpec, value: number): number {
  const span = range.max - range.min;
  if (!Number.isFinite(span) || span <= 0) return 0;
  const norm = clamp((clamp(value, range.min, range.max) - range.min) / span, 0, 1);
  return range.scaling === 'Square' ? Math.sqrt(norm) : norm;
}

export const SOUND_SERVICE_DEFAULTS: SoundServiceConfig = {
  AmbientReverb: 'NoReverb',
  DistanceFactor: 3.33,
  DopplerScale: 1,
  RespectFilteringEnabled: true,
  RolloffScale: 1,
  VolumetricAudio: 'Automatic',
};

export const AUDIO_API_DEFAULTS: AudioApiPropsMap = {
  Sound: {
    EmitterSize: 10,
    IsLoaded: false,
    IsPaused: false,
    IsPlaying: false,
    LoopRegion: { min: 0, max: 60000 },
    Looped: false,
    MaxDistance: 10000,
    PlayOnRemove: false,
    PlaybackRegion: { min: 0, max: 60000 },
    PlaybackRegionsEnabled: false,
    PlaybackSpeed: 1,
    Playing: false,
    RollOffMaxDistance: 10000,
    RollOffMinDistance: 10,
    RollOffMode: 'Inverse',
    SoundGroup: null,
    SoundId: '',
    TimeLength: 0,
    TimePosition: 0,
    Volume: 0.5,
  },
  SoundGroup: {
    Volume: 0.5,
  },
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
  AudioDeviceInput: {
    AccessType: 'Deny',
    Active: true,
    IsReady: false,
    Muted: false,
    Player: null,
    Volume: 1,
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
  AudioChorus: {
    Bypass: false,
    Depth: 0.45,
    Mix: 0.85,
    Rate: 5,
  },
  AudioDistortion: {
    Bypass: false,
    Level: 0.5,
  },
  AudioEcho: {
    Bypass: false,
    DelayTime: 1,
    DryLevel: 0,
    Feedback: 0.5,
    WetLevel: 0,
  },
  AudioFlanger: {
    Bypass: false,
    Depth: 0.45,
    Mix: 0.85,
    Rate: 5,
  },
  AudioPitchShifter: {
    Bypass: false,
    Pitch: 1,
    WindowSize: 'Medium',
  },
  AudioGate: {
    Attack: 0.01,
    Bypass: false,
    Release: 0.1,
    Threshold: -40,
  },
  AudioTremolo: {
    Bypass: false,
    Depth: 0.5,
    Duty: 0.5,
    Frequency: 5,
    Shape: 0.5,
    Skew: 0,
    Square: 0,
  },
  AudioAnalyzer: {
    PeakLevel: 0,
    RmsLevel: 0,
    SpectrumEnabled: true,
    WindowSize: 'Medium',
  },
  AudioChannelMixer: {
    Layout: 'Stereo',
  },
  AudioChannelSplitter: {
    Layout: 'Stereo',
  },
  AudioFDNReverb: {
    Bypass: false,
    Dry: 0,
    RoomSize: 10,
    Wet: -6,
  },
  AudioTextToSpeech: {
    IsLoaded: false,
    IsPlaying: false,
    Looping: false,
    Pitch: 0,
    PlaybackSpeed: 1,
    Speed: 1,
    Text: '',
    TimeLength: 0,
    TimePosition: 0,
    VoiceId: '1',
    Volume: 1,
  },
  AudioWindSynthesizer: {
    Gustiness: 0.5,
    Intensity: 0.5,
    IsPlaying: false,
    Pitch: 1,
    Volume: 1,
  },
  AudioRecorder: {
    IsRecording: false,
  },
  AudioSpeechToText: {
    Enabled: false,
    Text: '',
  },
  ChorusSoundEffect: {
    Depth: 0.15,
    Enabled: true,
    Mix: 0.5,
    Priority: 0,
    Rate: 0.5,
  },
  CompressorSoundEffect: {
    Attack: 0.1,
    Enabled: true,
    GainMakeup: 0,
    Priority: 0,
    Ratio: 40,
    Release: 0.1,
    SideChain: null,
    Threshold: -40,
  },
  DistortionSoundEffect: {
    Enabled: true,
    Level: 0.75,
    Priority: 0,
  },
  EchoSoundEffect: {
    Delay: 1,
    DryLevel: 0,
    Enabled: true,
    Feedback: 0.5,
    Priority: 0,
    WetLevel: 0,
  },
  EqualizerSoundEffect: {
    Enabled: true,
    HighGain: 0,
    LowGain: -20,
    MidGain: -10,
    Priority: 0,
  },
  FlangeSoundEffect: {
    Depth: 0.45,
    Enabled: true,
    Mix: 0.85,
    Priority: 0,
    Rate: 5,
  },
  PitchShiftSoundEffect: {
    Enabled: true,
    Octave: 1.25,
    Priority: 0,
  },
  ReverbSoundEffect: {
    DecayTime: 1.5,
    Density: 1,
    Diffusion: 1,
    DryLevel: -6,
    Enabled: true,
    Priority: 0,
    WetLevel: 0,
  },
  TremoloSoundEffect: {
    Depth: 1,
    Duty: 0.5,
    Enabled: true,
    Frequency: 5,
    Priority: 0,
  },
  Wire: {
    Connected: false,
    SourceInstance: null,
    SourceName: 'Output',
    TargetInstance: null,
    TargetName: 'Input',
  },
};

export const AUDIO_API_PROPERTY_RANGES: Readonly<
  Partial<Record<AudioApiNodeClass, Readonly<Record<string, AudioPropertyRangeSpec>>>>
> = {
  Sound: {
    Volume: { min: 0, max: 10, numTicks: 1000, scaling: 'Square' },
    PlaybackSpeed: { min: 0, max: 20, numTicks: 1000, scaling: 'Square' },
  },
  SoundGroup: {
    Volume: { min: 0, max: 10, numTicks: 1000, scaling: 'Square' },
  },
  AudioPlayer: {
    Volume: { min: 0, max: 10, numTicks: 1000, scaling: 'Square' },
    PlaybackSpeed: { min: 0, max: 20, numTicks: 1000, scaling: 'Square' },
  },
  AudioDeviceInput: {
    Volume: { min: 0, max: 3, numTicks: 100, scaling: 'Square' },
  },
  AudioFader: {
    Volume: { min: 0, max: 3, numTicks: 100, scaling: 'Square' },
  },
  AudioEqualizer: {
    MidRange: { min: 200, max: 20000, numTicks: 20000, scaling: 'Square' },
    LowGain: { min: -80, max: 10, numTicks: 1000 },
    MidGain: { min: -80, max: 10, numTicks: 1000 },
    HighGain: { min: -80, max: 10, numTicks: 1000 },
  },
  AudioFilter: {
    Frequency: { min: 20, max: 22000, numTicks: 1000, scaling: 'Square' },
    Gain: { min: -30, max: 30, numTicks: 1000 },
    Q: { min: 0.1, max: 10, numTicks: 1000, scaling: 'Square' },
  },
  AudioCompressor: {
    Attack: { min: 0.0001, max: 0.5, numTicks: 100 },
    MakeupGain: { min: -30, max: 30, numTicks: 1000 },
    Ratio: { min: 1, max: 50, numTicks: 1000 },
    Release: { min: 0.01, max: 5, numTicks: 100 },
    Threshold: { min: -60, max: 0, numTicks: 1000 },
  },
  AudioLimiter: {
    MaxLevel: { min: -12, max: 0, numTicks: 1000 },
    Release: { min: 0.001, max: 1, numTicks: 1000 },
  },
  AudioGate: {
    Attack: { min: 0.001, max: 5, numTicks: 1000, scaling: 'Square' },
    Release: { min: 0.001, max: 5, numTicks: 1000, scaling: 'Square' },
    Threshold: { min: -80, max: 30, numTicks: 1000 },
  },
  AudioReverb: {
    Density: { min: 0, max: 1, numTicks: 100 },
    Diffusion: { min: 0, max: 1, numTicks: 100 },
    ReferenceFrequency: { min: 20, max: 20000, numTicks: 20000, scaling: 'Square' },
    DecayRatio: { min: 0.1, max: 1, numTicks: 100 },
    DecayTime: { min: 0.1, max: 20, numTicks: 1000 },
    EarlyDelayTime: { min: 0, max: 0.1, numTicks: 100 },
    LateDelayTime: { min: 0, max: 0.1, numTicks: 100 },
    HighCutFrequency: { min: 20, max: 20000, numTicks: 20000, scaling: 'Square' },
    LowShelfFrequency: { min: 20, max: 20000, numTicks: 20000, scaling: 'Square' },
    LowShelfGain: { min: -36, max: 12, numTicks: 1000 },
    DryLevel: { min: -80, max: 20, numTicks: 1000 },
    WetLevel: { min: -80, max: 20, numTicks: 1000 },
  },
  AudioFDNReverb: {
    Wet: { min: -80, max: 20, numTicks: 1000 },
    Dry: { min: -80, max: 20, numTicks: 1000 },
    RoomSize: { min: 0.1, max: 1000, numTicks: 1000, scaling: 'Square' },
  },
  AudioChorus: {
    Depth: { min: 0, max: 1, numTicks: 100 },
    Mix: { min: 0, max: 1, numTicks: 100 },
    Rate: { min: 0, max: 20, numTicks: 1000, scaling: 'Square' },
  },
  AudioDistortion: {
    Level: { min: 0, max: 1, numTicks: 100 },
  },
  AudioEcho: {
    DelayTime: { min: 0.001, max: 5, numTicks: 100 },
    Feedback: { min: 0, max: 1, numTicks: 100 },
    DryLevel: { min: -80, max: 10, numTicks: 1000 },
    WetLevel: { min: -80, max: 10, numTicks: 1000 },
  },
  AudioFlanger: {
    Depth: { min: 0, max: 1, numTicks: 100 },
    Mix: { min: 0, max: 1, numTicks: 100 },
    Rate: { min: 0, max: 20, numTicks: 1000, scaling: 'Square' },
  },
  AudioPitchShifter: {
    Pitch: { min: 0.5, max: 2, numTicks: 100, scaling: 'Square' },
  },
  AudioTremolo: {
    Depth: { min: 0, max: 1, numTicks: 100 },
    Duty: { min: 0, max: 1, numTicks: 100 },
    Frequency: { min: 0, max: 20, numTicks: 1000, scaling: 'Square' },
    Shape: { min: 0, max: 1, numTicks: 1000 },
    Skew: { min: -1, max: 1, numTicks: 1000 },
    Square: { min: 0, max: 1, numTicks: 1000 },
  },
  AudioTextToSpeech: {
    Pitch: { min: -12, max: 12, numTicks: 240, scaling: 'Square' },
    PlaybackSpeed: { min: 0, max: 20, numTicks: 1000, scaling: 'Square' },
    Speed: { min: 0.5, max: 2, numTicks: 100, scaling: 'Square' },
    Volume: { min: 0, max: 3, numTicks: 100, scaling: 'Square' },
  },
  AudioWindSynthesizer: {
    Volume: { min: 0, max: 3, numTicks: 100, scaling: 'Square' },
  },
  ChorusSoundEffect: {
    Mix: { min: 0, max: 1, numTicks: 100 },
    Rate: { min: 0, max: 20, numTicks: 100 },
    Depth: { min: 0, max: 1, numTicks: 100 },
  },
  CompressorSoundEffect: {
    Threshold: { min: -80, max: 0, numTicks: 100 },
    Attack: { min: 0.001, max: 1, numTicks: 100 },
    Release: { min: 0.001, max: 5, numTicks: 100 },
    Ratio: { min: 1, max: 50, numTicks: 100 },
    GainMakeup: { min: -30, max: 30, numTicks: 100 },
  },
  DistortionSoundEffect: {
    Level: { min: 0, max: 1, numTicks: 100 },
  },
  EchoSoundEffect: {
    Delay: { min: 0.01, max: 5, numTicks: 100 },
    Feedback: { min: 0, max: 1, numTicks: 100 },
    DryLevel: { min: -80, max: 10, numTicks: 100 },
    WetLevel: { min: -80, max: 10, numTicks: 100 },
  },
  EqualizerSoundEffect: {
    LowGain: { min: -80, max: 10, numTicks: 100 },
    MidGain: { min: -80, max: 10, numTicks: 100 },
    HighGain: { min: -80, max: 10, numTicks: 100 },
  },
  FlangeSoundEffect: {
    Mix: { min: 0, max: 1, numTicks: 100 },
    Depth: { min: 0.01, max: 1, numTicks: 100 },
    Rate: { min: 0, max: 20, numTicks: 100 },
  },
  PitchShiftSoundEffect: {
    Octave: { min: 0.5, max: 2, numTicks: 100 },
  },
  ReverbSoundEffect: {
    DecayTime: { min: 0.1, max: 20, numTicks: 100 },
    Diffusion: { min: 0, max: 1, numTicks: 100 },
    Density: { min: 0, max: 1, numTicks: 100 },
    DryLevel: { min: -80, max: 20, numTicks: 100 },
    WetLevel: { min: -80, max: 20, numTicks: 100 },
  },
  TremoloSoundEffect: {
    Frequency: { min: 0.1, max: 20, numTicks: 100 },
    Depth: { min: 0, max: 1, numTicks: 100 },
    Duty: { min: 0, max: 1, numTicks: 100 },
  },
};

export const AUDIO_API_PIN_LAYOUTS: Readonly<Record<AudioApiNodeClass, AudioPinLayout>> = {
  Sound: { inputs: [], outputs: ['Output'] },
  SoundGroup: { inputs: ['Input'], outputs: ['Output'] },
  AudioPlayer: { inputs: [], outputs: ['Output'] },
  AudioDeviceInput: { inputs: [], outputs: ['Output'] },
  AudioTextToSpeech: { inputs: [], outputs: ['Output'] },
  AudioWindSynthesizer: { inputs: [], outputs: ['Output'] },
  AudioEmitter: { inputs: ['Input'], outputs: [] },
  AudioListener: { inputs: [], outputs: ['Output'] },
  AudioDeviceOutput: { inputs: ['Input'], outputs: [] },
  AudioAnalyzer: { inputs: ['Input'], outputs: [] },
  AudioRecorder: { inputs: ['Input'], outputs: [] },
  AudioSpeechToText: { inputs: ['Input'], outputs: [] },
  AudioFader: { inputs: ['Input'], outputs: ['Output'] },
  AudioEqualizer: { inputs: ['Input'], outputs: ['Output'] },
  AudioFilter: { inputs: ['Input'], outputs: ['Output'] },
  AudioCompressor: { inputs: ['Input', 'Sidechain'], outputs: ['Output'] },
  AudioLimiter: { inputs: ['Input'], outputs: ['Output'] },
  AudioGate: { inputs: ['Input', 'Sidechain'], outputs: ['Output'] },
  AudioReverb: { inputs: ['Input'], outputs: ['Output'] },
  AudioFDNReverb: { inputs: ['Input'], outputs: ['Output'] },
  AudioChorus: { inputs: ['Input'], outputs: ['Output'] },
  AudioDistortion: { inputs: ['Input'], outputs: ['Output'] },
  AudioEcho: { inputs: ['Input'], outputs: ['Output'] },
  AudioFlanger: { inputs: ['Input'], outputs: ['Output'] },
  AudioPitchShifter: { inputs: ['Input'], outputs: ['Output'] },
  AudioTremolo: { inputs: ['Input'], outputs: ['Output'] },
  AudioChannelMixer: {
    inputs: ['Mono', 'Left', 'Right', 'Center', 'LowFrequency', 'BackLeft', 'BackRight', 'SideLeft', 'SideRight', 'TopFrontLeft', 'TopFrontRight', 'TopBackLeft', 'TopBackRight'],
    outputs: ['Output'],
  },
  AudioChannelSplitter: {
    inputs: ['Input'],
    outputs: ['Mono', 'Left', 'Right', 'Center', 'LowFrequency', 'BackLeft', 'BackRight', 'SideLeft', 'SideRight', 'TopFrontLeft', 'TopFrontRight', 'TopBackLeft', 'TopBackRight'],
  },
  ChorusSoundEffect: { inputs: ['Input'], outputs: ['Output'] },
  CompressorSoundEffect: { inputs: ['Input', 'Sidechain'], outputs: ['Output'] },
  DistortionSoundEffect: { inputs: ['Input'], outputs: ['Output'] },
  EchoSoundEffect: { inputs: ['Input'], outputs: ['Output'] },
  EqualizerSoundEffect: { inputs: ['Input'], outputs: ['Output'] },
  FlangeSoundEffect: { inputs: ['Input'], outputs: ['Output'] },
  PitchShiftSoundEffect: { inputs: ['Input'], outputs: ['Output'] },
  ReverbSoundEffect: { inputs: ['Input'], outputs: ['Output'] },
  TremoloSoundEffect: { inputs: ['Input'], outputs: ['Output'] },
};

export function getAudioNodePins(className: AudioApiNodeClass): AudioPinLayout {
  return Object.prototype.hasOwnProperty.call(AUDIO_API_PIN_LAYOUTS, className)
    ? AUDIO_API_PIN_LAYOUTS[className]
    : { inputs: [], outputs: [] };
}

export function isValidWireConnection(
  sourceClass: AudioApiNodeClass,
  sourcePin: string,
  targetClass: AudioApiNodeClass,
  targetPin: string,
): boolean {
  if (
    !Object.prototype.hasOwnProperty.call(AUDIO_API_PIN_LAYOUTS, sourceClass) ||
    !Object.prototype.hasOwnProperty.call(AUDIO_API_PIN_LAYOUTS, targetClass)
  ) {
    return false;
  }
  const srcPins = AUDIO_API_PIN_LAYOUTS[sourceClass];
  const dstPins = AUDIO_API_PIN_LAYOUTS[targetClass];
  return srcPins.outputs.includes(sourcePin) && dstPins.inputs.includes(targetPin);
}

export function getChannelLayoutCount(layout: AudioChannelLayout): number {
  switch (layout) {
    case 'Mono':
      return 1;
    case 'Stereo':
      return 2;
    case 'Quad':
      return 4;
    case 'Surround_5':
      return 5;
    case 'Surround_5_1':
      return 6;
    case 'Surround_7_1':
      return 8;
    case 'Surround_7_1_4':
      return 12;
    default:
      return 2;
  }
}

const CHANNEL_PIN_INDICES: Readonly<Record<string, number>> = {
  Mono: 0,
  Left: 0,
  Right: 1,
  Center: 2,
  LowFrequency: 3,
  BackLeft: 4,
  BackRight: 5,
  SideLeft: 6,
  SideRight: 7,
  TopFrontLeft: 8,
  TopFrontRight: 9,
  TopBackLeft: 10,
  TopBackRight: 11,
};

export function resolveChannelPinIndex(pinName: string): number | null {
  return Object.prototype.hasOwnProperty.call(CHANNEL_PIN_INDICES, pinName)
    ? CHANNEL_PIN_INDICES[pinName]
    : null;
}

const CHANNEL_LAYOUT_PINS: Readonly<Record<AudioChannelLayout, readonly string[]>> = {
  Mono: ['Mono'],
  Stereo: ['Left', 'Right'],
  Quad: ['Left', 'Right', 'BackLeft', 'BackRight'],
  Surround_5: ['Left', 'Right', 'Center', 'BackLeft', 'BackRight'],
  Surround_5_1: ['Left', 'Right', 'Center', 'LowFrequency', 'BackLeft', 'BackRight'],
  Surround_7_1: ['Left', 'Right', 'Center', 'LowFrequency', 'BackLeft', 'BackRight', 'SideLeft', 'SideRight'],
  Surround_7_1_4: [
    'Left',
    'Right',
    'Center',
    'LowFrequency',
    'BackLeft',
    'BackRight',
    'SideLeft',
    'SideRight',
    'TopFrontLeft',
    'TopFrontRight',
    'TopBackLeft',
    'TopBackRight',
  ],
};

export function getChannelLayoutPins(layout: AudioChannelLayout): readonly string[] {
  return Object.prototype.hasOwnProperty.call(CHANNEL_LAYOUT_PINS, layout)
    ? CHANNEL_LAYOUT_PINS[layout]
    : CHANNEL_LAYOUT_PINS.Stereo;
}

const ROLLOFF_MODES: readonly RollOffMode[] = ['Inverse', 'Linear', 'LinearSquared', 'InverseTapered'];
const AUDIO_FILTER_TYPES: readonly AudioFilterType[] = [
  'Peak',
  'LowShelf',
  'HighShelf',
  'Lowpass12dB',
  'Lowpass24dB',
  'Lowpass48dB',
  'Highpass12dB',
  'Highpass24dB',
  'Highpass48dB',
  'Bandpass',
  'Notch',
  'Lowpass6dB',
];

export function normalizeRollOffMode(value: unknown, fallback: RollOffMode = 'Inverse'): RollOffMode {
  if (typeof value === 'string' && (ROLLOFF_MODES as readonly string[]).includes(value)) {
    return value as RollOffMode;
  }
  const idx = typeof value === 'number' ? value : typeof value === 'string' ? Number(value) : NaN;
  if (Number.isInteger(idx) && idx >= 0 && idx < ROLLOFF_MODES.length) {
    return ROLLOFF_MODES[idx];
  }
  return fallback;
}

export function normalizeAudioFilterType(value: unknown, fallback: AudioFilterType = 'Peak'): AudioFilterType {
  if (typeof value === 'string' && (AUDIO_FILTER_TYPES as readonly string[]).includes(value)) {
    return value as AudioFilterType;
  }
  const idx = typeof value === 'number' ? value : typeof value === 'string' ? Number(value) : NaN;
  if (Number.isInteger(idx) && idx >= 0 && idx < AUDIO_FILTER_TYPES.length) {
    return AUDIO_FILTER_TYPES[idx];
  }
  return fallback;
}

const DISTANCE_ATTENUATION_MODES: readonly DistanceAttenuationMode[] = [
  'Custom',
  'InverseTapered',
  'Linear',
  'LinearSquared',
  'Inverse',
];

export function normalizeDistanceAttenuationMode(
  value: unknown,
  fallback: DistanceAttenuationMode = 'Custom',
): DistanceAttenuationMode {
  if (typeof value === 'string' && (DISTANCE_ATTENUATION_MODES as readonly string[]).includes(value)) {
    return value as DistanceAttenuationMode;
  }
  const idx = typeof value === 'number' ? value : typeof value === 'string' ? Number(value) : NaN;
  if (Number.isInteger(idx) && idx >= 0 && idx < DISTANCE_ATTENUATION_MODES.length) {
    return DISTANCE_ATTENUATION_MODES[idx];
  }
  return fallback;
}

const AUDIO_CHANNEL_LAYOUTS: readonly AudioChannelLayout[] = [
  'Mono',
  'Stereo',
  'Quad',
  'Surround_5',
  'Surround_5_1',
  'Surround_7_1',
  'Surround_7_1_4',
];

export function normalizeAudioChannelLayout(
  value: unknown,
  fallback: AudioChannelLayout = 'Stereo',
): AudioChannelLayout {
  if (typeof value === 'string' && (AUDIO_CHANNEL_LAYOUTS as readonly string[]).includes(value)) {
    return value as AudioChannelLayout;
  }
  const idx = typeof value === 'number' ? value : typeof value === 'string' ? Number(value) : NaN;
  if (Number.isInteger(idx) && idx >= 0 && idx < AUDIO_CHANNEL_LAYOUTS.length) {
    return AUDIO_CHANNEL_LAYOUTS[idx];
  }
  return fallback;
}

const AUDIO_WINDOW_SIZES: readonly AudioWindowSize[] = ['Small', 'Medium', 'Large', 'VeryLarge'];

export function normalizeAudioWindowSize(
  value: unknown,
  fallback: AudioWindowSize = 'Medium',
): AudioWindowSize {
  if (typeof value === 'string' && (AUDIO_WINDOW_SIZES as readonly string[]).includes(value)) {
    return value as AudioWindowSize;
  }
  const idx = typeof value === 'number' ? value : typeof value === 'string' ? Number(value) : NaN;
  if (Number.isInteger(idx) && idx >= 0 && idx < AUDIO_WINDOW_SIZES.length) {
    return AUDIO_WINDOW_SIZES[idx];
  }
  return fallback;
}

const AMBIENT_REVERB_TYPES: readonly AmbientReverbType[] = [
  'NoReverb',
  'GenericReverb',
  'PaddedCell',
  'Room',
  'Bathroom',
  'LivingRoom',
  'StoneRoom',
  'Auditorium',
  'ConcertHall',
  'Cave',
  'Arena',
  'Hangar',
  'CarpettedHallway',
  'Hallway',
  'StoneCorridor',
  'Alley',
  'Forest',
  'City',
  'Mountains',
  'Quarry',
  'Plain',
  'ParkingLot',
  'SewerPipe',
  'UnderWater',
];

export function normalizeAmbientReverb(
  value: unknown,
  fallback: AmbientReverbType = 'NoReverb',
): AmbientReverbType {
  if (typeof value === 'string' && (AMBIENT_REVERB_TYPES as readonly string[]).includes(value)) {
    return value as AmbientReverbType;
  }
  const idx = typeof value === 'number' ? value : typeof value === 'string' ? Number(value) : NaN;
  if (Number.isInteger(idx) && idx >= 0 && idx < AMBIENT_REVERB_TYPES.length) {
    return AMBIENT_REVERB_TYPES[idx];
  }
  return fallback;
}

const VOLUMETRIC_AUDIO_TYPES: readonly VolumetricAudioType[] = ['Disabled', 'Automatic', 'Enabled'];

export function normalizeVolumetricAudio(
  value: unknown,
  fallback: VolumetricAudioType = 'Automatic',
): VolumetricAudioType {
  if (typeof value === 'string' && (VOLUMETRIC_AUDIO_TYPES as readonly string[]).includes(value)) {
    return value as VolumetricAudioType;
  }
  const idx = typeof value === 'number' ? value : typeof value === 'string' ? Number(value) : NaN;
  if (Number.isInteger(idx) && idx >= 0 && idx < VOLUMETRIC_AUDIO_TYPES.length) {
    return VOLUMETRIC_AUDIO_TYPES[idx];
  }
  return fallback;
}

const SIMULATION_MODES: readonly SimulationMode[] = ['Default', 'Enabled', 'Disabled'];

export function normalizeSimulationMode(
  value: unknown,
  fallback: SimulationMode = 'Default',
): SimulationMode {
  if (typeof value === 'string' && (SIMULATION_MODES as readonly string[]).includes(value)) {
    return value as SimulationMode;
  }
  const idx = typeof value === 'number' ? value : typeof value === 'string' ? Number(value) : NaN;
  if (Number.isInteger(idx) && idx >= 0 && idx < SIMULATION_MODES.length) {
    return SIMULATION_MODES[idx];
  }
  return fallback;
}

const POSITION_TYPES: readonly EmitterPositionType[] = ['Parent', 'Instance'];

export function normalizePositionType(
  value: unknown,
  fallback: EmitterPositionType = 'Parent',
): EmitterPositionType {
  if (typeof value === 'string' && (POSITION_TYPES as readonly string[]).includes(value)) {
    return value as EmitterPositionType;
  }
  const idx = typeof value === 'number' ? value : typeof value === 'string' ? Number(value) : NaN;
  if (Number.isInteger(idx) && idx >= 0 && idx < POSITION_TYPES.length) {
    return POSITION_TYPES[idx];
  }
  return fallback;
}

const SIMULATION_FIDELITIES: readonly AudioSimulationFidelity[] = ['None', 'Automatic'];

export function normalizeSimulationFidelity(
  value: unknown,
  fallback: AudioSimulationFidelity = 'Automatic',
): AudioSimulationFidelity {
  if (typeof value === 'string' && (SIMULATION_FIDELITIES as readonly string[]).includes(value)) {
    return value as AudioSimulationFidelity;
  }
  const idx = typeof value === 'number' ? value : typeof value === 'string' ? Number(value) : NaN;
  if (Number.isInteger(idx) && idx >= 0 && idx < SIMULATION_FIDELITIES.length) {
    return SIMULATION_FIDELITIES[idx];
  }
  return fallback;
}

const ACCESS_MODIFIER_TYPES: readonly AccessModifierType[] = ['Allow', 'Deny'];

export function normalizeAccessModifierType(
  value: unknown,
  fallback: AccessModifierType = 'Deny',
): AccessModifierType {
  if (typeof value === 'string' && (ACCESS_MODIFIER_TYPES as readonly string[]).includes(value)) {
    return value as AccessModifierType;
  }
  const idx = typeof value === 'number' ? value : typeof value === 'string' ? Number(value) : NaN;
  if (Number.isInteger(idx) && idx >= 0 && idx < ACCESS_MODIFIER_TYPES.length) {
    return ACCESS_MODIFIER_TYPES[idx];
  }
  return fallback;
}

const ASSET_REPRESENTATIONS: readonly AssetRepresentation[] = ['FullLength', 'ShortPreview'];

export function normalizeAssetRepresentation(
  value: unknown,
  fallback: AssetRepresentation = 'FullLength',
): AssetRepresentation {
  if (typeof value === 'string' && (ASSET_REPRESENTATIONS as readonly string[]).includes(value)) {
    return value as AssetRepresentation;
  }
  const idx = typeof value === 'number' ? value : typeof value === 'string' ? Number(value) : NaN;
  if (Number.isInteger(idx) && idx >= 0 && idx < ASSET_REPRESENTATIONS.length) {
    return ASSET_REPRESENTATIONS[idx];
  }
  return fallback;
}

/**
 * Computes Doppler playback pitch multiplier in [0.5, 2.0] using Roblox SoundService
 * `DistanceFactor` (studs per meter, default 3.33) and `DopplerScale` (default 1).
 */
export function computeDopplerPitchMultiplier(
  sourcePos: AudioVec3,
  sourceVel: AudioVec3,
  listenerPos: AudioVec3,
  listenerVel: AudioVec3,
  config?: Partial<Pick<SoundServiceConfig, 'DistanceFactor' | 'DopplerScale'>>,
): number {
  const dopplerScale = clamp(finiteOr(config?.DopplerScale, SOUND_SERVICE_DEFAULTS.DopplerScale), 0, 10);
  if (dopplerScale <= 0) return 1;
  const distanceFactor = clamp(finiteOr(config?.DistanceFactor, SOUND_SERVICE_DEFAULTS.DistanceFactor), 0.01, 1000);
  const dx = listenerPos.x - sourcePos.x;
  const dy = listenerPos.y - sourcePos.y;
  const dz = listenerPos.z - sourcePos.z;
  const dist = Math.hypot(dx, dy, dz);
  if (!Number.isFinite(dist) || dist <= 1e-6) return 1;

  const ux = dx / dist;
  const uy = dy / dist;
  const uz = dz / dist;
  // Project velocities onto unit vector from source toward listener.
  const vSourceAlong = sourceVel.x * ux + sourceVel.y * uy + sourceVel.z * uz;
  const vListenerAlong = listenerVel.x * ux + listenerVel.y * uy + listenerVel.z * uz;
  const speedOfSoundStuds = 343 * distanceFactor;
  const num = speedOfSoundStuds - vListenerAlong * dopplerScale;
  const den = speedOfSoundStuds - vSourceAlong * dopplerScale;
  if (!Number.isFinite(num) || !Number.isFinite(den) || den <= 1e-3) return 2;
  return clamp(num / den, 0.5, 2);
}

function clamp(value: number, min: number, max: number): number {
  if (!Number.isFinite(value)) return min;
  if (value < min) return min;
  if (value > max) return max;
  return value;
}

function finiteOr(value: unknown, fallback: number): number {
  const num = typeof value === 'number' ? value : Number(value);
  return Number.isFinite(num) ? num : fallback;
}

export function dbToLinear(db: number): number {
  if (!Number.isFinite(db)) return 0;
  return Math.pow(10, db / 20);
}

export function linearToDb(linear: number): number {
  if (!Number.isFinite(linear) || linear <= 1e-12) return -120;
  return 20 * Math.log10(linear);
}

/**
 * Extracts a numeric Roblox asset ID from common Studio URI formats:
 * - bare digits: "1843404009"
 * - rbxassetid://1843404009
 * - http(s)://(www.)roblox.com/asset/?id=1843404009
 * - http(s)://assetdelivery.roblox.com/v1/asset/?id=1843404009
 * - rbxthumb://type=Asset&id=1843404009&w=150&h=150
 */
export function extractAudioAssetNumericId(raw: unknown): string | null {
  if (typeof raw === 'number') {
    if (Number.isFinite(raw) && raw > 0 && Math.floor(raw) === raw) {
      return String(raw);
    }
    return null;
  }
  if (typeof raw !== 'string') return null;
  const trimmed = raw.trim();
  if (!trimmed) return null;
  if (/^\d+$/.test(trimmed)) return /^0+$/.test(trimmed) ? null : trimmed;

  const rbxAssetId = /^rbxassetid:\/\/(\d+)/i.exec(trimmed);
  if (rbxAssetId) return /^0+$/.test(rbxAssetId[1]) ? null : rbxAssetId[1];

  const rbxThumb = /^rbxthumb:\/\/.*\bid=(\d+)/i.exec(trimmed);
  if (rbxThumb) return /^0+$/.test(rbxThumb[1]) ? null : rbxThumb[1];

  const urlMatch = /^https?:\/\/[^/\s]+\/.*[?&]id=(\d+)/i.exec(trimmed);
  if (urlMatch) return /^0+$/.test(urlMatch[1]) ? null : urlMatch[1];

  return null;
}

/**
 * Normalizes Roblox audio asset references to canonical `rbxassetid://<id>`,
 * preserving `rbxasset://`, `rbxtemp://`, and `data:` URIs intact.
 */
export function normalizeAudioAssetId(raw: unknown): string {
  if (raw === null || raw === undefined) return '';
  if (typeof raw === 'number') {
    const id = extractAudioAssetNumericId(raw);
    return id ? `rbxassetid://${id}` : '';
  }
  if (typeof raw !== 'string') return '';
  const trimmed = raw.trim();
  if (!trimmed) return '';

  if (/^0+$/.test(trimmed) || /^rbxassetid:\/\/0+$/i.test(trimmed)) {
    return '';
  }

  const numericId = extractAudioAssetNumericId(trimmed);
  if (numericId) return `rbxassetid://${numericId}`;

  if (/^(?:rbxasset|rbxtemp|rbxassetid):\/\//i.test(trimmed)) {
    return trimmed;
  }
  if (/^(?:data:audio\/|blob:|https?:\/\/)/i.test(trimmed)) {
    return trimmed;
  }
  return trimmed;
}

/**
 * Resolves a Roblox audio asset reference (`rbxassetid://<id>`, bare numeric ID,
 * or direct URL) into a fetchable assetdelivery/proxy URL for WebAudio decoding.
 * Returns `null` for empty or unresolvable references.
 */
export function resolveAudioAssetUrl(raw: unknown, basePath = '/v1/asset/'): string | null {
  const normalized = normalizeAudioAssetId(raw);
  if (!normalized) return null;
  if (/^(?:data:audio\/|blob:|https?:\/\/)/i.test(normalized)) {
    return normalized;
  }
  const numericId = extractAudioAssetNumericId(normalized);
  if (numericId) {
    const sep = basePath.includes('?') ? '&' : '?';
    return `${basePath}${sep}id=${numericId}`;
  }
  return null;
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
    const parts = value.trim().split(/[\s,]+/).filter(Boolean);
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
  const points: AttenuationPoint[] = [];
  if (Array.isArray(value)) {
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
  } else if (value && typeof value === 'object') {
    // Support Roblox dictionary format `{ [distanceOrAngle]: gain }` from SetDistanceAttenuation / SetAngleAttenuation.
    for (const [k, v] of Object.entries(value as Record<string, unknown>)) {
      const distance = Number(k);
      const gain = Number(v);
      if (Number.isFinite(distance) && Number.isFinite(gain)) {
        points.push({
          distance: Math.max(0, distance),
          gain: clamp(gain, 0, 1),
        });
      }
    }
  } else {
    return [];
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
    if (!Object.prototype.hasOwnProperty.call(defaults, key)) continue;
    if (
      key === 'LoopRegion' ||
      key === 'PlaybackRegion' ||
      key === 'MidRange' ||
      key === 'DistanceAttenuationBounds'
    ) {
      next[key] = normalizeNumberRange(val, defaults[key] as NumberRangeLike);
    } else if (key === 'DistanceAttenuation' || key === 'AngleAttenuation') {
      next[key] = normalizeAttenuationCurve(val);
    } else if (className === 'Sound' && key === 'RollOffMode') {
      next[key] = normalizeRollOffMode(val, AUDIO_API_DEFAULTS.Sound.RollOffMode);
    } else if (className === 'AudioFilter' && key === 'FilterType') {
      next[key] = normalizeAudioFilterType(val, AUDIO_API_DEFAULTS.AudioFilter.FilterType);
    } else if (className === 'AudioEmitter' && key === 'DistanceAttenuationMode') {
      next[key] = normalizeDistanceAttenuationMode(val, AUDIO_API_DEFAULTS.AudioEmitter.DistanceAttenuationMode);
    } else if ((className === 'AudioChannelMixer' || className === 'AudioChannelSplitter') && key === 'Layout') {
      next[key] = normalizeAudioChannelLayout(val, 'Stereo');
    } else if ((className === 'AudioPitchShifter' || className === 'AudioAnalyzer') && key === 'WindowSize') {
      next[key] = normalizeAudioWindowSize(val, 'Medium');
    } else if (
      (className === 'AudioEmitter' || className === 'AudioListener') &&
      (key === 'DiffractionEnabled' || key === 'OcclusionEnabled' || key === 'ReverbEnabled')
    ) {
      next[key] = normalizeSimulationMode(val, 'Default');
    } else if ((className === 'AudioEmitter' || className === 'AudioListener') && key === 'PositionType') {
      next[key] = normalizePositionType(val, 'Parent');
    } else if ((className === 'AudioEmitter' || className === 'AudioListener') && key === 'SimulationFidelity') {
      next[key] = normalizeSimulationFidelity(val, 'Automatic');
    } else if (className === 'AudioDeviceInput' && key === 'AccessType') {
      next[key] = normalizeAccessModifierType(val, 'Deny');
    } else if (className === 'AudioPlayer' && key === 'AssetRepresentation') {
      next[key] = normalizeAssetRepresentation(val, 'FullLength');
    } else if (
      (className === 'Sound' && key === 'SoundId') ||
      (className === 'AudioPlayer' && (key === 'Asset' || key === 'AssetId' || key === 'AudioContent'))
    ) {
      next[key] = normalizeAudioAssetId(val);
    } else if (className === 'Wire' && (key === 'SourceName' || key === 'TargetName')) {
      if (typeof val === 'string') {
        const trimmed = val.trim();
        next[key] = trimmed || (defaults[key] as string);
      }
    } else if (
      key === 'SoundGroup' ||
      key === 'PositionInstance' ||
      key === 'Player' ||
      key === 'SideChain' ||
      key === 'SourceInstance' ||
      key === 'TargetInstance'
    ) {
      if (val === null) {
        next[key] = null;
      } else if (typeof val === 'string') {
        const trimmed = val.trim();
        next[key] = trimmed ? trimmed : null;
      }
    } else if (typeof defaults[key] === 'number') {
      const num = typeof val === 'number' ? val : Number(val);
      if (Number.isFinite(num)) {
        next[key] = num;
      }
    } else if (typeof defaults[key] === 'boolean') {
      if (typeof val === 'boolean') {
        next[key] = val;
      } else if (typeof val === 'string') {
        const lower = val.trim().toLowerCase();
        if (lower === 'true' || lower === '1') next[key] = true;
        else if (lower === 'false' || lower === '0') next[key] = false;
      } else if (typeof val === 'number') {
        next[key] = val !== 0;
      }
    } else {
      next[key] = val;
    }
  }

  if (className === 'AudioPlayer') {
    const prevAsset = (target as unknown as AudioPlayerProps).Asset;
    const prevAssetId = (target as unknown as AudioPlayerProps).AssetId;
    const prevContent = (target as unknown as AudioPlayerProps).AudioContent;
    const canonical =
      patch.Asset !== undefined
        ? (next.Asset as string)
        : patch.AssetId !== undefined
          ? (next.AssetId as string)
          : patch.AudioContent !== undefined
            ? (next.AudioContent as string)
            : '';
    if (patch.Asset !== undefined || patch.AssetId !== undefined || patch.AudioContent !== undefined) {
      if (patch.Asset === undefined && (!next.Asset || next.Asset === prevAssetId || next.Asset === prevContent)) {
        next.Asset = canonical;
      }
      if (patch.AssetId === undefined && (!next.AssetId || next.AssetId === prevAsset || next.AssetId === prevContent)) {
        next.AssetId = canonical;
      }
      if (
        patch.AudioContent === undefined &&
        (!next.AudioContent || next.AudioContent === prevAsset || next.AudioContent === prevAssetId)
      ) {
        next.AudioContent = canonical;
      }
    }
  } else if (className === 'Sound') {
    if (patch.RollOffMinDistance !== undefined && patch.EmitterSize === undefined) {
      next.RollOffMinDistance = Math.max(0, next.RollOffMinDistance as number);
      next.EmitterSize = next.RollOffMinDistance;
    } else if (patch.EmitterSize !== undefined && patch.RollOffMinDistance === undefined) {
      next.EmitterSize = Math.max(0, next.EmitterSize as number);
      next.RollOffMinDistance = next.EmitterSize;
    } else {
      next.RollOffMinDistance = Math.max(0, next.RollOffMinDistance as number);
      next.EmitterSize = Math.max(0, next.EmitterSize as number);
    }
    if (patch.RollOffMaxDistance !== undefined && patch.MaxDistance === undefined) {
      next.RollOffMaxDistance = Math.max(0, next.RollOffMaxDistance as number);
      next.MaxDistance = next.RollOffMaxDistance;
    } else if (patch.MaxDistance !== undefined && patch.RollOffMaxDistance === undefined) {
      next.MaxDistance = Math.max(0, next.MaxDistance as number);
      next.RollOffMaxDistance = next.MaxDistance;
    } else {
      next.RollOffMaxDistance = Math.max(0, next.RollOffMaxDistance as number);
      next.MaxDistance = Math.max(0, next.MaxDistance as number);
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

function normalizeUnitVec3(value: Partial<AudioVec3> | undefined, fallback: AudioVec3): AudioVec3 {
  const v = normalizeVec3(value, fallback);
  const len = Math.hypot(v.x, v.y, v.z);
  if (!Number.isFinite(len) || len <= 1e-8) {
    return { ...fallback };
  }
  return { x: v.x / len, y: v.y / len, z: v.z / len };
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
  const rawMin = options?.minDistance ?? 4;
  const minDist =
    mode === 'Linear' || mode === 'LinearSquared'
      ? Math.max(0, Number.isFinite(rawMin) ? rawMin : 4)
      : Math.max(0.001, Number.isFinite(rawMin) ? rawMin : 4);
  const rawMax = options?.maxDistance ?? 10000;
  const maxDist = Math.max(minDist + 0.001, Number.isFinite(rawMax) ? rawMax : 10000);
  const rolloff = Math.max(0, Number.isFinite(options?.rolloffFactor ?? 1) ? (options?.rolloffFactor ?? 1) : 1);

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

  const cleanCurve: AttenuationPoint[] = [];
  if (curve && curve.length > 0) {
    for (let i = 0; i < curve.length; i++) {
      const pt = curve[i];
      if (pt && Number.isFinite(pt.distance) && Number.isFinite(pt.gain)) {
        cleanCurve.push({ distance: Math.max(0, pt.distance), gain: clamp(pt.gain, 0, 1) });
      }
    }
  }

  if (cleanCurve.length === 0) {
    if (d <= minDist) return 1;
    if (d >= maxDist) return 0;
    const raw = minDist / (minDist + rolloff * (d - minDist));
    const t = clamp((d - minDist) / (maxDist - minDist), 0, 1);
    return clamp(raw * (1 - t * t), 0, 1);
  }

  if (cleanCurve.length > 1) {
    cleanCurve.sort((a, b) => a.distance - b.distance);
  }

  if (d <= cleanCurve[0].distance) return cleanCurve[0].gain;
  const last = cleanCurve[cleanCurve.length - 1];
  if (d >= last.distance) return last.gain;

  for (let i = 0; i < cleanCurve.length - 1; i++) {
    const a = cleanCurve[i];
    const b = cleanCurve[i + 1];
    if (d >= a.distance && d <= b.distance) {
      const span = b.distance - a.distance;
      if (span <= 0) return b.gain;
      const t = (d - a.distance) / span;
      return clamp(a.gain + (b.gain - a.gain) * t, 0, 1);
    }
  }

  return last.gain;
}

export function sampleDistanceAttenuationCurve(
  curve: readonly AttenuationPoint[] | null | undefined,
  distances: readonly number[],
  options?: DistanceAttenuationOptions,
): number[] {
  return distances.map((d) => computeDistanceAttenuation(curve, d, options));
}

/**
 * Computes angle in degrees [0, 180] between a forward direction vector and a target vector.
 */
export function computeAngleDegrees(forward: AudioVec3, toTarget: AudioVec3): number {
  const fLen = Math.hypot(forward.x, forward.y, forward.z);
  const tLen = Math.hypot(toTarget.x, toTarget.y, toTarget.z);
  if (!Number.isFinite(fLen) || fLen <= 1e-8 || !Number.isFinite(tLen) || tLen <= 1e-8) return 0;
  const dot = (forward.x * toTarget.x + forward.y * toTarget.y + forward.z * toTarget.z) / (fLen * tLen);
  if (!Number.isFinite(dot)) return 0;
  return (Math.acos(clamp(dot, -1, 1)) * 180) / Math.PI;
}

/**
 * Evaluates directional angle attenuation gain in [0, 1] for an angle in degrees [0, 180].
 * Empty curves return 1 (omnidirectional).
 */
export function computeAngleAttenuation(
  curve: readonly AttenuationPoint[] | null | undefined,
  angleDeg: number,
): number {
  if (!curve || curve.length === 0) return 1;
  const cleanCurve: AttenuationPoint[] = [];
  for (let i = 0; i < curve.length; i++) {
    const pt = curve[i];
    if (pt && Number.isFinite(pt.distance) && Number.isFinite(pt.gain)) {
      cleanCurve.push({ distance: clamp(pt.distance, 0, 180), gain: clamp(pt.gain, 0, 1) });
    }
  }
  if (cleanCurve.length === 0) return 1;
  const angle = clamp(Number.isFinite(angleDeg) ? angleDeg : 0, 0, 180);
  if (cleanCurve.length > 1) {
    cleanCurve.sort((a, b) => a.distance - b.distance);
  }
  if (angle <= cleanCurve[0].distance) return cleanCurve[0].gain;
  const last = cleanCurve[cleanCurve.length - 1];
  if (angle >= last.distance) return last.gain;
  for (let i = 0; i < cleanCurve.length - 1; i++) {
    const a = cleanCurve[i];
    const b = cleanCurve[i + 1];
    if (angle >= a.distance && angle <= b.distance) {
      const span = b.distance - a.distance;
      if (span <= 0) return b.gain;
      const t = (angle - a.distance) / span;
      return clamp(a.gain + (b.gain - a.gain) * t, 0, 1);
    }
  }
  return last.gain;
}

/**
 * Computes constant-power 3D stereo panning gains (`sqrt(0.5 * (1 -/+ pan))`)
 * matching `rbx_audio_compute_stereo_pan` in `src/client_decomp/audio/audio_graph.c`.
 */
export function computeConstantPowerStereoPan(
  emitterPos: AudioVec3,
  listenerPos: AudioVec3,
  listenerForward: AudioVec3,
  listenerUp: AudioVec3,
  attenuation: number,
): StereoPanResult {
  const att = clamp(Number.isFinite(attenuation) ? attenuation : 0, 0, 10);
  const dx = emitterPos.x - listenerPos.x;
  const dy = emitterPos.y - listenerPos.y;
  const dz = emitterPos.z - listenerPos.z;
  const dist = Math.hypot(dx, dy, dz);
  let pan = 0;

  if (dist > 1e-4 && att > 0) {
    const fwd = normalizeUnitVec3(listenerForward, { x: 0, y: 0, z: -1 });
    const up = normalizeUnitVec3(listenerUp, { x: 0, y: 1, z: 0 });
    // right = normalize(cross(fwd, up))
    const rx = fwd.y * up.z - fwd.z * up.y;
    const ry = fwd.z * up.x - fwd.x * up.z;
    const rz = fwd.x * up.y - fwd.y * up.x;
    const right = normalizeUnitVec3({ x: rx, y: ry, z: rz }, { x: 1, y: 0, z: 0 });
    const dirX = dx / dist;
    const dirY = dy / dist;
    const dirZ = dz / dist;
    pan = clamp(dirX * right.x + dirY * right.y + dirZ * right.z, -1, 1);
  }

  const leftGain = att * Math.sqrt(0.5 * (1 - pan));
  const rightGain = att * Math.sqrt(0.5 * (1 + pan));
  return { pan, leftGain, rightGain, attenuation: att };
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

  const sr = Math.max(8000, finiteOr(sampleRate, 48000));
  const lowGain = clamp(finiteOr(eq.LowGain, AUDIO_API_DEFAULTS.AudioEqualizer.LowGain), -80, 24);
  const midGain = clamp(finiteOr(eq.MidGain, AUDIO_API_DEFAULTS.AudioEqualizer.MidGain), -80, 24);
  const highGain = clamp(finiteOr(eq.HighGain, AUDIO_API_DEFAULTS.AudioEqualizer.HighGain), -80, 24);
  const midRange = normalizeNumberRange(eq.MidRange, AUDIO_API_DEFAULTS.AudioEqualizer.MidRange);
  const lowFreq = clamp(midRange.min, 20, sr * 0.45);
  const highFreq = clamp(Math.max(lowFreq + 10, midRange.max), 40, sr * 0.48);
  const midCenter = Math.sqrt(lowFreq * highFreq);
  const octaves = Math.max(0.25, Math.log2(highFreq / lowFreq));
  const midQ = clamp(Math.SQRT2 / (Math.pow(2, octaves / 2) - Math.pow(2, -octaves / 2)), 0.2, 8);

  const low = makeBiquadCoeffs('lowshelf', lowFreq, Math.SQRT1_2, lowGain, sr);
  const mid = makeBiquadCoeffs('peaking', midCenter, midQ, midGain, sr);
  const high = makeBiquadCoeffs('highshelf', highFreq, Math.SQRT1_2, highGain, sr);

  return freqs.map((f) => {
    const magSq =
      evalBiquadMagnitudeSq(low, f, sr) *
      evalBiquadMagnitudeSq(mid, f, sr) *
      evalBiquadMagnitudeSq(high, f, sr);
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

  const sr = Math.max(8000, finiteOr(sampleRate, 48000));
  const filterType = normalizeAudioFilterType(
    filter.FilterType,
    AUDIO_API_DEFAULTS.AudioFilter.FilterType,
  );
  const freq = clamp(finiteOr(filter.Frequency, AUDIO_API_DEFAULTS.AudioFilter.Frequency), 10, sr * 0.49);
  const q = clamp(finiteOr(filter.Q, AUDIO_API_DEFAULTS.AudioFilter.Q), 0.05, 50);
  const gain = clamp(finiteOr(filter.Gain, AUDIO_API_DEFAULTS.AudioFilter.Gain), -80, 24);
  const spec = resolveFilterSpec(filterType);

  if (spec.isOnePole) {
    return freqs.map((f) => {
      const ratio = Math.max(0, finiteOr(f, 0)) / freq;
      return -10 * Math.log10(1 + ratio * ratio);
    });
  }

  const stage = makeBiquadCoeffs(spec.calcType, freq, q, gain, sr);
  return freqs.map((f) => {
    const single = evalBiquadMagnitudeSq(stage, f, sr);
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
  const threshold = clamp(finiteOr(comp.Threshold, AUDIO_API_DEFAULTS.AudioCompressor.Threshold), -100, 0);
  const ratio = Math.max(1, finiteOr(comp.Ratio, AUDIO_API_DEFAULTS.AudioCompressor.Ratio));
  const makeupGain = clamp(finiteOr(comp.MakeupGain, AUDIO_API_DEFAULTS.AudioCompressor.MakeupGain), -40, 40);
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
  const maxLevel = clamp(finiteOr(limiter.MaxLevel, AUDIO_API_DEFAULTS.AudioLimiter.MaxLevel), -80, 12);
  const bypass = Boolean(limiter.Bypass);

  if (Array.isArray(inputDb)) {
    return inputDb.map((x) => (bypass ? x : Math.min(x, maxLevel)));
  }
  return bypass ? (inputDb as number) : Math.min(inputDb as number, maxLevel);
}

/**
 * Samples the static AudioGate transfer curve (passes signal >= Threshold, attenuates below).
 */
export function sampleGateCurve(gate: Partial<AudioGateProps>, inputDb: number): number;
export function sampleGateCurve(gate: Partial<AudioGateProps>, inputDb: readonly number[]): number[];
export function sampleGateCurve(
  gate: Partial<AudioGateProps>,
  inputDb: number | readonly number[],
): number | number[] {
  const threshold = clamp(finiteOr(gate.Threshold, AUDIO_API_DEFAULTS.AudioGate.Threshold), -80, 30);
  const bypass = Boolean(gate.Bypass);
  const evalGate = (x: number): number => {
    if (bypass || x >= threshold) return x;
    return -120;
  };
  if (Array.isArray(inputDb)) {
    return inputDb.map(evalGate);
  }
  return evalGate(inputDb as number);
}

/**
 * Samples the static AudioDistortion / DistortionSoundEffect soft-clip transfer curve
 * for input samples in [-1, 1].
 */
export function sampleDistortionCurve(
  dist: Partial<Pick<AudioDistortionProps, 'Bypass' | 'Level'>>,
  input: number,
): number;
export function sampleDistortionCurve(
  dist: Partial<Pick<AudioDistortionProps, 'Bypass' | 'Level'>>,
  input: readonly number[],
): number[];
export function sampleDistortionCurve(
  dist: Partial<Pick<AudioDistortionProps, 'Bypass' | 'Level'>>,
  input: number | readonly number[],
): number | number[] {
  const bypass = Boolean(dist.Bypass);
  const level = clamp(finiteOr(dist.Level, AUDIO_API_DEFAULTS.AudioDistortion.Level), 0, 1);
  const k = level * 100;
  const norm = k > 1e-4 ? Math.tanh(1 + k * 0.15) : 1;
  const evalSample = (x: number): number => {
    const clampedX = clamp(x, -1, 1);
    if (bypass || k <= 1e-4) return clampedX;
    return Math.tanh(clampedX * (1 + k * 0.15)) / norm;
  };
  if (Array.isArray(input)) {
    return input.map(evalSample);
  }
  return evalSample(input as number);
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
  const sr = Math.max(8000, finiteOr(sampleRate, 48000));
  const decayTime = clamp(finiteOr(props.DecayTime, AUDIO_API_DEFAULTS.AudioReverb.DecayTime), 0.05, 12);
  const decayRatio = clamp(finiteOr(props.DecayRatio, AUDIO_API_DEFAULTS.AudioReverb.DecayRatio), 0.05, 1);
  const density = clamp(finiteOr(props.Density, AUDIO_API_DEFAULTS.AudioReverb.Density), 0.1, 1);
  const diffusion = clamp(finiteOr(props.Diffusion, AUDIO_API_DEFAULTS.AudioReverb.Diffusion), 0.1, 1);
  const earlyDelay = clamp(finiteOr(props.EarlyDelayTime, AUDIO_API_DEFAULTS.AudioReverb.EarlyDelayTime), 0, 0.25);
  const lateDelay = clamp(finiteOr(props.LateDelayTime, AUDIO_API_DEFAULTS.AudioReverb.LateDelayTime), 0, 0.5);
  const highCut = clamp(finiteOr(props.HighCutFrequency, AUDIO_API_DEFAULTS.AudioReverb.HighCutFrequency), 200, sr * 0.48);
  const lowShelfFreq = clamp(finiteOr(props.LowShelfFrequency, AUDIO_API_DEFAULTS.AudioReverb.LowShelfFrequency), 20, sr * 0.45);
  const lowShelfGainDb = clamp(finiteOr(props.LowShelfGain, AUDIO_API_DEFAULTS.AudioReverb.LowShelfGain), -36, 12);
  const lowShelfDelta = dbToLinear(lowShelfGainDb) - 1;

  const totalSamples = Math.max(64, Math.min(sr * 12, Math.round((earlyDelay + lateDelay + decayTime) * sr)));
  const earlyOffset = Math.round(earlyDelay * sr);
  const lateOffset = Math.min(totalSamples - 1, earlyOffset + Math.round(lateDelay * sr));
  const lpAlpha = clamp(1 - Math.exp((-2 * Math.PI * highCut) / sr), 0.02, 1);
  const lsAlpha = clamp(1 - Math.exp((-2 * Math.PI * lowShelfFreq) / sr), 0.002, 1);

  const chCount = Math.max(1, Math.min(8, Math.floor(finiteOr(channels, 2))));
  const out: Float32Array[] = [];
  for (let ch = 0; ch < chCount; ch++) {
    const buf = new Float32Array(totalSamples);
    const rng = mulberry32(0x52455642 + ch * 1013);
    let lpState = 0;
    let lsState = 0;

    // Sparse early reflections scaled by density.
    const earlyTapCount = Math.max(2, Math.round(8 * density));
    for (let t = 0; t < earlyTapCount; t++) {
      const frac = (t + 1) / earlyTapCount;
      const idx = Math.min(totalSamples - 1, earlyOffset + Math.round(frac * Math.max(1, lateOffset - earlyOffset)));
      buf[idx] += (rng() * 2 - 1) * (0.45 * (1 - 0.35 * frac));
    }

    // Exponentially decaying diffused tail with high-cut and low-shelf shaping.
    const tailLen = Math.max(1, totalSamples - lateOffset);
    for (let i = lateOffset; i < totalSamples; i++) {
      const dt = (i - lateOffset) / sr;
      const env = Math.pow(10, (-3 * dt) / (decayTime * (0.5 + 0.5 * decayRatio)));
      const gate = rng() <= density ? 1 : 0.25;
      const noise = (rng() * 2 - 1) * env * gate * (0.5 + 0.5 * diffusion);
      lpState += lpAlpha * (noise - lpState);
      lsState += lsAlpha * (lpState - lsState);
      const shaped = lpState + lsState * lowShelfDelta;
      const blend = 1 - (0.5 * (i - lateOffset)) / tailLen;
      buf[i] += shaped * blend;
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
  sampleMetrics?: () => AudioAnalyzerMetrics;
}

function getGlobalAudioContextCtor(): (new () => AudioContext) | null {
  const g = globalThis as unknown as {
    AudioContext?: new () => AudioContext;
    webkitAudioContext?: new () => AudioContext;
  };
  return g.AudioContext ?? g.webkitAudioContext ?? null;
}

function setParamSmooth(param: AudioParam | undefined | null, value: number, ctx: AudioContext): void {
  if (!param || !Number.isFinite(value)) return;
  try {
    if (typeof param.setTargetAtTime === 'function' && Number.isFinite(ctx.currentTime)) {
      param.setTargetAtTime(value, ctx.currentTime, 0.01);
    } else {
      param.value = value;
    }
  } catch {
    try {
      param.value = value;
    } catch {
      // Ignore read-only/mock AudioParam failures.
    }
  }
}

function makeDistortionCurve(level: number, samples = 256): Float32Array<ArrayBuffer> {
  const safeLevel = clamp(level, 0, 1);
  const k = safeLevel * 100;
  const curve = new Float32Array(new ArrayBuffer(samples * 4));
  if (k <= 1e-4) {
    for (let i = 0; i < samples; i++) {
      curve[i] = (i * 2) / (samples - 1) - 1;
    }
    return curve;
  }
  const norm = Math.tanh(1 + k * 0.15);
  for (let i = 0; i < samples; i++) {
    const x = (i * 2) / (samples - 1) - 1;
    curve[i] = Math.tanh(x * (1 + k * 0.15)) / norm;
  }
  return curve;
}

function safeDisconnect(node: AudioNode | null | undefined): void {
  if (!node) return;
  try {
    node.disconnect();
  } catch {
    // Ignore nodes already disconnected or disposed.
  }
}

function safeConnect(source: AudioNode, target: AudioNode, outputIndex?: number, inputIndex?: number): void {
  try {
    if (outputIndex !== undefined || inputIndex !== undefined) {
      source.connect(target, outputIndex ?? 0, inputIndex ?? 0);
    } else {
      source.connect(target);
    }
  } catch {
    try {
      source.connect(target);
    } catch {
      // Ignore duplicate or unsupported connections in mock/limited contexts.
    }
  }
}

export class AudioApiGraph {
  private readonly nodes = new Map<string, AudioGraphNode>();
  private readonly wires = new Map<string, AudioGraphWire>();
  private readonly handles = new Map<string, AudioNodeHandle>();
  private readonly wireConnections = new Map<
    string,
    { sourceId: string; targetId: string; outputIndex?: number; inputIndex?: number }
  >();
  private readonly edgeRefCounts = new Map<string, number>();
  private readonly spatialLinkGains = new Map<string, { emitterId: string; listenerId: string; gainNode: GainNode }>();
  private readonly audioBuffers = new Map<string, AudioBuffer>();
  private readonly bufferCache = new Map<string, AudioBuffer>();
  private readonly inFlightLoads = new Map<string, Promise<AudioBuffer | null>>();
  private readonly transportListeners = new Set<(event: AudioTransportEvent) => void>();
  private readonly activeSources = new Map<
    string,
    { source: AudioBufferSourceNode; startedAtCtxTime: number; startOffset: number; lastSpeed: number }
  >();
  private readonly oneShotSources = new Set<{ source: AudioBufferSourceNode; gain: GainNode }>();
  private soundService: SoundServiceConfig = { ...SOUND_SERVICE_DEFAULTS };
  private masterMuted = false;
  private readonly contextFactory: (() => AudioContext | null) | null;
  private context: AudioContext | null;
  private ownsContext: boolean;
  private contextInitAttempted: boolean;
  private readonly fallbackSampleRate: number;

  constructor(options?: AudioApiGraphOptions) {
    this.context = options?.audioContext ?? null;
    this.ownsContext = false;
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
        this.ownsContext = this.context !== null;
      } else {
        const Ctor = getGlobalAudioContextCtor();
        this.context = Ctor ? new Ctor() : null;
        this.ownsContext = this.context !== null;
      }
    } catch {
      this.context = null;
      this.ownsContext = false;
    }

    if (this.context) {
      this.materializeAllNodes();
      this.materializeAllWires();
      this.syncSpatialLinks();
    }
    return this.context;
  }

  public getSoundServiceConfig(): SoundServiceConfig {
    return { ...this.soundService };
  }

  public setSoundServiceConfig(patch: Partial<SoundServiceConfig>): SoundServiceConfig {
    if (patch.AmbientReverb !== undefined) {
      this.soundService.AmbientReverb = normalizeAmbientReverb(patch.AmbientReverb, this.soundService.AmbientReverb);
    }
    if (patch.VolumetricAudio !== undefined) {
      this.soundService.VolumetricAudio = normalizeVolumetricAudio(
        patch.VolumetricAudio,
        this.soundService.VolumetricAudio,
      );
    }
    if (patch.RespectFilteringEnabled !== undefined) {
      this.soundService.RespectFilteringEnabled = Boolean(patch.RespectFilteringEnabled);
    }
    if (patch.DistanceFactor !== undefined && Number.isFinite(Number(patch.DistanceFactor))) {
      this.soundService.DistanceFactor = clamp(Number(patch.DistanceFactor), 0.01, 1000);
    }
    if (patch.DopplerScale !== undefined && Number.isFinite(Number(patch.DopplerScale))) {
      this.soundService.DopplerScale = clamp(Number(patch.DopplerScale), 0, 10);
    }
    let rolloffChanged = false;
    if (patch.RolloffScale !== undefined && Number.isFinite(Number(patch.RolloffScale))) {
      const nextRolloff = clamp(Number(patch.RolloffScale), 0, 10);
      if (nextRolloff !== this.soundService.RolloffScale) {
        this.soundService.RolloffScale = nextRolloff;
        rolloffChanged = true;
      }
    }
    if (rolloffChanged && this.context) {
      for (const node of this.nodes.values()) {
        if (node.className !== 'Sound') continue;
        const h = this.handles.get(node.id);
        if (h) h.update(node.props as unknown as Record<string, unknown>, node);
      }
    }
    return this.getSoundServiceConfig();
  }

  public getContext(): AudioContext | null {
    return this.context;
  }

  /**
   * Resumes a suspended WebAudio `AudioContext` (e.g. after a user gesture).
   * Returns `false` safely in headless/SSR environments without throwing.
   */
  public async resumeContext(): Promise<boolean> {
    const ctx = this.ensureContext();
    if (!ctx) return false;
    if (ctx.state === 'running') return true;
    if (typeof ctx.resume !== 'function') return false;
    try {
      await ctx.resume();
      return ctx.state === 'running';
    } catch {
      return false;
    }
  }

  public getSampleRate(): number {
    return this.context ? Math.max(8000, finiteOr(this.context.sampleRate, this.fallbackSampleRate)) : this.fallbackSampleRate;
  }

  public getGraphStats(): AudioGraphStats {
    let connectedWireCount = 0;
    for (const wire of this.wires.values()) {
      if (wire.props.Connected) connectedWireCount++;
    }
    return {
      nodeCount: this.nodes.size,
      wireCount: this.wires.size,
      connectedWireCount,
      spatialLinkCount: this.getActiveSpatialLinks().length,
      activeSourceCount: this.activeSources.size,
      masterMuted: this.masterMuted,
      contextState: this.context ? this.context.state : 'headless',
    };
  }

  /**
   * Sets global master mute (matching Roblox Studio's Mute button / WASM verb 81 `audioMuted`).
   * Silences all `AudioDeviceOutput` nodes immediately without mutating individual node `Volume`s.
   */
  public setMasterMuted(muted: boolean): boolean {
    const next = Boolean(muted);
    if (this.masterMuted === next) return this.masterMuted;
    this.masterMuted = next;
    for (const node of this.nodes.values()) {
      if (node.className !== 'AudioDeviceOutput') continue;
      const h = this.handles.get(node.id);
      if (h) h.update(node.props as unknown as Record<string, unknown>, node);
    }
    return this.masterMuted;
  }

  public isMasterMuted(): boolean {
    return this.masterMuted;
  }

  /**
   * Subscribes to playback/load lifecycle events (`Played`, `Paused`, `Stopped`,
   * `Ended`, `Loaded`, `LoadFailed`) for `AudioPlayer` and `Sound` nodes.
   * Returns an unsubscribe function.
   */
  public onTransportEvent(listener: (event: AudioTransportEvent) => void): () => void {
    this.transportListeners.add(listener);
    return () => {
      this.transportListeners.delete(listener);
    };
  }

  private emitTransportEvent(
    type: AudioTransportEventType,
    node: AudioGraphNode<'AudioPlayer' | 'Sound'>,
    extra?: { url?: string; error?: string },
  ): void {
    if (this.transportListeners.size === 0) return;
    const props = node.props as AudioPlayerProps & SoundProps;
    const event: AudioTransportEvent = {
      type,
      nodeId: node.id,
      className: node.className,
      timePosition: Number.isFinite(props.TimePosition) ? props.TimePosition : 0,
      timeLength: Number.isFinite(props.TimeLength) ? props.TimeLength : 0,
      url: extra?.url,
      error: extra?.error,
    };
    for (const listener of this.transportListeners) {
      try {
        listener(event);
      } catch {
        // Isolate subscriber errors from audio transport state.
      }
    }
  }

  /**
   * Clears decoded `AudioBuffer` cache entries populated by `loadNodeAudio()`.
   */
  public clearBufferCache(): void {
    this.bufferCache.clear();
  }

  /**
   * Fetches and decodes the audio asset referenced by an `AudioPlayer` or `Sound` node,
   * caching decoded buffers by URL and deduplicating concurrent loads.
   * Safe in headless/SSR environments without `fetch` or `AudioContext` (returns `null`).
   */
  public async loadNodeAudio(id: string, options?: LoadNodeAudioOptions): Promise<AudioBuffer | null> {
    if (options?.signal?.aborted) return null;
    const node = this.nodes.get(id);
    if (!node || (node.className !== 'AudioPlayer' && node.className !== 'Sound')) {
      return null;
    }
    const rawRef =
      node.className === 'AudioPlayer'
        ? (node.props as AudioPlayerProps).Asset ||
          (node.props as AudioPlayerProps).AssetId ||
          (node.props as AudioPlayerProps).AudioContent
        : (node.props as SoundProps).SoundId;
    const url = resolveAudioAssetUrl(rawRef, options?.basePath);
    if (!url) {
      this.emitTransportEvent('LoadFailed', node as AudioGraphNode<'AudioPlayer' | 'Sound'>, {
        error: 'Unresolvable audio asset reference',
      });
      return null;
    }

    if (!options?.forceReload && this.bufferCache.has(url)) {
      const cached = this.bufferCache.get(url)!;
      this.setNodeAudioBuffer(id, cached);
      this.emitTransportEvent('Loaded', node as AudioGraphNode<'AudioPlayer' | 'Sound'>, { url });
      return cached;
    }

    const ctx = this.ensureContext();
    const fetchImpl = options?.fetchFn ?? (typeof globalThis.fetch === 'function' ? globalThis.fetch : null);
    if (!ctx || typeof ctx.decodeAudioData !== 'function' || !fetchImpl) {
      this.emitTransportEvent('LoadFailed', node as AudioGraphNode<'AudioPlayer' | 'Sound'>, {
        url,
        error: 'AudioContext or fetch unavailable',
      });
      return null;
    }

    let pending = options?.forceReload ? undefined : this.inFlightLoads.get(url);
    if (!pending) {
      pending = (async () => {
        try {
          const resp = await fetchImpl(url, options?.signal ? { signal: options.signal } : undefined);
          if (!resp.ok) {
            throw new Error(`HTTP ${resp.status}`);
          }
          const arrayBuf = await resp.arrayBuffer();
          const decoded = await ctx.decodeAudioData(arrayBuf.slice(0));
          if (this.context === ctx) {
            this.bufferCache.set(url, decoded);
          }
          return decoded;
        } finally {
          if (this.inFlightLoads.get(url) === pending) {
            this.inFlightLoads.delete(url);
          }
        }
      })();
      this.inFlightLoads.set(url, pending);
    }

    try {
      const decoded = await pending;
      if (decoded && this.nodes.get(id) === node) {
        this.setNodeAudioBuffer(id, decoded);
        this.emitTransportEvent('Loaded', node as AudioGraphNode<'AudioPlayer' | 'Sound'>, { url });
      }
      return decoded;
    } catch (err) {
      const message = err instanceof Error ? err.message : String(err);
      if (this.nodes.get(id) === node) {
        this.emitTransportEvent('LoadFailed', node as AudioGraphNode<'AudioPlayer' | 'Sound'>, {
          url,
          error: message,
        });
      }
      return null;
    }
  }

  /**
   * Preloads all `AudioPlayer` and `Sound` nodes with resolvable asset IDs in parallel.
   * Returns counts of loaded vs failed nodes.
   */
  public async loadAllAudioAssets(
    options?: LoadNodeAudioOptions,
  ): Promise<{ loaded: number; failed: number }> {
    const ids: string[] = [];
    for (const node of this.nodes.values()) {
      if (node.className !== 'AudioPlayer' && node.className !== 'Sound') continue;
      const rawRef =
        node.className === 'AudioPlayer'
          ? (node.props as AudioPlayerProps).Asset ||
            (node.props as AudioPlayerProps).AssetId ||
            (node.props as AudioPlayerProps).AudioContent
          : (node.props as SoundProps).SoundId;
      if (rawRef) ids.push(node.id);
    }
    const results = await Promise.all(ids.map((id) => this.loadNodeAudio(id, options)));
    let loaded = 0;
    let failed = 0;
    for (let i = 0; i < results.length; i++) {
      if (results[i]) loaded++;
      else failed++;
    }
    return { loaded, failed };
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

  /**
   * Returns all graph nodes sorted deterministically by category
   * (`Source` -> `Spatial` -> `Effect` -> `Routing` -> `Analysis` -> `Output` -> `Legacy`),
   * then `className`, then `id`.
   */
  public getNodesSorted(): AudioGraphNode[] {
    const order: Readonly<Record<AudioClassCategory, number>> = {
      Source: 0,
      Spatial: 1,
      Effect: 2,
      Routing: 3,
      Analysis: 4,
      Output: 5,
      Legacy: 6,
    };
    return Array.from(this.nodes.values()).sort((a, b) => {
      const ca = order[getAudioClassCategory(a.className)];
      const cb = order[getAudioClassCategory(b.className)];
      if (ca !== cb) return ca - cb;
      const clsCmp = a.className.localeCompare(b.className);
      if (clsCmp !== 0) return clsCmp;
      return a.id.localeCompare(b.id);
    });
  }

  public getNodesByClass<K extends AudioApiNodeClass>(className: K): Array<AudioGraphNode<K>> {
    const out: Array<AudioGraphNode<K>> = [];
    for (const node of this.nodes.values()) {
      if (node.className === className) out.push(node as AudioGraphNode<K>);
    }
    return out;
  }

  public getNodesByCategory(category: AudioClassCategory): AudioGraphNode[] {
    const out: AudioGraphNode[] = [];
    for (const node of this.nodes.values()) {
      if (getAudioClassCategory(node.className) === category) out.push(node);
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

  public getConnectedWiresForNode(nodeId: string): AudioGraphWire[] {
    const out: AudioGraphWire[] = [];
    for (const wire of this.wires.values()) {
      if (
        wire.props.Connected &&
        (wire.props.SourceInstance === nodeId || wire.props.TargetInstance === nodeId)
      ) {
        out.push(wire);
      }
    }
    return out;
  }

  public findWiresBetween(sourceId: string, targetId: string): AudioGraphWire[] {
    const out: AudioGraphWire[] = [];
    for (const wire of this.wires.values()) {
      if (
        wire.props.Connected &&
        wire.props.SourceInstance === sourceId &&
        wire.props.TargetInstance === targetId
      ) {
        out.push(wire);
      }
    }
    return out;
  }

  public hasWireBetween(sourceId: string, targetId: string): boolean {
    for (const wire of this.wires.values()) {
      if (
        wire.props.Connected &&
        wire.props.SourceInstance === sourceId &&
        wire.props.TargetInstance === targetId
      ) {
        return true;
      }
    }
    return false;
  }

  /**
   * Returns all connected-graph root nodes (nodes with no incoming connected wires).
   */
  public getSourceNodes(): AudioGraphNode[] {
    const hasIncoming = new Set<string>();
    for (const wire of this.wires.values()) {
      if (wire.props.Connected && wire.props.TargetInstance) {
        hasIncoming.add(wire.props.TargetInstance);
      }
    }
    const out: AudioGraphNode[] = [];
    for (const node of this.nodes.values()) {
      if (!hasIncoming.has(node.id)) out.push(node);
    }
    return out;
  }

  /**
   * Returns all connected-graph leaf nodes (nodes with no outgoing connected wires).
   */
  public getSinkNodes(): AudioGraphNode[] {
    const hasOutgoing = new Set<string>();
    for (const wire of this.wires.values()) {
      if (wire.props.Connected && wire.props.SourceInstance) {
        hasOutgoing.add(wire.props.SourceInstance);
      }
    }
    const out: AudioGraphNode[] = [];
    for (const node of this.nodes.values()) {
      if (!hasOutgoing.has(node.id)) out.push(node);
    }
    return out;
  }

  /**
   * Returns true if `nodeId` (`AudioCompressor`, `AudioGate`, or `CompressorSoundEffect`)
   * has a connected incoming wire targeting its `'Sidechain'` pin or a non-empty `SideChain` property.
   */
  public hasSidechainInput(nodeId: string): boolean {
    const node = this.nodes.get(nodeId);
    if (!node) return false;
    if (node.className === 'CompressorSoundEffect') {
      const sc = (node.props as CompressorSoundEffectProps).SideChain;
      if (sc && this.nodes.has(sc)) return true;
    }
    for (const wire of this.wires.values()) {
      if (
        wire.props.Connected &&
        wire.props.TargetInstance === nodeId &&
        wire.props.TargetName === 'Sidechain'
      ) {
        return true;
      }
    }
    return false;
  }

  /**
   * Returns all downstream node IDs reachable from `nodeId` via connected wires (BFS, cycle-safe).
   */
  public getDownstreamNodes(nodeId: string): string[] {
    if (!this.nodes.has(nodeId)) return [];
    const visited = new Set<string>([nodeId]);
    const queue: string[] = [nodeId];
    let head = 0;
    const result: string[] = [];
    while (head < queue.length) {
      const current = queue[head++];
      for (const wire of this.wires.values()) {
        if (!wire.props.Connected || wire.props.SourceInstance !== current) continue;
        const next = wire.props.TargetInstance;
        if (next && this.nodes.has(next) && !visited.has(next)) {
          visited.add(next);
          result.push(next);
          queue.push(next);
        }
      }
    }
    return result;
  }

  /**
   * Returns all upstream node IDs that can reach `nodeId` via connected wires (BFS, cycle-safe).
   */
  public getUpstreamNodes(nodeId: string): string[] {
    if (!this.nodes.has(nodeId)) return [];
    const visited = new Set<string>([nodeId]);
    const queue: string[] = [nodeId];
    let head = 0;
    const result: string[] = [];
    while (head < queue.length) {
      const current = queue[head++];
      for (const wire of this.wires.values()) {
        if (!wire.props.Connected || wire.props.TargetInstance !== current) continue;
        const prev = wire.props.SourceInstance;
        if (prev && this.nodes.has(prev) && !visited.has(prev)) {
          visited.add(prev);
          result.push(prev);
          queue.push(prev);
        }
      }
    }
    return result;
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
      if (className === 'SoundGroup') {
        this.refreshSoundGroupMembers(id);
      }
      if (className === 'AudioEmitter' || className === 'AudioListener') {
        this.syncSpatialLinks();
      }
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

  /**
   * Deep-clones an existing node (class, properties, and 3D transform) under `newId`.
   * Returns `null` if `sourceId` does not exist.
   */
  public cloneNode(sourceId: string, newId: string): AudioGraphNode | null {
    const src = this.nodes.get(sourceId);
    if (!src) return null;
    const clonedProps: Record<string, unknown> = {};
    for (const [k, v] of Object.entries(src.props as unknown as Record<string, unknown>)) {
      if (Array.isArray(v)) {
        clonedProps[k] = v.map((item) => (item && typeof item === 'object' ? { ...item } : item));
      } else if (v && typeof v === 'object') {
        clonedProps[k] = { ...v };
      } else {
        clonedProps[k] = v;
      }
    }
    if (src.className === 'AudioPlayer') {
      clonedProps.IsPlaying = false;
      clonedProps.TimePosition = 0;
    } else if (src.className === 'Sound') {
      clonedProps.IsPlaying = false;
      clonedProps.Playing = false;
      clonedProps.IsPaused = false;
      clonedProps.TimePosition = 0;
    }
    const created = this.addNode(newId, src.className, clonedProps as Partial<AudioNodePropsMap[typeof src.className]>);
    if ((src.className === 'AudioPlayer' || src.className === 'Sound') && this.audioBuffers.has(sourceId)) {
      this.audioBuffers.set(newId, this.audioBuffers.get(sourceId)!);
    }
    this.setNodeTransform(newId, src.position, src.forward, src.up);
    return created;
  }

  public updateNodeProps(id: string, partialProps: Record<string, unknown>): AudioGraphNode | undefined {
    const node = this.nodes.get(id);
    if (!node) return undefined;
    const prevAssetRef =
      node.className === 'Sound'
        ? (node.props as SoundProps).SoundId
        : node.className === 'AudioPlayer'
          ? (node.props as AudioPlayerProps).Asset ||
            (node.props as AudioPlayerProps).AssetId ||
            (node.props as AudioPlayerProps).AudioContent
          : '';

    node.props = mergeProps(node.className, node.props, partialProps);

    if (node.className === 'Sound' || node.className === 'AudioPlayer') {
      const nextAssetRef =
        node.className === 'Sound'
          ? (node.props as SoundProps).SoundId
          : (node.props as AudioPlayerProps).Asset ||
            (node.props as AudioPlayerProps).AssetId ||
            (node.props as AudioPlayerProps).AudioContent;
      if (nextAssetRef !== prevAssetRef && this.audioBuffers.has(id)) {
        this.setNodeAudioBuffer(id, null);
      }
    }

    const handle = this.handles.get(id);
    if (handle) {
      handle.update(node.props as unknown as Record<string, unknown>, node);
    }
    if (node.className === 'AudioPlayer' || node.className === 'Sound') {
      this.syncActiveSourceParams(id, node);
    }
    if (node.className === 'SoundGroup') {
      this.refreshSoundGroupMembers(id);
    }
    if (node.className === 'AudioEmitter' || node.className === 'AudioListener') {
      this.syncSpatialLinks();
    }
    return node;
  }

  private refreshSoundGroupMembers(groupId: string): void {
    const members = this.getSoundGroupMembers(groupId);
    for (let i = 0; i < members.length; i++) {
      const member = members[i];
      const memberHandle = this.handles.get(member.id);
      if (memberHandle) {
        memberHandle.update(member.props as unknown as Record<string, unknown>, member);
      }
    }
  }

  /**
   * Returns all `Sound` nodes referencing `groupId` via `Sound.SoundGroup`.
   */
  public getSoundGroupMembers(groupId: string): Array<AudioGraphNode<'Sound'>> {
    const out: Array<AudioGraphNode<'Sound'>> = [];
    for (const node of this.nodes.values()) {
      if (node.className === 'Sound' && (node.props as SoundProps).SoundGroup === groupId) {
        out.push(node as AudioGraphNode<'Sound'>);
      }
    }
    return out;
  }

  /**
   * Returns effective linear volume for a legacy `Sound`, multiplying `Sound.Volume`
   * by its referenced `SoundGroup.Volume` when present.
   */
  public getEffectiveSoundVolume(soundId: string): number {
    const sound = this.nodes.get(soundId);
    if (!sound || sound.className !== 'Sound') return 0;
    const props = sound.props as SoundProps;
    let groupVol = 1;
    if (props.SoundGroup) {
      const group = this.nodes.get(props.SoundGroup);
      if (group && group.className === 'SoundGroup') {
        groupVol = clamp((group.props as SoundGroupProps).Volume, 0, 10);
      }
    }
    return clamp(props.Volume, 0, 10) * groupVol;
  }

  private syncActiveSourceParams(id: string, node: AudioGraphNode): void {
    const active = this.activeSources.get(id);
    const ctx = this.context;
    if (!active || !ctx) return;
    if (Number.isFinite(ctx.currentTime)) {
      active.startOffset = this.getLiveTimePosition(id);
      active.startedAtCtxTime = ctx.currentTime;
    }
    const isPlayer = node.className === 'AudioPlayer';
    const props = node.props as AudioPlayerProps & SoundProps;
    const speed = clamp(props.PlaybackSpeed, 0, 20);
    active.lastSpeed = speed;
    setParamSmooth(active.source.playbackRate, speed, ctx);
    const looping = isPlayer ? Boolean(props.Looping) : Boolean(props.Looped);
    active.source.loop = looping;
    const duration = Math.max(0, props.TimeLength);
    if (looping && duration > 0) {
      const loopStart = clamp(props.LoopRegion.min, 0, duration);
      const loopEnd = clamp(props.LoopRegion.max, loopStart, duration);
      if (loopEnd > loopStart) {
        active.source.loopStart = loopStart;
        active.source.loopEnd = loopEnd;
      }
    }
  }

  /**
   * Toggles mute/bypass state on any audio node:
   * - `AudioDeviceInput`: sets `Muted`
   * - `*SoundEffect`: sets `Enabled = !muted`
   * - `Audio*` effects with `Bypass`: sets `Bypass = muted`
   * - `AudioSpeechToText`: sets `Enabled = !muted`
   */
  public setNodeBypassedOrMuted(id: string, muted: boolean): boolean {
    const node = this.nodes.get(id);
    if (!node) return false;
    const props = node.props as unknown as Record<string, unknown>;
    if ('Muted' in props) {
      this.updateNodeProps(id, { Muted: Boolean(muted) });
      return true;
    }
    if ('Bypass' in props) {
      this.updateNodeProps(id, { Bypass: Boolean(muted) });
      return true;
    }
    if ('Enabled' in props) {
      this.updateNodeProps(id, { Enabled: !Boolean(muted) });
      return true;
    }
    return false;
  }

  public isNodeBypassedOrMuted(id: string): boolean {
    const node = this.nodes.get(id);
    if (!node) return false;
    if (node.className === 'AudioDeviceInput') {
      const p = node.props as AudioDeviceInputProps;
      return Boolean(p.Muted || !p.Active);
    }
    const props = node.props as unknown as Record<string, unknown>;
    if ('Muted' in props) return Boolean(props.Muted);
    if ('Bypass' in props) return Boolean(props.Bypass);
    if ('Enabled' in props) return !Boolean(props.Enabled);
    return false;
  }

  public removeNode(id: string): boolean {
    const node = this.nodes.get(id);
    if (!node) return false;

    if (node.className === 'Sound' && (node.props as SoundProps).PlayOnRemove && !this.masterMuted && this.context) {
      const buf = this.audioBuffers.get(id);
      if (buf && typeof this.context.createBufferSource === 'function' && this.context.destination) {
        try {
          const oneShot = this.context.createBufferSource();
          const gain = this.context.createGain();
          oneShot.buffer = buf;
          setParamSmooth(gain.gain, this.getEffectiveSoundVolume(id), this.context);
          setParamSmooth(oneShot.playbackRate, clamp((node.props as SoundProps).PlaybackSpeed, 0, 20), this.context);
          safeConnect(oneShot, gain);
          safeConnect(gain, this.context.destination);
          const entry = { source: oneShot, gain };
          this.oneShotSources.add(entry);
          oneShot.onended = () => {
            this.oneShotSources.delete(entry);
            safeDisconnect(oneShot);
            safeDisconnect(gain);
          };
          oneShot.start(0);
        } catch {
          // Ignore mock/headless one-shot errors.
        }
      }
    }

    for (const [wireId, wire] of this.wires.entries()) {
      if (wire.props.SourceInstance === id || wire.props.TargetInstance === id) {
        this.detachWireAudio(wireId);
        wire.props.Connected = false;
      }
    }

    for (const [linkKey, link] of Array.from(this.spatialLinkGains.entries())) {
      if (link.emitterId === id || link.listenerId === id) {
        this.detachSpatialLink(linkKey);
      }
    }

    this.stopActiveSource(id);
    this.audioBuffers.delete(id);

    const handle = this.handles.get(id);
    if (handle) {
      handle.dispose();
      this.handles.delete(id);
    }
    const deleted = this.nodes.delete(id);
    if (deleted && node.className === 'SoundGroup') {
      this.refreshSoundGroupMembers(id);
    }
    return deleted;
  }

  /**
   * Attaches a decoded WebAudio `AudioBuffer` to an `AudioPlayer` or `Sound` node,
   * updating `TimeLength` and `IsReady`/`IsLoaded`.
   */
  public setNodeAudioBuffer(id: string, buffer: AudioBuffer | null): boolean {
    const node = this.nodes.get(id);
    if (!node || (node.className !== 'AudioPlayer' && node.className !== 'Sound')) {
      return false;
    }
    this.stopActiveSource(id);
    if (!buffer) {
      this.audioBuffers.delete(id);
      if (node.className === 'AudioPlayer') {
        const p = node.props as AudioPlayerProps;
        p.IsReady = false;
        p.TimeLength = 0;
        p.TimePosition = 0;
        p.IsPlaying = false;
      } else {
        const s = node.props as SoundProps;
        s.IsLoaded = false;
        s.TimeLength = 0;
        s.TimePosition = 0;
        s.IsPlaying = false;
        s.Playing = false;
        s.IsPaused = false;
      }
      return true;
    }

    this.audioBuffers.set(id, buffer);
    const duration = Number.isFinite(buffer.duration) ? Math.max(0, buffer.duration) : 0;
    let shouldAutoPlay = false;
    if (node.className === 'AudioPlayer') {
      const p = node.props as AudioPlayerProps;
      p.IsReady = true;
      p.TimeLength = duration;
      shouldAutoPlay = Boolean(p.AutoPlay);
    } else {
      const s = node.props as SoundProps;
      s.IsLoaded = true;
      s.TimeLength = duration;
      shouldAutoPlay = Boolean(s.Playing) && !Boolean(s.IsPaused);
    }
    if (shouldAutoPlay) {
      this.playNode(id);
    }
    return true;
  }

  public playNode(id: string): boolean {
    const node = this.nodes.get(id);
    if (!node || (node.className !== 'AudioPlayer' && node.className !== 'Sound')) {
      return false;
    }
    this.stopActiveSource(id);

    const isPlayer = node.className === 'AudioPlayer';
    const props = node.props as AudioPlayerProps & SoundProps;
    const speed = clamp(props.PlaybackSpeed, 0, 20);
    const duration = Math.max(0, props.TimeLength);
    const regionsEnabled = isPlayer || Boolean(props.PlaybackRegionsEnabled);
    const regionMin = regionsEnabled ? Math.max(0, props.PlaybackRegion.min) : 0;
    const regionMax =
      regionsEnabled && duration > 0
        ? Math.min(duration, Math.max(regionMin, props.PlaybackRegion.max))
        : duration;

    let offset = Number.isFinite(props.TimePosition) ? props.TimePosition : regionMin;
    if (duration > 0) {
      offset = clamp(offset, regionMin, Math.max(regionMin, regionMax));
      if (offset >= regionMax && regionMax > regionMin) offset = regionMin;
    } else {
      offset = Math.max(0, offset);
    }
    props.TimePosition = offset;
    props.IsPlaying = true;
    if (!isPlayer) {
      props.Playing = true;
      props.IsPaused = false;
    }

    const ctx = this.context;
    const buffer = this.audioBuffers.get(id);
    const handle = this.handles.get(id);
    if (ctx && buffer && handle && typeof ctx.createBufferSource === 'function') {
      const src = ctx.createBufferSource();
      src.buffer = buffer;
      const looping = isPlayer ? Boolean(props.Looping) : Boolean(props.Looped);
      src.loop = looping;
      if (looping && duration > 0) {
        const loopStart = clamp(props.LoopRegion.min, 0, duration);
        const loopEnd = clamp(props.LoopRegion.max, loopStart, duration);
        if (loopEnd > loopStart) {
          src.loopStart = loopStart;
          src.loopEnd = loopEnd;
        }
      }
      setParamSmooth(src.playbackRate, speed, ctx);
      safeConnect(src, handle.input);

      const startedAt = Number.isFinite(ctx.currentTime) ? ctx.currentTime : 0;
      const entry = { source: src, startedAtCtxTime: startedAt, startOffset: offset, lastSpeed: speed };
      this.activeSources.set(id, entry);

      src.onended = () => {
        if (this.activeSources.get(id) === entry) {
          this.activeSources.delete(id);
          safeDisconnect(src);
          props.IsPlaying = false;
          if (!isPlayer) props.Playing = false;
          this.emitTransportEvent('Ended', node as AudioGraphNode<'AudioPlayer' | 'Sound'>);
        }
      };

      try {
        if (!looping && regionMax > offset) {
          src.start(0, offset, regionMax - offset);
        } else {
          src.start(0, offset);
        }
      } catch {
        this.activeSources.delete(id);
        safeDisconnect(src);
      }
    }
    this.emitTransportEvent('Played', node as AudioGraphNode<'AudioPlayer' | 'Sound'>);
    return true;
  }

  /**
   * Computes the live playback head position in seconds for an `AudioPlayer` or `Sound`,
   * wrapping cleanly inside `LoopRegion` when looping is enabled.
   */
  public getLiveTimePosition(id: string): number {
    const node = this.nodes.get(id);
    if (!node || (node.className !== 'AudioPlayer' && node.className !== 'Sound')) {
      return 0;
    }
    const isPlayer = node.className === 'AudioPlayer';
    const props = node.props as AudioPlayerProps & SoundProps;
    const active = this.activeSources.get(id);
    if (!active || !this.context || !Number.isFinite(this.context.currentTime)) {
      return Number.isFinite(props.TimePosition) ? Math.max(0, props.TimePosition) : 0;
    }
    const elapsed = Math.max(0, this.context.currentTime - active.startedAtCtxTime) * active.lastSpeed;
    const rawPos = active.startOffset + elapsed;
    const duration = Math.max(0, props.TimeLength);
    const looping = isPlayer ? Boolean(props.Looping) : Boolean(props.Looped);
    if (looping && duration > 0) {
      const loopStart = clamp(props.LoopRegion.min, 0, duration);
      const loopEnd = clamp(props.LoopRegion.max, loopStart, duration);
      const span = loopEnd > loopStart ? loopEnd - loopStart : duration;
      const base = loopEnd > loopStart ? loopStart : 0;
      if (span > 0 && rawPos >= base) {
        return base + ((rawPos - base) % span);
      }
    }
    return duration > 0 ? clamp(rawPos, 0, duration) : Math.max(0, rawPos);
  }

  /**
   * Returns normalized playback progress in [0, 1] for an `AudioPlayer` or `Sound` node.
   */
  public getPlaybackProgress(id: string): number {
    const node = this.nodes.get(id);
    if (!node || (node.className !== 'AudioPlayer' && node.className !== 'Sound')) {
      return 0;
    }
    const duration = Number((node.props as AudioPlayerProps | SoundProps).TimeLength);
    if (!Number.isFinite(duration) || duration <= 0) return 0;
    return clamp(this.getLiveTimePosition(id) / duration, 0, 1);
  }

  public pauseNode(id: string): boolean {
    const node = this.nodes.get(id);
    if (!node || (node.className !== 'AudioPlayer' && node.className !== 'Sound')) {
      return false;
    }
    const props = node.props as AudioPlayerProps & SoundProps;
    if (this.activeSources.has(id)) {
      props.TimePosition = this.getLiveTimePosition(id);
    }
    this.stopActiveSource(id);
    props.IsPlaying = false;
    if (node.className === 'Sound') {
      props.Playing = false;
      props.IsPaused = true;
    }
    this.emitTransportEvent('Paused', node as AudioGraphNode<'AudioPlayer' | 'Sound'>);
    return true;
  }

  public isNodePaused(id: string): boolean {
    const node = this.nodes.get(id);
    if (!node) return false;
    if (node.className === 'Sound') {
      return Boolean((node.props as SoundProps).IsPaused);
    }
    if (node.className === 'AudioPlayer') {
      const p = node.props as AudioPlayerProps;
      return !p.IsPlaying && p.TimePosition > 0;
    }
    return false;
  }

  /**
   * Resumes a paused `Sound` or `AudioPlayer` from its saved `TimePosition`
   * (matching Roblox `Sound:Resume()`). Returns `false` if the node is not paused.
   */
  public resumeNode(id: string): boolean {
    if (!this.isNodePaused(id)) return false;
    return this.playNode(id);
  }

  public stopNode(id: string): boolean {
    const node = this.nodes.get(id);
    if (!node || (node.className !== 'AudioPlayer' && node.className !== 'Sound')) {
      return false;
    }
    this.stopActiveSource(id);
    const props = node.props as AudioPlayerProps & SoundProps;
    props.IsPlaying = false;
    props.TimePosition = 0;
    if (node.className === 'Sound') {
      props.Playing = false;
      props.IsPaused = false;
    }
    this.emitTransportEvent('Stopped', node as AudioGraphNode<'AudioPlayer' | 'Sound'>);
    return true;
  }

  /**
   * Stops all playing `AudioPlayer` and `Sound` nodes and resets their `TimePosition` to 0.
   * Returns the number of nodes stopped.
   */
  public stopAll(): number {
    let count = 0;
    for (const node of this.nodes.values()) {
      if (node.className !== 'AudioPlayer' && node.className !== 'Sound') continue;
      const props = node.props as AudioPlayerProps & SoundProps;
      if (props.IsPlaying || this.activeSources.has(node.id) || (node.className === 'Sound' && props.Playing)) {
        this.stopNode(node.id);
        count++;
      }
    }
    return count;
  }

  /**
   * Plays a one-shot non-spatial local copy of a `Sound` or `AudioPlayer` directly
   * to `ctx.destination` (matching Roblox `SoundService:PlayLocalSound(sound)`).
   * Respects `masterMuted`, `SoundGroup` volume, and `PlaybackSpeed`, and cleans up
   * nodes on `onended`.
   */
  public playLocalSound(id: string): boolean {
    const node = this.nodes.get(id);
    if (!node || (node.className !== 'AudioPlayer' && node.className !== 'Sound')) {
      return false;
    }
    if (this.masterMuted) return false;
    const ctx = this.context;
    const buf = this.audioBuffers.get(id);
    if (!ctx || !buf || !ctx.destination || typeof ctx.createBufferSource !== 'function') {
      return false;
    }
    const isPlayer = node.className === 'AudioPlayer';
    const props = node.props as AudioPlayerProps & SoundProps;
    const vol = isPlayer ? clamp(props.Volume, 0, 10) : this.getEffectiveSoundVolume(id);
    const speed = clamp(props.PlaybackSpeed, 0, 20);
    try {
      const src = ctx.createBufferSource();
      const gain = ctx.createGain();
      src.buffer = buf;
      setParamSmooth(gain.gain, vol, ctx);
      setParamSmooth(src.playbackRate, speed, ctx);
      safeConnect(src, gain);
      safeConnect(gain, ctx.destination);
      const entry = { source: src, gain };
      this.oneShotSources.add(entry);
      src.onended = () => {
        this.oneShotSources.delete(entry);
        safeDisconnect(src);
        safeDisconnect(gain);
      };
      src.start(0);
      this.emitTransportEvent('Played', node as AudioGraphNode<'AudioPlayer' | 'Sound'>);
      return true;
    } catch {
      return false;
    }
  }

  public seekNode(id: string, timeSeconds: number): boolean {
    const node = this.nodes.get(id);
    if (!node || (node.className !== 'AudioPlayer' && node.className !== 'Sound')) {
      return false;
    }
    const props = node.props as AudioPlayerProps & SoundProps;
    const safeTime = Number.isFinite(timeSeconds) ? Math.max(0, timeSeconds) : 0;
    props.TimePosition = props.TimeLength > 0 ? clamp(safeTime, 0, props.TimeLength) : safeTime;
    if (props.IsPlaying) {
      return this.playNode(id);
    }
    return true;
  }

  private stopActiveSource(id: string): void {
    const active = this.activeSources.get(id);
    if (!active) return;
    this.activeSources.delete(id);
    active.source.onended = null;
    try {
      active.source.stop();
    } catch {
      // Ignore if already stopped.
    }
    safeDisconnect(active.source);
  }

  /**
   * Returns true if an `AudioPlayer` or `Sound` node is currently playing.
   */
  public isNodePlaying(id: string): boolean {
    const node = this.nodes.get(id);
    if (!node || (node.className !== 'AudioPlayer' && node.className !== 'Sound')) {
      return false;
    }
    const props = node.props as AudioPlayerProps & SoundProps;
    return Boolean(props.IsPlaying) || this.activeSources.has(id);
  }

  /**
   * Returns IDs of all `AudioPlayer` and `Sound` nodes currently playing.
   */
  public getPlayingNodeIds(): string[] {
    const out: string[] = [];
    for (const node of this.nodes.values()) {
      if (node.className !== 'AudioPlayer' && node.className !== 'Sound') continue;
      if (this.isNodePlaying(node.id)) out.push(node.id);
    }
    return out;
  }

  /**
   * Audits the audio graph for disconnected wires, invalid pins, self-loops,
   * dangling node references (`SoundGroup`, `PositionInstance`, `SideChain`),
   * unmatched spatial emitter/listener interaction groups, and empty asset references.
   */
  public validateGraph(): AudioGraphDiagnostic[] {
    const diagnostics: AudioGraphDiagnostic[] = [];
    for (const wire of this.wires.values()) {
      if (wire.props.SourceInstance && wire.props.SourceInstance === wire.props.TargetInstance) {
        diagnostics.push({
          severity: 'error',
          code: 'self-loop',
          targetId: wire.id,
          message: `Wire "${wire.id}" connects node "${wire.props.SourceInstance}" to itself.`,
        });
        continue;
      }
      if (!wire.props.Connected) {
        diagnostics.push({
          severity: 'warning',
          code: 'disconnected-wire',
          targetId: wire.id,
          message: `Wire "${wire.id}" is not connected.`,
        });
        continue;
      }
      const src = wire.props.SourceInstance ? this.nodes.get(wire.props.SourceInstance) : undefined;
      const dst = wire.props.TargetInstance ? this.nodes.get(wire.props.TargetInstance) : undefined;
      if (
        src &&
        dst &&
        !isValidWireConnection(src.className, wire.props.SourceName, dst.className, wire.props.TargetName)
      ) {
        diagnostics.push({
          severity: 'error',
          code: 'invalid-pins',
          targetId: wire.id,
          message: `Wire "${wire.id}" uses invalid pins ${src.className}.${wire.props.SourceName} -> ${dst.className}.${wire.props.TargetName}.`,
        });
      }
    }

    const listenerGroups = new Set<string>();
    const emitterGroups = new Set<string>();
    for (const node of this.nodes.values()) {
      if (node.className === 'AudioListener') {
        const lProps = node.props as AudioListenerProps;
        listenerGroups.add(lProps.AudioInteractionGroup ?? '');
        if (lProps.PositionType === 'Instance' && lProps.PositionInstance && !this.nodes.has(lProps.PositionInstance)) {
          diagnostics.push({
            severity: 'warning',
            code: 'dangling-ref',
            targetId: node.id,
            message: `AudioListener "${node.id}" references missing PositionInstance "${lProps.PositionInstance}".`,
          });
        }
      } else if (node.className === 'AudioEmitter') {
        const eProps = node.props as AudioEmitterProps;
        emitterGroups.add(eProps.AudioInteractionGroup ?? '');
        if (eProps.PositionType === 'Instance' && eProps.PositionInstance && !this.nodes.has(eProps.PositionInstance)) {
          diagnostics.push({
            severity: 'warning',
            code: 'dangling-ref',
            targetId: node.id,
            message: `AudioEmitter "${node.id}" references missing PositionInstance "${eProps.PositionInstance}".`,
          });
        }
      } else if (node.className === 'AudioPlayer') {
        const p = node.props as AudioPlayerProps;
        if (!p.Asset && !p.AssetId && !p.AudioContent) {
          diagnostics.push({
            severity: 'warning',
            code: 'empty-asset',
            targetId: node.id,
            message: `AudioPlayer "${node.id}" has no Asset/AssetId configured.`,
          });
        }
      } else if (node.className === 'Sound') {
        const s = node.props as SoundProps;
        if (!s.SoundId) {
          diagnostics.push({
            severity: 'warning',
            code: 'empty-asset',
            targetId: node.id,
            message: `Sound "${node.id}" has no SoundId configured.`,
          });
        }
        if (s.SoundGroup && !this.nodes.has(s.SoundGroup)) {
          diagnostics.push({
            severity: 'warning',
            code: 'dangling-ref',
            targetId: node.id,
            message: `Sound "${node.id}" references missing SoundGroup "${s.SoundGroup}".`,
          });
        }
      } else if (node.className === 'CompressorSoundEffect') {
        const c = node.props as CompressorSoundEffectProps;
        if (c.SideChain && !this.nodes.has(c.SideChain)) {
          diagnostics.push({
            severity: 'warning',
            code: 'dangling-ref',
            targetId: node.id,
            message: `CompressorSoundEffect "${node.id}" references missing SideChain "${c.SideChain}".`,
          });
        }
      }
    }

    for (const node of this.nodes.values()) {
      if (node.className === 'AudioEmitter') {
        const group = (node.props as AudioEmitterProps).AudioInteractionGroup ?? '';
        if (!listenerGroups.has(group)) {
          diagnostics.push({
            severity: 'warning',
            code: 'unmatched-emitter',
            targetId: node.id,
            message: `AudioEmitter "${node.id}" has no matching AudioListener in group "${group}".`,
          });
        }
      } else if (node.className === 'AudioListener') {
        const group = (node.props as AudioListenerProps).AudioInteractionGroup ?? '';
        if (emitterGroups.size > 0 && !emitterGroups.has(group)) {
          diagnostics.push({
            severity: 'warning',
            code: 'unmatched-listener',
            targetId: node.id,
            message: `AudioListener "${node.id}" has no matching AudioEmitter in group "${group}".`,
          });
        }
      }
    }
    return diagnostics;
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
    if (forward) node.forward = normalizeUnitVec3(forward, node.forward);
    if (up) node.up = normalizeUnitVec3(up, node.up);

    const handle = this.handles.get(id);
    if (handle) {
      handle.update(node.props as unknown as Record<string, unknown>, node);
    }
    for (const other of this.nodes.values()) {
      if (other.id === id) continue;
      if (other.className !== 'AudioEmitter' && other.className !== 'AudioListener') continue;
      const otherProps = other.props as AudioEmitterProps | AudioListenerProps;
      if (otherProps.PositionType === 'Instance' && otherProps.PositionInstance === id) {
        const otherHandle = this.handles.get(other.id);
        if (otherHandle) {
          otherHandle.update(other.props as unknown as Record<string, unknown>, other);
        }
      }
    }
    if (this.context) {
      this.syncSpatialLinks();
    }
    return true;
  }

  private resolveNodePosition(node: AudioGraphNode): AudioVec3 {
    if (node.className === 'AudioEmitter' || node.className === 'AudioListener') {
      const props = node.props as AudioEmitterProps | AudioListenerProps;
      if (props.PositionType === 'Instance' && props.PositionInstance && props.PositionInstance !== node.id) {
        const refNode = this.nodes.get(props.PositionInstance);
        if (refNode) return refNode.position;
      }
    }
    return node.position;
  }

  public computeEmitterGain(emitterId: string, listenerId: string): number {
    const emitter = this.nodes.get(emitterId);
    const listener = this.nodes.get(listenerId);
    if (!emitter || emitter.className !== 'AudioEmitter' || !listener || listener.className !== 'AudioListener') {
      return 0;
    }
    const eProps = emitter.props as AudioEmitterProps;
    const lProps = listener.props as AudioListenerProps;
    if ((eProps.AudioInteractionGroup ?? '') !== (lProps.AudioInteractionGroup ?? '')) {
      return 0;
    }

    const ePos = this.resolveNodePosition(emitter);
    const lPos = this.resolveNodePosition(listener);
    const dx = ePos.x - lPos.x;
    const dy = ePos.y - lPos.y;
    const dz = ePos.z - lPos.z;
    const distance = Math.sqrt(dx * dx + dy * dy + dz * dz);

    let gain = computeDistanceAttenuation(eProps.DistanceAttenuation, distance, {
      mode: eProps.DistanceAttenuationMode,
      minDistance: eProps.DistanceAttenuationBounds.min,
      maxDistance: eProps.DistanceAttenuationBounds.max,
    });

    if (lProps.DistanceAttenuation && lProps.DistanceAttenuation.length > 0) {
      gain *= computeDistanceAttenuation(lProps.DistanceAttenuation, distance);
    }

    if (distance > 1e-6) {
      if (eProps.AngleAttenuation && eProps.AngleAttenuation.length > 0) {
        const emitterToListener: AudioVec3 = { x: -dx, y: -dy, z: -dz };
        const angle = computeAngleDegrees(emitter.forward, emitterToListener);
        gain *= computeAngleAttenuation(eProps.AngleAttenuation, angle);
      }
      if (lProps.AngleAttenuation && lProps.AngleAttenuation.length > 0) {
        const listenerToEmitter: AudioVec3 = { x: dx, y: dy, z: dz };
        const angle = computeAngleDegrees(listener.forward, listenerToEmitter);
        gain *= computeAngleAttenuation(lProps.AngleAttenuation, angle);
      }
    }

    return clamp(gain, 0, 1);
  }

  /**
   * Computes 3D constant-power stereo pan (`leftGain`, `rightGain`, `pan` in [-1, 1])
   * for an `AudioEmitter` or `Sound` relative to an `AudioListener`.
   */
  public computeStereoPan(sourceId: string, listenerId: string): StereoPanResult {
    const source = this.nodes.get(sourceId);
    const listener = this.nodes.get(listenerId);
    if (!source || !listener || listener.className !== 'AudioListener') {
      return { pan: 0, leftGain: 0, rightGain: 0, attenuation: 0 };
    }
    let att = 0;
    if (source.className === 'AudioEmitter') {
      att = this.computeEmitterGain(sourceId, listenerId);
    } else if (source.className === 'Sound') {
      att = this.computeSoundGain(sourceId, listenerId);
    } else {
      return { pan: 0, leftGain: 0, rightGain: 0, attenuation: 0 };
    }
    return computeConstantPowerStereoPan(
      this.resolveNodePosition(source),
      this.resolveNodePosition(listener),
      listener.forward,
      listener.up,
      att,
    );
  }

  /**
   * Returns legacy `*SoundEffect` nodes wired directly downstream of `parentId`,
   * sorted by `Priority` ascending (matching Roblox `SoundEffect.Priority` execution order).
   */
  public getLegacySoundEffectChain(parentId: string): Array<AudioGraphNode<LegacySoundEffectClass>> {
    const downstream = this.getDownstreamNodes(parentId);
    const effects: Array<AudioGraphNode<LegacySoundEffectClass>> = [];
    for (let i = 0; i < downstream.length; i++) {
      const node = this.nodes.get(downstream[i]);
      if (node && isLegacySoundEffectClass(node.className)) {
        effects.push(node as AudioGraphNode<LegacySoundEffectClass>);
      }
    }
    effects.sort((a, b) => {
      const pa = Number((a.props as { Priority?: number }).Priority ?? 0);
      const pb = Number((b.props as { Priority?: number }).Priority ?? 0);
      return pa - pb || a.id.localeCompare(b.id);
    });
    return effects;
  }

  /**
   * Lists all active spatial links between `AudioEmitter` and `AudioListener` pairs
   * that share the same `AudioInteractionGroup`.
   */
  public getActiveSpatialLinks(): SpatialAudioLink[] {
    const emitters = this.getNodesByClass('AudioEmitter');
    const listeners = this.getNodesByClass('AudioListener');
    const links: SpatialAudioLink[] = [];
    for (let i = 0; i < emitters.length; i++) {
      const e = emitters[i];
      const eGroup = e.props.AudioInteractionGroup ?? '';
      const ePos = this.resolveNodePosition(e);
      for (let j = 0; j < listeners.length; j++) {
        const l = listeners[j];
        if (eGroup !== (l.props.AudioInteractionGroup ?? '')) continue;
        const lPos = this.resolveNodePosition(l);
        const distance = Math.hypot(ePos.x - lPos.x, ePos.y - lPos.y, ePos.z - lPos.z);
        links.push({
          emitterId: e.id,
          listenerId: l.id,
          distance,
          gain: this.computeEmitterGain(e.id, l.id),
          group: eGroup,
        });
      }
    }
    return links;
  }

  /**
   * Reconciles WebAudio gain links between all matching `AudioEmitter` and `AudioListener` pairs.
   * Safe no-op in headless/SSR environments when no AudioContext is materialized.
   */
  public syncSpatialLinks(): void {
    const ctx = this.context;
    if (!ctx) return;

    const activeLinks = this.getActiveSpatialLinks();
    const keepKeys = new Set<string>();

    for (let i = 0; i < activeLinks.length; i++) {
      const link = activeLinks[i];
      const key = `${link.emitterId}\0${link.listenerId}`;
      keepKeys.add(key);

      let existing = this.spatialLinkGains.get(key);
      if (!existing) {
        const eHandle = this.handles.get(link.emitterId);
        const lHandle = this.handles.get(link.listenerId);
        if (!eHandle || !lHandle) continue;
        const gainNode = ctx.createGain();
        safeConnect(eHandle.output, gainNode);
        safeConnect(gainNode, lHandle.input);
        existing = { emitterId: link.emitterId, listenerId: link.listenerId, gainNode };
        this.spatialLinkGains.set(key, existing);
      }
      setParamSmooth(existing.gainNode.gain, link.gain, ctx);
    }

    for (const key of Array.from(this.spatialLinkGains.keys())) {
      if (!keepKeys.has(key)) {
        this.detachSpatialLink(key);
      }
    }
  }

  private detachSpatialLink(linkKey: string): void {
    const link = this.spatialLinkGains.get(linkKey);
    if (!link) return;
    this.spatialLinkGains.delete(linkKey);
    const eHandle = this.handles.get(link.emitterId);
    if (eHandle) {
      try {
        eHandle.output.disconnect(link.gainNode);
      } catch {
        // Ignore if already disconnected.
      }
    }
    safeDisconnect(link.gainNode);
  }

  /**
   * Samples live peak/RMS/spectrum metrics for an `AudioAnalyzer` node.
   * Returns zeroed metrics safely in headless/SSR environments without WebAudio.
   */
  public sampleAnalyzerMetrics(analyzerId: string): AudioAnalyzerMetrics {
    const node = this.nodes.get(analyzerId);
    if (!node || node.className !== 'AudioAnalyzer') {
      return { peakLevel: 0, rmsLevel: 0, spectrum: new Float32Array(0) };
    }
    const handle = this.handles.get(analyzerId);
    if (handle?.sampleMetrics) {
      const metrics = handle.sampleMetrics();
      const props = node.props as AudioAnalyzerProps;
      props.PeakLevel = metrics.peakLevel;
      props.RmsLevel = metrics.rmsLevel;
      return metrics;
    }
    return { peakLevel: 0, rmsLevel: 0, spectrum: new Float32Array(0) };
  }

  /**
   * Computes effective spatial gain for a legacy `Sound` relative to an `AudioListener`,
   * applying `RollOffMode`, `RollOffMinDistance`, `RollOffMaxDistance`, `Sound.Volume`,
   * and optional `SoundGroup.Volume` scaling.
   */
  public computeSoundGain(soundId: string, listenerId: string): number {
    const sound = this.nodes.get(soundId);
    const listener = this.nodes.get(listenerId);
    if (!sound || sound.className !== 'Sound' || !listener || listener.className !== 'AudioListener') {
      return 0;
    }
    const props = sound.props as SoundProps;
    const dx = sound.position.x - listener.position.x;
    const dy = sound.position.y - listener.position.y;
    const dz = sound.position.z - listener.position.z;
    const distance = Math.sqrt(dx * dx + dy * dy + dz * dz);
    const attenuation = computeDistanceAttenuation(null, distance, {
      mode: props.RollOffMode,
      minDistance: props.RollOffMinDistance,
      maxDistance: props.RollOffMaxDistance,
      rolloffFactor: this.soundService.RolloffScale,
    });
    let groupVol = 1;
    if (props.SoundGroup) {
      const group = this.nodes.get(props.SoundGroup);
      if (group && group.className === 'SoundGroup') {
        groupVol = clamp((group.props as SoundGroupProps).Volume, 0, 10);
      }
    }
    return clamp(props.Volume, 0, 10) * groupVol * attenuation;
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

  public connectWire(
    wireId: string,
    props?: Partial<WireProps>,
    options?: WireConnectOptions,
  ): WireConnectResult {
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
    const srcNode = this.nodes.get(src);
    if (!srcNode) {
      return { ok: false, reason: 'missing-source', wire };
    }
    const dstNode = this.nodes.get(dst);
    if (!dstNode) {
      return { ok: false, reason: 'missing-target', wire };
    }
    if (src === dst) {
      return { ok: false, reason: 'self-loop', wire };
    }
    if (options?.validatePins && !isValidWireConnection(srcNode.className, merged.SourceName, dstNode.className, merged.TargetName)) {
      return { ok: false, reason: 'invalid-pins', wire };
    }
    if (this.wouldCreateCycle(src, dst, wireId)) {
      return { ok: false, reason: 'cycle', wire };
    }

    wire.props.Connected = true;
    if (this.context) {
      this.attachWireAudio(wireId, src, dst);
      if (srcNode.className === 'Sound' && dstNode.className === 'SoundGroup') {
        const srcHandle = this.handles.get(src);
        if (srcHandle) srcHandle.update(srcNode.props as unknown as Record<string, unknown>, srcNode);
      }
    }
    return { ok: true, wire };
  }

  public disconnectWire(wireId: string): boolean {
    const wire = this.wires.get(wireId);
    if (!wire) return false;
    const prevSrc = wire.props.SourceInstance;
    const prevDst = wire.props.TargetInstance;
    this.detachWireAudio(wireId);
    wire.props.Connected = false;
    const deleted = this.wires.delete(wireId);
    if (prevSrc && prevDst) {
      const srcNode = this.nodes.get(prevSrc);
      const dstNode = this.nodes.get(prevDst);
      if (srcNode?.className === 'Sound' && dstNode?.className === 'SoundGroup') {
        const srcHandle = this.handles.get(prevSrc);
        if (srcHandle) srcHandle.update(srcNode.props as unknown as Record<string, unknown>, srcNode);
      }
    }
    return deleted;
  }

  /**
   * Disconnects and removes all wires where `nodeId` is either the source or target.
   * Returns the number of wires removed.
   */
  public disconnectAllWiresForNode(nodeId: string): number {
    const wireIds: string[] = [];
    for (const [wireId, wire] of this.wires.entries()) {
      if (wire.props.SourceInstance === nodeId || wire.props.TargetInstance === nodeId) {
        wireIds.push(wireId);
      }
    }
    let removed = 0;
    for (let i = 0; i < wireIds.length; i++) {
      if (this.disconnectWire(wireIds[i])) removed++;
    }
    return removed;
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
    let head = 0;
    while (head < queue.length) {
      const current = queue[head++];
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
      if (inst.className === 'SoundService') {
        const svcProps = (inst.properties ?? inst.props ?? {}) as Partial<SoundServiceConfig>;
        this.setSoundServiceConfig(svcProps);
        continue;
      }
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

    if (this.context) {
      for (const node of this.nodes.values()) {
        if (node.className === 'SoundGroup') {
          this.refreshSoundGroupMembers(node.id);
        }
      }
      this.syncSpatialLinks();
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

  /**
   * Exports a serializable snapshot of SoundService, all audio nodes (with transforms),
   * and all wires, suitable for round-tripping through `syncFromInstances()`.
   */
  public exportSnapshot(): StudioAudioInstanceSnapshot[] {
    const out: StudioAudioInstanceSnapshot[] = [
      {
        id: 'SoundService',
        className: 'SoundService',
        properties: { ...this.soundService },
      },
    ];
    for (const node of this.nodes.values()) {
      const clonedProps: Record<string, unknown> = {};
      for (const [k, v] of Object.entries(node.props as unknown as Record<string, unknown>)) {
        if (Array.isArray(v)) {
          clonedProps[k] = v.map((item) => (item && typeof item === 'object' ? { ...item } : item));
        } else if (v && typeof v === 'object') {
          clonedProps[k] = { ...v };
        } else {
          clonedProps[k] = v;
        }
      }
      out.push({
        id: node.id,
        className: node.className,
        properties: clonedProps,
        position: { ...node.position },
        forward: { ...node.forward },
        up: { ...node.up },
      });
    }
    for (const wire of this.wires.values()) {
      out.push({
        id: wire.id,
        className: 'Wire',
        properties: { ...wire.props },
      });
    }
    return out;
  }

  /**
   * Clears all nodes, wires, spatial links, and active playback sources while keeping
   * the `AudioContext` alive for reuse, and resets `SoundService` to defaults.
   */
  public reset(): void {
    for (const id of Array.from(this.activeSources.keys())) {
      this.stopActiveSource(id);
    }
    for (const entry of Array.from(this.oneShotSources)) {
      this.oneShotSources.delete(entry);
      entry.source.onended = null;
      try {
        entry.source.stop();
      } catch {
        // Ignore if already stopped.
      }
      safeDisconnect(entry.source);
      safeDisconnect(entry.gain);
    }
    this.audioBuffers.clear();
    for (const linkKey of Array.from(this.spatialLinkGains.keys())) {
      this.detachSpatialLink(linkKey);
    }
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
    this.edgeRefCounts.clear();
    this.soundService = { ...SOUND_SERVICE_DEFAULTS };
  }

  public dispose(): void {
    this.reset();
    this.bufferCache.clear();
    this.inFlightLoads.clear();
    this.transportListeners.clear();

    if (this.ownsContext && this.context) {
      const ctxToClose = this.context;
      this.context = null;
      this.ownsContext = false;
      this.contextInitAttempted = false;
      try {
        if (typeof ctxToClose.close === 'function' && ctxToClose.state !== 'closed') {
          void Promise.resolve(ctxToClose.close()).catch(() => {
            // Ignore async close rejections in headless/mock contexts.
          });
        }
      } catch {
        // Ignore synchronous close errors in headless/mock contexts.
      }
    }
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
    if (this.wireConnections.has(wireId)) {
      this.detachWireAudio(wireId);
    }
    const srcHandle = this.handles.get(sourceId);
    const dstHandle = this.handles.get(targetId);
    if (!srcHandle || !dstHandle) return;

    const wire = this.wires.get(wireId);
    const srcNode = this.nodes.get(sourceId);
    const dstNode = this.nodes.get(targetId);
    const rawOutIdx =
      srcNode?.className === 'AudioChannelSplitter' && wire
        ? resolveChannelPinIndex(wire.props.SourceName)
        : null;
    const rawInIdx =
      dstNode?.className === 'AudioChannelMixer' && wire
        ? resolveChannelPinIndex(wire.props.TargetName)
        : null;
    const maxOutCh =
      srcNode?.className === 'AudioChannelSplitter'
        ? getChannelLayoutCount((srcNode.props as AudioChannelSplitterProps).Layout)
        : 1;
    const maxInCh =
      dstNode?.className === 'AudioChannelMixer'
        ? getChannelLayoutCount((dstNode.props as AudioChannelMixerProps).Layout)
        : 1;
    const outputIndex = rawOutIdx !== null ? clamp(rawOutIdx, 0, Math.max(0, maxOutCh - 1)) : undefined;
    const inputIndex = rawInIdx !== null ? clamp(rawInIdx, 0, Math.max(0, maxInCh - 1)) : undefined;

    const edgeKey = `${sourceId}\0${outputIndex ?? ''}\0${targetId}\0${inputIndex ?? ''}`;
    const prevCount = this.edgeRefCounts.get(edgeKey) ?? 0;
    if (prevCount === 0) {
      safeConnect(srcHandle.output, dstHandle.input, outputIndex, inputIndex);
    }
    this.edgeRefCounts.set(edgeKey, prevCount + 1);
    this.wireConnections.set(wireId, { sourceId, targetId, outputIndex, inputIndex });
  }

  private detachWireAudio(wireId: string): void {
    const conn = this.wireConnections.get(wireId);
    if (!conn) return;
    this.wireConnections.delete(wireId);

    const edgeKey = `${conn.sourceId}\0${conn.outputIndex ?? ''}\0${conn.targetId}\0${conn.inputIndex ?? ''}`;
    const nextCount = (this.edgeRefCounts.get(edgeKey) ?? 1) - 1;
    if (nextCount > 0) {
      this.edgeRefCounts.set(edgeKey, nextCount);
      return;
    }
    this.edgeRefCounts.delete(edgeKey);

    const srcHandle = this.handles.get(conn.sourceId);
    const dstHandle = this.handles.get(conn.targetId);
    if (srcHandle && dstHandle) {
      try {
        if (conn.outputIndex !== undefined || conn.inputIndex !== undefined) {
          srcHandle.output.disconnect(dstHandle.input, conn.outputIndex ?? 0, conn.inputIndex ?? 0);
        } else {
          srcHandle.output.disconnect(dstHandle.input);
        }
      } catch {
        try {
          srcHandle.output.disconnect(dstHandle.input);
        } catch {
          // Ignore if already disconnected.
        }
      }
    }
  }

  private createHandleForNode(node: AudioGraphNode): void {
    const ctx = this.context;
    if (!ctx) return;

    let handle: AudioNodeHandle;
    switch (node.className) {
      case 'Sound':
        handle = this.buildSoundHandle(ctx, node as AudioGraphNode<'Sound'>);
        break;
      case 'SoundGroup':
        handle = this.buildSoundGroupHandle(ctx, node.props as SoundGroupProps);
        break;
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
      case 'AudioChorus':
        handle = this.buildChorusHandle(ctx, node.props as AudioChorusProps);
        break;
      case 'AudioDistortion':
        handle = this.buildDistortionHandle(ctx, node.props as AudioDistortionProps);
        break;
      case 'AudioEcho':
        handle = this.buildEchoHandle(ctx, node.props as AudioEchoProps);
        break;
      case 'AudioFlanger':
        handle = this.buildFlangerHandle(ctx, node.props as AudioFlangerProps);
        break;
      case 'AudioPitchShifter':
        handle = this.buildPitchShifterHandle(ctx, node.props as AudioPitchShifterProps);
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
      case 'AudioDeviceInput':
        handle = this.buildDeviceInputHandle(ctx, node.props as AudioDeviceInputProps);
        break;
      case 'AudioGate':
        handle = this.buildGateHandle(ctx, node.props as AudioGateProps);
        break;
      case 'AudioTremolo':
        handle = this.buildTremoloHandle(ctx, node.props as AudioTremoloProps);
        break;
      case 'AudioAnalyzer':
        handle = this.buildAnalyzerHandle(ctx, node.props as AudioAnalyzerProps);
        break;
      case 'AudioChannelMixer':
        handle = this.buildChannelMixerHandle(ctx, node.props as AudioChannelMixerProps);
        break;
      case 'AudioChannelSplitter':
        handle = this.buildChannelSplitterHandle(ctx, node.props as AudioChannelSplitterProps);
        break;
      case 'AudioFDNReverb':
        handle = this.buildFDNReverbHandle(ctx, node.props as AudioFDNReverbProps);
        break;
      case 'AudioTextToSpeech':
        handle = this.buildTextToSpeechHandle(ctx, node.props as AudioTextToSpeechProps);
        break;
      case 'AudioWindSynthesizer':
        handle = this.buildWindSynthesizerHandle(ctx, node.props as AudioWindSynthesizerProps);
        break;
      case 'AudioRecorder':
      case 'AudioSpeechToText':
        handle = this.buildPassThroughSinkHandle(ctx);
        break;
      case 'ChorusSoundEffect': {
        const p = node.props as ChorusSoundEffectProps;
        const inner = this.buildChorusHandle(ctx, { Bypass: !p.Enabled, Depth: p.Depth, Mix: p.Mix, Rate: p.Rate });
        handle = {
          ...inner,
          update: (raw, gNode) => {
            const np = raw as unknown as ChorusSoundEffectProps;
            inner.update({ Bypass: !np.Enabled, Depth: np.Depth, Mix: np.Mix, Rate: np.Rate }, gNode);
          },
        };
        break;
      }
      case 'CompressorSoundEffect': {
        const p = node.props as CompressorSoundEffectProps;
        const mapComp = (c: CompressorSoundEffectProps): AudioCompressorProps => ({
          Attack: c.Attack,
          Bypass: !c.Enabled,
          Editor: false,
          MakeupGain: c.GainMakeup,
          Ratio: c.Ratio,
          Release: c.Release,
          Threshold: c.Threshold,
        });
        const inner = this.buildCompressorHandle(ctx, mapComp(p));
        handle = {
          ...inner,
          update: (raw, gNode) => inner.update(mapComp(raw as unknown as CompressorSoundEffectProps) as unknown as Record<string, unknown>, gNode),
        };
        break;
      }
      case 'DistortionSoundEffect': {
        const p = node.props as DistortionSoundEffectProps;
        const inner = this.buildDistortionHandle(ctx, { Bypass: !p.Enabled, Level: p.Level });
        handle = {
          ...inner,
          update: (raw, gNode) => {
            const np = raw as unknown as DistortionSoundEffectProps;
            inner.update({ Bypass: !np.Enabled, Level: np.Level }, gNode);
          },
        };
        break;
      }
      case 'EchoSoundEffect': {
        const p = node.props as EchoSoundEffectProps;
        const mapEcho = (e: EchoSoundEffectProps): AudioEchoProps => ({
          Bypass: !e.Enabled,
          DelayTime: e.Delay,
          DryLevel: e.DryLevel,
          Feedback: e.Feedback,
          WetLevel: e.WetLevel,
        });
        const inner = this.buildEchoHandle(ctx, mapEcho(p));
        handle = {
          ...inner,
          update: (raw, gNode) => inner.update(mapEcho(raw as unknown as EchoSoundEffectProps) as unknown as Record<string, unknown>, gNode),
        };
        break;
      }
      case 'EqualizerSoundEffect': {
        const p = node.props as EqualizerSoundEffectProps;
        const mapEq = (e: EqualizerSoundEffectProps): AudioEqualizerProps => ({
          Bypass: !e.Enabled,
          Editor: false,
          HighGain: e.HighGain,
          LowGain: e.LowGain,
          MidGain: e.MidGain,
          MidRange: AUDIO_API_DEFAULTS.AudioEqualizer.MidRange,
        });
        const inner = this.buildEqualizerHandle(ctx, mapEq(p));
        handle = {
          ...inner,
          update: (raw, gNode) => inner.update(mapEq(raw as unknown as EqualizerSoundEffectProps) as unknown as Record<string, unknown>, gNode),
        };
        break;
      }
      case 'FlangeSoundEffect': {
        const p = node.props as FlangeSoundEffectProps;
        const inner = this.buildFlangerHandle(ctx, { Bypass: !p.Enabled, Depth: p.Depth, Mix: p.Mix, Rate: p.Rate });
        handle = {
          ...inner,
          update: (raw, gNode) => {
            const np = raw as unknown as FlangeSoundEffectProps;
            inner.update({ Bypass: !np.Enabled, Depth: np.Depth, Mix: np.Mix, Rate: np.Rate }, gNode);
          },
        };
        break;
      }
      case 'PitchShiftSoundEffect': {
        const p = node.props as PitchShiftSoundEffectProps;
        const inner = this.buildPitchShifterHandle(ctx, { Bypass: !p.Enabled, Pitch: p.Octave, WindowSize: 'Medium' });
        handle = {
          ...inner,
          update: (raw, gNode) => {
            const np = raw as unknown as PitchShiftSoundEffectProps;
            inner.update({ Bypass: !np.Enabled, Pitch: np.Octave, WindowSize: 'Medium' }, gNode);
          },
        };
        break;
      }
      case 'ReverbSoundEffect': {
        const p = node.props as ReverbSoundEffectProps;
        const mapRev = (r: ReverbSoundEffectProps): AudioReverbProps => ({
          ...AUDIO_API_DEFAULTS.AudioReverb,
          Bypass: !r.Enabled,
          DecayTime: r.DecayTime,
          Density: r.Density,
          Diffusion: r.Diffusion,
          DryLevel: r.DryLevel,
          WetLevel: r.WetLevel,
        });
        const inner = this.buildReverbHandle(ctx, mapRev(p));
        handle = {
          ...inner,
          update: (raw, gNode) => inner.update(mapRev(raw as unknown as ReverbSoundEffectProps) as unknown as Record<string, unknown>, gNode),
        };
        break;
      }
      case 'TremoloSoundEffect': {
        const p = node.props as TremoloSoundEffectProps;
        const mapTrem = (t: TremoloSoundEffectProps): AudioTremoloProps => ({
          ...AUDIO_API_DEFAULTS.AudioTremolo,
          Bypass: !t.Enabled,
          Depth: t.Depth,
          Duty: t.Duty,
          Frequency: t.Frequency,
        });
        const inner = this.buildTremoloHandle(ctx, mapTrem(p));
        handle = {
          ...inner,
          update: (raw, gNode) => inner.update(mapTrem(raw as unknown as TremoloSoundEffectProps) as unknown as Record<string, unknown>, gNode),
        };
        break;
      }
    }

    this.handles.set(node.id, handle);
  }

  private buildGateHandle(ctx: AudioContext, initial: AudioGateProps): AudioNodeHandle {
    const gain = ctx.createGain();
    const apply = (p: AudioGateProps) => {
      const open = p.Bypass || clamp(p.Threshold, -80, 30) <= 0;
      setParamSmooth(gain.gain, open ? 1 : 0, ctx);
    };
    apply(initial);
    return {
      input: gain,
      output: gain,
      update: (props) => apply(props as unknown as AudioGateProps),
      dispose: () => safeDisconnect(gain),
    };
  }

  private buildTremoloHandle(ctx: AudioContext, initial: AudioTremoloProps): AudioNodeHandle {
    const input = ctx.createGain();
    const output = ctx.createGain();
    const lfo = typeof ctx.createOscillator === 'function' ? ctx.createOscillator() : null;
    const lfoDepth = lfo ? ctx.createGain() : null;

    safeConnect(input, output);
    if (lfo && lfoDepth) {
      lfo.type = 'sine';
      safeConnect(lfo, lfoDepth);
      try {
        lfoDepth.connect(output.gain);
      } catch {
        // Ignore mock AudioParam connect errors.
      }
      try {
        lfo.start();
      } catch {
        // Ignore mock oscillator start errors.
      }
    }

    const apply = (p: AudioTremoloProps) => {
      const depth = p.Bypass ? 0 : clamp(p.Depth, 0, 1);
      setParamSmooth(output.gain, 1 - depth * 0.5, ctx);
      if (lfo && lfoDepth) {
        lfo.type = clamp(p.Square, 0, 1) >= 0.5 ? 'square' : 'sine';
        setParamSmooth(lfo.frequency, clamp(p.Frequency, 0, 20), ctx);
        setParamSmooth(lfoDepth.gain, depth * 0.5, ctx);
      }
    };

    apply(initial);
    return {
      input,
      output,
      update: (props) => apply(props as unknown as AudioTremoloProps),
      dispose: () => {
        if (lfo) {
          try {
            lfo.stop();
          } catch {
            // Ignore if already stopped.
          }
        }
        safeDisconnect(lfo);
        safeDisconnect(lfoDepth);
        safeDisconnect(input);
        safeDisconnect(output);
      },
    };
  }

  private buildAnalyzerHandle(ctx: AudioContext, initial: AudioAnalyzerProps): AudioNodeHandle {
    const analyser = typeof ctx.createAnalyser === 'function' ? ctx.createAnalyser() : null;
    const fallback = analyser ? null : ctx.createGain();
    const node = (analyser ?? fallback)!;
    let spectrumEnabled = initial.SpectrumEnabled;

    const apply = (p: AudioAnalyzerProps) => {
      spectrumEnabled = Boolean(p.SpectrumEnabled);
      if (analyser) {
        const fftSize =
          p.WindowSize === 'Small'
            ? 256
            : p.WindowSize === 'Large'
              ? 2048
              : p.WindowSize === 'VeryLarge'
                ? 4096
                : 1024;
        try {
          analyser.fftSize = fftSize;
        } catch {
          // Ignore mock analyser fftSize errors.
        }
      }
    };

    apply(initial);
    return {
      input: node,
      output: node,
      update: (props) => apply(props as unknown as AudioAnalyzerProps),
      sampleMetrics: (): AudioAnalyzerMetrics => {
        if (!analyser) {
          return { peakLevel: 0, rmsLevel: 0, spectrum: new Float32Array(0) };
        }
        const tdLen = Math.max(1, analyser.fftSize || 1024);
        const td = new Float32Array(tdLen);
        let peak = 0;
        let sumSq = 0;
        if (typeof analyser.getFloatTimeDomainData === 'function') {
          analyser.getFloatTimeDomainData(td);
          for (let i = 0; i < td.length; i++) {
            const a = Math.abs(td[i]);
            if (a > peak) peak = a;
            sumSq += td[i] * td[i];
          }
        }
        const rms = Math.sqrt(sumSq / tdLen);
        let spectrum: Float32Array = new Float32Array(0);
        if (spectrumEnabled && typeof analyser.getFloatFrequencyData === 'function') {
          const bins = Math.max(0, analyser.frequencyBinCount || 0);
          spectrum = new Float32Array(bins);
          if (bins > 0) analyser.getFloatFrequencyData(spectrum);
        }
        return { peakLevel: peak, rmsLevel: rms, spectrum };
      },
      dispose: () => safeDisconnect(node),
    };
  }

  private buildChannelMixerHandle(ctx: AudioContext, initial: AudioChannelMixerProps): AudioNodeHandle {
    const channelCount = getChannelLayoutCount(initial.Layout);
    const node =
      typeof ctx.createChannelMerger === 'function'
        ? ctx.createChannelMerger(channelCount)
        : ctx.createGain();
    return {
      input: node,
      output: node,
      update: () => {
        // ChannelMerger channel count is fixed per WebAudio spec.
      },
      dispose: () => safeDisconnect(node),
    };
  }

  private buildChannelSplitterHandle(ctx: AudioContext, initial: AudioChannelSplitterProps): AudioNodeHandle {
    const channelCount = getChannelLayoutCount(initial.Layout);
    const node =
      typeof ctx.createChannelSplitter === 'function'
        ? ctx.createChannelSplitter(channelCount)
        : ctx.createGain();
    return {
      input: node,
      output: node,
      update: () => {
        // ChannelSplitter channel count is fixed per WebAudio spec.
      },
      dispose: () => safeDisconnect(node),
    };
  }

  private buildFDNReverbHandle(ctx: AudioContext, initial: AudioFDNReverbProps): AudioNodeHandle {
    const input = ctx.createGain();
    const dry = ctx.createGain();
    const wet = ctx.createGain();
    const convolver = typeof ctx.createConvolver === 'function' ? ctx.createConvolver() : null;
    const output = ctx.createGain();

    safeConnect(input, dry);
    safeConnect(dry, output);
    if (convolver) {
      safeConnect(input, convolver);
      safeConnect(convolver, wet);
      safeConnect(wet, output);
    }

    let lastRoomSize = -1;
    const apply = (p: AudioFDNReverbProps) => {
      setParamSmooth(dry.gain, p.Bypass ? 1 : dbToLinear(clamp(p.Dry, -80, 20)), ctx);
      setParamSmooth(wet.gain, p.Bypass || !convolver ? 0 : dbToLinear(clamp(p.Wet, -80, 20)), ctx);
      const roomSize = clamp(p.RoomSize, 0.1, 1000);
      if (convolver && !p.Bypass && roomSize !== lastRoomSize && typeof ctx.createBuffer === 'function') {
        lastRoomSize = roomSize;
        const sr = Math.max(8000, finiteOr(ctx.sampleRate, this.fallbackSampleRate));
        const decayTime = clamp(0.15 + Math.log10(1 + roomSize) * 2.2, 0.1, 12);
        const channels = generateReverbImpulseData({ DecayTime: decayTime }, sr, 2);
        const buffer = ctx.createBuffer(channels.length, channels[0].length, sr);
        for (let ch = 0; ch < channels.length; ch++) {
          buffer.copyToChannel(channels[ch], ch);
        }
        convolver.buffer = buffer;
      }
    };

    apply(initial);
    return {
      input,
      output,
      update: (props) => apply(props as unknown as AudioFDNReverbProps),
      dispose: () => {
        if (convolver) {
          try {
            convolver.buffer = null;
          } catch {
            // Ignore mock convolver buffer clear errors.
          }
        }
        safeDisconnect(input);
        safeDisconnect(dry);
        safeDisconnect(convolver);
        safeDisconnect(wet);
        safeDisconnect(output);
      },
    };
  }

  private buildTextToSpeechHandle(ctx: AudioContext, initial: AudioTextToSpeechProps): AudioNodeHandle {
    const gain = ctx.createGain();
    setParamSmooth(gain.gain, clamp(initial.Volume, 0, 3), ctx);
    return {
      input: gain,
      output: gain,
      update: (props) => {
        const p = props as unknown as AudioTextToSpeechProps;
        setParamSmooth(gain.gain, clamp(p.Volume, 0, 3), ctx);
      },
      dispose: () => safeDisconnect(gain),
    };
  }

  private buildWindSynthesizerHandle(ctx: AudioContext, initial: AudioWindSynthesizerProps): AudioNodeHandle {
    const gain = ctx.createGain();
    setParamSmooth(gain.gain, clamp(initial.Volume, 0, 3), ctx);
    return {
      input: gain,
      output: gain,
      update: (props) => {
        const p = props as unknown as AudioWindSynthesizerProps;
        setParamSmooth(gain.gain, clamp(p.Volume, 0, 3), ctx);
      },
      dispose: () => safeDisconnect(gain),
    };
  }

  private buildPassThroughSinkHandle(ctx: AudioContext): AudioNodeHandle {
    const gain = ctx.createGain();
    return {
      input: gain,
      output: gain,
      update: () => {
        // Sink node.
      },
      dispose: () => safeDisconnect(gain),
    };
  }

  private buildSoundHandle(ctx: AudioContext, node: AudioGraphNode<'Sound'>): AudioNodeHandle {
    const gain = ctx.createGain();
    const panner = typeof ctx.createPanner === 'function' ? ctx.createPanner() : null;
    if (panner) {
      panner.panningModel = 'HRTF';
      safeConnect(gain, panner);
    }

    const apply = (p: SoundProps, gNode: AudioGraphNode) => {
      const groupWired =
        Boolean(p.SoundGroup) &&
        this.getOutgoingWires(gNode.id).some((w) => w.props.TargetInstance === p.SoundGroup);
      const effectiveGain = groupWired ? clamp(p.Volume, 0, 10) : this.getEffectiveSoundVolume(gNode.id);
      setParamSmooth(gain.gain, effectiveGain, ctx);
      if (panner) {
        const minDist = Math.max(0.01, p.RollOffMinDistance);
        const maxDist = Math.max(minDist + 0.01, p.RollOffMaxDistance);
        panner.refDistance = minDist;
        panner.maxDistance = maxDist;
        panner.rolloffFactor = clamp(this.soundService.RolloffScale, 0, 10);
        panner.distanceModel =
          p.RollOffMode === 'Linear' || p.RollOffMode === 'LinearSquared' ? 'linear' : 'inverse';
        if (panner.positionX && panner.positionY && panner.positionZ) {
          setParamSmooth(panner.positionX, gNode.position.x, ctx);
          setParamSmooth(panner.positionY, gNode.position.y, ctx);
          setParamSmooth(panner.positionZ, gNode.position.z, ctx);
        } else if (typeof panner.setPosition === 'function') {
          panner.setPosition(gNode.position.x, gNode.position.y, gNode.position.z);
        }
      }
    };

    apply(node.props, node);
    return {
      input: gain,
      output: panner ?? gain,
      update: (props, gNode) => apply(props as unknown as SoundProps, gNode),
      dispose: () => {
        safeDisconnect(gain);
        safeDisconnect(panner);
      },
    };
  }

  private buildSoundGroupHandle(ctx: AudioContext, initial: SoundGroupProps): AudioNodeHandle {
    const gain = ctx.createGain();
    setParamSmooth(gain.gain, clamp(initial.Volume, 0, 10), ctx);
    return {
      input: gain,
      output: gain,
      update: (props) => {
        const p = props as unknown as SoundGroupProps;
        setParamSmooth(gain.gain, clamp(p.Volume, 0, 10), ctx);
      },
      dispose: () => safeDisconnect(gain),
    };
  }

  private buildDeviceInputHandle(ctx: AudioContext, initial: AudioDeviceInputProps): AudioNodeHandle {
    const gain = ctx.createGain();
    const apply = (p: AudioDeviceInputProps) => {
      const effective = p.Muted || !p.Active ? 0 : clamp(p.Volume, 0, 3);
      setParamSmooth(gain.gain, effective, ctx);
    };
    apply(initial);
    return {
      input: gain,
      output: gain,
      update: (props) => apply(props as unknown as AudioDeviceInputProps),
      dispose: () => safeDisconnect(gain),
    };
  }

  private buildChorusHandle(ctx: AudioContext, initial: AudioChorusProps): AudioNodeHandle {
    const input = ctx.createGain();
    const dry = ctx.createGain();
    const wet = ctx.createGain();
    const output = ctx.createGain();
    const delay = typeof ctx.createDelay === 'function' ? ctx.createDelay(0.1) : null;
    const lfo = typeof ctx.createOscillator === 'function' ? ctx.createOscillator() : null;
    const lfoDepth = lfo ? ctx.createGain() : null;

    safeConnect(input, dry);
    safeConnect(dry, output);
    if (delay) {
      safeConnect(input, delay);
      safeConnect(delay, wet);
      safeConnect(wet, output);
      if (lfo && lfoDepth) {
        lfo.type = 'sine';
        safeConnect(lfo, lfoDepth);
        try {
          lfoDepth.connect(delay.delayTime);
        } catch {
          // Ignore mock AudioParam connect errors.
        }
        try {
          lfo.start();
        } catch {
          // Ignore mock oscillator start errors.
        }
      }
    }

    const apply = (p: AudioChorusProps) => {
      const mix = p.Bypass ? 0 : clamp(p.Mix, 0, 1);
      setParamSmooth(dry.gain, 1 - mix * 0.5, ctx);
      setParamSmooth(wet.gain, mix, ctx);
      if (delay) {
        const depth = clamp(p.Depth, 0, 1);
        setParamSmooth(delay.delayTime, 0.015 + depth * 0.01, ctx);
        if (lfo && lfoDepth) {
          setParamSmooth(lfo.frequency, clamp(p.Rate, 0, 20), ctx);
          setParamSmooth(lfoDepth.gain, p.Bypass ? 0 : depth * 0.008, ctx);
        }
      }
    };

    apply(initial);
    return {
      input,
      output,
      update: (props) => apply(props as unknown as AudioChorusProps),
      dispose: () => {
        if (lfo) {
          try {
            lfo.stop();
          } catch {
            // Ignore if already stopped.
          }
        }
        safeDisconnect(lfo);
        safeDisconnect(lfoDepth);
        safeDisconnect(delay);
        safeDisconnect(input);
        safeDisconnect(dry);
        safeDisconnect(wet);
        safeDisconnect(output);
      },
    };
  }

  private buildDistortionHandle(ctx: AudioContext, initial: AudioDistortionProps): AudioNodeHandle {
    const input = ctx.createGain();
    const dry = ctx.createGain();
    const wet = ctx.createGain();
    const output = ctx.createGain();
    const shaper = typeof ctx.createWaveShaper === 'function' ? ctx.createWaveShaper() : null;

    safeConnect(input, dry);
    safeConnect(dry, output);
    if (shaper) {
      shaper.oversample = '2x';
      safeConnect(input, shaper);
      safeConnect(shaper, wet);
      safeConnect(wet, output);
    }

    let lastLevel = -1;
    const apply = (p: AudioDistortionProps) => {
      const level = clamp(p.Level, 0, 1);
      if (p.Bypass || !shaper) {
        setParamSmooth(dry.gain, 1, ctx);
        setParamSmooth(wet.gain, 0, ctx);
        return;
      }
      if (level !== lastLevel) {
        shaper.curve = makeDistortionCurve(level);
        lastLevel = level;
      }
      setParamSmooth(dry.gain, 1 - level * 0.5, ctx);
      setParamSmooth(wet.gain, level, ctx);
    };

    apply(initial);
    return {
      input,
      output,
      update: (props) => apply(props as unknown as AudioDistortionProps),
      dispose: () => {
        if (shaper) {
          try {
            shaper.curve = null;
          } catch {
            // Ignore mock shaper curve clear errors.
          }
        }
        safeDisconnect(shaper);
        safeDisconnect(input);
        safeDisconnect(dry);
        safeDisconnect(wet);
        safeDisconnect(output);
      },
    };
  }

  private buildEchoHandle(ctx: AudioContext, initial: AudioEchoProps): AudioNodeHandle {
    const input = ctx.createGain();
    const dry = ctx.createGain();
    const wet = ctx.createGain();
    const feedback = ctx.createGain();
    const output = ctx.createGain();
    const delay = typeof ctx.createDelay === 'function' ? ctx.createDelay(5.0) : null;

    safeConnect(input, dry);
    safeConnect(dry, output);
    if (delay) {
      safeConnect(input, delay);
      safeConnect(delay, feedback);
      safeConnect(feedback, delay);
      safeConnect(delay, wet);
      safeConnect(wet, output);
    }

    const apply = (p: AudioEchoProps) => {
      setParamSmooth(dry.gain, p.Bypass ? 1 : dbToLinear(clamp(p.DryLevel, -80, 10)), ctx);
      setParamSmooth(wet.gain, p.Bypass ? 0 : dbToLinear(clamp(p.WetLevel, -80, 10)), ctx);
      setParamSmooth(feedback.gain, p.Bypass ? 0 : clamp(p.Feedback, 0, 0.98), ctx);
      if (delay) {
        setParamSmooth(delay.delayTime, clamp(p.DelayTime, 0.001, 5), ctx);
      }
    };

    apply(initial);
    return {
      input,
      output,
      update: (props) => apply(props as unknown as AudioEchoProps),
      dispose: () => {
        safeDisconnect(delay);
        safeDisconnect(feedback);
        safeDisconnect(input);
        safeDisconnect(dry);
        safeDisconnect(wet);
        safeDisconnect(output);
      },
    };
  }

  private buildFlangerHandle(ctx: AudioContext, initial: AudioFlangerProps): AudioNodeHandle {
    const input = ctx.createGain();
    const dry = ctx.createGain();
    const wet = ctx.createGain();
    const output = ctx.createGain();
    const delay = typeof ctx.createDelay === 'function' ? ctx.createDelay(0.05) : null;
    const lfo = typeof ctx.createOscillator === 'function' ? ctx.createOscillator() : null;
    const lfoDepth = lfo ? ctx.createGain() : null;

    safeConnect(input, dry);
    safeConnect(dry, output);
    if (delay) {
      safeConnect(input, delay);
      safeConnect(delay, wet);
      safeConnect(wet, output);
      if (lfo && lfoDepth) {
        lfo.type = 'sine';
        safeConnect(lfo, lfoDepth);
        try {
          lfoDepth.connect(delay.delayTime);
        } catch {
          // Ignore mock AudioParam connect errors.
        }
        try {
          lfo.start();
        } catch {
          // Ignore mock oscillator start errors.
        }
      }
    }

    const apply = (p: AudioFlangerProps) => {
      const mix = p.Bypass ? 0 : clamp(p.Mix, 0, 1);
      setParamSmooth(dry.gain, 1 - mix * 0.5, ctx);
      setParamSmooth(wet.gain, mix, ctx);
      if (delay) {
        const depth = clamp(p.Depth, 0, 1);
        setParamSmooth(delay.delayTime, 0.003 + depth * 0.004, ctx);
        if (lfo && lfoDepth) {
          setParamSmooth(lfo.frequency, clamp(p.Rate, 0, 20), ctx);
          setParamSmooth(lfoDepth.gain, p.Bypass ? 0 : depth * 0.0025, ctx);
        }
      }
    };

    apply(initial);
    return {
      input,
      output,
      update: (props) => apply(props as unknown as AudioFlangerProps),
      dispose: () => {
        if (lfo) {
          try {
            lfo.stop();
          } catch {
            // Ignore if already stopped.
          }
        }
        safeDisconnect(lfo);
        safeDisconnect(lfoDepth);
        safeDisconnect(delay);
        safeDisconnect(input);
        safeDisconnect(dry);
        safeDisconnect(wet);
        safeDisconnect(output);
      },
    };
  }

  private buildPitchShifterHandle(ctx: AudioContext, initial: AudioPitchShifterProps): AudioNodeHandle {
    const gain = ctx.createGain();
    setParamSmooth(gain.gain, 1, ctx);
    let currentPitch = clamp(initial.Pitch, 0.5, 2);
    return {
      input: gain,
      output: gain,
      update: (props) => {
        const p = props as unknown as AudioPitchShifterProps;
        currentPitch = p.Bypass ? 1 : clamp(p.Pitch, 0.5, 2);
        void currentPitch;
      },
      dispose: () => safeDisconnect(gain),
    };
  }

  private buildPlayerHandle(ctx: AudioContext, initial: AudioPlayerProps): AudioNodeHandle {
    const gain = ctx.createGain();
    setParamSmooth(gain.gain, clamp(initial.Volume, 0, 10), ctx);
    return {
      input: gain,
      output: gain,
      update: (props) => {
        const p = props as unknown as AudioPlayerProps;
        setParamSmooth(gain.gain, clamp(p.Volume, 0, 10), ctx);
      },
      dispose: () => safeDisconnect(gain),
    };
  }

  private buildFaderHandle(ctx: AudioContext, initial: AudioFaderProps): AudioNodeHandle {
    const gain = ctx.createGain();
    setParamSmooth(gain.gain, initial.Bypass ? 1 : clamp(initial.Volume, 0, 3), ctx);
    return {
      input: gain,
      output: gain,
      update: (props) => {
        const p = props as unknown as AudioFaderProps;
        setParamSmooth(gain.gain, p.Bypass ? 1 : clamp(p.Volume, 0, 3), ctx);
      },
      dispose: () => safeDisconnect(gain),
    };
  }

  private buildEqualizerHandle(ctx: AudioContext, initial: AudioEqualizerProps): AudioNodeHandle {
    if (typeof ctx.createBiquadFilter !== 'function') {
      const gain = ctx.createGain();
      return {
        input: gain,
        output: gain,
        update: () => {},
        dispose: () => safeDisconnect(gain),
      };
    }
    const low = ctx.createBiquadFilter();
    const mid = ctx.createBiquadFilter();
    const high = ctx.createBiquadFilter();
    low.type = 'lowshelf';
    mid.type = 'peaking';
    high.type = 'highshelf';
    safeConnect(low, mid);
    safeConnect(mid, high);

    const apply = (p: AudioEqualizerProps) => {
      const sr = Math.max(8000, finiteOr(ctx.sampleRate, this.fallbackSampleRate));
      const range = normalizeNumberRange(p.MidRange, AUDIO_API_DEFAULTS.AudioEqualizer.MidRange);
      const lowFreq = clamp(range.min, 20, sr * 0.45);
      const highFreq = clamp(Math.max(lowFreq + 10, range.max), 40, sr * 0.48);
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
    let currentBypass: boolean | null = null;
    let currentFilterType: AudioFilterType | null = null;

    const updateStageParams = (p: AudioFilterProps) => {
      const sr = Math.max(8000, finiteOr(ctx.sampleRate, this.fallbackSampleRate));
      const freq = clamp(p.Frequency, 10, sr * 0.49);
      const q = clamp(p.Q, 0.05, 50);
      const gain = clamp(p.Gain, -80, 24);
      for (let i = 0; i < stages.length; i++) {
        setParamSmooth(stages[i].frequency, freq, ctx);
        setParamSmooth(stages[i].Q, q, ctx);
        setParamSmooth(stages[i].gain, gain, ctx);
      }
    };

    const apply = (p: AudioFilterProps) => {
      if (currentBypass === p.Bypass && (p.Bypass || currentFilterType === p.FilterType)) {
        if (!p.Bypass) updateStageParams(p);
        return;
      }

      for (let i = 0; i < stages.length; i++) safeDisconnect(stages[i]);
      safeDisconnect(input);
      stages = [];
      currentBypass = p.Bypass;
      currentFilterType = p.FilterType;

      if (p.Bypass || typeof ctx.createBiquadFilter !== 'function') {
        safeConnect(input, output);
        return;
      }

      const spec = resolveFilterSpec(p.FilterType);
      for (let i = 0; i < spec.stages; i++) {
        const bq = ctx.createBiquadFilter();
        bq.type = spec.webType;
        stages.push(bq);
      }
      updateStageParams(p);

      safeConnect(input, stages[0]);
      for (let i = 0; i < stages.length - 1; i++) {
        safeConnect(stages[i], stages[i + 1]);
      }
      safeConnect(stages[stages.length - 1], output);
    };

    apply(initial);
    return {
      input,
      output,
      update: (props) => apply(props as unknown as AudioFilterProps),
      dispose: () => {
        safeDisconnect(input);
        for (let i = 0; i < stages.length; i++) safeDisconnect(stages[i]);
        stages = [];
        safeDisconnect(output);
      },
    };
  }

  private buildCompressorHandle(ctx: AudioContext, initial: AudioCompressorProps): AudioNodeHandle {
    const input = ctx.createGain();
    const comp = typeof ctx.createDynamicsCompressor === 'function' ? ctx.createDynamicsCompressor() : null;
    const makeup = ctx.createGain();
    const output = ctx.createGain();
    let lastBypass: boolean | null = null;

    const apply = (p: AudioCompressorProps) => {
      if (lastBypass !== p.Bypass) {
        safeDisconnect(input);
        safeDisconnect(comp);
        safeDisconnect(makeup);
        lastBypass = p.Bypass;
        if (p.Bypass || !comp) {
          safeConnect(input, output);
          return;
        }
        safeConnect(input, comp);
        safeConnect(comp, makeup);
        safeConnect(makeup, output);
      }
      if (p.Bypass || !comp) return;
      setParamSmooth(comp.threshold, clamp(p.Threshold, -100, 0), ctx);
      setParamSmooth(comp.ratio, clamp(p.Ratio, 1, 20), ctx);
      setParamSmooth(comp.attack, clamp(p.Attack, 0, 1), ctx);
      setParamSmooth(comp.release, clamp(p.Release, 0, 1), ctx);
      setParamSmooth(makeup.gain, dbToLinear(clamp(p.MakeupGain, -40, 40)), ctx);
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
    const comp = typeof ctx.createDynamicsCompressor === 'function' ? ctx.createDynamicsCompressor() : null;
    const output = ctx.createGain();
    let lastBypass: boolean | null = null;

    const apply = (p: AudioLimiterProps) => {
      if (lastBypass !== p.Bypass) {
        safeDisconnect(input);
        safeDisconnect(comp);
        lastBypass = p.Bypass;
        if (p.Bypass || !comp) {
          safeConnect(input, output);
          return;
        }
        safeConnect(input, comp);
        safeConnect(comp, output);
      }
      if (p.Bypass || !comp) return;
      setParamSmooth(comp.threshold, clamp(p.MaxLevel, -100, 0), ctx);
      setParamSmooth(comp.ratio, 20, ctx);
      setParamSmooth(comp.knee, 0, ctx);
      setParamSmooth(comp.attack, 0.001, ctx);
      setParamSmooth(comp.release, clamp(p.Release, 0.001, 1), ctx);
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
    const convolver = typeof ctx.createConvolver === 'function' ? ctx.createConvolver() : null;
    const output = ctx.createGain();

    safeConnect(input, dry);
    safeConnect(dry, output);
    if (convolver) {
      safeConnect(input, convolver);
      safeConnect(convolver, wet);
      safeConnect(wet, output);
    }

    let lastImpulseKey = '';
    const applyImpulse = (p: AudioReverbProps) => {
      if (!convolver || typeof ctx.createBuffer !== 'function') return;
      const sr = Math.max(8000, finiteOr(ctx.sampleRate, this.fallbackSampleRate));
      const key = `${p.DecayTime}|${p.DecayRatio}|${p.Density}|${p.Diffusion}|${p.EarlyDelayTime}|${p.LateDelayTime}|${p.HighCutFrequency}|${p.LowShelfFrequency}|${p.LowShelfGain}|${p.ReferenceFrequency}|${sr}`;
      if (key === lastImpulseKey) return;
      lastImpulseKey = key;
      const channels = generateReverbImpulseData(p, sr, 2);
      const buffer = ctx.createBuffer(channels.length, channels[0].length, sr);
      for (let ch = 0; ch < channels.length; ch++) {
        buffer.copyToChannel(channels[ch], ch);
      }
      convolver.buffer = buffer;
    };

    const apply = (p: AudioReverbProps) => {
      const dryDb = clamp(finiteOr(p.DryLevel, AUDIO_API_DEFAULTS.AudioReverb.DryLevel), -80, 20);
      const wetDb = clamp(finiteOr(p.WetLevel, AUDIO_API_DEFAULTS.AudioReverb.WetLevel), -80, 20);
      setParamSmooth(dry.gain, p.Bypass ? 1 : dbToLinear(dryDb), ctx);
      setParamSmooth(wet.gain, p.Bypass || !convolver ? 0 : dbToLinear(wetDb), ctx);
      if (convolver && !p.Bypass) applyImpulse(p);
    };

    apply(initial);
    return {
      input,
      output,
      update: (props) => apply(props as unknown as AudioReverbProps),
      dispose: () => {
        if (convolver) {
          try {
            convolver.buffer = null;
          } catch {
            // Ignore mock convolver buffer clear errors.
          }
        }
        safeDisconnect(input);
        safeDisconnect(dry);
        safeDisconnect(convolver);
        safeDisconnect(wet);
        safeDisconnect(output);
      },
    };
  }

  private buildEmitterHandle(ctx: AudioContext, node: AudioGraphNode<'AudioEmitter'>): AudioNodeHandle {
    const panner = typeof ctx.createPanner === 'function' ? ctx.createPanner() : null;
    const fallbackGain = panner ? null : ctx.createGain();
    if (panner) {
      panner.panningModel = 'HRTF';
    }

    const apply = (p: AudioEmitterProps, gNode: AudioGraphNode) => {
      if (!panner) return;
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

      const pos = this.resolveNodePosition(gNode);
      if (panner.positionX && panner.positionY && panner.positionZ) {
        setParamSmooth(panner.positionX, pos.x, ctx);
        setParamSmooth(panner.positionY, pos.y, ctx);
        setParamSmooth(panner.positionZ, pos.z, ctx);
      } else if (typeof panner.setPosition === 'function') {
        panner.setPosition(pos.x, pos.y, pos.z);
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
    const ioNode = (panner ?? fallbackGain)!;
    return {
      input: ioNode,
      output: ioNode,
      update: (props, gNode) => apply(props as unknown as AudioEmitterProps, gNode),
      dispose: () => safeDisconnect(ioNode),
    };
  }

  private buildListenerHandle(ctx: AudioContext, node: AudioGraphNode<'AudioListener'>): AudioNodeHandle {
    const gain = ctx.createGain();
    const apply = (gNode: AudioGraphNode) => {
      const listener = ctx.listener;
      if (!listener) return;
      const pos = this.resolveNodePosition(gNode);
      if (listener.positionX && listener.positionY && listener.positionZ) {
        setParamSmooth(listener.positionX, pos.x, ctx);
        setParamSmooth(listener.positionY, pos.y, ctx);
        setParamSmooth(listener.positionZ, pos.z, ctx);
      } else if (typeof listener.setPosition === 'function') {
        listener.setPosition(pos.x, pos.y, pos.z);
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
    const apply = () => {
      setParamSmooth(gain.gain, this.masterMuted ? 0 : 1, ctx);
    };
    apply();
    if (ctx.destination) {
      safeConnect(gain, ctx.destination);
    }
    return {
      input: gain,
      output: gain,
      update: () => apply(),
      dispose: () => safeDisconnect(gain),
    };
  }
}
