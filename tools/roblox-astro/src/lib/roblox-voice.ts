/**
 * Cloudflare Realtime SFU + TURN voice client for Roblox.
 * Uses real getUserMedia mic capture, RTCPeerConnection against /v1/voice/*
 * backend routes, optional WebAudio HRTF PannerNode spatialization (3D in-game)
 * or flat non-spatial playback (website voice calls), and /v1/voice/call/*
 * signaling helpers.
 */

export type VoiceMode = 'spatial' | 'flat';

export type VoiceCallStatus =
  | 'idle'
  | 'ringing'
  | 'active'
  | 'accepted'
  | 'declined'
  | 'ended'
  | 'missed'
  | string;

export interface VoiceCallRecord {
  callId: string;
  roomId: string;
  status: VoiceCallStatus;
  callerId: number;
  callerName: string;
  calleeId: number;
  calleeName: string;
  participants: number[];
  createdAt: number;
  updatedAt: number;
}

export interface StartVoiceCallInput {
  targetUserId: number;
  targetName?: string;
  roomId?: string;
  partyId?: string;
}

export interface VoiceCallActionResult {
  ok: boolean;
  call: VoiceCallRecord | null;
  calls: VoiceCallRecord[];
  error: string | null;
}

export interface VoicePeerState {
  peerId: string;
  userId?: number;
  displayName?: string;
  sessionId?: string;
  trackName?: string;
  mid?: string;
  muted: boolean;
  hasPos: boolean;
  x: number;
  y: number;
  z: number;
}

export interface VoicePosition {
  x: number;
  y: number;
  z: number;
  lookX?: number;
  lookY?: number;
  lookZ?: number;
}

export interface VoiceJoinOptions {
  roomId?: string;
  userId?: number;
  displayName?: string;
  muted?: boolean;
  withMic?: boolean;
  mode?: VoiceMode;
  spatial?: boolean;
}

export interface VoiceState {
  joined: boolean;
  muted: boolean;
  speaking: boolean;
  mode: VoiceMode;
  spatial: boolean;
  roomId: string;
  peerId: string;
  sessionId: string;
  provider: string;
  peerCount: number;
  peers: VoicePeerState[];
  hasMic: boolean;
  error: string | null;
}

export interface RobloxVoiceController {
  join(opts?: VoiceJoinOptions): Promise<VoiceState>;
  leave(): Promise<void>;
  setMuted(muted: boolean): Promise<boolean>;
  setMode(mode: VoiceMode): void;
  updatePosition(pos: VoicePosition): void;
  setPeerPosition(peerId: string, x: number, y: number, z: number): void;
  startCall(input: StartVoiceCallInput): Promise<VoiceCallActionResult>;
  acceptCall(callId: string): Promise<VoiceCallActionResult>;
  declineCall(callId: string): Promise<VoiceCallActionResult>;
  endCall(callId: string): Promise<VoiceCallActionResult>;
  getActiveCalls(): Promise<VoiceCallActionResult>;
  getState(): VoiceState;
}

export interface VoiceCallManagerState {
  phase: 'idle' | 'ringing_out' | 'ringing_in' | 'active';
  call: VoiceCallRecord | null;
  incomingCall: VoiceCallRecord | null;
  voice: VoiceState;
  peerLabel: string;
  error: string | null;
}

export interface VoiceCallManager {
  subscribe(listener: (state: VoiceCallManagerState) => void): () => void;
  getState(): VoiceCallManagerState;
  startPolling(): void;
  stopPolling(): void;
  refreshActive(): Promise<VoiceCallManagerState>;
  startCall(targetUserId: number, targetName?: string): Promise<VoiceCallManagerState>;
  acceptCall(callId?: string): Promise<VoiceCallManagerState>;
  declineCall(callId?: string): Promise<VoiceCallManagerState>;
  endCall(callId?: string): Promise<VoiceCallManagerState>;
  setMuted(muted: boolean): Promise<boolean>;
  toggleMuted(): Promise<boolean>;
}

interface RemoteTrackNode {
  key: string;
  peerId: string;
  mid?: string;
  stream: MediaStream;
  audio: HTMLAudioElement;
  source: MediaStreamAudioSourceNode | null;
  panner: PannerNode | null;
}

interface VoiceHudCallbacks {
  onStateChange?: (state: VoiceState) => void;
  audioSink?: HTMLElement | null;
  fetcher?: typeof fetch;
  mode?: VoiceMode;
  spatial?: boolean;
  registerGlobal?: boolean;
}

declare global {
  interface Window {
    __robloxVoice?: RobloxVoiceController;
    __robloxCallVoice?: RobloxVoiceController;
    __robloxCallManager?: VoiceCallManager;
  }
}

const DEFAULT_STUN: RTCIceServer[] = [{ urls: ['stun:stun.cloudflare.com:3478'] }];

function asRecord(val: unknown): Record<string, unknown> | null {
  return val && typeof val === 'object' ? (val as Record<string, unknown>) : null;
}

