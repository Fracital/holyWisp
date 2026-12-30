export type VideoRecorderState = 'idle' | 'recording' | 'paused' | 'stopped';

export type RecordingStopReason =
  | 'manual'
  | 'max-duration'
  | 'max-bytes'
  | 'track-ended'
  | 'error'
  | 'external';

export type VideoQualityPreset = 'low' | 'medium' | 'high' | 'ultra' | 'lossless';

export type VideoContainerPreference = 'auto' | 'webm' | 'mp4';

export type ScreenshotFormat = 'image/png' | 'image/jpeg' | 'image/webp';

export type ScreenshotResolutionScale = 0.5 | 1 | 2;

export interface VideoRecorderOptions {
  /** Target frames per second for canvas.captureStream (clamped 0..120; 0 = manual requestFrame(), default 30). */
  fps?: number;
  /** Studio quality preset mapped to videoBitsPerSecond when explicit bitrate is omitted. */
  quality?: VideoQualityPreset;
  /** Explicit video bitrate in bits per second. */
  videoBitsPerSecond?: number;
  /** Explicit audio bitrate in bits per second when audio is mixed (default 128_000). */
  audioBitsPerSecond?: number;
  /** MediaRecorder dataavailable timeslice in ms (clamped 50..60_000, default 250). */
  timesliceMs?: number;
  /** Preferred MIME type override; falls back to supported candidates if unsupported. */
  mimeType?: string;
  /** Preferred container format ('auto' | 'webm' | 'mp4') for codec selection. */
  container?: VideoContainerPreference;
  /** Optional periodic flush/keyframe interval in ms (clamped 100..60_000). */
  keyFrameIntervalMs?: number;
  /** Whether to mix audio tracks from getAudioStream into the recording. */
  includeAudio?: boolean;
  /** Optional audio stream provider (e.g. WebAudio MediaStreamAudioDestinationNode.stream). */
  getAudioStream?: () => MediaStream | null;
  /** Optional multi-source audio stream provider (e.g. game audio + mic); tracks are cloned and mixed. */
  getAudioStreams?: () => ReadonlyArray<MediaStream | null>;
  /** Optional maximum recording duration in ms; auto-stops cleanly when reached. */
  maxDurationMs?: number;
  /** Optional maximum captured size in bytes; auto-stops cleanly to prevent tab OOM. */
  maxBytes?: number;
  /** Abort active recording on window pagehide to prevent leaked capture tracks (default true). */
  stopOnPageHide?: boolean;
  /** Auto-pause recording when document becomes hidden and resume when visible (default false). */
  pauseOnHidden?: boolean;
  /** Prefix for auto-generated video filenames (default 'RobloxVideo'). */
  filenamePrefix?: string;
  /** Prefix for auto-generated screenshot filenames (default 'RobloxScreenShot'). */
  screenshotPrefix?: string;
  /** Fallback timeout in ms if MediaRecorder fails to fire onstop (default 5000). */
  stopTimeoutMs?: number;
  /** Delay in ms before revoking download ObjectURLs (clamped 100..60_000, default 1500). */
  revokeDelayMs?: number;
  /** Optional hook invoked immediately before screenshot capture (e.g. force WebGL render frame). */
  onBeforeScreenshot?: () => void | Promise<void>;
  /** Optional status listener invoked on state transitions. */
  onStatusChange?: (status: VideoRecorderStatus) => void;
  /** Optional error listener invoked on capture/encoder failures. */
  onError?: (error: Error) => void;
}

export interface VideoRecorderStatus {
  state: VideoRecorderState;
  elapsedMs: number;
  bytes: number;
  supported: boolean;
  mimeType: string;
  fps: number;
  hasAudio: boolean;
  chunkCount: number;
  width: number;
  height: number;
  estimatedBitrateBps: number;
  stopReason: RecordingStopReason | null;
  error: string | null;
}

export interface RecordingMetadata {
  blob: Blob;
  mimeType: string;
  extension: string;
  filename: string;
  durationMs: number;
  bytes: number;
  fps: number;
  hasAudio: boolean;
  width: number;
  height: number;
  stopReason: RecordingStopReason;
  createdAt: number;
}

export interface ScreenshotOptions {
  /** Image MIME type (default 'image/png'). */
  mimeType?: ScreenshotFormat;
  /** Encoder quality 0..1 for lossy formats (JPEG/WebP, default 0.92). */
  quality?: number;
  /** Optional uniform scale factor (clamped 0.05..2, default 1). */
  scale?: number;
  /** Optional maximum output width in pixels (preserves aspect ratio). */
  maxWidth?: number;
  /** Optional maximum output height in pixels (preserves aspect ratio). */
  maxHeight?: number;
  /** Optional CSS background color painted behind the canvas (useful for opaque JPEG exports). */
  backgroundColor?: string;
  /** Optional subtle watermark text painted in the bottom-right corner of the screenshot. */
  watermark?: string;
  /** Optional AbortSignal to cancel pending async screenshot capture cleanly. */
  signal?: AbortSignal;
  /** Optional hook invoked right before reading pixels (overrides VideoRecorderOptions.onBeforeScreenshot). */
  beforeCapture?: () => void | Promise<void>;
}

export interface ScreenshotFormatOption {
  id: ScreenshotFormat;
  label: string;
  extension: string;
  lossy: boolean;
}

export interface ScreenshotScaleOption {
  scale: ScreenshotResolutionScale;
  label: string;
}

export const SCREENSHOT_FORMAT_OPTIONS: ReadonlyArray<ScreenshotFormatOption> = [
  { id: 'image/png', label: 'PNG (Lossless)', extension: 'png', lossy: false },
  { id: 'image/webp', label: 'WebP (Balanced)', extension: 'webp', lossy: true },
  { id: 'image/jpeg', label: 'JPEG (Compact)', extension: 'jpg', lossy: true },
];

export const SCREENSHOT_SCALE_OPTIONS: ReadonlyArray<ScreenshotScaleOption> = [
  { scale: 0.5, label: '0.5x' },
  { scale: 1, label: '1x' },
  { scale: 2, label: '2x' },
];

export interface FrameStepCaptureOptions extends Omit<VideoRecorderOptions, 'fps'> {
  /** Virtual playback FPS used to compute deterministic frame timestamps (clamped 1..240, default 30). */
  virtualFps?: number;
  /** Optional hook invoked synchronously or asynchronously before each stepped frame is captured. */
  onBeforeFrame?: (frameIndex: number, virtualTimeMs: number) => void | Promise<void>;
}

export interface FrameStepCaptureStatus {
  frameCount: number;
  virtualFps: number;
  virtualElapsedMs: number;
  state: VideoRecorderState;
  bytes: number;
  mimeType: string;
}

export interface FrameStepCaptureSession {
  stepFrame: () => Promise<boolean>;
  stepFrames: (count: number) => Promise<number>;
  pause: () => void;
  resume: () => void;
  stop: () => Promise<Blob | null>;
  abort: () => void;
  getStatus: () => FrameStepCaptureStatus;
}

export interface ScreenshotResult {
  blob: Blob;
  mimeType: string;
  width: number;
  height: number;
  filename: string;
}

export interface HotkeyBindingOptions {
  /** EventTarget to attach keydown listener to (defaults to canvas.ownerDocument.defaultView or window). */
  target?: EventTarget | null;
  /** Key/code for toggling video recording (default 'F12'). */
  recordKey?: string;
  /** Key/code for taking a screenshot (default 'PrintScreen'). */
  screenshotKey?: string;
  /** Auto-download video when F12 stops recording (default true, matching Studio 0.751). */
  autoDownloadOnStop?: boolean;
  /** Auto-download PNG when PrintScreen is pressed (default true). */
  autoDownloadScreenshot?: boolean;
  /** Copy PNG to clipboard when Ctrl+PrintScreen is pressed (default true). */
  copyOnCtrlPrintScreen?: boolean;
  /** Optional callback after F12 toggles recording. */
  onToggle?: (result: ToggleRecordingResult) => void;
  /** Optional callback after PrintScreen captures a screenshot. */
  onScreenshot?: (result: ScreenshotResult | null) => void;
}

export interface ToggleRecordingResult {
  action: 'started' | 'stopped' | 'noop';
  blob: Blob | null;
}

export interface HudMountOptions {
  /** Refresh interval for HUD timer in ms (clamped 100..2000, default 250). */
  refreshMs?: number;
  /** Show F12 / Shift+F12 hotkey hint inside the HUD pill (default true). */
  showHotkeyHint?: boolean;
  /** Custom label shown inside the HUD hotkey hint brackets (default 'F12'). */
  hotkeyLabel?: string;
  /** Render clickable Pause/Resume and Stop controls inside the HUD pill (default false). */
  interactive?: boolean;
}

export interface TrackedPreviewUrl {
  url: string;
  revoke: () => void;
}

export interface RecorderCapabilities {
  supported: boolean;
  canCaptureCanvas: boolean;
  canRecordVideo: boolean;
  supportedMimeTypes: string[];
  defaultMimeType: string;
  canCaptureScreenshot: boolean;
  canCopyScreenshot: boolean;
}

interface PendingObjectUrlEntry {
  timerId: ReturnType<typeof setTimeout>;
  clearTimer: (id: ReturnType<typeof setTimeout>) => void;
  revoke: () => void;
}

interface ManagedTimer {
  id: ReturnType<typeof setTimeout>;
  clear: (id: ReturnType<typeof setTimeout>) => void;
}

export interface VideoQualityPresetInfo {
  id: VideoQualityPreset;
  label: string;
  videoBitsPerSecond: number;
  recommendedFps: number;
  keyFrameIntervalMs: number;
}

export const VIDEO_QUALITY_PRESETS: ReadonlyArray<VideoQualityPresetInfo> = [
  { id: 'low', label: 'Low (2.5 Mbps, 24 FPS)', videoBitsPerSecond: 2_500_000, recommendedFps: 24, keyFrameIntervalMs: 2_000 },
  { id: 'medium', label: 'Medium (5 Mbps, 30 FPS)', videoBitsPerSecond: 5_000_000, recommendedFps: 30, keyFrameIntervalMs: 2_000 },
  { id: 'high', label: 'High (8 Mbps, 60 FPS)', videoBitsPerSecond: 8_000_000, recommendedFps: 60, keyFrameIntervalMs: 1_000 },
  { id: 'ultra', label: 'Ultra (16 Mbps, 60 FPS)', videoBitsPerSecond: 16_000_000, recommendedFps: 60, keyFrameIntervalMs: 1_000 },
  { id: 'lossless', label: 'Lossless (40 Mbps, 60 FPS)', videoBitsPerSecond: 40_000_000, recommendedFps: 60, keyFrameIntervalMs: 500 },
];

const QUALITY_BITRATES: Record<VideoQualityPreset, number> = {
  low: 2_500_000,
  medium: 5_000_000,
  high: 8_000_000,
  ultra: 16_000_000,
  lossless: 40_000_000,
};

