// Pure TypeScript Wisp v1/v2 client engine with automatic WebTransport -> WebSocket
// fallback, Epoxy-compatible WispPipe function-transport carrier hook, and full
// holyWisp v2 extensions (0x01 UDP, 0x05 stream-confirm, 0xE2 stream credit,
// 0xE4 upload credit, 0xE5 transparent HTTP/S).
//
// Zero runtime dependencies, zero WASM, zero SharedArrayBuffer/COOP/COEP required:
// works across iOS/macOS Safari, Chrome, Firefox, Android, older WebViews, Workers,
// Service Workers, and Node 20+.

export const WISP_CONNECT = 0x01;
export const WISP_DATA = 0x02;
export const WISP_CONTINUE = 0x03;
export const WISP_CLOSE = 0x04;
export const WISP_INFO = 0x05;
export const WISP_CREDIT = 0xe2;

export const STREAM_TCP = 0x01;
export const STREAM_UDP = 0x02;
export const STREAM_HTTP = 0x04;

export const CLOSE_UNKNOWN = 0x01;
export const CLOSE_VOLUNTARY = 0x02;
export const CLOSE_NET_ERR = 0x03;
export const CLOSE_BAD_VERSION = 0x04;
export const CLOSE_BLOCKED = 0x48;

export const EXT_UDP = 0x01;
export const EXT_PASSWORD = 0x02;
export const EXT_MOTD = 0x04;
export const EXT_STREAM_CONFIRM = 0x05;
export const EXT_LANES = 0xe1;
export const EXT_STREAM_CREDIT = 0xe2;
export const EXT_STREAM_LIMIT = 0xe3;
export const EXT_UPLOAD_CREDIT = 0xe4;
export const EXT_TRANSPARENT_HTTP = 0xe5;

const DEFAULT_CREDIT_WINDOW = 2 * 1024 * 1024;
const CREDIT_REFILL_THRESHOLD = 512 * 1024;
const DEFAULT_HANDSHAKE_TIMEOUT_MS = 10000;
const DEFAULT_WT_TIMEOUT_MS = 3000;

const textEncoder = new TextEncoder();

/** Matches Epoxy's function-transport result (`powerMouse` `wispSplit.ts` `WispPipe`). */
export interface WispPipe {
	read: ReadableStream<ArrayBuffer | Uint8Array>;
	write: WritableStream<Uint8Array>;
	more?: () => Promise<unknown>;
}

export type WispCarrierFactory = () => WispPipe | Promise<WispPipe>;

export interface WispWebTransportConfig {
	url?: string;
	timeoutMs?: number;
	serverCertificateHashes?: Array<{ algorithm: string; value: ArrayBuffer | Uint8Array }>;
}

export interface WispClientOptions {
	/** Wisp relay URL (`ws://`, `wss://`, `https://`) or Epoxy-style function-transport carrier. */
	wisp: string | WispCarrierFactory;
	/** Negotiate Wisp v2 (default true). */
	wispV2?: boolean;
	/** Attempt WebTransport (HTTP/3 QUIC) first with automatic fallback to WebSocket. */
	webTransport?: boolean | WispWebTransportConfig;
	/** Request 0xE5 transparent HTTP/S extension in v2 INFO (default true). */
	transparentHttp?: boolean;
	/** Request 0xE2 per-stream credit window in bytes (default 512 KiB; 0 disables). */
	streamCreditWindow?: number;
	/** Handshake timeout in ms (default 10000). */
	handshakeTimeoutMs?: number;
}

export interface WispCapabilities {
	v2: boolean;
	udp: boolean;
	streamConfirm: boolean;
	streamCredit: boolean;
	uploadCredit: boolean;
	uploadCreditWindow: number;
	transparentHttp: boolean;
	carrier: 'webtransport' | 'websocket' | 'pipe';
}

export interface WispStreamHandlers {
	onData: (chunk: Uint8Array) => void;
	onClose: (reason: number) => void;
	onOpen?: (() => void) | undefined;
}

