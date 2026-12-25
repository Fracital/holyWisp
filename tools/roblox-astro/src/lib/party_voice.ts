/**
 * Website Voice Calls & Parties WebRTC client.
 *
 * Uses real navigator.mediaDevices.getUserMedia({ audio: true }),
 * RTCPeerConnection against src/apps/roblox_voice.c (/v1/voice/*),
 * WebAudio AnalyserNode speaking detection for both local and remote peers,
 * and REST calls to /roblox/party/* for party membership and launch-together.
 *
 * Never fakes audio or silently swallows missing SFU/TURN/mic errors.
 */

export type VoiceConnectionStatus =
  | 'idle'
  | 'connecting'
  | 'connected'
  | 'sfu_unconfigured'
  | 'error';

export type IceProvider = 'cloudflare-turn' | 'stun-fallback' | 'unknown';

export interface VoicePeerInfo {
  peerId: string;
  userId?: number;
  displayName?: string;
  sessionId?: string;
  trackName?: string;
  mid?: string;
  muted: boolean;
  speaking: boolean;
  level: number;
}

export interface PartyMember {
  userId: number;
  username: string;
  displayName: string;
  avatarUrl?: string;
  isLeader: boolean;
  inVoice: boolean;
  muted: boolean;
  speaking: boolean;
  level: number;
  peerId?: string;
}

export interface PartyLaunchState {
  placeId: number;
  roomId: string;
  gameName?: string;
  launchedBy?: number;
  launchedAt?: number;
}

export interface PartyState {
  partyId: string;
  name: string;
  inviteCode: string;
  leaderId: number;
  voiceRoomId: string;
  voiceActive: boolean;
  members: PartyMember[];
  launch: PartyLaunchState | null;
}

export interface PartyVoiceSnapshot {
  party: PartyState | null;
  inVoice: boolean;
  connectionStatus: VoiceConnectionStatus;
  iceProvider: IceProvider;
  sfuConfigured: boolean | null;
  voiceRoomId: string;
  peerId: string;
  sessionId: string;
  muted: boolean;
  deafened: boolean;
  hasMic: boolean;
  localLevel: number;
  localSpeaking: boolean;
  peers: VoicePeerInfo[];
  speakingLevels: Record<string, number>;
  error: string | null;
  errorCode: string | null;
}

export interface PartyVoiceClientOptions {
  audioSink?: HTMLElement | null;
  fetcher?: typeof fetch;
  onStateChange?: (state: PartyVoiceSnapshot) => void;
  onLaunch?: (launch: PartyLaunchState, party: PartyState) => void;
  onError?: (message: string, code: string) => void;
  speakingThreshold?: number;
  pollIntervalMs?: number;
}

export interface PartyLaunchResult {
  party: PartyState | null;
  launch: PartyLaunchState;
}

interface RemoteAudioEntry {
  key: string;
  peerId: string;
  mid: string;
  stream: MediaStream;
  audio: HTMLAudioElement;
  source: MediaStreamAudioSourceNode | null;
  analyser: AnalyserNode | null;
  buffer: Uint8Array | null;
}

const DEFAULT_STUN_SERVERS: RTCIceServer[] = [
  { urls: ['stun:stun.cloudflare.com:3478'] },
];

const DEFAULT_SPEAKING_THRESHOLD = 0.04;
const DEFAULT_POLL_INTERVAL_MS = 2000;
const METER_INTERVAL_MS = 80;

function randomToken(prefix: string): string {
  const rand = Math.random().toString(36).slice(2, 10);
  const ts = Date.now().toString(36);
  return `${prefix}-${rand}-${ts}`;
}

function asRecord(val: unknown): Record<string, unknown> | null {
  return val && typeof val === 'object' ? (val as Record<string, unknown>) : null;
}

function readString(obj: Record<string, unknown>, ...keys: string[]): string {
  for (const k of keys) {
    const v = obj[k];
    if (typeof v === 'string' && v.trim()) return v.trim();
    if (typeof v === 'number' && Number.isFinite(v)) return String(v);
  }
  return '';
}

function readNumber(obj: Record<string, unknown>, fallback: number, ...keys: string[]): number {
  for (const k of keys) {
    const v = obj[k];
    if (typeof v === 'number' && Number.isFinite(v)) return v;
    if (typeof v === 'string' && v.trim() !== '') {
      const n = Number(v);
      if (Number.isFinite(n)) return n;
    }
  }
  return fallback;
}

function readBool(obj: Record<string, unknown>, fallback: boolean, ...keys: string[]): boolean {
  for (const k of keys) {
    const v = obj[k];
    if (typeof v === 'boolean') return v;
  }
  return fallback;
}

