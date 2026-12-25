export type VideoRecorderState = 'idle' | 'recording' | 'paused' | 'stopped';

export interface VideoRecorderStatus {
  state: VideoRecorderState;
  elapsedMs: number;
  bytes: number;
  supported: boolean;
  mimeType: string;
}

const PREFERRED_MIME_TYPES = [
  'video/webm;codecs=vp9',
  'video/webm;codecs=vp8',
  'video/webm',
];

function selectSupportedMimeType(): string {
  if (typeof MediaRecorder === 'undefined') return '';
  if (typeof MediaRecorder.isTypeSupported !== 'function') return 'video/webm';
  for (let i = 0; i < PREFERRED_MIME_TYPES.length; i++) {
    if (MediaRecorder.isTypeSupported(PREFERRED_MIME_TYPES[i])) {
      return PREFERRED_MIME_TYPES[i];
    }
  }
  return '';
}

export class StudioVideoRecorder {
  private readonly getCanvas: () => HTMLCanvasElement | null;
  private recorder: MediaRecorder | null = null;
  private stream: MediaStream | null = null;
  private chunks: Blob[] = [];
  private lastBlob: Blob | null = null;
  private state: VideoRecorderState = 'idle';
  private mimeType: string;
  private readonly supported: boolean;
  private bytes = 0;
  private activeStartMs = 0;
  private accumulatedMs = 0;

  constructor(getCanvas: () => HTMLCanvasElement | null) {
    this.getCanvas = getCanvas;
    this.mimeType = selectSupportedMimeType();
    this.supported =
      typeof MediaRecorder !== 'undefined' &&
      typeof HTMLCanvasElement !== 'undefined' &&
      typeof HTMLCanvasElement.prototype.captureStream === 'function' &&
      this.mimeType.length > 0;
  }

  start(): boolean {
    if (!this.supported) return false;
    if (this.state === 'recording' || this.state === 'paused') return false;

    const canvas = this.getCanvas();
    if (!canvas || typeof canvas.captureStream !== 'function') return false;

    this.chunks = [];
    this.lastBlob = null;
    this.bytes = 0;
    this.accumulatedMs = 0;

    try {
      this.stream = canvas.captureStream(30);
      this.recorder = new MediaRecorder(this.stream, { mimeType: this.mimeType });
    } catch {
      this.releaseStream();
      this.recorder = null;
      return false;
    }

    this.recorder.ondataavailable = (ev: BlobEvent) => {
      if (ev.data && ev.data.size > 0) {
        this.chunks.push(ev.data);
        this.bytes += ev.data.size;
      }
    };

    this.recorder.start(250);
    this.activeStartMs = performance.now();
    this.state = 'recording';
    return true;
  }

  pause(): void {
    if (!this.recorder || this.state !== 'recording') return;
    if (this.recorder.state === 'recording') {
      this.recorder.pause();
      this.accumulatedMs += performance.now() - this.activeStartMs;
      this.activeStartMs = 0;
      this.state = 'paused';
    }
  }

  resume(): void {
    if (!this.recorder || this.state !== 'paused') return;
    if (this.recorder.state === 'paused') {
      this.recorder.resume();
      this.activeStartMs = performance.now();
      this.state = 'recording';
    }
  }

  stop(): Promise<Blob | null> {
    const rec = this.recorder;
    if (!rec || (this.state !== 'recording' && this.state !== 'paused')) {
      return Promise.resolve(this.lastBlob);
    }

    if (this.state === 'recording') {
      this.accumulatedMs += performance.now() - this.activeStartMs;
      this.activeStartMs = 0;
    }

    return new Promise((resolve) => {
      rec.onstop = () => {
        const blob =
          this.chunks.length > 0
            ? new Blob(this.chunks, { type: this.mimeType || 'video/webm' })
            : null;
        this.lastBlob = blob;
        this.bytes = blob ? blob.size : 0;
        this.state = 'stopped';
        this.recorder = null;
        this.releaseStream();
        resolve(blob);
      };

      try {
        if (rec.state !== 'inactive') {
          rec.stop();
        } else {
          this.state = 'stopped';
          this.recorder = null;
          this.releaseStream();
          resolve(this.lastBlob);
        }
      } catch {
        this.state = 'stopped';
        this.recorder = null;
        this.releaseStream();
        resolve(this.lastBlob);
      }
    });
  }

  download(filename = 'studio-recording.webm'): void {
    if (!this.lastBlob) return;
    const url = URL.createObjectURL(this.lastBlob);
    const a = document.createElement('a');
    a.href = url;
    a.download = filename;
    a.style.display = 'none';
    document.body.appendChild(a);
    a.click();
    a.remove();
    window.setTimeout(() => URL.revokeObjectURL(url), 1000);
  }

  getStatus(): VideoRecorderStatus {
    const elapsedMs =
      this.state === 'recording'
        ? this.accumulatedMs + Math.max(0, performance.now() - this.activeStartMs)
        : this.accumulatedMs;
    return {
      state: this.state,
      elapsedMs,
      bytes: this.bytes,
      supported: this.supported,
      mimeType: this.mimeType,
    };
  }

  private releaseStream(): void {
    if (!this.stream) return;
    const tracks = this.stream.getTracks();
    for (let i = 0; i < tracks.length; i++) {
      tracks[i].stop();
    }
    this.stream = null;
  }
}