interface ActiveStream {
	id: number;
	type: number;
	handlers: WispStreamHandlers;
	creditRemaining: number; // packets (v1/v2) or bytes (0xE4 upload credit)
	rxDelivered: number;
	rxLimit: number;
	pendingWrites: Array<{ data: Uint8Array; resolve: () => void; reject: (err: Error) => void }>;
	closed: boolean;
}

function readU32LE(buf: Uint8Array, off: number): number {
	return (
		((buf[off] ?? 0) |
			((buf[off + 1] ?? 0) << 8) |
			((buf[off + 2] ?? 0) << 16) |
			((buf[off + 3] ?? 0) << 24)) >>>
		0
	);
}

function writeU32LE(buf: Uint8Array, off: number, val: number): void {
	buf[off] = val & 0xff;
	buf[off + 1] = (val >>> 8) & 0xff;
	buf[off + 2] = (val >>> 16) & 0xff;
	buf[off + 3] = (val >>> 24) & 0xff;
}

function writeU64LE(buf: Uint8Array, off: number, val: number): void {
	const lo = val >>> 0;
	const hi = Math.floor(val / 0x100000000) >>> 0;
	writeU32LE(buf, off, lo);
	writeU32LE(buf, off + 4, hi);
}

function makeSubprotocolToken(): string {
	const c = (globalThis as { crypto?: { randomUUID?: () => string } }).crypto;
	if (c && typeof c.randomUUID === 'function') return c.randomUUID();
	return 'wisp-' + Math.random().toString(16).slice(2) + '-' + Date.now().toString(16);
}

function toWebSocketUrl(raw: string): string {
	if (raw.startsWith('https://')) return 'wss://' + raw.slice(8);
	if (raw.startsWith('http://')) return 'ws://' + raw.slice(7);
	return raw;
}

function toWebTransportUrl(raw: string): string {
	if (raw.startsWith('wss://')) return 'https://' + raw.slice(6);
	if (raw.startsWith('ws://')) return 'http://' + raw.slice(5);
	return raw;
}

interface RawTransport {
	carrier: 'webtransport' | 'websocket' | 'pipe';
	send: (pkt: Uint8Array) => void;
	close: () => void;
	onPacket: (cb: (pkt: Uint8Array) => void) => void;
	onClose: (cb: (reason: string) => void) => void;
}

async function openWebSocketCarrier(url: string, v2: boolean, timeoutMs: number): Promise<RawTransport> {
	const WS = (globalThis as unknown as { WebSocket?: typeof WebSocket }).WebSocket;
	if (typeof WS !== 'function') {
		throw new Error('WebSocket is not available in this runtime');
	}
	const wsUrl = toWebSocketUrl(url);
	const ws = v2 ? new WS(wsUrl, [makeSubprotocolToken()]) : new WS(wsUrl);
	ws.binaryType = 'arraybuffer';

	let pktCb: ((pkt: Uint8Array) => void) | null = null;
	let closeCb: ((reason: string) => void) | null = null;
	let closed = false;
	let closeReason: string | null = null;
	const pendingPkts: Uint8Array[] = [];

	const emitPkt = (pkt: Uint8Array) => {
		if (pktCb) {
			pktCb(pkt);
		} else {
			pendingPkts.push(pkt);
		}
	};
	const fireClose = (reason: string) => {
		if (closed) return;
		closed = true;
		closeReason = reason;
		if (closeCb) closeCb(reason);
	};

	// Attach onmessage BEFORE awaiting ws.onopen so an immediate server CONTINUE/INFO
	// arriving in the same tick as 'open' is buffered instead of dropped.
	ws.onmessage = (ev: MessageEvent) => {
		if (ev.data instanceof ArrayBuffer) {
			emitPkt(new Uint8Array(ev.data));
		} else if (ArrayBuffer.isView(ev.data)) {
			emitPkt(new Uint8Array(ev.data.buffer, ev.data.byteOffset, ev.data.byteLength));
		} else if (typeof Blob !== 'undefined' && ev.data instanceof Blob) {
			void ev.data.arrayBuffer().then((ab) => {
				emitPkt(new Uint8Array(ab));
			});
		}
	};

	await new Promise<void>((resolve, reject) => {
		const timer = setTimeout(() => {
			try {
				ws.close();
			} catch {
				// ignore
			}
			reject(new Error(`WebSocket connect timeout (${timeoutMs}ms)`));
		}, timeoutMs);
		ws.onopen = () => {
			clearTimeout(timer);
			resolve();
		};
		ws.onerror = () => {
			clearTimeout(timer);
			reject(new Error(`WebSocket connection failed for ${wsUrl}`));
		};
	});

	ws.onclose = (ev: CloseEvent) => {
		fireClose(ev.reason || `ws closed (${ev.code})`);
	};
	ws.onerror = () => {
		fireClose('ws error');
	};

	return {
		carrier: 'websocket',
		send: (pkt: Uint8Array) => {
			if (!closed && ws.readyState === 1) ws.send(pkt as Uint8Array<ArrayBuffer>);
		},
		close: () => {
			if (closed) return;
			closed = true;
			try {
				ws.close(1000, 'closing');
			} catch {
				// ignore
			}
		},
		onPacket: (cb) => {
			pktCb = cb;
			while (pendingPkts.length > 0 && pktCb) {
				const pkt = pendingPkts.shift()!;
				pktCb(pkt);
			}
		},
		onClose: (cb) => {
			closeCb = cb;
			if (closed && closeReason !== null) {
				cb(closeReason);
			}
		},
	};
}