function describeMicError(err: unknown): { code: string; message: string } {
  if (!navigator.mediaDevices || typeof navigator.mediaDevices.getUserMedia !== 'function') {
    return {
      code: 'mic_api_unavailable',
      message:
        'Microphone capture is unavailable in this browser context. Open this page over HTTPS or localhost.',
    };
  }
  const name = err instanceof Error ? err.name : '';
  if (name === 'NotAllowedError' || name === 'PermissionDeniedError') {
    return {
      code: 'mic_permission_denied',
      message:
        'Microphone permission was denied. Allow microphone access in your browser site settings and try again.',
    };
  }
  if (name === 'NotFoundError' || name === 'DevicesNotFoundError') {
    return {
      code: 'mic_not_found',
      message: 'No microphone device was found. Connect a microphone and try again.',
    };
  }
  if (name === 'NotReadableError' || name === 'TrackStartError') {
    return {
      code: 'mic_in_use',
      message: 'Your microphone could not be opened because another app may be using it.',
    };
  }
  const detail = err instanceof Error && err.message ? `: ${err.message}` : '';
  return {
    code: 'mic_error',
    message: `Could not access microphone${detail}`,
  };
}

function computeRmsLevel(analyser: AnalyserNode, buf: Uint8Array): number {
  analyser.getByteTimeDomainData(buf as Uint8Array<ArrayBuffer>);
  let sumSq = 0;
  for (let i = 0; i < buf.length; i++) {
    const sample = (buf[i] - 128) / 128;
    sumSq += sample * sample;
  }
  const rms = Math.sqrt(sumSq / buf.length);
  return Math.max(0, Math.min(1, rms * 3.5));
}

function normalizePartyState(raw: unknown): PartyState | null {
  const root = asRecord(raw);
  if (!root) return null;
  const obj = asRecord(root.party) ?? asRecord(root.data) ?? root;
  const partyId = readString(obj, 'partyId', 'id');
  if (!partyId) return null;

  const leaderId = readNumber(obj, 0, 'leaderId', 'leaderUserId', 'hostUserId');
  const inviteCode = readString(obj, 'inviteCode', 'code') || partyId;
  const name = readString(obj, 'name', 'title') || `Party ${inviteCode}`;
  const voiceRoomId = readString(obj, 'voiceRoomId', 'roomId') || `party:${partyId}`;
  const voiceActive = readBool(obj, false, 'voiceActive', 'inVoice');

  const rawMembers = Array.isArray(obj.members)
    ? obj.members
    : Array.isArray(obj.peers)
      ? obj.peers
      : [];

  const members: PartyMember[] = [];
  for (const item of rawMembers) {
    const m = asRecord(item);
    if (!m) continue;
    const userId = readNumber(m, 0, 'userId', 'id');
    const username = readString(m, 'username', 'name') || (userId ? `Player${userId}` : 'Player');
    const displayName = readString(m, 'displayName', 'username', 'name') || username;
    const isLeader = readBool(m, leaderId > 0 && userId === leaderId, 'isLeader', 'leader');
    members.push({
      userId,
      username,
      displayName,
      avatarUrl: readString(m, 'avatarUrl', 'thumbnail') || undefined,
      isLeader,
      inVoice: readBool(m, false, 'inVoice', 'voiceJoined'),
      muted: readBool(m, true, 'muted'),
      speaking: false,
      level: 0,
      peerId: readString(m, 'peerId') || undefined,
    });
  }

  let launch: PartyLaunchState | null = null;
  const rawLaunch = asRecord(obj.launch) ?? asRecord(obj.activeLaunch);
  if (rawLaunch) {
    const placeId = readNumber(rawLaunch, 0, 'placeId');
    const roomId = readString(rawLaunch, 'roomId', 'jobId');
    if (placeId > 0) {
      launch = {
        placeId,
        roomId: roomId || `party-${partyId}`,
        gameName: readString(rawLaunch, 'gameName', 'name') || undefined,
        launchedBy: readNumber(rawLaunch, 0, 'launchedBy', 'userId') || undefined,
        launchedAt: readNumber(rawLaunch, 0, 'launchedAt', 'timestamp') || undefined,
      };
    }
  } else {
    const topPlaceId = readNumber(obj, 0, 'placeId', 'launchPlaceId');
    const topRoomId = readString(obj, 'launchRoomId', 'roomId', 'jobId');
    if (topPlaceId > 0 && topRoomId) {
      launch = {
        placeId: topPlaceId,
        roomId: topRoomId,
      };
    }
  }

  return {
    partyId,
    name,
    inviteCode,
    leaderId,
    voiceRoomId,
    voiceActive,
    members,
    launch,
  };
}

export class PartyVoiceClient {
  private readonly doFetch: typeof fetch;
  private readonly audioSink: HTMLElement | null;
  private readonly speakingThreshold: number;
  private readonly pollIntervalMs: number;
  private readonly onStateChange?: (state: PartyVoiceSnapshot) => void;
  private readonly onLaunch?: (launch: PartyLaunchState, party: PartyState) => void;
  private readonly onError?: (message: string, code: string) => void;

  private readonly peerId: string;
  private party: PartyState | null = null;
  private inVoice = false;
  private connectionStatus: VoiceConnectionStatus = 'idle';
  private iceProvider: IceProvider = 'unknown';
  private sfuConfigured: boolean | null = null;
  private iceServers: RTCIceServer[] = DEFAULT_STUN_SERVERS;
  private voiceRoomId = '';
  private sessionId = '';
  private publishedMid = '';
  private publishedTrackName = '';
  private muted = false;
  private deafened = false;
  private localLevel = 0;
  private localSpeaking = false;
  private errorMessage: string | null = null;
  private errorCode: string | null = null;
  private lastLaunchKey = '';