function readStr(obj: Record<string, unknown>, ...keys: string[]): string {
  for (const k of keys) {
    const v = obj[k];
    if (typeof v === 'string' && v.trim()) return v.trim();
    if (typeof v === 'number' && Number.isFinite(v)) return String(v);
  }
  return '';
}

function readNum(obj: Record<string, unknown>, fallback: number, ...keys: string[]): number {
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

export function normalizeVoiceCall(raw: unknown): VoiceCallRecord | null {
  const obj = asRecord(raw);
  if (!obj) return null;
  const callId = readStr(obj, 'callId', 'call_id', 'id');
  const roomId = readStr(obj, 'roomId', 'room_id', 'voiceRoomId', 'voice_room_id') || (callId ? `call:${callId}` : '');
  if (!callId && !roomId) return null;
  const callerId = readNum(obj, 0, 'callerId', 'caller_id', 'fromUserId', 'from_user_id');
  const calleeId = readNum(obj, 0, 'calleeId', 'callee_id', 'targetUserId', 'target_user_id', 'toUserId', 'to_user_id');
  const callerName = readStr(obj, 'callerName', 'caller_name', 'fromName') || (callerId ? `User #${callerId}` : 'Caller');
  const calleeName = readStr(obj, 'calleeName', 'callee_name', 'targetName', 'toName') || (calleeId ? `User #${calleeId}` : 'Friend');
  const rawStatus = readStr(obj, 'status', 'state') || 'ringing';
  const rawParticipants = Array.isArray(obj.participants) ? obj.participants : [];
  const participants: number[] = [];
  for (const p of rawParticipants) {
    if (typeof p === 'number' && Number.isFinite(p)) {
      participants.push(p);
    } else if (p && typeof p === 'object') {
      const uid = readNum(p as Record<string, unknown>, 0, 'userId', 'id');
      if (uid > 0) participants.push(uid);
    }
  }
  return {
    callId: callId || roomId.replace(/^call:/, ''),
    roomId,
    status: rawStatus.toLowerCase(),
    callerId,
    callerName,
    calleeId,
    calleeName,
    participants,
    createdAt: readNum(obj, 0, 'createdAt', 'created_at'),
    updatedAt: readNum(obj, 0, 'updatedAt', 'updated_at'),
  };
}

function parseVoiceCallResponse(data: unknown, httpOk: boolean, status: number): VoiceCallActionResult {
  const root = asRecord(data);
  const error = root && typeof root.error === 'string' && root.error ? root.error : httpOk ? null : `http_${status}`;
  const rawCall = root ? (root.call ?? (root.callId || root.id || root.roomId ? root : null)) : null;
  const call = normalizeVoiceCall(rawCall);
  const rawList = root
    ? (Array.isArray(root.calls)
        ? root.calls
        : Array.isArray(root.activeCalls)
          ? root.activeCalls
          : Array.isArray(root.data)
            ? root.data
            : [])
    : [];
  const calls: VoiceCallRecord[] = [];
  for (const item of rawList) {
    const parsed = normalizeVoiceCall(item);
    if (parsed) calls.push(parsed);
  }
  if (!calls.length && call) {
    calls.push(call);
  }
  const primary = call ?? calls[0] ?? null;
  const ok = httpOk && !(root && root.ok === false);
  return { ok, call: primary, calls, error: ok ? null : error || 'call_request_failed' };
}

async function callVoiceEndpoint(
  path: string,
  method: 'GET' | 'POST',
  body?: unknown,
  fetcher?: typeof fetch,
): Promise<VoiceCallActionResult> {
  const doFetch = fetcher ?? window.fetch.bind(window);
  try {
    const init: RequestInit = {
      method,
      credentials: 'include',
      cache: 'no-store',
      headers: method === 'POST' ? { 'Content-Type': 'application/json', Accept: 'application/json' } : { Accept: 'application/json' },
    };
    if (method === 'POST' && body !== undefined) {
      init.body = JSON.stringify(body);
    }
    const res = await doFetch(path, init);
    let data: unknown = null;
    try {
      data = await res.json();
    } catch {
      data = null;
    }
    return parseVoiceCallResponse(data, res.ok, res.status);
  } catch (err) {
    return {
      ok: false,
      call: null,
      calls: [],
      error: err instanceof Error ? err.message : 'network_error',
    };
  }
}

export const VoiceCallApi = {
  start(input: StartVoiceCallInput, fetcher?: typeof fetch): Promise<VoiceCallActionResult> {
    return callVoiceEndpoint(
      '/v1/voice/call/start',
      'POST',
      {
        targetUserId: input.targetUserId,
        calleeId: input.targetUserId,
        ...(input.targetName ? { targetName: input.targetName, calleeName: input.targetName } : {}),
        ...(input.roomId ? { roomId: input.roomId } : {}),
        ...(input.partyId ? { partyId: input.partyId } : {}),
      },
      fetcher,
    );
  },
  accept(callId: string, fetcher?: typeof fetch): Promise<VoiceCallActionResult> {
    return callVoiceEndpoint('/v1/voice/call/accept', 'POST', { callId }, fetcher);
  },
  decline(callId: string, fetcher?: typeof fetch): Promise<VoiceCallActionResult> {
    return callVoiceEndpoint('/v1/voice/call/decline', 'POST', { callId }, fetcher);
  },
  end(callId: string, fetcher?: typeof fetch): Promise<VoiceCallActionResult> {
    return callVoiceEndpoint('/v1/voice/call/end', 'POST', { callId }, fetcher);
  },
  active(fetcher?: typeof fetch): Promise<VoiceCallActionResult> {
    return callVoiceEndpoint('/v1/voice/call/active', 'GET', undefined, fetcher);
  },
};

function resolveVoiceMode(mode?: VoiceMode, spatial?: boolean, fallback: VoiceMode = 'spatial'): VoiceMode {
  if (mode === 'flat' || mode === 'spatial') return mode;
  if (typeof spatial === 'boolean') return spatial ? 'spatial' : 'flat';
  return fallback;
}

export function createRobloxVoiceClient(callbacks: VoiceHudCallbacks = {}): RobloxVoiceController {
  const doFetch = callbacks.fetcher ?? window.fetch.bind(window);
  const sinkEl = callbacks.audioSink ?? document.getElementById('rbx-vc-audio-sink');

  let mode: VoiceMode = resolveVoiceMode(callbacks.mode, callbacks.spatial, 'spatial');
  let roomId = 'default';
  const peerId = `p-${Math.random().toString(36).slice(2, 10)}-${Date.now().toString(36)}`;
  let userId = 0;
  let displayName = 'Player';
  let sessionId = '';
  let provider = 'stun-fallback';
  let muted = true;
  let speaking = false;
  let joined = false;
  let lastError: string | null = null;
  let publishedMid = '';
  let publishedTrackName = '';
  let iceServers: RTCIceServer[] = DEFAULT_STUN;

  let pc: RTCPeerConnection | null = null;
  let localStream: MediaStream | null = null;
  let audioCtx: AudioContext | null = null;
  let micAnalyser: AnalyserNode | null = null;
  let meterTimer: number | null = null;
  let pollTimer: number | null = null;
  let posTimer: number | null = null;

  let pendingPos: VoicePosition | null = null;
  let lastPosSentAt = 0;
  const peers = new Map<string, VoicePeerState>();
  const remoteNodes = new Map<string, RemoteTrackNode>();
  const subscribedKeys = new Set<string>();

  const snapshot = (): VoiceState => ({
    joined,
    muted,
    speaking,
    mode,
    spatial: mode === 'spatial',
    roomId,
    peerId,
    sessionId,
    provider,
    peerCount: peers.size,
    peers: Array.from(peers.values()),
    hasMic: localStream !== null,
    error: lastError,
  });

  const emit = (): void => {
    callbacks.onStateChange?.(snapshot());
  };

  const ensureAudioContext = (): AudioContext | null => {
    if (audioCtx) {
      if (audioCtx.state === 'suspended') {
        void audioCtx.resume().catch(() => {});
      }
      return audioCtx;
    }
    const Ctx = window.AudioContext || (window as unknown as { webkitAudioContext?: typeof AudioContext }).webkitAudioContext;
    if (!Ctx) return null;
    audioCtx = new Ctx({ latencyHint: 'interactive' });
    return audioCtx;
  };

  const applyListenerPosition = (pos: VoicePosition): void => {
    const ctx = audioCtx;
    if (!ctx) return;
    const t = ctx.currentTime;
    const l = ctx.listener;
    if (l.positionX) {
      l.positionX.setTargetAtTime(pos.x, t, 0.015);
      l.positionY.setTargetAtTime(pos.y, t, 0.015);
      l.positionZ.setTargetAtTime(pos.z, t, 0.015);
    } else if (typeof (l as unknown as { setPosition?: (x: number, y: number, z: number) => void }).setPosition === 'function') {
      (l as unknown as { setPosition: (x: number, y: number, z: number) => void }).setPosition(pos.x, pos.y, pos.z);
    }
    if (typeof pos.lookX === 'number' && typeof pos.lookY === 'number' && typeof pos.lookZ === 'number') {
      if (l.forwardX) {
        l.forwardX.setTargetAtTime(pos.lookX, t, 0.015);
        l.forwardY.setTargetAtTime(pos.lookY, t, 0.015);
        l.forwardZ.setTargetAtTime(pos.lookZ, t, 0.015);
        l.upX.setTargetAtTime(0, t, 0.015);
        l.upY.setTargetAtTime(1, t, 0.015);
        l.upZ.setTargetAtTime(0, t, 0.015);
      } else if (typeof (l as unknown as { setOrientation?: (...n: number[]) => void }).setOrientation === 'function') {
        (l as unknown as { setOrientation: (...n: number[]) => void }).setOrientation(pos.lookX, pos.lookY, pos.lookZ, 0, 1, 0);
      }
    }
  };

  const applyPeerPanner = (peer: VoicePeerState): void => {
    for (const node of remoteNodes.values()) {
      if (node.peerId !== peer.peerId) continue;
      if (mode === 'flat') {
        node.audio.muted = peer.muted;
        continue;
      }
      const ctx = audioCtx;
      if (!ctx || !peer.hasPos || !node.panner) continue;
      const t = ctx.currentTime;
      const p = node.panner;
      if (p.positionX) {
        p.positionX.setTargetAtTime(peer.x, t, 0.015);
        p.positionY.setTargetAtTime(peer.y, t, 0.015);
        p.positionZ.setTargetAtTime(peer.z, t, 0.015);
      } else if (typeof (p as unknown as { setPosition?: (x: number, y: number, z: number) => void }).setPosition === 'function') {
        (p as unknown as { setPosition: (x: number, y: number, z: number) => void }).setPosition(peer.x, peer.y, peer.z);
      }
      node.audio.muted = peer.muted;
    }
  };

  const startSpeakingMeter = (): void => {
    if (!localStream || meterTimer !== null) return;
    const ctx = ensureAudioContext();
    if (!ctx) return;
    try {
      const src = ctx.createMediaStreamSource(localStream);
      micAnalyser = ctx.createAnalyser();
      micAnalyser.fftSize = 256;
      src.connect(micAnalyser);
      const buf = new Uint8Array(micAnalyser.frequencyBinCount);
      meterTimer = window.setInterval(() => {
        if (muted || !micAnalyser) {
          if (speaking) {
            speaking = false;
            emit();
          }
          return;
        }
        micAnalyser.getByteTimeDomainData(buf);
        let sum = 0;
        for (let i = 0; i < buf.length; i++) {
          const d = (buf[i] - 128) / 128;
          sum += d * d;
        }
        const nowSpeaking = Math.sqrt(sum / buf.length) > 0.03;
        if (nowSpeaking !== speaking) {
          speaking = nowSpeaking;
          emit();
        }
      }, 120);
    } catch {
      // Speaking indicator is optional when AudioContext is blocked.
    }
  };

  const postJson = async (path: string, body: unknown): Promise<Response | null> => {
    try {
      return await doFetch(path, {
        method: 'POST',
        credentials: 'include',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(body),
      });
    } catch {
      return null;
    }
  };

  const loadIceServers = async (): Promise<void> => {
    try {
      const res = await doFetch('/v1/voice/ice', { cache: 'no-store', credentials: 'include' });
      if (!res.ok) return;
      const data = await res.json();
      if (Array.isArray(data.iceServers) && data.iceServers.length > 0) {
        iceServers = data.iceServers as RTCIceServer[];
      }
      if (typeof data.provider === 'string' && data.provider) {
        provider = data.provider;
      }
    } catch {
      iceServers = DEFAULT_STUN;
    }
  };

  const configureNodeAudioGraph = (node: RemoteTrackNode): void => {
    try {
      node.source?.disconnect();
      node.panner?.disconnect();
    } catch {
      // Ignore disconnect errors during mode switch.
    }
    node.source = null;
    node.panner = null;

    if (mode === 'flat') {
      const peer = peers.get(node.peerId);
      node.audio.muted = peer ? peer.muted : false;
      node.audio.volume = 1;
      void node.audio.play().catch(() => {});
      return;
    }

    const ctx = ensureAudioContext();
    if (ctx) {
      try {
        const source = ctx.createMediaStreamSource(node.stream);
        const panner = ctx.createPanner();
        // Real Roblox 80-stud spatial proximity voice (single attenuation owner: PannerNode).
        panner.panningModel = 'HRTF';
        panner.distanceModel = 'inverse';
        panner.refDistance = 7;
        panner.maxDistance = 80;
        panner.rolloffFactor = 1.4;
        source.connect(panner);
        panner.connect(ctx.destination);
        node.source = source;
        node.panner = panner;
        node.audio.muted = true;
      } catch {
        node.audio.muted = false;
      }
    } else {
      node.audio.muted = false;
    }
  };

  const attachRemoteTrack = (track: MediaStreamTrack, stream: MediaStream, mid: string): void => {
    let matchedPeerId = mid;
    for (const p of peers.values()) {
      if (p.mid && p.mid === mid) {
        matchedPeerId = p.peerId;
        break;
      }
    }
    const key = `${mid}:${track.id}`;
    if (remoteNodes.has(key)) return;

    const audio = document.createElement('audio');
    audio.autoplay = true;
    (audio as HTMLAudioElement & { playsInline?: boolean }).playsInline = true;
    audio.srcObject = stream;
    (sinkEl ?? document.body)?.appendChild(audio);

    const node: RemoteTrackNode = { key, peerId: matchedPeerId, mid, stream, audio, source: null, panner: null };
    configureNodeAudioGraph(node);
    remoteNodes.set(key, node);
    const peer = peers.get(matchedPeerId);
    if (peer) applyPeerPanner(peer);
  };

  const ensurePeerConnection = (): RTCPeerConnection => {
    if (pc) return pc;
    pc = new RTCPeerConnection({ iceServers, bundlePolicy: 'max-bundle' });
    pc.ontrack = (ev) => {
      const stream = ev.streams && ev.streams[0] ? ev.streams[0] : new MediaStream([ev.track]);
      const mid = ev.transceiver?.mid ?? ev.track.id;
      attachRemoteTrack(ev.track, stream, mid);
    };
    return pc;
  };

  const ensureMic = async (): Promise<boolean> => {
    if (localStream) return true;
    try {
      localStream = await navigator.mediaDevices.getUserMedia({ audio: true });
      for (const t of localStream.getAudioTracks()) t.enabled = !muted;
      startSpeakingMeter();
      return true;
    } catch {
      lastError = 'mic_unavailable';
      emit();
      return false;
    }
  };

  const publishMicTrack = async (): Promise<void> => {
    if (!joined || !sessionId || !localStream || publishedTrackName) return;
    const track = localStream.getAudioTracks()[0];
    if (!track) return;
    const conn = ensurePeerConnection();
    const transceiver = conn.addTransceiver(track, { direction: 'sendonly', streams: [localStream] });
    const offer = await conn.createOffer();
    await conn.setLocalDescription(offer);
    const mid = transceiver.mid ?? '0';
    const trackName = `mic-${peerId}`;
    const res = await postJson('/v1/voice/publish', {
      roomId,
      peerId,
      sessionId,
      mid,
      trackName,
      sessionDescription: { type: offer.type, sdp: offer.sdp },
    });
    if (!res || !res.ok) return;
    const data = await res.json();
    publishedMid = mid;
    publishedTrackName = trackName;
    if (data.sessionDescription && data.sessionDescription.sdp) {
      await conn.setRemoteDescription(data.sessionDescription).catch(() => {});
    }
  };

  const subscribeNewPeers = async (): Promise<void> => {
    if (!joined || !sessionId) return;
    const sources: { sessionId: string; trackName: string }[] = [];
    for (const p of peers.values()) {
      if (p.peerId === peerId || !p.sessionId || !p.trackName) continue;
      const key = `${p.sessionId}:${p.trackName}`;
      if (subscribedKeys.has(key)) continue;
      subscribedKeys.add(key);
      sources.push({ sessionId: p.sessionId, trackName: p.trackName });
    }
    if (sources.length === 0) return;

    const res = await postJson('/v1/voice/subscribe', {
      roomId,
      peerId,
      sessionId,
      sources,
    });
    if (!res || !res.ok) return;
    const data = await res.json();
    if (data.requiresImmediateRenegotiation && data.sessionDescription && data.sessionDescription.sdp) {
      const conn = ensurePeerConnection();
      await conn.setRemoteDescription(data.sessionDescription);
      const answer = await conn.createAnswer();
      await conn.setLocalDescription(answer);
      await postJson('/v1/voice/answer', {
        sessionId,
        sessionDescription: { type: answer.type, sdp: answer.sdp },
      });
    }
  };

  const pollPeers = async (): Promise<void> => {
    if (!joined) return;
    try {
      const qs = new URLSearchParams({ roomId });
      if (userId > 0) qs.set('userId', String(userId));
      const res = await doFetch(`/v1/voice/peers?${qs.toString()}`, { cache: 'no-store', credentials: 'include' });
      if (!res.ok) return;
      const data = await res.json();
      if (Array.isArray(data.peers)) {
        const seen = new Set<string>();
        for (const raw of data.peers as VoicePeerState[]) {
          if (!raw || !raw.peerId) continue;
          seen.add(raw.peerId);
          peers.set(raw.peerId, raw);
          applyPeerPanner(raw);
        }
        for (const existing of Array.from(peers.keys())) {
          if (!seen.has(existing)) peers.delete(existing);
        }
        emit();
        void subscribeNewPeers();
      }
    } catch {
      // Transient poll failures keep the current session intact.
    }
  };

  const flushPosition = (): void => {
    if (!joined || mode === 'flat' || !pendingPos) return;
    const now = Date.now();
    if (now - lastPosSentAt < 250) return;
    lastPosSentAt = now;
    const pos = pendingPos;
    pendingPos = null;
    void postJson('/v1/voice/position', {
      roomId,
      peerId,
      x: pos.x,
      y: pos.y,
      z: pos.z,
      muted,
    });
  };

  const controller: RobloxVoiceController = {
    async join(opts: VoiceJoinOptions = {}): Promise<VoiceState> {
      const nextMode = resolveVoiceMode(opts.mode, opts.spatial, mode);
      if (nextMode !== mode) {
        mode = nextMode;
        for (const node of remoteNodes.values()) {
          configureNodeAudioGraph(node);
        }
      }
      if (opts.roomId) roomId = opts.roomId.replace(/[^A-Za-z0-9_:.-]/g, '_').slice(0, 60) || 'default';
      if (typeof opts.userId === 'number') userId = opts.userId;
      if (opts.displayName) displayName = opts.displayName;
      if (typeof opts.muted === 'boolean') muted = opts.muted;

      if (joined) {
        if (opts.withMic) {
          await ensureMic();
          await publishMicTrack().catch(() => {});
        }
        return snapshot();
      }

      lastError = null;
      await loadIceServers();
      if (opts.withMic) {
        await ensureMic();
      }
      const res = await postJson('/v1/voice/join', {
        roomId,
        peerId,
        userId,
        displayName,
        muted,
        mode,
        spatial: mode === 'spatial',
      });
      if (!res || !res.ok) {
        lastError = 'join_failed';
        emit();
        return snapshot();
      }
      const data = await res.json();
      joined = true;
      sessionId = typeof data.sessionId === 'string' ? data.sessionId : '';
      if (typeof data.provider === 'string' && data.provider) provider = data.provider;
      peers.clear();
      if (Array.isArray(data.peers)) {
        for (const p of data.peers as VoicePeerState[]) {
          if (p && p.peerId) peers.set(p.peerId, p);
        }
      }
      emit();

      if (localStream && sessionId) {
        await publishMicTrack().catch(() => {});
      }
      if (pollTimer === null) {
        pollTimer = window.setInterval(() => void pollPeers(), 1200);
      }
      if (mode === 'spatial' && posTimer === null) {
        posTimer = window.setInterval(flushPosition, 250);
      }
      void subscribeNewPeers();
      return snapshot();
    },

    async leave(): Promise<void> {
      if (pollTimer !== null) {
        window.clearInterval(pollTimer);
        pollTimer = null;
      }
      if (posTimer !== null) {
        window.clearInterval(posTimer);
        posTimer = null;
      }
      if (meterTimer !== null) {
        window.clearInterval(meterTimer);
        meterTimer = null;
      }
      for (const node of remoteNodes.values()) {
        try {
          node.source?.disconnect();
          node.panner?.disconnect();
          node.audio.remove();
        } catch {
          // Ignore teardown errors on already-detached elements.
        }
      }
      remoteNodes.clear();
      subscribedKeys.clear();
      if (pc) {
        try {
          pc.close();
        } catch {
          // Ignore close errors.
        }
        pc = null;
      }
      if (localStream) {
        for (const t of localStream.getTracks()) t.stop();
        localStream = null;
      }
      if (audioCtx) {
        try {
          await audioCtx.close();
        } catch {
          // Ignore AudioContext close errors.
        }
        audioCtx = null;
      }
      micAnalyser = null;
      if (joined) {
        joined = false;
        const mids = publishedMid ? [publishedMid] : [];
        const payload = JSON.stringify({ roomId, peerId, sessionId, mids });
        try {
          navigator.sendBeacon('/v1/voice/close', new Blob([payload], { type: 'application/json' }));
        } catch {
          void postJson('/v1/voice/close', { roomId, peerId, sessionId, mids });
        }
      }
      sessionId = '';
      publishedMid = '';
      publishedTrackName = '';
      speaking = false;
      peers.clear();
      emit();
    },

    async setMuted(nextMuted: boolean): Promise<boolean> {
      muted = Boolean(nextMuted);
      if (!muted && !localStream) {
        const ok = await ensureMic();
        if (!ok) {
          muted = true;
          emit();
          return muted;
        }
      }
      if (localStream) {
        for (const t of localStream.getAudioTracks()) t.enabled = !muted;
      }
      if (!muted && !joined) {
        await controller.join({ roomId, userId, displayName, muted, withMic: true });
      } else if (joined && sessionId && localStream && !publishedTrackName) {
        await publishMicTrack().catch(() => {});
      }
      if (joined) {
        void postJson('/v1/voice/position', { roomId, peerId, muted });
      }
      if (muted) speaking = false;
      emit();
      return muted;
    },

    setMode(nextMode: VoiceMode): void {
      if (nextMode !== 'spatial' && nextMode !== 'flat') return;
      if (mode === nextMode) return;
      mode = nextMode;
      if (mode === 'flat' && posTimer !== null) {
        window.clearInterval(posTimer);
        posTimer = null;
      } else if (mode === 'spatial' && joined && posTimer === null) {
        posTimer = window.setInterval(flushPosition, 250);
      }
      for (const node of remoteNodes.values()) {
        configureNodeAudioGraph(node);
        const peer = peers.get(node.peerId);
        if (peer) applyPeerPanner(peer);
      }
      emit();
    },

    updatePosition(pos: VoicePosition): void {
      if (mode === 'flat') return;
      if (!pos || !Number.isFinite(pos.x) || !Number.isFinite(pos.y) || !Number.isFinite(pos.z)) return;
      applyListenerPosition(pos);
      pendingPos = pos;
      flushPosition();
    },

    setPeerPosition(targetPeerId: string, x: number, y: number, z: number): void {
      if (!targetPeerId || !Number.isFinite(x) || !Number.isFinite(y) || !Number.isFinite(z)) return;
      const existing = peers.get(targetPeerId);
      if (existing) {
        existing.hasPos = true;
        existing.x = x;
        existing.y = y;
        existing.z = z;
        applyPeerPanner(existing);
      } else {
        const tempPeer: VoicePeerState = {
          peerId: targetPeerId,
          muted: false,
          hasPos: true,
          x,
          y,
          z,
        };
        peers.set(targetPeerId, tempPeer);
        applyPeerPanner(tempPeer);
      }
    },

    startCall(input: StartVoiceCallInput): Promise<VoiceCallActionResult> {
      return VoiceCallApi.start(input, doFetch);
    },

    acceptCall(callId: string): Promise<VoiceCallActionResult> {
      return VoiceCallApi.accept(callId, doFetch);
    },

    declineCall(callId: string): Promise<VoiceCallActionResult> {
      return VoiceCallApi.decline(callId, doFetch);
    },

    endCall(callId: string): Promise<VoiceCallActionResult> {
      return VoiceCallApi.end(callId, doFetch);
    },

    getActiveCalls(): Promise<VoiceCallActionResult> {
      return VoiceCallApi.active(doFetch);
    },

    getState(): VoiceState {
      return snapshot();
    },
  };

  if (callbacks.registerGlobal !== false) {
    window.__robloxVoice = controller;
  }
  return controller;
}

function getCurrentSessionIdentity(): { userId: number; displayName: string } {
  const w = window as unknown as {
    __RBX_SESSION__?: { userId?: string | number; accountId?: number; displayName?: string; username?: string } | null;
    __RBX_SSR_SESSION__?: { userId?: string | number; accountId?: number; displayName?: string; username?: string } | null;
  };
  const sess = w.__RBX_SESSION__ || w.__RBX_SSR_SESSION__ || null;
  const uid = Number(sess?.accountId ?? sess?.userId ?? 0);
  const name = sess?.displayName || sess?.username || 'Player';
  return { userId: Number.isFinite(uid) && uid > 0 ? uid : 0, displayName: name };
}

function ensureCallAudioSink(): HTMLElement {
  let sink = document.getElementById('rbx-call-audio-sink');
  if (!sink) {
    sink = document.createElement('div');
    sink.id = 'rbx-call-audio-sink';
    sink.hidden = true;
    sink.setAttribute('aria-hidden', 'true');
    document.body.appendChild(sink);
  }
  return sink;
}

export function getVoiceCallManager(): VoiceCallManager {
  if (window.__robloxCallManager) return window.__robloxCallManager;

  const listeners = new Set<(state: VoiceCallManagerState) => void>();
  let currentCall: VoiceCallRecord | null = null;
  let incomingCall: VoiceCallRecord | null = null;
  let peerLabel = '';
  let callError: string | null = null;
  let activePollTimer: number | null = null;

  const voice = createRobloxVoiceClient({
    mode: 'flat',
    audioSink: ensureCallAudioSink(),
    registerGlobal: false,
    onStateChange: () => {
      notify();
    },
  });
  window.__robloxCallVoice = voice;

  const computePhase = (): VoiceCallManagerState['phase'] => {
    const v = voice.getState();
    if (v.joined) return 'active';
    if (currentCall) {
      const st = currentCall.status;
      if (st === 'active' || st === 'accepted') return 'active';
      if (st === 'ringing') {
        const me = getCurrentSessionIdentity();
        if (me.userId > 0 && currentCall.callerId === me.userId) return 'ringing_out';
        return 'ringing_in';
      }
    }
    if (incomingCall && incomingCall.status === 'ringing') return 'ringing_in';
    return 'idle';
  };

  const resolvePeerLabel = (call: VoiceCallRecord | null): string => {
    if (!call) return peerLabel || 'Voice Call';
    const me = getCurrentSessionIdentity();
    if (me.userId > 0 && call.callerId === me.userId) {
      return call.calleeName || peerLabel || (call.calleeId ? `User #${call.calleeId}` : 'Friend');
    }
    if (me.userId > 0 && call.calleeId === me.userId) {
      return call.callerName || peerLabel || (call.callerId ? `User #${call.callerId}` : 'Friend');
    }
    return peerLabel || call.calleeName || call.callerName || 'Voice Call';
  };

  const buildState = (): VoiceCallManagerState => {
    const activeRef = currentCall ?? incomingCall;
    return {
      phase: computePhase(),
      call: currentCall,
      incomingCall,
      voice: voice.getState(),
      peerLabel: resolvePeerLabel(activeRef),
      error: callError || voice.getState().error,
    };
  };

  const notify = (): void => {
    const state = buildState();
    for (const fn of listeners) {
      try {
        fn(state);
      } catch {
        // Ignore subscriber UI errors.
      }
    }
  };

  const joinCallAudio = async (call: VoiceCallRecord): Promise<void> => {
    const me = getCurrentSessionIdentity();
    const targetRoom = call.roomId || `call:${call.callId}`;
    await voice.join({
      roomId: targetRoom,
      userId: me.userId,
      displayName: me.displayName,
      muted: false,
      withMic: true,
      mode: 'flat',
    });
  };

  const manager: VoiceCallManager = {
    subscribe(listener) {
      listeners.add(listener);
      listener(buildState());
      return () => {
        listeners.delete(listener);
      };
    },

    getState() {
      return buildState();
    },

    startPolling() {
      if (activePollTimer !== null) return;
      activePollTimer = window.setInterval(() => {
        if (document.documentElement.dataset.auth !== 'authed') return;
        void manager.refreshActive();
      }, 3000);
      if (document.documentElement.dataset.auth === 'authed') {
        void manager.refreshActive();
      }
    },

    stopPolling() {
      if (activePollTimer !== null) {
        window.clearInterval(activePollTimer);
        activePollTimer = null;
      }
    },

    async refreshActive(): Promise<VoiceCallManagerState> {
      if (document.documentElement.dataset.auth !== 'authed') return buildState();
      const res = await voice.getActiveCalls();
      if (!res.ok) return buildState();
      const me = getCurrentSessionIdentity();
      const liveCalls = res.calls.filter(
        (c) => c.status === 'ringing' || c.status === 'active' || c.status === 'accepted',
      );
      if (liveCalls.length === 0) {
        incomingCall = null;
        if (currentCall) {
          currentCall = null;
          if (voice.getState().joined) {
            await voice.leave();
          }
          notify();
        }
        return buildState();
      }

      const activeOne = liveCalls.find((c) => c.status === 'active' || c.status === 'accepted') ?? null;
      const ringingIn =
        liveCalls.find((c) => c.status === 'ringing' && (me.userId === 0 || c.callerId !== me.userId)) ?? null;
      const ringingOut =
        liveCalls.find((c) => c.status === 'ringing' && me.userId > 0 && c.callerId === me.userId) ?? null;

      if (activeOne) {
        currentCall = activeOne;
        incomingCall = null;
        if (!voice.getState().joined || voice.getState().roomId !== activeOne.roomId) {
          await joinCallAudio(activeOne);
        }
      } else if (ringingOut) {
        currentCall = ringingOut;
        incomingCall = ringingIn;
      } else if (ringingIn) {
        incomingCall = ringingIn;
        if (currentCall && currentCall.callId !== ringingIn.callId) {
          currentCall = null;
        }
      }
      notify();
      return buildState();
    },

    async startCall(targetUserId: number, targetName?: string): Promise<VoiceCallManagerState> {
      callError = null;
      peerLabel = targetName || (targetUserId > 0 ? `User #${targetUserId}` : 'Friend');
      const res = await voice.startCall({ targetUserId, targetName });
      if (!res.ok || !res.call) {
        callError = res.error || 'call_start_failed';
        notify();
        return buildState();
      }
      currentCall = res.call;
      incomingCall = null;
      notify();
      await joinCallAudio(res.call);
      notify();
      return buildState();
    },

    async acceptCall(callId?: string): Promise<VoiceCallManagerState> {
      callError = null;
      const targetId = callId || incomingCall?.callId || currentCall?.callId || '';
      if (!targetId) return buildState();
      const res = await voice.acceptCall(targetId);
      if (!res.ok) {
        callError = res.error || 'call_accept_failed';
        notify();
        return buildState();
      }
      const accepted = res.call ?? incomingCall ?? currentCall;
      if (accepted) {
        currentCall = { ...accepted, status: 'active' };
        incomingCall = null;
        notify();
        await joinCallAudio(currentCall);
      }
      notify();
      return buildState();
    },

    async declineCall(callId?: string): Promise<VoiceCallManagerState> {
      callError = null;
      const targetId = callId || incomingCall?.callId || currentCall?.callId || '';
      if (targetId) {
        await voice.declineCall(targetId);
      }
      if (incomingCall && incomingCall.callId === targetId) incomingCall = null;
      if (currentCall && currentCall.callId === targetId) currentCall = null;
      if (voice.getState().joined && !currentCall) {
        await voice.leave();
      }
      notify();
      return buildState();
    },

    async endCall(callId?: string): Promise<VoiceCallManagerState> {
      callError = null;
      const targetId = callId || currentCall?.callId || incomingCall?.callId || '';
      if (targetId) {
        await voice.endCall(targetId);
      }
      currentCall = null;
      incomingCall = null;
      peerLabel = '';
      if (voice.getState().joined) {
        await voice.leave();
      }
      notify();
      return buildState();
    },

    async setMuted(nextMuted: boolean): Promise<boolean> {
      const m = await voice.setMuted(nextMuted);
      notify();
      return m;
    },

    async toggleMuted(): Promise<boolean> {
      const m = await voice.setMuted(!voice.getState().muted);
      notify();
      return m;
    },
  };

  window.addEventListener('beforeunload', () => {
    if (voice.getState().joined) {
      void voice.leave();
    }
  });

  window.__robloxCallManager = manager;
  return manager;
}