async function openWebTransportCarrier(
	url: string,
	cfg: WispWebTransportConfig | undefined,
): Promise<RawTransport> {
	type WTConstructor = new (
		url: string,
		opts?: Record<string, unknown>,
	) => {
		ready: Promise<void>;
		closed: Promise<unknown>;
		close: () => void;
		createBidirectionalStream: () => Promise<{
			readable: ReadableStream<Uint8Array>;
			writable: WritableStream<Uint8Array>;
		}>;
	};
	const WT = (globalThis as unknown as { WebTransport?: WTConstructor }).WebTransport;
	if (typeof WT !== 'function') {
		throw new Error('WebTransport unavailable');
	}
	const wtUrl = toWebTransportUrl(cfg?.url ?? url);
	const timeoutMs = cfg?.timeoutMs ?? DEFAULT_WT_TIMEOUT_MS;
	const wtOpts: Record<string, unknown> = {};
	if (cfg?.serverCertificateHashes && cfg.serverCertificateHashes.length > 0) {
		wtOpts.serverCertificateHashes = cfg.serverCertificateHashes;
	}
	const wt = new WT(wtUrl, wtOpts);

	await Promise.race([
		wt.ready,
		new Promise<never>((_, reject) =>
			setTimeout(() => {
				try {
					wt.close();
				} catch {
					// ignore
				}
				reject(new Error(`WebTransport timeout (${timeoutMs}ms)`));
			}, timeoutMs),
		),
	]);

	const bidi = await wt.createBidirectionalStream();
	const writer = bidi.writable.getWriter();
	const reader = bidi.readable.getReader();

	let pktCb: ((pkt: Uint8Array) => void) | null = null;
	let closeCb: ((reason: string) => void) | null = null;
	let closed = false;
	let closeReason: string | null = null;
	const pendingPkts: Uint8Array[] = [];
	let pumpStarted = false;

	const emitPkt = (pkt: Uint8Array) => {
		if (pktCb) {
			pktCb(pkt);
		} else {
			pendingPkts.push(pkt.slice());
		}
	};
	const fireClose = (reason: string) => {
		if (closed) return;
		closed = true;
		closeReason = reason;
		if (closeCb) closeCb(reason);
	};

	// Frame Wisp packets with u32 LE length prefix on the WebTransport bidi stream.
	const startPump = () => {
		if (pumpStarted) return;
		pumpStarted = true;
		void (async () => {
			let acc = new Uint8Array(0);
			try {
				for (;;) {
					const { done, value } = await reader.read();
					if (done) break;
					if (!value || value.byteLength === 0) continue;
					const next = new Uint8Array(acc.byteLength + value.byteLength);
					next.set(acc, 0);
					next.set(value, acc.byteLength);
					acc = next;
					let off = 0;
					while (acc.byteLength - off >= 4) {
						const len = readU32LE(acc, off);
						if (acc.byteLength - off < 4 + len) break;
						const pkt = acc.subarray(off + 4, off + 4 + len);
						off += 4 + len;
						emitPkt(pkt);
					}
					if (off > 0) acc = acc.slice(off);
				}
				fireClose('webtransport stream ended');
			} catch (err) {
				fireClose(err instanceof Error ? err.message : 'webtransport read error');
			}
		})();
	};

	void wt.closed.then(
		() => fireClose('webtransport closed'),
		(err) => fireClose(err instanceof Error ? err.message : 'webtransport error'),
	);

	return {
		carrier: 'webtransport',
		send: (pkt: Uint8Array) => {
			if (closed) return;
			const framed = new Uint8Array(4 + pkt.byteLength);
			writeU32LE(framed, 0, pkt.byteLength);
			framed.set(pkt, 4);
			void writer.write(framed).catch(() => fireClose('webtransport write error'));
		},
		close: () => {
			if (closed) return;
			closed = true;
			try {
				wt.close();
			} catch {
				// ignore
			}
		},
		onPacket: (cb) => {
			pktCb = cb;
			while (pendingPkts.length > 0 && pktCb) {
				const pkt = pendingPkts.shift()!;
				pktCb(pkt);
			}
			startPump();
		},
		onClose: (cb) => {
			closeCb = cb;
			if (closed && closeReason !== null) {
				cb(closeReason);
			}
		},
	};
}