  private pc: RTCPeerConnection | null = null;
  private localStream: MediaStream | null = null;
  private audioCtx: AudioContext | null = null;
  private localSource: MediaStreamAudioSourceNode | null = null;
  private localAnalyser: AnalyserNode | null = null;
  private localBuf: Uint8Array | null = null;

  private meterTimer: number | null = null;
  private pollTimer: number | null = null;

  private readonly peers = new Map<string, VoicePeerInfo>();
  private readonly remoteNodes = new Map<string, RemoteAudioEntry>();
  private readonly subscribedKeys = new Set<string>();

  constructor(options: PartyVoiceClientOptions = {}) {
    this.doFetch = options.fetcher ?? window.fetch.bind(window);
    this.audioSink = options.audioSink ?? null;
    this.speakingThreshold = options.speakingThreshold ?? DEFAULT_SPEAKING_THRESHOLD;
    this.pollIntervalMs = options.pollIntervalMs ?? DEFAULT_POLL_INTERVAL_MS;
    this.onStateChange = options.onStateChange;
    this.onLaunch = options.onLaunch;
    this.onError = options.onError;
    this.peerId = randomToken('pv');
  }

  public getState(): PartyVoiceSnapshot {
    const speakingLevels: Record<string, number> = {};
    speakingLevels[this.peerId] = this.localLevel;

    const peerList: VoicePeerInfo[] = [];
    for (const p of this.peers.values()) {
      speakingLevels[p.peerId] = p.level;
      peerList.push({ ...p });
    }

    let partyCopy: PartyState | null = null;
    if (this.party) {
      const mergedMembers = this.party.members.map((m) => {
        const matchedPeer = this.findPeerForMember(m, peerList);
        const level = matchedPeer ? matchedPeer.level : 0;
        const speaking = matchedPeer ? matchedPeer.speaking : false;
        const inVoice = matchedPeer ? true : m.inVoice;
        const muted = matchedPeer ? matchedPeer.muted : m.muted;
        return {
          ...m,
          inVoice,
          muted,
          speaking,
          level,
          peerId: matchedPeer?.peerId ?? m.peerId,
        };
      });
      partyCopy = {
        ...this.party,
        members: mergedMembers,
        launch: this.party.launch ? { ...this.party.launch } : null,
      };
    }

    return {
      party: partyCopy,
      inVoice: this.inVoice,
      connectionStatus: this.connectionStatus,
      iceProvider: this.iceProvider,
      sfuConfigured: this.sfuConfigured,
      voiceRoomId: this.voiceRoomId,
      peerId: this.peerId,
      sessionId: this.sessionId,
      muted: this.muted,
      deafened: this.deafened,
      hasMic: this.localStream !== null,
      localLevel: this.localLevel,
      localSpeaking: this.localSpeaking,
      peers: peerList,
      speakingLevels,
      error: this.errorMessage,
      errorCode: this.errorCode,
    };
  }

  private findPeerForMember(member: PartyMember, peers: VoicePeerInfo[]): VoicePeerInfo | null {
    for (const p of peers) {
      if (member.peerId && p.peerId === member.peerId) return p;
      if (member.userId > 0 && p.userId && p.userId === member.userId) return p;
      if (
        p.displayName &&
        (p.displayName === member.displayName || p.displayName === member.username)
      ) {
        return p;
      }
    }
    return null;
  }

  private emit(): void {
    this.onStateChange?.(this.getState());
  }

  private setError(code: string, message: string, status: VoiceConnectionStatus = 'error'): void {
    this.errorCode = code;
    this.errorMessage = message;
    this.connectionStatus = status;
    this.onError?.(message, code);
    this.emit();
  }

  private clearError(): void {
    this.errorCode = null;
    this.errorMessage = null;
  }

  private async requestJson(
    path: string,
    init: RequestInit = {},
  ): Promise<{ ok: boolean; status: number; data: Record<string, unknown> | null; error: string }> {
    try {
      const headers = new Headers(init.headers);
      if (init.body && !headers.has('Content-Type')) {
        headers.set('Content-Type', 'application/json');
      }
      if (!headers.has('Accept')) {
        headers.set('Accept', 'application/json');
      }
      const res = await this.doFetch(path, {
        ...init,
        credentials: 'include',
        headers,
      });
      let data: Record<string, unknown> | null = null;
      const text = await res.text();
      if (text) {
        try {
          const parsed = JSON.parse(text) as unknown;
          data = asRecord(parsed);
        } catch {
          data = null;
        }
      }
      const errText = data ? readString(data, 'error', 'message') : '';
      return {
        ok: res.ok,
        status: res.status,
        data,
        error: errText || (res.ok ? '' : `HTTP ${res.status}`),
      };
    } catch (err) {
      return {
        ok: false,
        status: 0,
        data: null,
        error: err instanceof Error ? err.message : 'network_error',
      };
    }
  }

