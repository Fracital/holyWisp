/**
 * Cloudflare Realtime SFU + TURN spatial voice chat client for Roblox.
 * Uses real getUserMedia mic capture, RTCPeerConnection against /v1/voice/*
 * backend routes, and WebAudio HRTF PannerNode spatialization per remote peer.
 */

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
}

export interface VoiceState {
  joined: boolean;
  muted: boolean;
  speaking: boolean;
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
  updatePosition(pos: VoicePosition): void;
  setPeerPosition(peerId: string, x: number, y: number, z: number): void;
  getState(): VoiceState;
}

interface RemoteTrackNode {
  key: string;
  peerId: string;
  mid?: string;
  audio: HTMLAudioElement;
  source: MediaStreamAudioSourceNode | null;
  panner: PannerNode | null;
}

interface VoiceHudCallbacks {
  onStateChange?: (state: VoiceState) => void;
  audioSink?: HTMLElement | null;
  fetcher?: typeof fetch;
}

declare global {
  interface Window {
    __robloxVoice?: RobloxVoiceController;
  }
}

const DEFAULT_STUN: RTCIceServer[] = [{ urls: ['stun:stun.cloudflare.com:3478'] }];

export function createRobloxVoiceClient(callbacks: VoiceHudCallbacks = {}): RobloxVoiceController {
  const doFetch = callbacks.fetcher ?? window.fetch.bind(window);
  const sinkEl = callbacks.audioSink ?? document.getElementById('rbx-vc-audio-sink');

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
    const ctx = audioCtx;
    if (!ctx || !peer.hasPos) return;
    const t = ctx.currentTime;
    for (const node of remoteNodes.values()) {
      if (node.peerId !== peer.peerId || !node.panner) continue;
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
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(body),
      });
    } catch {
      return null;
    }
  };

  const loadIceServers = async (): Promise<void> => {
    try {
      const res = await doFetch('/v1/voice/ice', { cache: 'no-store' });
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
    sinkEl?.appendChild(audio);

    let source: MediaStreamAudioSourceNode | null = null;
    let panner: PannerNode | null = null;
    const ctx = ensureAudioContext();
    if (ctx) {
      try {
        source = ctx.createMediaStreamSource(stream);
        panner = ctx.createPanner();
        // Real Roblox 80-stud spatial proximity voice (single attenuation owner: PannerNode).
        panner.panningModel = 'HRTF';
        panner.distanceModel = 'inverse';
        panner.refDistance = 7;
        panner.maxDistance = 80;
        panner.rolloffFactor = 1.4;
        source.connect(panner);
        panner.connect(ctx.destination);
        audio.muted = true;
      } catch {
        audio.muted = false;
      }
    }

    remoteNodes.set(key, { key, peerId: matchedPeerId, mid, audio, source, panner });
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
      const res = await doFetch(`/v1/voice/peers?roomId=${encodeURIComponent(roomId)}`, { cache: 'no-store' });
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
    if (!joined || !pendingPos) return;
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
      if (opts.roomId) roomId = opts.roomId.replace(/[^A-Za-z0-9_.-]/g, '_').slice(0, 60) || 'default';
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
      if (posTimer === null) {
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

    updatePosition(pos: VoicePosition): void {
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

    getState(): VoiceState {
      return snapshot();
    },
  };

  window.__robloxVoice = controller;
  return controller;
}