async function openPipeCarrier(factory: WispCarrierFactory): Promise<RawTransport> {
	const pipe = await factory();
	const reader = pipe.read.getReader();
	const writer = pipe.write.getWriter();

	let pktCb: ((pkt: Uint8Array) => void) | null = null;
	let closeCb: ((reason: string) => void) | null = null;
	let closed = false;
	let closeReason: string | null = null;
	const pendingPkts: Uint8Array[] = [];
	let pumpStarted = false;

	const emitPkt = (pkt: Uint8Array) => {
		if (pktCb) {
			pktCb(pkt);
		} else {
			pendingPkts.push(pkt);
		}
	};
	const fireClose = (reason: string) => {
		if (closed) return;
		closed = true;
		closeReason = reason;
		if (closeCb) closeCb(reason);
	};

	const startPump = () => {
		if (pumpStarted) return;
		pumpStarted = true;
		void (async () => {
			try {
				for (;;) {
					const { done, value } = await reader.read();
					if (done) break;
					if (!value) continue;
					const u8 = value instanceof Uint8Array ? value : new Uint8Array(value);
					emitPkt(u8);
				}
				fireClose('pipe ended');
			} catch (err) {
				fireClose(err instanceof Error ? err.message : 'pipe error');
			}
		})();
	};

	return {
		carrier: 'pipe',
		send: (pkt: Uint8Array) => {
			if (closed) return;
			void writer.write(pkt).catch(() => fireClose('pipe write error'));
		},
		close: () => {
			if (closed) return;
			closed = true;
			void writer.close().catch(() => {});
			void reader.cancel().catch(() => {});
		},
		onPacket: (cb) => {
			pktCb = cb;
			while (pendingPkts.length > 0 && pktCb) {
				const pkt = pendingPkts.shift()!;
				pktCb(pkt);
			}
			startPump();
		},
		onClose: (cb) => {
			closeCb = cb;
			if (closed && closeReason !== null) {
				cb(closeReason);
			}
		},
	};
}

export class WispClient {
	private readonly opts: WispClientOptions;
	private raw: RawTransport | null = null;
	private streams = new Map<number, ActiveStream>();
	private nextStreamId = 1;
	private initialBufferRemaining = 128;
	private txSlab = new Uint8Array(64 * 1024 + 16);
	private readyFlag = false;
	private connecting: Promise<void> | null = null;
	private handshakeResolve: (() => void) | null = null;
	private handshakeReject: ((err: Error) => void) | null = null;

	public capabilities: WispCapabilities = {
		v2: false,
		udp: false,
		streamConfirm: false,
		streamCredit: false,
		uploadCredit: false,
		uploadCreditWindow: 0,
		transparentHttp: false,
		carrier: 'websocket',
	};

	constructor(opts: WispClientOptions) {
		this.opts = opts;
	}