  private ensureAudioContext(): AudioContext | null {
    if (this.audioCtx) {
      if (this.audioCtx.state === 'suspended') {
        void this.audioCtx.resume().catch(() => {});
      }
      return this.audioCtx;
    }
    const Ctx =
      window.AudioContext ||
      (window as unknown as { webkitAudioContext?: typeof AudioContext }).webkitAudioContext;
    if (!Ctx) return null;
    this.audioCtx = new Ctx({ latencyHint: 'interactive' });
    return this.audioCtx;
  }

  private startSpeakingMeterLoop(): void {
    if (this.meterTimer !== null) return;
    this.meterTimer = window.setInterval(() => {
      let changed = false;

      if (this.localAnalyser && this.localBuf && !this.muted && this.localStream) {
        const level = computeRmsLevel(this.localAnalyser, this.localBuf);
        const speaking = level >= this.speakingThreshold;
        if (Math.abs(level - this.localLevel) > 0.03 || speaking !== this.localSpeaking) {
          this.localLevel = level;
          this.localSpeaking = speaking;
          changed = true;
        }
      } else if (this.localLevel !== 0 || this.localSpeaking) {
        this.localLevel = 0;
        this.localSpeaking = false;
        changed = true;
      }

      const selfPeer = this.peers.get(this.peerId);
      if (selfPeer) {
        if (selfPeer.level !== this.localLevel || selfPeer.speaking !== this.localSpeaking) {
          selfPeer.level = this.localLevel;
          selfPeer.speaking = this.localSpeaking;
          changed = true;
        }
      }

      for (const entry of this.remoteNodes.values()) {
        if (!entry.analyser || !entry.buffer) continue;
        const level = this.deafened ? 0 : computeRmsLevel(entry.analyser, entry.buffer);
        const speaking = !this.deafened && level >= this.speakingThreshold;
        const peer = this.peers.get(entry.peerId);
        if (peer && (Math.abs(level - peer.level) > 0.03 || speaking !== peer.speaking)) {
          peer.level = level;
          peer.speaking = speaking;
          changed = true;
        }
      }

      if (changed) {
        this.emit();
      }
    }, METER_INTERVAL_MS);
  }

  private stopSpeakingMeterLoop(): void {
    if (this.meterTimer !== null) {
      window.clearInterval(this.meterTimer);
      this.meterTimer = null;
    }
    this.localLevel = 0;
    this.localSpeaking = false;
  }

  private setupLocalMicAnalyser(stream: MediaStream): void {
    const ctx = this.ensureAudioContext();
    if (!ctx) return;
    try {
      this.localSource?.disconnect();
      this.localAnalyser?.disconnect();
      this.localSource = ctx.createMediaStreamSource(stream);
      this.localAnalyser = ctx.createAnalyser();
      this.localAnalyser.fftSize = 256;
      this.localAnalyser.smoothingTimeConstant = 0.6;
      this.localBuf = new Uint8Array(this.localAnalyser.frequencyBinCount);
      this.localSource.connect(this.localAnalyser);
      this.startSpeakingMeterLoop();
    } catch {
      // Speaking meter requires WebAudio; audio capture itself continues.
    }
  }

  private attachRemoteTrack(track: MediaStreamTrack, stream: MediaStream, mid: string): void {
    let matchedPeerId = mid;
    for (const p of this.peers.values()) {
      if (p.mid && p.mid === mid) {
        matchedPeerId = p.peerId;
        break;
      }
    }
    const key = `${mid}:${track.id}`;
    if (this.remoteNodes.has(key)) return;

    const audio = document.createElement('audio');
    audio.autoplay = true;
    (audio as HTMLAudioElement & { playsInline?: boolean }).playsInline = true;
    audio.srcObject = stream;
    audio.muted = this.deafened;
    if (this.audioSink) {
      this.audioSink.appendChild(audio);
    }

    let source: MediaStreamAudioSourceNode | null = null;
    let analyser: AnalyserNode | null = null;
    let buffer: Uint8Array | null = null;
    const ctx = this.ensureAudioContext();
    if (ctx) {
      try {
        source = ctx.createMediaStreamSource(stream);
        analyser = ctx.createAnalyser();
        analyser.fftSize = 256;
        analyser.smoothingTimeConstant = 0.6;
        buffer = new Uint8Array(analyser.frequencyBinCount);
        source.connect(analyser);
        this.startSpeakingMeterLoop();
      } catch {
        source = null;
        analyser = null;
        buffer = null;
      }
    }

    this.remoteNodes.set(key, {
      key,
      peerId: matchedPeerId,
      mid,
      stream,
      audio,
      source,
      analyser,
      buffer,
    });
    void audio.play().catch(() => {
      // Autoplay may wait for user gesture.
    });
  }