const DEFAULT_FPS = 30;
const MIN_FPS = 0;
const MAX_FPS = 120;
const DEFAULT_TIMESLICE_MS = 250;
const MIN_TIMESLICE_MS = 50;
const MAX_TIMESLICE_MS = 60_000;
const DEFAULT_AUDIO_BITRATE = 128_000;
const DEFAULT_STOP_TIMEOUT_MS = 5_000;
const DEFAULT_REVOKE_DELAY_MS = 1_500;

const PREFERRED_VIDEO_MIME_TYPES = [
  'video/webm;codecs=vp9',
  'video/webm;codecs=vp8',
  'video/webm;codecs=av01.0.04M.08',
  'video/webm',
  'video/mp4;codecs=avc1.42E01E',
  'video/mp4;codecs=h264',
  'video/mp4',
];

const PREFERRED_AV_MIME_TYPES = [
  'video/webm;codecs=vp9,opus',
  'video/webm;codecs=vp8,opus',
  'video/webm;codecs=av01.0.04M.08,opus',
  'video/webm',
  'video/mp4;codecs=avc1.42E01E,mp4a.40.2',
  'video/mp4;codecs=h264,aac',
  'video/mp4',
];

function nowMs(): number {
  if (typeof performance !== 'undefined' && typeof performance.now === 'function') {
    return performance.now();
  }
  return Date.now();
}

function clampFinite(value: number | undefined, fallback: number, min: number, max: number): number {
  if (typeof value !== 'number' || !Number.isFinite(value)) return fallback;
  if (value < min) return min;
  if (value > max) return max;
  return value;
}

function resolveMediaRecorderCtor(win: (Window & typeof globalThis) | null): typeof MediaRecorder | null {
  const ctor =
    (win as unknown as { MediaRecorder?: typeof MediaRecorder } | null)?.MediaRecorder ??
    (typeof MediaRecorder !== 'undefined' ? MediaRecorder : null);
  return typeof ctor === 'function' ? ctor : null;
}

function resolveMediaStreamCtor(win: (Window & typeof globalThis) | null): typeof MediaStream | null {
  const ctor =
    (win as unknown as { MediaStream?: typeof MediaStream } | null)?.MediaStream ??
    (typeof MediaStream !== 'undefined' ? MediaStream : null);
  return typeof ctor === 'function' ? ctor : null;
}

function isMimeSupportedSafe(
  mimeType: string,
  recorderCtor: typeof MediaRecorder | null = typeof MediaRecorder !== 'undefined' ? MediaRecorder : null
): boolean {
  if (!mimeType || !recorderCtor) return false;
  if (typeof recorderCtor.isTypeSupported !== 'function') return true;
  try {
    return Boolean(recorderCtor.isTypeSupported(mimeType));
  } catch {
    return false;
  }
}

export function selectSupportedMimeType(options?: {
  preferred?: string;
  includeAudio?: boolean;
  container?: VideoContainerPreference;
  mediaRecorderCtor?: typeof MediaRecorder | null;
}): string {
  const recorderCtor =
    options?.mediaRecorderCtor !== undefined
      ? options.mediaRecorderCtor
      : typeof MediaRecorder !== 'undefined'
        ? MediaRecorder
        : null;
  if (!recorderCtor) return '';
  const preferred = options?.preferred?.trim() || '';
  if (preferred && isMimeSupportedSafe(preferred, recorderCtor)) {
    return preferred;
  }
  if (typeof recorderCtor.isTypeSupported !== 'function') {
    if (preferred) return preferred;
    return options?.container === 'mp4' ? 'video/mp4' : 'video/webm';
  }
  const container = options?.container || 'auto';
  const filterByContainer = (list: string[]): string[] => {
    if (container === 'webm') return list.filter((m) => m.startsWith('video/webm'));
    if (container === 'mp4') return list.filter((m) => m.startsWith('video/mp4'));
    return list;
  };
  const baseCandidates = options?.includeAudio
    ? PREFERRED_AV_MIME_TYPES
    : PREFERRED_VIDEO_MIME_TYPES;
  const preferredCandidates = filterByContainer(baseCandidates);
  for (let i = 0; i < preferredCandidates.length; i++) {
    if (isMimeSupportedSafe(preferredCandidates[i], recorderCtor)) {
      return preferredCandidates[i];
    }
  }
  if (container !== 'auto') {
    for (let i = 0; i < baseCandidates.length; i++) {
      if (isMimeSupportedSafe(baseCandidates[i], recorderCtor)) {
        return baseCandidates[i];
      }
    }
  }
  if (options?.includeAudio) {
    const videoOnly = filterByContainer(PREFERRED_VIDEO_MIME_TYPES);
    for (let i = 0; i < videoOnly.length; i++) {
      if (isMimeSupportedSafe(videoOnly[i], recorderCtor)) {
        return videoOnly[i];
      }
    }
    for (let i = 0; i < PREFERRED_VIDEO_MIME_TYPES.length; i++) {
      if (isMimeSupportedSafe(PREFERRED_VIDEO_MIME_TYPES[i], recorderCtor)) {
        return PREFERRED_VIDEO_MIME_TYPES[i];
      }
    }
  }
  return '';
}

export function getExtensionForMimeType(mimeType: string): string {
  const lower = (mimeType || '').toLowerCase();
  if (lower.includes('mp4')) return 'mp4';
  if (lower.includes('matroska') || lower.includes('mkv')) return 'mkv';
  if (lower.includes('png')) return 'png';
  if (lower.includes('jpeg') || lower.includes('jpg')) return 'jpg';
  if (lower.includes('webp')) return 'webp';
  return 'webm';
}

export function getRecorderCapabilities(canvas?: HTMLCanvasElement | null): RecorderCapabilities {
  const doc = resolveDocument(canvas ?? null);
  const win = resolveWindow(doc);
  const recorderCtor = resolveMediaRecorderCtor(win);
  const canRecordVideo = Boolean(recorderCtor);
  const extCanvas = (canvas ?? null) as (HTMLCanvasElement & { mozCaptureStream?: (fps?: number) => MediaStream }) | null;
  const proto =
    typeof HTMLCanvasElement !== 'undefined'
      ? (HTMLCanvasElement.prototype as HTMLCanvasElement & { mozCaptureStream?: (fps?: number) => MediaStream })
      : null;
  const canCaptureCanvas = Boolean(
    (extCanvas && (typeof extCanvas.captureStream === 'function' || typeof extCanvas.mozCaptureStream === 'function')) ||
      (proto && (typeof proto.captureStream === 'function' || typeof proto.mozCaptureStream === 'function'))
  );
  const canCaptureScreenshot = Boolean(
    (extCanvas && (typeof extCanvas.toBlob === 'function' || typeof extCanvas.toDataURL === 'function')) ||
      (proto && (typeof proto.toBlob === 'function' || typeof proto.toDataURL === 'function'))
  );
  const nav = win?.navigator ?? (typeof navigator !== 'undefined' ? navigator : null);
  const ClipboardItemCtor =
    (win as unknown as { ClipboardItem?: typeof ClipboardItem } | null)?.ClipboardItem ??
    (typeof ClipboardItem !== 'undefined' ? ClipboardItem : null);
  const canCopyScreenshot = Boolean(
    nav?.clipboard && typeof nav.clipboard.write === 'function' && ClipboardItemCtor
  );

  const seen = new Set<string>();
  const supportedMimeTypes: string[] = [];
  if (canRecordVideo) {
    const all = [...PREFERRED_AV_MIME_TYPES, ...PREFERRED_VIDEO_MIME_TYPES];
    for (let i = 0; i < all.length; i++) {
      const m = all[i];
      if (!seen.has(m) && isMimeSupportedSafe(m, recorderCtor)) {
        seen.add(m);
        supportedMimeTypes.push(m);
      }
    }
  }
  const defaultMimeType = selectSupportedMimeType({ mediaRecorderCtor: recorderCtor });
  return {
    supported: canRecordVideo && canCaptureCanvas,
    canCaptureCanvas,
    canRecordVideo,
    supportedMimeTypes,
    defaultMimeType,
    canCaptureScreenshot,
    canCopyScreenshot,
  };
}

function captureCanvasStream(canvas: HTMLCanvasElement, fps: number): MediaStream | null {
  const extCanvas = canvas as HTMLCanvasElement & { mozCaptureStream?: (frameRate?: number) => MediaStream };
  if (typeof extCanvas.captureStream === 'function') {
    return extCanvas.captureStream(fps);
  }
  if (typeof extCanvas.mozCaptureStream === 'function') {
    return extCanvas.mozCaptureStream(fps);
  }
  return null;
}

export function formatCaptureFilename(
  prefix = 'RobloxVideo',
  ext = 'webm',
  date: Date = new Date()
): string {
  const safeDate = date instanceof Date && Number.isFinite(date.getTime()) ? date : new Date();
  const cleanPrefix = (prefix || 'RobloxCapture').replace(/[^a-zA-Z0-9._-]+/g, '-').replace(/^-+|-+$/g, '') || 'RobloxCapture';
  const cleanExt = (ext || 'webm').replace(/[^a-zA-Z0-9]+/g, '').toLowerCase() || 'webm';
  const yyyy = String(safeDate.getFullYear()).padStart(4, '0');
  const mm = String(safeDate.getMonth() + 1).padStart(2, '0');
  const dd = String(safeDate.getDate()).padStart(2, '0');
  const hh = String(safeDate.getHours()).padStart(2, '0');
  const min = String(safeDate.getMinutes()).padStart(2, '0');
  const ss = String(safeDate.getSeconds()).padStart(2, '0');
  return `${cleanPrefix}-${yyyy}${mm}${dd}-${hh}${min}${ss}.${cleanExt}`;
}