	get ready(): boolean {
		return this.readyFlag && this.raw !== null;
	}

	async connect(): Promise<void> {
		if (this.ready) return;
		if (this.connecting) return this.connecting;

		this.connecting = this.doConnect().finally(() => {
			this.connecting = null;
		});
		return this.connecting;
	}

	private async doConnect(): Promise<void> {
		const v2 = this.opts.wispV2 !== false;
		const timeoutMs = this.opts.handshakeTimeoutMs ?? DEFAULT_HANDSHAKE_TIMEOUT_MS;

		let raw: RawTransport;
		if (typeof this.opts.wisp === 'function') {
			raw = await openPipeCarrier(this.opts.wisp);
		} else {
			const tryWT =
				this.opts.webTransport !== false &&
				(this.opts.webTransport !== undefined || this.opts.wisp.startsWith('https://'));
			if (tryWT) {
				try {
					const wtCfg = typeof this.opts.webTransport === 'object' ? this.opts.webTransport : undefined;
					raw = await openWebTransportCarrier(this.opts.wisp, wtCfg);
				} catch {
					// Automatic fallback to WebSocket on Safari, older WebViews, or UDP-blocked networks.
					raw = await openWebSocketCarrier(this.opts.wisp, v2, timeoutMs);
				}
			} else {
				raw = await openWebSocketCarrier(this.opts.wisp, v2, timeoutMs);
			}
		}

		this.raw = raw;
		this.capabilities.carrier = raw.carrier;

		const handshake = new Promise<void>((resolve, reject) => {
			const timer = setTimeout(() => {
				this.handshakeResolve = null;
				this.handshakeReject = null;
				reject(new Error(`Wisp handshake timeout (${timeoutMs}ms)`));
			}, timeoutMs);
			this.handshakeResolve = () => {
				clearTimeout(timer);
				this.handshakeResolve = null;
				this.handshakeReject = null;
				this.readyFlag = true;
				resolve();
			};
			this.handshakeReject = (err: Error) => {
				clearTimeout(timer);
				this.handshakeResolve = null;
				this.handshakeReject = null;
				reject(err);
			};
		});

		raw.onPacket((pkt) => this.handlePacket(pkt));
		raw.onClose((reason) => this.handleCarrierClose(reason));

		await handshake;
	}

	private sendClientInfo(): void {
		if (!this.raw) return;
		const exts: Array<{ id: number; meta: Uint8Array }> = [];
		if (this.capabilities.streamConfirm) {
			exts.push({ id: EXT_STREAM_CONFIRM, meta: new Uint8Array(0) });
		}
		const creditWin = this.opts.streamCreditWindow ?? DEFAULT_CREDIT_WINDOW;
		if (this.capabilities.streamCredit && creditWin > 0) {
			const meta = new Uint8Array(4);
			writeU32LE(meta, 0, Math.max(16384, creditWin));
			exts.push({ id: EXT_STREAM_CREDIT, meta });
		}
		if (this.capabilities.transparentHttp && this.opts.transparentHttp !== false) {
			// Extension 0xE5 metadata: version=1, flags=0x03 (streaming + H3/H2)
			exts.push({ id: EXT_TRANSPARENT_HTTP, meta: new Uint8Array([1, 0x03]) });
		}

		let total = 5 + 2;
		for (const e of exts) total += 5 + e.meta.byteLength;
		const pkt = new Uint8Array(total);
		pkt[0] = WISP_INFO;
		writeU32LE(pkt, 1, 0);
		pkt[5] = 2; // major
		pkt[6] = 0; // minor
		let off = 7;
		for (const e of exts) {
			pkt[off] = e.id;
			writeU32LE(pkt, off + 1, e.meta.byteLength);
			pkt.set(e.meta, off + 5);
			off += 5 + e.meta.byteLength;
		}
		this.raw.send(pkt);
	}