  private ensurePeerConnection(): RTCPeerConnection {
    if (this.pc) return this.pc;
    const conn = new RTCPeerConnection({
      iceServers: this.iceServers,
      bundlePolicy: 'max-bundle',
    });
    conn.ontrack = (ev) => {
      const stream = ev.streams && ev.streams[0] ? ev.streams[0] : new MediaStream([ev.track]);
      const mid = ev.transceiver?.mid ?? ev.track.id;
      this.attachRemoteTrack(ev.track, stream, mid);
    };
    conn.onconnectionstatechange = () => {
      if (!this.inVoice) return;
      if (conn.connectionState === 'connected') {
        this.connectionStatus = 'connected';
        this.emit();
      } else if (conn.connectionState === 'failed') {
        this.setError(
          'webrtc_connection_failed',
          'WebRTC peer connection failed. TURN relay credentials may be unavailable on this network.',
          'error',
        );
      } else if (conn.connectionState === 'disconnected') {
        this.connectionStatus = 'connecting';
        this.emit();
      }
    };
    this.pc = conn;
    return conn;
  }

  private async fetchIceServers(): Promise<boolean> {
    const res = await this.requestJson('/v1/voice/ice', { cache: 'no-store' });
    if (!res.ok || !res.data) {
      this.iceServers = DEFAULT_STUN_SERVERS;
      this.iceProvider = 'stun-fallback';
      return false;
    }
    const servers = res.data.iceServers;
    if (Array.isArray(servers) && servers.length > 0) {
      this.iceServers = servers as RTCIceServer[];
    } else {
      this.iceServers = DEFAULT_STUN_SERVERS;
    }
    const provider = readString(res.data, 'provider');
    if (provider === 'cloudflare-turn') {
      this.iceProvider = 'cloudflare-turn';
    } else if (provider === 'stun-fallback') {
      this.iceProvider = 'stun-fallback';
    } else {
      this.iceProvider = 'unknown';
    }
    return true;
  }

  private async publishLocalMic(): Promise<boolean> {
    if (!this.inVoice || !this.sessionId || !this.localStream || this.publishedTrackName) {
      return false;
    }
    const track = this.localStream.getAudioTracks()[0];
    if (!track) return false;

    const conn = this.ensurePeerConnection();
    const transceiver = conn.addTransceiver(track, {
      direction: 'sendonly',
      streams: [this.localStream],
    });
    const offer = await conn.createOffer();
    await conn.setLocalDescription(offer);

    const mid = transceiver.mid ?? '0';
    const trackName = `mic-${this.peerId}`;
    const res = await this.requestJson('/v1/voice/publish', {
      method: 'POST',
      body: JSON.stringify({
        roomId: this.voiceRoomId,
        peerId: this.peerId,
        sessionId: this.sessionId,
        mid,
        trackName,
        sessionDescription: { type: offer.type, sdp: offer.sdp },
      }),
    });
    if (!res.ok) {
      if (res.status === 503 || res.error === 'sfu_not_configured') {
        this.sfuConfigured = false;
        this.setError(
          'sfu_not_configured',
          'Cloudflare Realtime SFU credentials are not configured on the server. Voice calls cannot publish audio until ROBLOX_CF_CALLS_APP_ID and ROBLOX_CF_CALLS_APP_SECRET are set.',
          'sfu_unconfigured',
        );
        return false;
      }
      this.setError(
        res.error || 'sfu_publish_failed',
        `Failed to publish microphone track to voice SFU (${res.error || res.status}).`,
      );
      return false;
    }

    this.publishedMid = mid;
    this.publishedTrackName = trackName;
    const sdpObj = res.data ? asRecord(res.data.sessionDescription) : null;
    if (sdpObj && typeof sdpObj.sdp === 'string' && typeof sdpObj.type === 'string') {
      await conn.setRemoteDescription({
        type: sdpObj.type as RTCSdpType,
        sdp: sdpObj.sdp,
      });
    }
    return true;
  }

  private async subscribeNewPeers(): Promise<void> {
    if (!this.inVoice || !this.sessionId || this.sfuConfigured === false) return;
    const sources: Array<{ sessionId: string; trackName: string }> = [];
    for (const p of this.peers.values()) {
      if (p.peerId === this.peerId || !p.sessionId || !p.trackName) continue;
      const key = `${p.sessionId}:${p.trackName}`;
      if (this.subscribedKeys.has(key)) continue;
      this.subscribedKeys.add(key);
      sources.push({ sessionId: p.sessionId, trackName: p.trackName });
    }
    if (sources.length === 0) return;

    const res = await this.requestJson('/v1/voice/subscribe', {
      method: 'POST',
      body: JSON.stringify({
        roomId: this.voiceRoomId,
        peerId: this.peerId,
        sessionId: this.sessionId,
        sources,
      }),
    });
    if (!res.ok) {
      for (const s of sources) {
        this.subscribedKeys.delete(`${s.sessionId}:${s.trackName}`);
      }
      if (res.status === 503 || res.error === 'sfu_not_configured') {
        this.sfuConfigured = false;
        this.setError(
          'sfu_not_configured',
          'Cloudflare Realtime SFU credentials are not configured on the server.',
          'sfu_unconfigured',
        );
      }
      return;
    }

    const data = res.data;
    if (data && data.requiresImmediateRenegotiation && asRecord(data.sessionDescription)) {
      const sdpObj = asRecord(data.sessionDescription)!;
      if (typeof sdpObj.sdp === 'string' && typeof sdpObj.type === 'string') {
        const conn = this.ensurePeerConnection();
        await conn.setRemoteDescription({
          type: sdpObj.type as RTCSdpType,
          sdp: sdpObj.sdp,
        });
        const answer = await conn.createAnswer();
        await conn.setLocalDescription(answer);
        const ansRes = await this.requestJson('/v1/voice/answer', {
          method: 'POST',
          body: JSON.stringify({
            sessionId: this.sessionId,
            sessionDescription: { type: answer.type, sdp: answer.sdp },
          }),
        });
        if (!ansRes.ok) {
          this.setError(
            ansRes.error || 'sfu_answer_failed',
            `Failed to complete SFU renegotiation answer (${ansRes.error || ansRes.status}).`,
          );
        }
      }
    }
  }