function sanitizeDownloadFilename(name: string, fallback: string): string {
  const base = (name || '').trim().split(/[\\/]/).pop() || '';
  const cleaned = base
    .replace(/[\x00-\x1f<>:"|?*]+/g, '-')
    .replace(/^\.+/, '')
    .trim();
  return cleaned.length > 0 ? cleaned : fallback;
}

export function formatRecordingDuration(ms: number): string {
  const safeMs = typeof ms === 'number' && Number.isFinite(ms) ? Math.max(0, ms) : 0;
  const totalSec = Math.floor(safeMs / 1000);
  const hours = Math.floor(totalSec / 3600);
  const min = Math.floor((totalSec % 3600) / 60);
  const sec = totalSec % 60;
  if (hours > 0) {
    return `${String(hours).padStart(2, '0')}:${String(min).padStart(2, '0')}:${String(sec).padStart(2, '0')}`;
  }
  return `${String(min).padStart(2, '0')}:${String(sec).padStart(2, '0')}`;
}

export function formatRecordingBytes(bytes: number): string {
  const safe = typeof bytes === 'number' && Number.isFinite(bytes) ? Math.max(0, bytes) : 0;
  if (safe < 1024) return `${Math.round(safe)} B`;
  if (safe < 1024 * 1024) return `${(safe / 1024).toFixed(1)} KB`;
  if (safe < 1024 * 1024 * 1024) return `${(safe / (1024 * 1024)).toFixed(2)} MB`;
  return `${(safe / (1024 * 1024 * 1024)).toFixed(2)} GB`;
}

export function estimateRecordingBitrateBps(bytes: number, elapsedMs: number): number {
  if (
    typeof bytes !== 'number' ||
    typeof elapsedMs !== 'number' ||
    !Number.isFinite(bytes) ||
    !Number.isFinite(elapsedMs) ||
    bytes <= 0 ||
    elapsedMs <= 0
  ) {
    return 0;
  }
  return Math.round((bytes * 8 * 1000) / elapsedMs);
}

export function formatRecordingBitrate(bps: number): string {
  const safe = typeof bps === 'number' && Number.isFinite(bps) ? Math.max(0, bps) : 0;
  if (safe < 1000) return `${Math.round(safe)} bps`;
  if (safe < 1_000_000) return `${(safe / 1000).toFixed(1)} kbps`;
  return `${(safe / 1_000_000).toFixed(2)} Mbps`;
}

function isImeComposingEvent(ev: KeyboardEvent): boolean {
  if (!ev) return false;
  if (ev.isComposing) return true;
  if (ev.key === 'Process' || ev.key === 'Dead') return true;
  if (typeof ev.keyCode === 'number' && ev.keyCode === 229) return true;
  return false;
}

function isEditableTarget(target: EventTarget | null): boolean {
  if (!target || typeof target !== 'object') return false;
  const el = target as { tagName?: string; isContentEditable?: boolean };
  if (el.isContentEditable) return true;
  const tag = typeof el.tagName === 'string' ? el.tagName.toUpperCase() : '';
  return tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT';
}

export function getVideoQualityPreset(id: VideoQualityPreset): VideoQualityPresetInfo {
  for (let i = 0; i < VIDEO_QUALITY_PRESETS.length; i++) {
    if (VIDEO_QUALITY_PRESETS[i].id === id) return VIDEO_QUALITY_PRESETS[i];
  }
  return VIDEO_QUALITY_PRESETS[1];
}

export function normalizeScreenshotOptions(input?: ScreenshotOptions): {
  mimeType: ScreenshotFormat;
  quality: number;
  scale: number;
} {
  const rawMime = input?.mimeType || 'image/png';
  const mimeType: ScreenshotFormat =
    rawMime === 'image/webp' || rawMime === 'image/jpeg' ? rawMime : 'image/png';
  const quality = clampFinite(input?.quality, mimeType === 'image/png' ? 1 : 0.92, 0.05, 1);
  const scale = clampFinite(input?.scale, 1, 0.05, 2);
  return { mimeType, quality, scale };
}

function resolveDocument(canvas: HTMLCanvasElement | null): Document | null {
  if (canvas && canvas.ownerDocument) return canvas.ownerDocument;
  if (typeof document !== 'undefined') return document;
  return null;
}

function resolveWindow(doc: Document | null): (Window & typeof globalThis) | null {
  if (doc && doc.defaultView) return doc.defaultView as Window & typeof globalThis;
  if (typeof window !== 'undefined') return window;
  return null;
}

function dataUrlToBlob(dataUrl: string, fallbackMime: string): Blob | null {
  if (typeof Blob === 'undefined' || !dataUrl) return null;
  const commaIdx = dataUrl.indexOf(',');
  if (commaIdx < 0) return null;
  const header = dataUrl.slice(0, commaIdx);
  const data = dataUrl.slice(commaIdx + 1);
  if (!data) return null;
  const mimeMatch = /^data:([^;,]+)/i.exec(header);
  const mimeType = mimeMatch ? mimeMatch[1] : fallbackMime;
  if (!/;base64/i.test(header)) {
    try {
      return new Blob([decodeURIComponent(data)], { type: mimeType });
    } catch {
      return null;
    }
  }
  if (typeof atob !== 'function') return null;
  try {
    const binary = atob(data);
    const bytes = new Uint8Array(binary.length);
    for (let i = 0; i < binary.length; i++) {
      bytes[i] = binary.charCodeAt(i);
    }
    return new Blob([bytes], { type: mimeType });
  } catch {
    return null;
  }
}

export class StudioVideoRecorder {
  private readonly getCanvas: () => HTMLCanvasElement | null;
  private readonly options: VideoRecorderOptions;
  private activeOptions: VideoRecorderOptions;
  private recorder: MediaRecorder | null = null;
  private stream: MediaStream | null = null;
  private ownedTracks: MediaStreamTrack[] = [];
  private videoTrackEndHandler: (() => void) | null = null;
  private watchedVideoTrack: MediaStreamTrack | null = null;
  private chunks: Blob[] = [];
  private lastBlob: Blob | null = null;
  private lastRecordingMeta: RecordingMetadata | null = null;
  private state: VideoRecorderState = 'idle';
  private mimeType: string;
  private readonly supported: boolean;
  private bytes = 0;
  private activeStartMs = 0;
  private accumulatedMs = 0;
  private currentFps: number;
  private currentHasAudio = false;
  private recordedWidth = 0;
  private recordedHeight = 0;
  private lastStopReason: RecordingStopReason | null = null;
  private lastError: string | null = null;
  private stopPromise: Promise<Blob | null> | null = null;
  private stopResolve: ((blob: Blob | null) => void) | null = null;
  private stopTimeout: ManagedTimer | null = null;
  private maxDurationTimer: ManagedTimer | null = null;
  private keyFrameIntervalTimer: ManagedTimer | null = null;
  private pageHideCleanup: (() => void) | null = null;
  private visibilityCleanup: (() => void) | null = null;
  private autoPausedByVisibility = false;
  private pendingObjectUrls = new Map<string, PendingObjectUrlEntry>();
  private trackedPreviewRevokers = new Set<() => void>();
  private statusListeners = new Set<(status: VideoRecorderStatus) => void>();
  private optionStatusListener: ((status: VideoRecorderStatus) => void) | null = null;
  private activeUnbinders = new Set<() => void>();
  private hudCleanup: (() => void) | null = null;
  private hudToastFn: ((message: string) => void) | null = null;
  private toggleInFlight = false;
  private sessionToken = 0;
  private disposed = false;

  constructor(getCanvas: () => HTMLCanvasElement | null, options: VideoRecorderOptions = {}) {
    this.getCanvas = getCanvas;
    this.options = { ...options };
    this.activeOptions = { ...options };
    if (typeof options.onStatusChange === 'function') {
      this.optionStatusListener = options.onStatusChange;
      this.statusListeners.add(options.onStatusChange);
    }
    this.currentFps = clampFinite(options.fps, DEFAULT_FPS, MIN_FPS, MAX_FPS);
    const initialCanvas = this.safeGetCanvas();
    const initialWin = resolveWindow(resolveDocument(initialCanvas));
    const initialCtor = resolveMediaRecorderCtor(initialWin);
    const wantsAudio = Boolean(options.includeAudio || options.getAudioStream || options.getAudioStreams);
    this.mimeType = selectSupportedMimeType({
      preferred: options.mimeType,
      includeAudio: wantsAudio,
      container: options.container,
      mediaRecorderCtor: initialCtor,
    });
    const caps = getRecorderCapabilities(initialCanvas);
    this.supported = caps.supported;
  }

  start(overrideOptions?: Partial<VideoRecorderOptions>): boolean {
    if (this.disposed) return false;
    if (this.stopPromise) return false;
    if (this.state === 'recording' || this.state === 'paused') return false;

    const canvas = this.safeGetCanvas();
    if (!canvas) return false;
    const doc = resolveDocument(canvas);
    const win = resolveWindow(doc);
    const recorderCtor = resolveMediaRecorderCtor(win);
    if (!recorderCtor) return false;

    const merged: VideoRecorderOptions = overrideOptions
      ? { ...this.options, ...overrideOptions }
      : { ...this.options };
    this.activeOptions = merged;

    const fps = clampFinite(merged.fps, DEFAULT_FPS, MIN_FPS, MAX_FPS);
    const timesliceMs = clampFinite(
      merged.timesliceMs,
      DEFAULT_TIMESLICE_MS,
      MIN_TIMESLICE_MS,
      MAX_TIMESLICE_MS
    );

    this.clearTimers();
    this.releaseStream();
    this.chunks = [];
    this.lastBlob = null;
    this.lastRecordingMeta = null;
    this.bytes = 0;
    this.accumulatedMs = 0;
    this.activeStartMs = 0;
    this.lastStopReason = null;
    this.lastError = null;
    this.currentFps = fps;
    this.currentHasAudio = false;
    this.recordedWidth = canvas.width || 0;
    this.recordedHeight = canvas.height || 0;
    this.autoPausedByVisibility = false;

    let canvasStream: MediaStream | null;
    try {
      canvasStream = captureCanvasStream(canvas, fps);
    } catch (err) {
      this.recordError(err, 'Failed to capture canvas stream');
      return false;
    }
    if (!canvasStream) return false;

    const owned: MediaStreamTrack[] = [];
    const videoTracks = typeof canvasStream.getVideoTracks === 'function'
      ? canvasStream.getVideoTracks()
      : typeof canvasStream.getTracks === 'function'
        ? canvasStream.getTracks()
        : [];
    let hasLiveVideo = false;
    for (let i = 0; i < videoTracks.length; i++) {
      owned.push(videoTracks[i]);
      if (videoTracks[i] && videoTracks[i].readyState !== 'ended') {
        hasLiveVideo = true;
      }
    }
    if (!hasLiveVideo) {
      for (let i = 0; i < owned.length; i++) {
        try {
          owned[i].stop();
        } catch {
          // Ignore stop errors.
        }
      }
      this.recordError(null, 'Canvas captureStream returned no live video tracks');
      return false;
    }

    const audioTracks: MediaStreamTrack[] = [];
    const ownedAudioTracks: MediaStreamTrack[] = [];
    const seenAudioTrackIds = new Set<string>();
    const wantsAudio = Boolean(merged.includeAudio || merged.getAudioStream || merged.getAudioStreams);
    if (wantsAudio) {
      const audioSources: Array<MediaStream | null> = [];
      if (typeof merged.getAudioStream === 'function') {
        try {
          audioSources.push(merged.getAudioStream());
        } catch {
          // Best-effort audio source.
        }
      }
      if (typeof merged.getAudioStreams === 'function') {
        try {
          const list = merged.getAudioStreams();
          if (Array.isArray(list)) {
            for (let i = 0; i < list.length; i++) {
              audioSources.push(list[i]);
            }
          }
        } catch {
          // Best-effort multi-audio source.
        }
      }
      for (let s = 0; s < audioSources.length; s++) {
        const audioSource = audioSources[s];
        if (!audioSource || typeof audioSource.getAudioTracks !== 'function') continue;
        try {
          const srcTracks = audioSource.getAudioTracks();
          for (let i = 0; i < srcTracks.length; i++) {
            const track = srcTracks[i];
            if (!track || track.readyState === 'ended') continue;
            if (track.id && seenAudioTrackIds.has(track.id)) continue;
            if (track.id) seenAudioTrackIds.add(track.id);
            if (typeof track.clone === 'function') {
              const cloned = track.clone();
              audioTracks.push(cloned);
              ownedAudioTracks.push(cloned);
            } else {
              // Do not push uncloned caller track into `owned` so releaseStream never stops it.
              audioTracks.push(track);
            }
          }
        } catch {
          // Audio mixing is best-effort; continue with remaining tracks.
        }
      }
    }

    let activeStream: MediaStream = canvasStream;
    const streamCtor = resolveMediaStreamCtor(win);
    if (audioTracks.length > 0) {
      if (streamCtor) {
        try {
          activeStream = new streamCtor([...videoTracks, ...audioTracks]);
          this.currentHasAudio = true;
        } catch {
          activeStream = canvasStream;
          this.currentHasAudio = false;
        }
      } else if (typeof canvasStream.addTrack === 'function') {
        try {
          for (let i = 0; i < audioTracks.length; i++) {
            canvasStream.addTrack(audioTracks[i]);
          }
          this.currentHasAudio = true;
        } catch {
          this.currentHasAudio = false;
        }
      }
    }

    if (this.currentHasAudio) {
      for (let i = 0; i < ownedAudioTracks.length; i++) {
        owned.push(ownedAudioTracks[i]);
      }
    } else if (ownedAudioTracks.length > 0) {
      // Composition failed; stop unused cloned audio tracks immediately instead of leaking them until stop().
      for (let i = 0; i < ownedAudioTracks.length; i++) {
        try {
          ownedAudioTracks[i].stop();
        } catch {
          // Ignore stop errors.
        }
      }
    }

    this.stream = activeStream;
    this.ownedTracks = owned;

    const selectedMime = selectSupportedMimeType({
      preferred: merged.mimeType,
      includeAudio: this.currentHasAudio,
      container: merged.container,
      mediaRecorderCtor: recorderCtor,
    });
    const videoBitrate = this.resolveVideoBitrate(merged);
    const audioBitrate = this.currentHasAudio
      ? clampFinite(merged.audioBitsPerSecond, DEFAULT_AUDIO_BITRATE, 16_000, 512_000)
      : undefined;

    const recorder = this.createMediaRecorder(recorderCtor, activeStream, selectedMime, videoBitrate, audioBitrate);
    if (!recorder) {
      this.releaseStream();
      return false;
    }

    const token = ++this.sessionToken;
    this.recorder = recorder;
    this.mimeType = recorder.mimeType || selectedMime || this.mimeType || 'video/webm';

    const maxBytes =
      typeof merged.maxBytes === 'number' && Number.isFinite(merged.maxBytes) && merged.maxBytes > 0
        ? Math.floor(merged.maxBytes)
        : 0;

    recorder.ondataavailable = (ev: BlobEvent) => {
      if (token !== this.sessionToken) return;
      if (ev && ev.data && ev.data.size > 0) {
        this.chunks.push(ev.data);
        this.bytes += ev.data.size;
        if (maxBytes > 0 && this.bytes >= maxBytes && (this.state === 'recording' || this.state === 'paused')) {
          void this.stopWithReason('max-bytes');
        }
      }
    };

    recorder.onerror = (ev: Event) => {
      if (token !== this.sessionToken) return;
      if (this.state === 'recording' && this.activeStartMs > 0) {
        this.accumulatedMs += Math.max(0, nowMs() - this.activeStartMs);
        this.activeStartMs = 0;
      }
      const errObj = (ev as unknown as { error?: unknown })?.error;
      this.recordError(errObj, 'MediaRecorder encountered an error');
      this.finalizeStopped(token, 'error');
    };

    if (videoTracks.length > 0) {
      const primaryTrack = videoTracks[0];
      this.watchedVideoTrack = primaryTrack;
      if (typeof primaryTrack.addEventListener === 'function') {
        const onEnded = () => {
          if (token !== this.sessionToken) return;
          if (this.state === 'recording' || this.state === 'paused') {
            void this.stopWithReason('track-ended');
          }
        };
        this.videoTrackEndHandler = onEnded;
        primaryTrack.addEventListener('ended', onEnded);
      }
    }

    try {
      recorder.start(timesliceMs);
    } catch (firstErr) {
      // Some older WebKit/MediaRecorder implementations reject the timeslice argument; retry without it.
      try {
        recorder.start();
      } catch (secondErr) {
        this.detachRecorderHandlers(recorder);
        this.recorder = null;
        this.releaseStream();
        this.recordError(secondErr ?? firstErr, 'Failed to start MediaRecorder');
        return false;
      }
    }

    this.activeStartMs = nowMs();
    this.state = 'recording';
    this.armMaxDurationTimer(token);
    this.armKeyFrameTimer(token);
    if (merged.stopOnPageHide !== false) {
      this.attachPageHideGuard(canvas, token);
    }
    if (merged.pauseOnHidden === true) {
      this.attachVisibilityGuard(canvas, token);
    }
    this.emitStatus();
    return true;
  }

  getOptions(): Readonly<VideoRecorderOptions> {
    return { ...this.options };
  }

  setOptions(partial: Partial<VideoRecorderOptions>): void {
    if (this.disposed || !partial) return;
    Object.assign(this.options, partial);
    if ('onStatusChange' in partial) {
      if (this.optionStatusListener) {
        this.statusListeners.delete(this.optionStatusListener);
        this.optionStatusListener = null;
      }
      if (typeof partial.onStatusChange === 'function') {
        this.optionStatusListener = partial.onStatusChange;
        this.statusListeners.add(partial.onStatusChange);
      }
    }
    if (this.state === 'idle' || this.state === 'stopped') {
      this.activeOptions = { ...this.options };
      this.currentFps = clampFinite(this.options.fps, DEFAULT_FPS, MIN_FPS, MAX_FPS);
      const canvas = this.safeGetCanvas();
      const win = resolveWindow(resolveDocument(canvas));
      const recorderCtor = resolveMediaRecorderCtor(win);
      const wantsAudio = Boolean(this.options.includeAudio || this.options.getAudioStream || this.options.getAudioStreams);
      const nextMime = selectSupportedMimeType({
        preferred: this.options.mimeType,
        includeAudio: wantsAudio,
        container: this.options.container,
        mediaRecorderCtor: recorderCtor,
      });
      if (nextMime) {
        this.mimeType = nextMime;
      }
      this.emitStatus();
    }
  }

  pause(): void {
    if (this.disposed || this.stopPromise) return;
    if (!this.recorder || this.state !== 'recording') return;
    if (this.recorder.state === 'inactive') {
      // Recorder stopped externally; reconcile state instead of leaving it stuck in 'recording'.
      if (this.activeStartMs > 0) {
        this.accumulatedMs += Math.max(0, nowMs() - this.activeStartMs);
        this.activeStartMs = 0;
      }
      this.finalizeStopped(this.sessionToken, 'external');
      return;
    }
    if (this.recorder.state === 'recording') {
      if (typeof this.recorder.pause !== 'function') {
        this.recordError(null, 'MediaRecorder does not support pause()');
        return;
      }
      try {
        this.recorder.pause();
      } catch (err) {
        this.recordError(err, 'Failed to pause MediaRecorder');
        return;
      }
      this.accumulatedMs += Math.max(0, nowMs() - this.activeStartMs);
      this.activeStartMs = 0;
      this.clearMaxDurationTimer();
      this.clearKeyFrameTimer();
      this.state = 'paused';
      this.emitStatus();
    }
  }

  resume(): void {
    if (this.disposed || this.stopPromise) return;
    if (!this.recorder || this.state !== 'paused') return;
    if (this.recorder.state === 'inactive') {
      this.finalizeStopped(this.sessionToken, 'external');
      return;
    }
    if (this.recorder.state === 'paused') {
      if (typeof this.recorder.resume !== 'function') {
        this.recordError(null, 'MediaRecorder does not support resume()');
        return;
      }
      try {
        this.recorder.resume();
      } catch (err) {
        this.recordError(err, 'Failed to resume MediaRecorder');
        return;
      }
      this.activeStartMs = nowMs();
      this.autoPausedByVisibility = false;
      this.state = 'recording';
      this.armMaxDurationTimer(this.sessionToken);
      this.armKeyFrameTimer(this.sessionToken);
      this.emitStatus();
    }
  }

  stop(): Promise<Blob | null> {
    return this.stopWithReason('manual');
  }

  private stopWithReason(reason: RecordingStopReason): Promise<Blob | null> {
    if (this.stopPromise) {
      return this.stopPromise;
    }
    const rec = this.recorder;
    if (!rec || (this.state !== 'recording' && this.state !== 'paused')) {
      return Promise.resolve(this.lastBlob);
    }

    if (this.state === 'recording') {
      this.accumulatedMs += Math.max(0, nowMs() - this.activeStartMs);
      this.activeStartMs = 0;
    }

    this.clearMaxDurationTimer();
    const token = this.sessionToken;
    const stopTimeoutMs = clampFinite(
      this.activeOptions.stopTimeoutMs,
      DEFAULT_STOP_TIMEOUT_MS,
      250,
      60_000
    );

    const promise = new Promise<Blob | null>((resolve) => {
      let settled = false;
      const settle = (blob: Blob | null) => {
        if (settled) return;
        settled = true;
        if (this.stopResolve === settle) {
          this.stopResolve = null;
        }
        resolve(blob);
      };
      this.stopResolve = settle;

      const finish = (finalReason: RecordingStopReason = reason) => {
        if (settled) return;
        this.clearStopTimeout();
        const blob = this.finalizeStopped(token, finalReason);
        settle(blob);
      };

      rec.onstop = () => {
        finish(reason);
      };

      rec.onerror = (ev: Event) => {
        const errObj = (ev as unknown as { error?: unknown })?.error;
        this.recordError(errObj, 'MediaRecorder failed while stopping');
        finish('error');
      };

      this.stopTimeout = this.scheduleManagedTimeout(() => {
        this.stopTimeout = null;
        finish(reason);
      }, stopTimeoutMs);

      try {
        if (rec.state !== 'inactive') {
          rec.stop();
        } else {
          finish(reason);
        }
      } catch (err) {
        this.recordError(err, 'MediaRecorder.stop() threw');
        finish('error');
      }
    });

    this.stopPromise = promise;
    void promise.finally(() => {
      if (this.stopPromise === promise) {
        this.stopPromise = null;
      }
    });
    return promise;
  }

  abort(): void {
    this.sessionToken++;
    this.clearTimers();
    const rec = this.recorder;
    this.recorder = null;
    this.stopPromise = null;
    const pendingStopResolve = this.stopResolve;
    this.stopResolve = null;
    if (rec) {
      this.detachRecorderHandlers(rec);
      try {
        if (rec.state !== 'inactive') {
          rec.stop();
        }
      } catch {
        // Ignore teardown errors during abort.
      }
    }
    this.releaseStream();
    this.chunks = [];
    this.bytes = 0;
    this.activeStartMs = 0;
    this.accumulatedMs = 0;
    this.currentHasAudio = false;
    this.state = 'idle';
    if (pendingStopResolve) {
      pendingStopResolve(null);
    }
    this.emitStatus();
  }

  download(filename?: string): boolean {
    if (this.disposed || !this.lastBlob) return false;
    const defaultName =
      this.lastRecordingMeta?.filename ||
      formatCaptureFilename(
        this.activeOptions.filenamePrefix || 'RobloxVideo',
        getExtensionForMimeType(this.lastBlob.type || this.mimeType)
      );
    const resolvedName =
      filename && filename.trim().length > 0
        ? sanitizeDownloadFilename(filename, defaultName)
        : defaultName;
    const ok = this.triggerBlobDownload(this.lastBlob, resolvedName);
    if (ok) {
      this.hudToastFn?.(`Video saved (${formatRecordingBytes(this.lastBlob.size)})`);
    }
    return ok;
  }

  async captureScreenshot(options: ScreenshotOptions = {}): Promise<ScreenshotResult | null> {
    const prep = await this.prepareScreenshotCanvas(options);
    if (!prep) return null;

    const { targetCanvas, offscreen, width: outW, height: outH, mimeType, quality } = prep;
    try {
      let blob: Blob | null = null;
      if (typeof targetCanvas.toBlob === 'function') {
        try {
          blob = await new Promise<Blob | null>((resolve) => {
            let done = false;
            const finish = (result: Blob | null) => {
              if (done) return;
              done = true;
              try {
                timer.clear(timer.id);
              } catch {
                // Ignore timer cleanup error.
              }
              resolve(result);
            };
            const timer = this.scheduleManagedTimeout(() => finish(null), 3_000);
            try {
              targetCanvas.toBlob((result) => finish(result), mimeType, quality);
            } catch {
              finish(null);
            }
          });
        } catch {
          blob = null;
        }
      }

      if (!blob || blob.size === 0) {
        if (typeof targetCanvas.toDataURL === 'function') {
          try {
            const dataUrl = targetCanvas.toDataURL(mimeType, quality);
            blob = dataUrlToBlob(dataUrl, mimeType);
          } catch (err) {
            this.recordError(err, 'Failed to capture screenshot (canvas may be tainted)');
            return null;
          }
        }
      }

      if (this.disposed || !blob || blob.size === 0) return null;
      const actualMime = blob.type || mimeType;
      const actualExt = getExtensionForMimeType(actualMime);
      const filename = formatCaptureFilename(this.activeOptions.screenshotPrefix || 'RobloxScreenShot', actualExt);
      return {
        blob,
        mimeType: actualMime,
        width: outW,
        height: outH,
        filename,
      };
    } finally {
      if (offscreen) {
        // Release GPU backing store immediately.
        offscreen.width = 0;
        offscreen.height = 0;
      }
    }
  }

  async captureScreenshotDataUrl(options: ScreenshotOptions = {}): Promise<string | null> {
    const prep = await this.prepareScreenshotCanvas(options);
    if (!prep) return null;

    const { targetCanvas, offscreen, mimeType, quality } = prep;
    try {
      if (typeof targetCanvas.toDataURL !== 'function') return null;
      const dataUrl = targetCanvas.toDataURL(mimeType, quality);
      if (!dataUrl || dataUrl === 'data:,' || dataUrl.indexOf(',') < 0) return null;
      const payload = dataUrl.slice(dataUrl.indexOf(',') + 1);
      return payload.length > 0 ? dataUrl : null;
    } catch (err) {
      this.recordError(err, 'Failed to capture screenshot data URL (canvas may be tainted)');
      return null;
    } finally {
      if (offscreen) {
        offscreen.width = 0;
        offscreen.height = 0;
      }
    }
  }

  async downloadScreenshot(filename?: string, options: ScreenshotOptions = {}): Promise<ScreenshotResult | null> {
    const result = await this.captureScreenshot(options);
    if (!result || this.disposed || options.signal?.aborted) return null;
    const targetName =
      filename && filename.trim().length > 0
        ? sanitizeDownloadFilename(filename, result.filename)
        : result.filename;
    const ok = this.triggerBlobDownload(result.blob, targetName);
    if (ok) {
      this.hudToastFn?.(`Screenshot saved (${result.width}x${result.height})`);
    }
    return { ...result, filename: targetName };
  }

  async captureScreenshotBurst(
    count: number,
    intervalMs = 100,
    options: ScreenshotOptions = {}
  ): Promise<ScreenshotResult[]> {
    const total = Math.max(0, Math.min(60, Math.floor(Number.isFinite(count) ? count : 0)));
    const delay = clampFinite(intervalMs, 100, 0, 10_000);
    const results: ScreenshotResult[] = [];
    for (let i = 0; i < total; i++) {
      if (this.disposed || options.signal?.aborted) break;
      const shot = await this.captureScreenshot(options);
      if (this.disposed || options.signal?.aborted) break;
      if (shot) results.push(shot);
      if (i + 1 < total && delay > 0) {
        await new Promise<void>((resolve) => {
          const signal = options.signal;
          const onAbort = () => {
            try {
              timer.clear(timer.id);
            } catch {
              // Ignore clear error.
            }
            resolve();
          };
          const timer = this.scheduleManagedTimeout(() => {
            if (signal && typeof signal.removeEventListener === 'function') {
              try {
                signal.removeEventListener('abort', onAbort);
              } catch {
                // Ignore cleanup error.
              }
            }
            resolve();
          }, delay);
          if (signal && typeof signal.addEventListener === 'function') {
            signal.addEventListener('abort', onAbort, { once: true });
          }
        });
      }
    }
    return results;
  }

  async copyScreenshotToClipboard(options: ScreenshotOptions = {}): Promise<boolean> {
    const result = await this.captureScreenshot({ ...options, mimeType: 'image/png' });
    if (!result || this.disposed) return false;
    const canvas = this.safeGetCanvas();
    const doc = resolveDocument(canvas);
    const win = resolveWindow(doc);
    const nav = win?.navigator ?? (typeof navigator !== 'undefined' ? navigator : null);
    const ClipboardItemCtor =
      (win as unknown as { ClipboardItem?: typeof ClipboardItem })?.ClipboardItem ??
      (typeof ClipboardItem !== 'undefined' ? ClipboardItem : null);
    if (!nav?.clipboard || typeof nav.clipboard.write !== 'function' || !ClipboardItemCtor) {
      return false;
    }
    try {
      await nav.clipboard.write([new ClipboardItemCtor({ [result.mimeType]: result.blob })]);
      if (this.disposed) return false;
      this.hudToastFn?.(`Screenshot copied (${result.width}x${result.height})`);
      return true;
    } catch (err) {
      this.recordError(err, 'Failed to copy screenshot to clipboard');
      return false;
    }
  }

  requestData(): boolean {
    if (this.disposed || !this.recorder) return false;
    if (this.recorder.state !== 'recording' && this.recorder.state !== 'paused') return false;
    if (typeof this.recorder.requestData !== 'function') return false;
    try {
      this.recorder.requestData();
      return true;
    } catch {
      return false;
    }
  }

  requestFrame(): boolean {
    if (this.disposed || (this.state !== 'recording' && this.state !== 'paused')) return false;
    const track = this.watchedVideoTrack as (MediaStreamTrack & { requestFrame?: () => void }) | null;
    if (!track || typeof track.requestFrame !== 'function') return false;
    try {
      track.requestFrame();
      return true;
    } catch {
      return false;
    }
  }

  startFrameStepCapture(options: FrameStepCaptureOptions = {}): FrameStepCaptureSession | null {
    const { virtualFps: rawFps, onBeforeFrame, ...recorderOpts } = options;
    const virtualFps = clampFinite(rawFps, DEFAULT_FPS, 1, 240);
    const frameDurationMs = 1000 / virtualFps;
    const started = this.start({ ...recorderOpts, fps: 0 });
    if (!started) return null;

    let frameCount = 0;
    let stepping = false;
    const sessionToken = this.sessionToken;

    const isSessionActive = (): boolean =>
      !this.disposed &&
      this.sessionToken === sessionToken &&
      (this.state === 'recording' || this.state === 'paused');

    const stepFrame = async (): Promise<boolean> => {
      if (stepping || !isSessionActive() || this.state !== 'recording') return false;
      stepping = true;
      try {
        const virtualTimeMs = frameCount * frameDurationMs;
        if (typeof onBeforeFrame === 'function') {
          try {
            await onBeforeFrame(frameCount, virtualTimeMs);
          } catch (err) {
            this.recordError(err, 'Frame-step onBeforeFrame hook failed');
            return false;
          }
        }
        if (!isSessionActive() || this.state !== 'recording') return false;
        const ok = this.requestFrame();
        if (ok) {
          frameCount++;
        }
        return ok;
      } finally {
        stepping = false;
      }
    };

    const stepFrames = async (count: number): Promise<number> => {
      const total = Math.max(0, Math.floor(Number.isFinite(count) ? count : 0));
      let captured = 0;
      for (let i = 0; i < total; i++) {
        if (!isSessionActive() || this.state !== 'recording') break;
        const ok = await stepFrame();
        if (!ok) break;
        captured++;
      }
      return captured;
    };

    return {
      stepFrame,
      stepFrames,
      pause: () => {
        if (this.sessionToken === sessionToken) this.pause();
      },
      resume: () => {
        if (this.sessionToken === sessionToken) this.resume();
      },
      stop: async () => {
        if (this.sessionToken !== sessionToken) return this.lastBlob;
        return this.stop();
      },
      abort: () => {
        if (this.sessionToken === sessionToken) this.abort();
      },
      getStatus: (): FrameStepCaptureStatus => {
        const st = this.getStatus();
        return {
          frameCount,
          virtualFps,
          virtualElapsedMs: frameCount * frameDurationMs,
          state: st.state,
          bytes: st.bytes,
          mimeType: st.mimeType,
        };
      },
    };
  }

  createPreviewUrl(blob: Blob | null = this.lastBlob): TrackedPreviewUrl | null {
    if (this.disposed || !blob) return null;
    const canvas = this.safeGetCanvas();
    const doc = resolveDocument(canvas);
    const win = resolveWindow(doc);
    const urlApi = win?.URL ?? (typeof URL !== 'undefined' ? URL : null);
    if (!urlApi || typeof urlApi.createObjectURL !== 'function') return null;

    let url: string;
    try {
      url = urlApi.createObjectURL(blob);
    } catch {
      return null;
    }

    let revoked = false;
    const revoke = () => {
      if (revoked) return;
      revoked = true;
      this.trackedPreviewRevokers.delete(revoke);
      if (typeof urlApi.revokeObjectURL === 'function') {
        try {
          urlApi.revokeObjectURL(url);
        } catch {
          // Ignore revoke error.
        }
      }
    };
    this.trackedPreviewRevokers.add(revoke);
    return { url, revoke };
  }

  revokePreviewUrls(): void {
    this.revokeAllPreviewUrls();
  }

  subscribe(listener: (status: VideoRecorderStatus) => void): () => void {
    if (this.disposed || typeof listener !== 'function') return () => {};
    this.statusListeners.add(listener);
    return () => {
      this.statusListeners.delete(listener);
    };
  }

  async toggleRecording(autoDownload = true): Promise<ToggleRecordingResult> {
    if (this.disposed || this.toggleInFlight) {
      return { action: 'noop', blob: null };
    }
    this.toggleInFlight = true;
    try {
      if (this.state === 'recording' || this.state === 'paused') {
        const blob = await this.stop();
        if (blob && autoDownload) {
          this.download();
        }
        return { action: 'stopped', blob };
      }
      const started = this.start();
      return { action: started ? 'started' : 'noop', blob: null };
    } finally {
      this.toggleInFlight = false;
    }
  }

  bindHotkeys(options: HotkeyBindingOptions = {}): () => void {
    if (this.disposed) return () => {};
    const canvas = this.safeGetCanvas();
    const doc = resolveDocument(canvas);
    const win = resolveWindow(doc);
    const target = options.target ?? win ?? doc;
    if (!target || typeof target.addEventListener !== 'function') {
      return () => {};
    }

    const autoDownloadOnStop = options.autoDownloadOnStop !== false;
    const autoDownloadScreenshot = options.autoDownloadScreenshot !== false;
    const copyOnCtrlPrintScreen = options.copyOnCtrlPrintScreen !== false;
    const recordKey = (options.recordKey || 'F12').trim() || 'F12';
    const screenshotKey = (options.screenshotKey || 'PrintScreen').trim() || 'PrintScreen';
    const matchesKey = (ev: KeyboardEvent, expected: string): boolean => {
      const k = ev.key || '';
      const c = ev.code || '';
      return k === expected || c === expected || k.toLowerCase() === expected.toLowerCase();
    };
    let lastPrintScreenMs = -Infinity;

    const triggerPrintScreen = (ev: KeyboardEvent) => {
      if (ev.altKey || ev.metaKey) return;
      const now = nowMs();
      // Deduplicate when a browser fires both keydown and keyup for PrintScreen.
      if (now - lastPrintScreenMs < 150) return;
      lastPrintScreenMs = now;
      if (typeof ev.preventDefault === 'function') ev.preventDefault();
      if (ev.ctrlKey && copyOnCtrlPrintScreen) {
        void this.copyScreenshotToClipboard();
        return;
      }
      const op = autoDownloadScreenshot
        ? this.downloadScreenshot()
        : this.captureScreenshot();
      void op.then((res) => {
        if (typeof options.onScreenshot === 'function') {
          try {
            options.onScreenshot(res);
          } catch {
            // Ignore listener errors.
          }
        }
      });
    };

    const onKeyDown = (rawEv: Event) => {
      if (this.disposed) return;
      const ev = rawEv as KeyboardEvent;
      if (ev.defaultPrevented || isImeComposingEvent(ev) || ev.repeat) return;

      if (matchesKey(ev, screenshotKey)) {
        triggerPrintScreen(ev);
        return;
      }

      if (matchesKey(ev, recordKey)) {
        if (ev.ctrlKey || ev.altKey || ev.metaKey) return;
        if (isEditableTarget(ev.target)) return;
        if (typeof ev.preventDefault === 'function') ev.preventDefault();

        if (ev.shiftKey) {
          if (this.state === 'recording') {
            this.pause();
          } else if (this.state === 'paused') {
            this.resume();
          }
          return;
        }

        void this.toggleRecording(autoDownloadOnStop).then((res) => {
          if (typeof options.onToggle === 'function') {
            try {
              options.onToggle(res);
            } catch {
              // Ignore listener errors.
            }
          }
        });
      }
    };

    // Windows/Linux often deliver PrintScreen only on keyup because the OS intercepts keydown.
    const onKeyUp = (rawEv: Event) => {
      if (this.disposed) return;
      const ev = rawEv as KeyboardEvent;
      if (ev.defaultPrevented || isImeComposingEvent(ev)) return;
      if (matchesKey(ev, screenshotKey)) {
        triggerPrintScreen(ev);
      }
    };

    target.addEventListener('keydown', onKeyDown);
    target.addEventListener('keyup', onKeyUp);
    let unbound = false;
    const unbind = () => {
      if (unbound) return;
      unbound = true;
      this.activeUnbinders.delete(unbind);
      try {
        target.removeEventListener('keydown', onKeyDown);
        target.removeEventListener('keyup', onKeyUp);
      } catch {
        // Ignore teardown errors.
      }
    };
    this.activeUnbinders.add(unbind);
    return unbind;
  }

  mountHud(container?: HTMLElement | null, options: HudMountOptions = {}): () => void {
    this.unmountHud();
    if (this.disposed) return () => {};

    const canvas = this.safeGetCanvas();
    const doc = container?.ownerDocument ?? resolveDocument(canvas);
    const win = resolveWindow(doc);
    const host = container ?? canvas?.parentElement ?? doc?.body ?? null;
    if (!doc || !host || typeof doc.createElement !== 'function' || typeof host.appendChild !== 'function') {
      return () => {};
    }

    const refreshMs = clampFinite(options.refreshMs, 250, 100, 2000);
    const showHint = options.showHotkeyHint !== false;
    const interactive = options.interactive === true;

    const root = doc.createElement('div');
    root.className = 'studio-video-recorder-hud';
    if (typeof root.setAttribute === 'function') {
      root.setAttribute('role', 'status');
      root.setAttribute('aria-live', 'polite');
      root.setAttribute('data-state', this.state);
    }
    if (root.style) {
      root.style.position = host === doc.body ? 'fixed' : 'absolute';
      root.style.top = '10px';
      root.style.right = '10px';
      root.style.zIndex = '40';
      root.style.display = 'none';
      root.style.alignItems = 'center';
      root.style.gap = '8px';
      root.style.padding = '5px 10px';
      root.style.borderRadius = '999px';
      root.style.background = 'rgba(18, 20, 26, 0.86)';
      root.style.color = '#f3f5f8';
      root.style.fontFamily = 'ui-monospace, SFMono-Regular, Menlo, monospace';
      root.style.fontSize = '12px';
      root.style.lineHeight = '1';
      root.style.pointerEvents = interactive ? 'auto' : 'none';
      root.style.boxShadow = '0 2px 8px rgba(0, 0, 0, 0.35)';
    }

    const dot = doc.createElement('span');
    dot.className = 'studio-video-recorder-hud-dot';
    if (dot.style) {
      dot.style.width = '8px';
      dot.style.height = '8px';
      dot.style.borderRadius = '50%';
      dot.style.background = '#e53935';
      dot.style.display = 'inline-block';
    }

    const label = doc.createElement('span');
    label.className = 'studio-video-recorder-hud-label';
    label.textContent = 'REC';

    const timerEl = doc.createElement('span');
    timerEl.className = 'studio-video-recorder-hud-timer';
    timerEl.textContent = '00:00';

    const metaEl = doc.createElement('span');
    metaEl.className = 'studio-video-recorder-hud-meta';
    if (metaEl.style) {
      metaEl.style.opacity = '0.8';
    }

    const hintEl = doc.createElement('span');
    hintEl.className = 'studio-video-recorder-hud-hint';
    if (hintEl.style) {
      hintEl.style.opacity = '0.65';
    }
    const hotkeyLabel = (options.hotkeyLabel || 'F12').trim() || 'F12';
    hintEl.textContent = showHint ? `[${hotkeyLabel}]` : '';

    root.appendChild(dot);
    root.appendChild(label);
    root.appendChild(timerEl);
    root.appendChild(metaEl);

    let pauseBtn: HTMLElement | null = null;
    let stopBtn: HTMLElement | null = null;
    const onPauseClick = () => {
      if (this.state === 'recording') this.pause();
      else if (this.state === 'paused') this.resume();
    };
    const onStopClick = () => {
      void this.stop();
    };
    if (interactive) {
      const styleBtn = (btn: HTMLElement) => {
        if (!btn.style) return;
        btn.style.background = 'rgba(255, 255, 255, 0.14)';
        btn.style.color = '#f3f5f8';
        btn.style.border = 'none';
        btn.style.borderRadius = '4px';
        btn.style.padding = '2px 6px';
        btn.style.fontSize = '11px';
        btn.style.cursor = 'pointer';
      };
      pauseBtn = doc.createElement('button');
      pauseBtn.className = 'studio-video-recorder-hud-pause';
      if (typeof pauseBtn.setAttribute === 'function') pauseBtn.setAttribute('type', 'button');
      pauseBtn.textContent = 'Pause';
      styleBtn(pauseBtn);
      if (typeof pauseBtn.addEventListener === 'function') {
        pauseBtn.addEventListener('click', onPauseClick);
      }

      stopBtn = doc.createElement('button');
      stopBtn.className = 'studio-video-recorder-hud-stop';
      if (typeof stopBtn.setAttribute === 'function') stopBtn.setAttribute('type', 'button');
      stopBtn.textContent = 'Stop';
      styleBtn(stopBtn);
      if (typeof stopBtn.addEventListener === 'function') {
        stopBtn.addEventListener('click', onStopClick);
      }

      root.appendChild(pauseBtn);
      root.appendChild(stopBtn);
    }

    if (showHint) root.appendChild(hintEl);
    host.appendChild(root);

    let tickId: ReturnType<typeof setInterval> | null = null;
    let toastTimerId: ReturnType<typeof setTimeout> | null = null;
    let activeToast: string | null = null;
    let blinkOn = true;

    const scheduleInterval = win?.setInterval?.bind(win) ?? setInterval;
    const cancelInterval = win?.clearInterval?.bind(win) ?? clearInterval;
    const scheduleTimeout = win?.setTimeout?.bind(win) ?? setTimeout;
    const cancelTimeout = win?.clearTimeout?.bind(win) ?? clearTimeout;

    const stopTick = () => {
      if (tickId !== null) {
        cancelInterval(tickId);
        tickId = null;
      }
    };

    const render = () => {
      const st = this.getStatus();
      if (typeof root.setAttribute === 'function') {
        root.setAttribute('data-state', st.state);
      }
      if (st.state === 'recording' || st.state === 'paused') {
        if (root.style) root.style.display = 'inline-flex';
        if (dot.style) {
          dot.style.background = st.state === 'paused' ? '#f59e0b' : '#e53935';
          dot.style.opacity = st.state === 'recording' ? (blinkOn ? '1' : '0.35') : '1';
        }
        label.textContent = st.state === 'paused' ? 'PAUSED' : 'REC';
        const maxDur = this.activeOptions.maxDurationMs;
        const elapsedStr = formatRecordingDuration(st.elapsedMs);
        timerEl.textContent =
          typeof maxDur === 'number' && Number.isFinite(maxDur) && maxDur > 0
            ? `${elapsedStr} / ${formatRecordingDuration(maxDur)}`
            : elapsedStr;
        const audioTag = st.hasAudio ? ' +AUD' : '';
        const fpsTag = st.fps > 0 ? `${st.fps}fps` : 'manual';
        metaEl.textContent = `${formatRecordingBytes(st.bytes)} | ${fpsTag}${audioTag}`;
        if (pauseBtn) {
          pauseBtn.textContent = st.state === 'paused' ? 'Resume' : 'Pause';
          if (pauseBtn.style) pauseBtn.style.display = 'inline-block';
        }
        if (stopBtn && stopBtn.style) {
          stopBtn.style.display = 'inline-block';
        }
        if (st.width > 0 && st.height > 0) {
          root.title = `${st.width}x${st.height} | ${st.mimeType || 'video/webm'}`;
        }
        if (st.state === 'recording' && tickId === null) {
          tickId = scheduleInterval(() => {
            blinkOn = !blinkOn;
            render();
          }, refreshMs);
        } else if (st.state === 'paused') {
          stopTick();
        }
      } else if (activeToast) {
        stopTick();
        if (root.style) root.style.display = 'inline-flex';
        if (dot.style) {
          dot.style.background = '#22c55e';
          dot.style.opacity = '1';
        }
        label.textContent = 'SNAP';
        timerEl.textContent = activeToast;
        metaEl.textContent = '';
        if (pauseBtn && pauseBtn.style) pauseBtn.style.display = 'none';
        if (stopBtn && stopBtn.style) stopBtn.style.display = 'none';
      } else {
        stopTick();
        if (root.style) root.style.display = 'none';
      }
    };

    const showToast = (msg: string) => {
      activeToast = msg;
      if (toastTimerId !== null) {
        cancelTimeout(toastTimerId);
      }
      render();
      toastTimerId = scheduleTimeout(() => {
        toastTimerId = null;
        activeToast = null;
        render();
      }, 2200);
    };

    const unsub = this.subscribe(() => render());
    this.hudToastFn = showToast;
    render();

    let cleaned = false;
    const unmount = () => {
      if (cleaned) return;
      cleaned = true;
      stopTick();
      if (toastTimerId !== null) {
        cancelTimeout(toastTimerId);
        toastTimerId = null;
      }
      unsub();
      if (this.hudToastFn === showToast) {
        this.hudToastFn = null;
      }
      if (this.hudCleanup === unmount) {
        this.hudCleanup = null;
      }
      if (pauseBtn && typeof pauseBtn.removeEventListener === 'function') {
        try {
          pauseBtn.removeEventListener('click', onPauseClick);
        } catch {
          // Ignore cleanup errors.
        }
      }
      if (stopBtn && typeof stopBtn.removeEventListener === 'function') {
        try {
          stopBtn.removeEventListener('click', onStopClick);
        } catch {
          // Ignore cleanup errors.
        }
      }
      if (typeof root.remove === 'function') {
        root.remove();
      } else if (root.parentNode) {
        root.parentNode.removeChild(root);
      }
    };

    this.hudCleanup = unmount;
    return unmount;
  }

  unmountHud(): void {
    if (this.hudCleanup) {
      this.hudCleanup();
    }
  }

  getLastBlob(): Blob | null {
    return this.lastBlob;
  }

  getLastRecordingMeta(): Readonly<RecordingMetadata> | null {
    return this.lastRecordingMeta ? { ...this.lastRecordingMeta } : null;
  }

  clearLastRecording(): void {
    this.lastBlob = null;
    this.lastRecordingMeta = null;
    this.lastStopReason = null;
    this.revokeAllPreviewUrls();
    if (this.state === 'stopped') {
      this.bytes = 0;
      this.accumulatedMs = 0;
      this.recordedWidth = 0;
      this.recordedHeight = 0;
      this.lastError = null;
      this.state = 'idle';
      this.emitStatus();
    }
  }

  isDisposed(): boolean {
    return this.disposed;
  }

  getStatus(): VideoRecorderStatus {
    const elapsedMs =
      this.state === 'recording'
        ? this.accumulatedMs + Math.max(0, nowMs() - this.activeStartMs)
        : this.accumulatedMs;
    const supported = this.supported || getRecorderCapabilities(this.safeGetCanvas()).supported;
    return {
      state: this.state,
      elapsedMs,
      bytes: this.bytes,
      supported,
      mimeType: this.mimeType,
      fps: this.currentFps,
      hasAudio: this.currentHasAudio,
      chunkCount: this.chunks.length,
      width: this.recordedWidth,
      height: this.recordedHeight,
      estimatedBitrateBps: estimateRecordingBitrateBps(this.bytes, elapsedMs),
      stopReason: this.lastStopReason,
      error: this.lastError,
    };
  }

  dispose(): void {
    if (this.disposed) return;
    this.disposed = true;
    this.unmountHud();
    for (const unbind of Array.from(this.activeUnbinders)) {
      unbind();
    }
    this.activeUnbinders.clear();
    this.abort();
    this.statusListeners.clear();
    this.optionStatusListener = null;
    this.lastBlob = null;
    this.lastRecordingMeta = null;
    this.revokeAllPreviewUrls();
    this.revokeAllObjectUrls();
  }

  private safeGetCanvas(): HTMLCanvasElement | null {
    try {
      return this.getCanvas();
    } catch {
      return null;
    }
  }

  private async prepareScreenshotCanvas(options: ScreenshotOptions): Promise<{
    targetCanvas: HTMLCanvasElement;
    offscreen: HTMLCanvasElement | null;
    width: number;
    height: number;
    mimeType: 'image/png' | 'image/jpeg' | 'image/webp';
    quality: number;
  } | null> {
    if (this.disposed || options.signal?.aborted) return null;
    const canvas = this.safeGetCanvas();
    if (!canvas) return null;

    const beforeHook = options.beforeCapture ?? this.activeOptions.onBeforeScreenshot ?? this.options.onBeforeScreenshot;
    if (typeof beforeHook === 'function') {
      try {
        await beforeHook();
      } catch (err) {
        this.recordError(err, 'onBeforeScreenshot hook failed');
      }
      if (this.disposed || options.signal?.aborted) return null;
    }

    // Read dimensions after beforeHook in case the hook allocated or resized the viewport buffer.
    const srcW = Math.floor(canvas.width || 0);
    const srcH = Math.floor(canvas.height || 0);
    if (srcW <= 0 || srcH <= 0) {
      this.recordError(null, 'Cannot capture screenshot from 0x0 canvas');
      return null;
    }

    const mimeType = options.mimeType || 'image/png';
    const quality = clampFinite(options.quality, 0.92, 0.05, 1);

    let targetCanvas: HTMLCanvasElement = canvas;
    let offscreen: HTMLCanvasElement | null = null;
    let outW = srcW;
    let outH = srcH;

    const scale =
      typeof options.scale === 'number' && Number.isFinite(options.scale)
        ? clampFinite(options.scale, 1, 0.05, 2)
        : 1;
    let desiredW = Math.max(1, Math.round(srcW * scale));
    let desiredH = Math.max(1, Math.round(srcH * scale));
    if (typeof options.maxWidth === 'number' && Number.isFinite(options.maxWidth) && options.maxWidth > 0 && desiredW > options.maxWidth) {
      const ratio = options.maxWidth / desiredW;
      desiredW = Math.max(1, Math.round(desiredW * ratio));
      desiredH = Math.max(1, Math.round(desiredH * ratio));
    }
    if (typeof options.maxHeight === 'number' && Number.isFinite(options.maxHeight) && options.maxHeight > 0 && desiredH > options.maxHeight) {
      const ratio = options.maxHeight / desiredH;
      desiredW = Math.max(1, Math.round(desiredW * ratio));
      desiredH = Math.max(1, Math.round(desiredH * ratio));
    }

    const bgColor = typeof options.backgroundColor === 'string' ? options.backgroundColor.trim() : '';
    const watermark = typeof options.watermark === 'string' ? options.watermark.trim() : '';
    if (desiredW !== srcW || desiredH !== srcH || bgColor.length > 0 || watermark.length > 0) {
      const doc = resolveDocument(canvas);
      if (doc && typeof doc.createElement === 'function') {
        try {
          const tmp = doc.createElement('canvas');
          tmp.width = desiredW;
          tmp.height = desiredH;
          const ctx2d = typeof tmp.getContext === 'function' ? tmp.getContext('2d') : null;
          if (ctx2d && typeof ctx2d.drawImage === 'function') {
            if (bgColor.length > 0 && typeof ctx2d.fillRect === 'function') {
              ctx2d.fillStyle = bgColor;
              ctx2d.fillRect(0, 0, desiredW, desiredH);
            }
            ctx2d.drawImage(canvas, 0, 0, desiredW, desiredH);
            if (watermark.length > 0 && typeof ctx2d.fillText === 'function') {
              const fontSize = Math.max(10, Math.min(28, Math.round(desiredH * 0.025)));
              ctx2d.font = `600 ${fontSize}px ui-monospace, SFMono-Regular, Menlo, monospace`;
              ctx2d.textAlign = 'right';
              ctx2d.textBaseline = 'bottom';
              const pad = Math.max(6, Math.round(fontSize * 0.5));
              ctx2d.fillStyle = 'rgba(0, 0, 0, 0.55)';
              ctx2d.fillText(watermark, desiredW - pad + 1, desiredH - pad + 1);
              ctx2d.fillStyle = 'rgba(255, 255, 255, 0.85)';
              ctx2d.fillText(watermark, desiredW - pad, desiredH - pad);
            }
            offscreen = tmp;
            targetCanvas = tmp;
            outW = desiredW;
            outH = desiredH;
          }
        } catch {
          offscreen = null;
          targetCanvas = canvas;
          outW = srcW;
          outH = srcH;
        }
      }
    }

    return { targetCanvas, offscreen, width: outW, height: outH, mimeType, quality };
  }

  private resolveVideoBitrate(opts: VideoRecorderOptions): number | undefined {
    if (typeof opts.videoBitsPerSecond === 'number' && Number.isFinite(opts.videoBitsPerSecond) && opts.videoBitsPerSecond > 0) {
      return Math.floor(opts.videoBitsPerSecond);
    }
    if (opts.quality && QUALITY_BITRATES[opts.quality]) {
      return QUALITY_BITRATES[opts.quality];
    }
    return undefined;
  }

  private createMediaRecorder(
    recorderCtor: typeof MediaRecorder,
    stream: MediaStream,
    mimeType: string,
    videoBitsPerSecond?: number,
    audioBitsPerSecond?: number
  ): MediaRecorder | null {
    const attempts: MediaRecorderOptions[] = [];
    const fullOpts: MediaRecorderOptions = {};
    if (mimeType) fullOpts.mimeType = mimeType;
    if (videoBitsPerSecond) fullOpts.videoBitsPerSecond = videoBitsPerSecond;
    if (audioBitsPerSecond) fullOpts.audioBitsPerSecond = audioBitsPerSecond;
    if (Object.keys(fullOpts).length > 0) {
      attempts.push(fullOpts);
    }
    if (mimeType && (videoBitsPerSecond || audioBitsPerSecond)) {
      attempts.push({ mimeType });
    }
    attempts.push({});

    let lastErr: unknown = null;
    for (let i = 0; i < attempts.length; i++) {
      try {
        const opts = attempts[i];
        return Object.keys(opts).length > 0 ? new recorderCtor(stream, opts) : new recorderCtor(stream);
      } catch (err) {
        lastErr = err;
      }
    }
    this.recordError(lastErr, 'Failed to construct MediaRecorder');
    return null;
  }

  private finalizeStopped(token: number, stopReason: RecordingStopReason = 'manual'): Blob | null {
    if (token !== this.sessionToken) {
      return this.lastBlob;
    }
    const rec = this.recorder;
    this.recorder = null;
    if (rec) {
      this.detachRecorderHandlers(rec);
    }
    this.clearTimers();
    this.releaseStream();

    let blob: Blob | null = null;
    if (this.chunks.length > 0 && typeof Blob !== 'undefined') {
      blob = new Blob(this.chunks, { type: this.mimeType || 'video/webm' });
    }
    this.lastBlob = blob;
    this.lastStopReason = stopReason;
    this.bytes = blob ? blob.size : 0;
    if (blob) {
      const resolvedMime = blob.type || this.mimeType || 'video/webm';
      const ext = getExtensionForMimeType(resolvedMime);
      this.lastRecordingMeta = {
        blob,
        mimeType: resolvedMime,
        extension: ext,
        filename: formatCaptureFilename(this.activeOptions.filenamePrefix || 'RobloxVideo', ext),
        durationMs: this.accumulatedMs,
        bytes: blob.size,
        fps: this.currentFps,
        hasAudio: this.currentHasAudio,
        width: this.recordedWidth,
        height: this.recordedHeight,
        stopReason,
        createdAt: Date.now(),
      };
    } else {
      this.lastRecordingMeta = null;
    }
    this.chunks = [];
    this.activeStartMs = 0;
    this.state = 'stopped';
    this.emitStatus();
    return blob;
  }

  private detachRecorderHandlers(rec: MediaRecorder): void {
    try {
      rec.ondataavailable = null;
      rec.onstop = null;
      rec.onerror = null;
    } catch {
      // Ignore read-only handler mocks.
    }
  }

  private triggerBlobDownload(blob: Blob, filename: string): boolean {
    const canvas = this.safeGetCanvas();
    const doc = resolveDocument(canvas);
    const win = resolveWindow(doc);
    const urlApi = win?.URL ?? (typeof URL !== 'undefined' ? URL : null);
    if (!doc || !urlApi || typeof urlApi.createObjectURL !== 'function') {
      return false;
    }

    let url: string;
    try {
      url = urlApi.createObjectURL(blob);
    } catch {
      return false;
    }

    try {
      const a = doc.createElement('a');
      a.href = url;
      a.download = filename;
      if (a.style) a.style.display = 'none';
      const mountTarget = doc.body || doc.documentElement;
      if (mountTarget && typeof mountTarget.appendChild === 'function') {
        mountTarget.appendChild(a);
      }
      if (typeof a.click === 'function') {
        a.click();
      }
      if (typeof a.remove === 'function') {
        a.remove();
      } else if (a.parentNode) {
        a.parentNode.removeChild(a);
      }
    } catch {
      if (typeof urlApi.revokeObjectURL === 'function') {
        try {
          urlApi.revokeObjectURL(url);
        } catch {
          // Ignore revoke error.
        }
      }
      return false;
    }

    const scheduleTimer = win?.setTimeout?.bind(win) ?? setTimeout;
    const cancelTimer = win?.clearTimeout?.bind(win) ?? clearTimeout;
    const revoke = () => {
      if (typeof urlApi.revokeObjectURL === 'function') {
        try {
          urlApi.revokeObjectURL(url);
        } catch {
          // Ignore revoke error.
        }
      }
    };
    const existingEntry = this.pendingObjectUrls.get(url);
    if (existingEntry) {
      try {
        existingEntry.clearTimer(existingEntry.timerId);
      } catch {
        // Ignore clearTimeout error.
      }
    }
    const revokeDelayMs = clampFinite(
      this.activeOptions.revokeDelayMs,
      DEFAULT_REVOKE_DELAY_MS,
      100,
      60_000
    );
    const timerId = scheduleTimer(() => {
      this.pendingObjectUrls.delete(url);
      revoke();
    }, revokeDelayMs);
    this.pendingObjectUrls.set(url, { timerId, clearTimer: cancelTimer, revoke });
    return true;
  }

  private revokeAllPreviewUrls(): void {
    for (const revoke of Array.from(this.trackedPreviewRevokers)) {
      revoke();
    }
    this.trackedPreviewRevokers.clear();
  }

  private revokeAllObjectUrls(): void {
    for (const entry of this.pendingObjectUrls.values()) {
      try {
        entry.clearTimer(entry.timerId);
      } catch {
        // Ignore clearTimeout error.
      }
      entry.revoke();
    }
    this.pendingObjectUrls.clear();
  }

  private scheduleManagedTimeout(fn: () => void, delayMs: number): ManagedTimer {
    const canvas = this.safeGetCanvas();
    const doc = resolveDocument(canvas);
    const win = resolveWindow(doc);
    const schedule = win?.setTimeout?.bind(win) ?? setTimeout;
    const clear = win?.clearTimeout?.bind(win) ?? clearTimeout;
    const id = schedule(fn, delayMs);
    return { id, clear };
  }

  private armMaxDurationTimer(token: number): void {
    this.clearMaxDurationTimer();
    const maxMs = this.activeOptions.maxDurationMs;
    if (typeof maxMs !== 'number' || !Number.isFinite(maxMs) || maxMs <= 0) return;
    const remainingMs = Math.floor(maxMs - this.accumulatedMs);
    if (remainingMs <= 0) {
      if (token === this.sessionToken && (this.state === 'recording' || this.state === 'paused')) {
        void this.stopWithReason('max-duration');
      }
      return;
    }
    this.maxDurationTimer = this.scheduleManagedTimeout(() => {
      this.maxDurationTimer = null;
      if (token === this.sessionToken && this.state === 'recording') {
        void this.stopWithReason('max-duration');
      }
    }, Math.max(50, remainingMs));
  }

  private clearMaxDurationTimer(): void {
    if (this.maxDurationTimer !== null) {
      try {
        this.maxDurationTimer.clear(this.maxDurationTimer.id);
      } catch {
        // Ignore clearTimeout error.
      }
      this.maxDurationTimer = null;
    }
  }

  private armKeyFrameTimer(token: number): void {
    this.clearKeyFrameTimer();
    const explicit = this.activeOptions.keyFrameIntervalMs;
    const intervalRaw =
      typeof explicit === 'number' && Number.isFinite(explicit)
        ? explicit > 0
          ? explicit
          : 0
        : this.activeOptions.quality
          ? getVideoQualityPreset(this.activeOptions.quality).keyFrameIntervalMs
          : 0;
    if (intervalRaw <= 0) return;
    const intervalMs = clampFinite(intervalRaw, 1_000, 100, 60_000);
    const canvas = this.safeGetCanvas();
    const doc = resolveDocument(canvas);
    const win = resolveWindow(doc);
    const schedule = win?.setInterval?.bind(win) ?? setInterval;
    const clear = win?.clearInterval?.bind(win) ?? clearInterval;
    const id = schedule(() => {
      if (token !== this.sessionToken || this.state !== 'recording') {
        this.clearKeyFrameTimer();
        return;
      }
      this.requestData();
    }, intervalMs);
    this.keyFrameIntervalTimer = { id, clear };
  }

  private clearKeyFrameTimer(): void {
    if (this.keyFrameIntervalTimer !== null) {
      try {
        this.keyFrameIntervalTimer.clear(this.keyFrameIntervalTimer.id);
      } catch {
        // Ignore clearInterval error.
      }
      this.keyFrameIntervalTimer = null;
    }
  }

  private clearStopTimeout(): void {
    if (this.stopTimeout !== null) {
      try {
        this.stopTimeout.clear(this.stopTimeout.id);
      } catch {
        // Ignore clearTimeout error.
      }
      this.stopTimeout = null;
    }
  }

  private clearTimers(): void {
    this.clearMaxDurationTimer();
    this.clearKeyFrameTimer();
    this.clearStopTimeout();
  }

  private emitStatus(): void {
    if (this.statusListeners.size === 0) return;
    const status = this.getStatus();
    for (const listener of Array.from(this.statusListeners)) {
      try {
        listener(status);
      } catch {
        // Never let a listener break recorder state transitions.
      }
    }
  }

  private recordError(err: unknown, fallbackMessage: string): void {
    const error =
      err instanceof Error
        ? err
        : new Error(typeof err === 'string' && err ? err : fallbackMessage);
    this.lastError = error.message || fallbackMessage;
    const handler = this.activeOptions.onError ?? this.options.onError;
    if (typeof handler === 'function') {
      try {
        handler(error);
      } catch {
        // Never let error listener throw.
      }
    }
  }

  private attachPageHideGuard(canvas: HTMLCanvasElement, token: number): void {
    this.detachPageHideGuard();
    const doc = resolveDocument(canvas);
    const win = resolveWindow(doc);
    if (!win || typeof win.addEventListener !== 'function') return;
    const onPageHide = () => {
      if (token === this.sessionToken && (this.state === 'recording' || this.state === 'paused')) {
        this.abort();
      }
    };
    win.addEventListener('pagehide', onPageHide);
    this.pageHideCleanup = () => {
      try {
        win.removeEventListener('pagehide', onPageHide);
      } catch {
        // Ignore teardown errors.
      }
    };
  }

  private detachPageHideGuard(): void {
    if (this.pageHideCleanup) {
      const fn = this.pageHideCleanup;
      this.pageHideCleanup = null;
      fn();
    }
  }

  private attachVisibilityGuard(canvas: HTMLCanvasElement, token: number): void {
    this.detachVisibilityGuard();
    const doc = resolveDocument(canvas);
    if (!doc || typeof doc.addEventListener !== 'function') return;
    const onVisibilityChange = () => {
      if (token !== this.sessionToken) return;
      const isHidden = Boolean((doc as Document & { hidden?: boolean }).hidden || doc.visibilityState === 'hidden');
      if (isHidden && this.state === 'recording') {
        this.pause();
        if (this.state === 'paused') {
          this.autoPausedByVisibility = true;
        }
      } else if (!isHidden && this.autoPausedByVisibility && this.state === 'paused') {
        this.autoPausedByVisibility = false;
        this.resume();
      }
    };
    doc.addEventListener('visibilitychange', onVisibilityChange);
    this.visibilityCleanup = () => {
      this.autoPausedByVisibility = false;
      try {
        doc.removeEventListener('visibilitychange', onVisibilityChange);
      } catch {
        // Ignore teardown errors.
      }
    };
  }

  private detachVisibilityGuard(): void {
    if (this.visibilityCleanup) {
      const fn = this.visibilityCleanup;
      this.visibilityCleanup = null;
      fn();
    }
  }

  private releaseStream(): void {
    this.detachPageHideGuard();
    this.detachVisibilityGuard();
    if (this.watchedVideoTrack && this.videoTrackEndHandler) {
      try {
        if (typeof this.watchedVideoTrack.removeEventListener === 'function') {
          this.watchedVideoTrack.removeEventListener('ended', this.videoTrackEndHandler);
        }
      } catch {
        // Ignore cleanup errors.
      }
      this.watchedVideoTrack = null;
      this.videoTrackEndHandler = null;
    }

    for (let i = 0; i < this.ownedTracks.length; i++) {
      try {
        this.ownedTracks[i].stop();
      } catch {
        // Ignore track stop errors.
      }
    }
    this.ownedTracks = [];
    this.stream = null;
  }
}