	private handlePacket(pkt: Uint8Array): void {
		if (pkt.byteLength < 5) return;
		const type = pkt[0] ?? 0;
		const sid = readU32LE(pkt, 1);
		const payload = pkt.subarray(5);

		if (type === WISP_INFO && sid === 0) {
			if (payload.byteLength >= 2) {
				const major = payload[0] ?? 0;
				if (major === 2) {
					this.capabilities.v2 = true;
					let off = 2;
					while (off + 5 <= payload.byteLength) {
						const id = payload[off] ?? 0;
						const len = readU32LE(payload, off + 1);
						off += 5;
						if (off + len > payload.byteLength) break;
						const meta = payload.subarray(off, off + len);
						off += len;
						if (id === EXT_UDP) this.capabilities.udp = true;
						else if (id === EXT_STREAM_CONFIRM) this.capabilities.streamConfirm = true;
						else if (id === EXT_STREAM_CREDIT) this.capabilities.streamCredit = true;
						else if (id === EXT_UPLOAD_CREDIT && len >= 4) {
							this.capabilities.uploadCreditWindow = readU32LE(meta, 0);
						} else if (id === EXT_TRANSPARENT_HTTP) {
							this.capabilities.transparentHttp = true;
						}
					}
					this.sendClientInfo();
				}
			}
			return;
		}

		if (type === WISP_CONTINUE) {
			if (payload.byteLength < 4) return;
			const rem = readU32LE(payload, 0);
			if (sid === 0) {
				this.initialBufferRemaining = rem > 0 ? rem : 128;
				if (this.handshakeResolve) this.handshakeResolve();
				return;
			}
			const s = this.streams.get(sid);
			if (s && !s.closed) {
				s.creditRemaining = rem;
				if (s.handlers.onOpen) {
					const cb = s.handlers.onOpen;
					s.handlers.onOpen = undefined;
					cb();
				}
				this.drainPendingWrites(s);
			}
			return;
		}

		if (type === WISP_DATA) {
			const s = this.streams.get(sid);
			if (!s || s.closed) return;
			// Zero-copy view: WebSocket/pipe already allocates a fresh ArrayBuffer per packet.
			const view = this.raw?.carrier === 'webtransport' ? payload.slice() : payload;
			s.handlers.onData(view);
			if (this.capabilities.streamCredit && s.type !== STREAM_UDP) {
				s.rxDelivered += view.byteLength;
				const creditWin = this.opts.streamCreditWindow ?? DEFAULT_CREDIT_WINDOW;
				if (creditWin > 0 && s.rxLimit - s.rxDelivered <= CREDIT_REFILL_THRESHOLD) {
					s.rxLimit = s.rxDelivered + creditWin;
					this.sendCredit(sid, s.rxLimit);
				}
			}
			return;
		}

		if (type === WISP_CLOSE) {
			const reason = payload.byteLength >= 1 ? (payload[0] ?? CLOSE_UNKNOWN) : CLOSE_UNKNOWN;
			if (sid === 0) {
				this.handleCarrierClose(`server closed session (0x${reason.toString(16)})`);
				return;
			}
			const s = this.streams.get(sid);
			if (s && !s.closed) {
				s.closed = true;
				this.streams.delete(sid);
				for (const pw of s.pendingWrites) pw.reject(new Error(`Wisp stream ${sid} closed (0x${reason.toString(16)})`));
				s.pendingWrites.length = 0;
				s.handlers.onClose(reason);
			}
		}
	}

	private sendCredit(streamId: number, limit: number): void {
		if (!this.raw) return;
		const pkt = new Uint8Array(13);
		pkt[0] = WISP_CREDIT;
		writeU32LE(pkt, 1, streamId);
		writeU64LE(pkt, 5, limit);
		this.raw.send(pkt);
	}

	private drainPendingWrites(s: ActiveStream): void {
		if (!this.raw || s.closed) return;
		while (s.pendingWrites.length > 0) {
			const head = s.pendingWrites[0];
			if (!head) break;
			if (s.type !== STREAM_UDP && s.creditRemaining <= 0) break;
			s.pendingWrites.shift();
			this.sendDataRaw(s, head.data);
			head.resolve();
		}
	}