  private mergePeersFromResponse(rawPeers: unknown): void {
    if (!Array.isArray(rawPeers)) return;
    const seen = new Set<string>();
    for (const item of rawPeers) {
      const p = asRecord(item);
      if (!p) continue;
      const pid = readString(p, 'peerId');
      if (!pid) continue;
      seen.add(pid);
      const prev = this.peers.get(pid);
      this.peers.set(pid, {
        peerId: pid,
        userId: readNumber(p, 0, 'userId') || undefined,
        displayName: readString(p, 'displayName') || 'Player',
        sessionId: readString(p, 'sessionId') || undefined,
        trackName: readString(p, 'trackName') || undefined,
        mid: readString(p, 'mid') || undefined,
        muted: readBool(p, true, 'muted'),
        speaking: prev?.speaking ?? false,
        level: prev?.level ?? 0,
      });
    }
    for (const existing of Array.from(this.peers.keys())) {
      if (!seen.has(existing)) {
        this.peers.delete(existing);
      }
    }
  }

  private handlePartyUpdate(next: PartyState | null): void {
    this.party = next;
    if (next && next.launch && next.launch.placeId > 0) {
      const key = `${next.partyId}:${next.launch.placeId}:${next.launch.roomId}:${next.launch.launchedAt ?? 0}`;
      if (this.lastLaunchKey && key !== this.lastLaunchKey) {
        this.lastLaunchKey = key;
        this.onLaunch?.(next.launch, next);
      } else if (!this.lastLaunchKey) {
        this.lastLaunchKey = key;
      }
    }
  }

  public async joinPartyVoice(
    partyId: string,
    opts: { userId?: number; displayName?: string; startMuted?: boolean } = {},
  ): Promise<PartyVoiceSnapshot> {
    const cleanId = partyId.trim();
    if (!cleanId) {
      this.setError('invalid_party_id', 'Cannot start voice without a valid party ID.');
      return this.getState();
    }

    this.clearError();
    this.connectionStatus = 'connecting';
    this.voiceRoomId = `party:${cleanId}`;
    this.muted = Boolean(opts.startMuted);
    this.emit();

    // Notify party backend to allocate/record voice room (best-effort if backend not mounted yet).
    const startRes = await this.requestJson(
      `/roblox/party/${encodeURIComponent(cleanId)}/voice/start`,
      { method: 'POST', body: JSON.stringify({}) },
    );
    if (startRes.ok && startRes.data) {
      const serverRoom = readString(startRes.data, 'voiceRoomId', 'roomId');
      if (serverRoom) this.voiceRoomId = serverRoom;
    }

    // Fetch ICE/TURN servers from Cloudflare Realtime TURN or STUN fallback.
    await this.fetchIceServers();

    // Capture real microphone audio.
    if (!navigator.mediaDevices || typeof navigator.mediaDevices.getUserMedia !== 'function') {
      const diag = describeMicError(null);
      this.setError(diag.code, diag.message);
      return this.getState();
    }

    try {
      this.localStream = await navigator.mediaDevices.getUserMedia({ audio: true });
      for (const t of this.localStream.getAudioTracks()) {
        t.enabled = !this.muted;
      }
      this.setupLocalMicAnalyser(this.localStream);
    } catch (err) {
      const diag = describeMicError(err);
      this.setError(diag.code, diag.message);
      return this.getState();
    }

    // Join voice room in src/apps/roblox_voice.c.
    const joinRes = await this.requestJson('/v1/voice/join', {
      method: 'POST',
      body: JSON.stringify({
        roomId: this.voiceRoomId,
        peerId: this.peerId,
        userId: opts.userId ?? 0,
        displayName: opts.displayName ?? 'Player',
        muted: this.muted,
      }),
    });
    if (!joinRes.ok || !joinRes.data) {
      this.stopLocalMedia();
      this.setError(
        joinRes.error || 'voice_join_failed',
        `Failed to join voice room ${this.voiceRoomId} (${joinRes.error || joinRes.status}).`,
      );
      return this.getState();
    }

    this.inVoice = true;
    const canonicalRoom = readString(joinRes.data, 'roomId');
    if (canonicalRoom) this.voiceRoomId = canonicalRoom;
    this.sessionId = readString(joinRes.data, 'sessionId');
    this.sfuConfigured = readBool(joinRes.data, false, 'sfuConfigured');
    this.mergePeersFromResponse(joinRes.data.peers);

    if (!this.sfuConfigured || !this.sessionId) {
      this.setError(
        'sfu_not_configured',
        'Cloudflare Realtime SFU credentials are unavailable on the server. Joined room presence, but real WebRTC audio publish/subscribe requires server-side SFU credentials.',
        'sfu_unconfigured',
      );
      this.startPartyPolling();
      return this.getState();
    }

    const published = await this.publishLocalMic();
    if (published) {
      this.connectionStatus = 'connected';
      this.clearError();
    }

    this.startPartyPolling();
    void this.subscribeNewPeers();
    this.emit();
    return this.getState();
  }