	private sendDataRaw(s: ActiveStream, data: Uint8Array): void {
		if (!this.raw || s.closed) return;
		const total = 5 + data.byteLength;
		let pkt: Uint8Array;
		if (this.raw.carrier === 'websocket' && total <= this.txSlab.byteLength) {
			// Zero-allocation fast path: ws.send() copies synchronously into the socket buffer.
			this.txSlab[0] = WISP_DATA;
			writeU32LE(this.txSlab, 1, s.id);
			this.txSlab.set(data, 5);
			pkt = this.txSlab.subarray(0, total);
		} else {
			pkt = new Uint8Array(total);
			pkt[0] = WISP_DATA;
			writeU32LE(pkt, 1, s.id);
			pkt.set(data, 5);
		}
		this.raw.send(pkt);
		if (s.type !== STREAM_UDP) {
			if (this.capabilities.uploadCredit && s.type !== STREAM_HTTP) {
				s.creditRemaining = Math.max(0, s.creditRemaining - data.byteLength);
			} else {
				s.creditRemaining = Math.max(0, s.creditRemaining - 1);
			}
		}
	}

	openStream(type: number, host: string, port: number, handlers: WispStreamHandlers): number {
		if (!this.raw || !this.readyFlag) {
			throw new Error('WispClient is not connected');
		}
		const sid = this.nextStreamId++;
		const creditWin = this.opts.streamCreditWindow ?? DEFAULT_CREDIT_WINDOW;
		const s: ActiveStream = {
			id: sid,
			type,
			handlers,
			creditRemaining:
				this.capabilities.uploadCredit && type === STREAM_TCP
					? this.capabilities.uploadCreditWindow || 256 * 1024
					: this.initialBufferRemaining,
			rxDelivered: 0,
			rxLimit: creditWin > 0 ? creditWin : DEFAULT_CREDIT_WINDOW,
			pendingWrites: [],
			closed: false,
		};
		this.streams.set(sid, s);

		const hostBytes = textEncoder.encode(host);
		const pkt = new Uint8Array(5 + 3 + hostBytes.byteLength);
		pkt[0] = WISP_CONNECT;
		writeU32LE(pkt, 1, sid);
		pkt[5] = type;
		pkt[6] = port & 0xff;
		pkt[7] = (port >>> 8) & 0xff;
		pkt.set(hostBytes, 8);
		this.raw.send(pkt);
		return sid;
	}

	sendStreamData(streamId: number, data: Uint8Array): Promise<void> {
		const s = this.streams.get(streamId);
		if (!s || s.closed || !this.raw) {
			return Promise.reject(new Error(`Wisp stream ${streamId} is closed`));
		}
		if (s.type === STREAM_UDP || s.creditRemaining > 0) {
			this.sendDataRaw(s, data);
			return Promise.resolve();
		}
		return new Promise<void>((resolve, reject) => {
			s.pendingWrites.push({ data, resolve, reject });
		});
	}

	setStreamHandlers(streamId: number, handlers: WispStreamHandlers): boolean {
		const s = this.streams.get(streamId);
		if (!s || s.closed) return false;
		s.handlers = handlers;
		return true;
	}

	closeStream(streamId: number, reason: number = CLOSE_VOLUNTARY): void {
		const s = this.streams.get(streamId);
		if (!s || s.closed) return;
		s.closed = true;
		this.streams.delete(streamId);
		for (const pw of s.pendingWrites) pw.reject(new Error('stream closed'));
		s.pendingWrites.length = 0;
		if (this.raw) {
			const pkt = new Uint8Array(6);
			pkt[0] = WISP_CLOSE;
			writeU32LE(pkt, 1, streamId);
			pkt[5] = reason;
			this.raw.send(pkt);
		}
	}

	private handleCarrierClose(reason: string): void {
		this.readyFlag = false;
		this.raw = null;
		if (this.handshakeReject) {
			this.handshakeReject(new Error(reason));
		}
		for (const [, s] of this.streams) {
			if (s.closed) continue;
			s.closed = true;
			for (const pw of s.pendingWrites) pw.reject(new Error(reason));
			s.pendingWrites.length = 0;
			s.handlers.onClose(CLOSE_NET_ERR);
		}
		this.streams.clear();
	}

	close(): void {
		if (this.raw) {
			this.raw.close();
			this.raw = null;
		}
		this.handleCarrierClose('client closed');
	}
}