  private stopLocalMedia(): void {
    this.stopSpeakingMeterLoop();
    try {
      this.localSource?.disconnect();
      this.localAnalyser?.disconnect();
    } catch {
      // Ignore disconnect errors during teardown.
    }
    this.localSource = null;
    this.localAnalyser = null;
    this.localBuf = null;
    if (this.localStream) {
      for (const t of this.localStream.getTracks()) {
        t.stop();
      }
      this.localStream = null;
    }
  }

  public async leaveVoice(): Promise<void> {
    const activePartyId = this.party?.partyId ?? '';
    const wasInVoice = this.inVoice;
    const prevRoomId = this.voiceRoomId;
    const prevSessionId = this.sessionId;
    const mids = this.publishedMid ? [this.publishedMid] : [];

    this.inVoice = false;
    this.stopLocalMedia();

    for (const node of this.remoteNodes.values()) {
      try {
        node.source?.disconnect();
        node.analyser?.disconnect();
        node.audio.srcObject = null;
        node.audio.remove();
      } catch {
        // Ignore teardown errors on already-detached elements.
      }
    }
    this.remoteNodes.clear();
    this.subscribedKeys.clear();

    if (this.pc) {
      try {
        this.pc.close();
      } catch {
        // Ignore peer connection close errors.
      }
      this.pc = null;
    }

    if (this.audioCtx) {
      try {
        await this.audioCtx.close();
      } catch {
        // Ignore AudioContext close errors.
      }
      this.audioCtx = null;
    }

    this.peers.clear();
    this.sessionId = '';
    this.publishedMid = '';
    this.publishedTrackName = '';
    this.connectionStatus = 'idle';
    this.clearError();
    this.emit();

    if (wasInVoice && prevRoomId) {
      await this.requestJson('/v1/voice/close', {
        method: 'POST',
        body: JSON.stringify({
          roomId: prevRoomId,
          peerId: this.peerId,
          sessionId: prevSessionId,
          mids,
        }),
      });
    }
    if (activePartyId) {
      await this.requestJson(`/roblox/party/${encodeURIComponent(activePartyId)}/voice/leave`, {
        method: 'POST',
        body: JSON.stringify({}),
      });
    }
  }

  public async setMuted(nextMuted: boolean): Promise<boolean> {
    this.muted = Boolean(nextMuted);
    if (this.localStream) {
      for (const t of this.localStream.getAudioTracks()) {
        t.enabled = !this.muted;
      }
    }
    if (this.muted) {
      this.localLevel = 0;
      this.localSpeaking = false;
    }
    const selfPeer = this.peers.get(this.peerId);
    if (selfPeer) {
      selfPeer.muted = this.muted;
      if (this.muted) {
        selfPeer.level = 0;
        selfPeer.speaking = false;
      }
    }
    this.emit();
    if (this.inVoice && this.voiceRoomId) {
      await this.requestJson('/v1/voice/position', {
        method: 'POST',
        body: JSON.stringify({
          roomId: this.voiceRoomId,
          peerId: this.peerId,
          muted: this.muted,
        }),
      });
    }
    return this.muted;
  }

  public setDeafened(nextDeafened: boolean): boolean {
    this.deafened = Boolean(nextDeafened);
    for (const node of this.remoteNodes.values()) {
      node.audio.muted = this.deafened;
      if (this.deafened) {
        const peer = this.peers.get(node.peerId);
        if (peer) {
          peer.level = 0;
          peer.speaking = false;
        }
      }
    }
    this.emit();
    return this.deafened;
  }

  public startPartyPolling(intervalMs?: number): void {
    const ms = intervalMs ?? this.pollIntervalMs;
    if (this.pollTimer !== null) return;
    this.pollTimer = window.setInterval(() => {
      void this.pollPartyAndPeers();
    }, ms);
  }

  public stopPartyPolling(): void {
    if (this.pollTimer !== null) {
      window.clearInterval(this.pollTimer);
      this.pollTimer = null;
    }
  }

  public async pollPartyAndPeers(): Promise<void> {
    const tasks: Array<Promise<void>> = [];

    tasks.push(
      (async () => {
        const res = await this.requestJson('/roblox/party/me', { cache: 'no-store' });
        if (res.ok && res.data) {
          const next = normalizePartyState(res.data);
          this.handlePartyUpdate(next);
        }
      })(),
    );

    if (this.inVoice && this.voiceRoomId) {
      tasks.push(
        (async () => {
          const res = await this.requestJson(
            `/v1/voice/peers?roomId=${encodeURIComponent(this.voiceRoomId)}`,
            { cache: 'no-store' },
          );
          if (res.ok && res.data) {
            if (typeof res.data.sfuConfigured === 'boolean') {
              this.sfuConfigured = res.data.sfuConfigured;
            }
            this.mergePeersFromResponse(res.data.peers);
            void this.subscribeNewPeers();
          }
        })(),
      );
    }

    await Promise.all(tasks);
    this.emit();
  }

  public async createParty(name?: string): Promise<PartyState | null> {
    this.clearError();
    const res = await this.requestJson('/roblox/party/create', {
      method: 'POST',
      body: JSON.stringify(name ? { name } : {}),
    });
    if (!res.ok || !res.data) {
      this.setError(
        res.error || 'party_create_failed',
        `Failed to create party (${res.error || res.status}).`,
        this.inVoice ? this.connectionStatus : 'error',
      );
      return null;
    }
    const party = normalizePartyState(res.data);
    this.handlePartyUpdate(party);
    this.startPartyPolling();
    this.emit();
    return party;
  }

  public async joinParty(partyIdOrCode: string): Promise<PartyState | null> {
    const clean = partyIdOrCode.trim();
    if (!clean) return null;
    this.clearError();
    const res = await this.requestJson(`/roblox/party/${encodeURIComponent(clean)}/join`, {
      method: 'POST',
      body: JSON.stringify({ code: clean }),
    });
    if (!res.ok || !res.data) {
      this.setError(
        res.error || 'party_join_failed',
        `Failed to join party "${clean}" (${res.error || res.status}).`,
        this.inVoice ? this.connectionStatus : 'error',
      );
      return null;
    }
    const party = normalizePartyState(res.data);
    this.handlePartyUpdate(party);
    this.startPartyPolling();
    this.emit();
    return party;
  }

  public async leaveParty(partyId?: string): Promise<boolean> {
    const targetId = (partyId || this.party?.partyId || '').trim();
    if (this.inVoice) {
      await this.leaveVoice();
    }
    if (!targetId) return false;
    const res = await this.requestJson(`/roblox/party/${encodeURIComponent(targetId)}/leave`, {
      method: 'POST',
      body: JSON.stringify({}),
    });
    if (res.ok) {
      this.party = null;
      this.lastLaunchKey = '';
      this.emit();
      return true;
    }
    this.setError(
      res.error || 'party_leave_failed',
      `Failed to leave party (${res.error || res.status}).`,
      this.connectionStatus,
    );
    return false;
  }

  public async inviteToParty(partyId: string, target: string): Promise<boolean> {
    const cleanId = partyId.trim();
    const cleanTarget = target.trim();
    if (!cleanId || !cleanTarget) return false;
    const numericId = /^\d+$/.test(cleanTarget) ? Number(cleanTarget) : 0;
    const body = numericId > 0 ? { userId: numericId } : { username: cleanTarget };
    const res = await this.requestJson(`/roblox/party/${encodeURIComponent(cleanId)}/invite`, {
      method: 'POST',
      body: JSON.stringify(body),
    });
    if (!res.ok) {
      this.setError(
        res.error || 'party_invite_failed',
        `Failed to invite "${cleanTarget}" (${res.error || res.status}).`,
        this.connectionStatus,
      );
      return false;
    }
    if (res.data) {
      const updated = normalizePartyState(res.data);
      if (updated) this.handlePartyUpdate(updated);
    }
    this.emit();
    return true;
  }

  public async launchPartyTogether(
    partyId: string,
    placeId: number,
    roomId?: string,
    gameName?: string,
  ): Promise<PartyLaunchResult | null> {
    const cleanId = partyId.trim();
    const cleanPlace = Number(placeId);
    if (!cleanId || !Number.isFinite(cleanPlace) || cleanPlace <= 0) return null;
    const targetRoomId = roomId?.trim() || `party-${cleanId}-${Date.now().toString(36)}`;
    const res = await this.requestJson(`/roblox/party/${encodeURIComponent(cleanId)}/launch`, {
      method: 'POST',
      body: JSON.stringify({
        placeId: cleanPlace,
        roomId: targetRoomId,
        gameName: gameName || undefined,
      }),
    });
    if (!res.ok) {
      this.setError(
        res.error || 'party_launch_failed',
        `Failed to launch game for party (${res.error || res.status}).`,
        this.connectionStatus,
      );
      return null;
    }
    const party = res.data ? normalizePartyState(res.data) : this.party;
    if (party) {
      this.party = party;
    }
    const launch: PartyLaunchState = party?.launch ?? {
      placeId: cleanPlace,
      roomId: targetRoomId,
      gameName,
    };
    this.lastLaunchKey = `${cleanId}:${launch.placeId}:${launch.roomId}:${launch.launchedAt ?? 0}`;
    this.emit();
    return { party, launch };
  }

  public async destroy(): Promise<void> {
    this.stopPartyPolling();
    await this.leaveVoice();
  }
}
