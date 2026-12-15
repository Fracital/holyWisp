// Epoxy-compatible Bare-Mux / `@mercuryworkshop/proxy-transports` ProxyTransport
// powered by holyWisp (Wisp v1/v2, automatic WebTransport -> WebSocket fallback,
// 0xE5 transparent HTTP/S with pooled H3/H2/H1.1, direct HTTP/1.1 + RFC 6455
// WebSocket over Wisp TCP, and Epoxy-style WispPipe function-transport carrier).
//
// Zero runtime dependencies, zero WASM, zero SharedArrayBuffer / COOP / COEP.

import {
	CLOSE_BLOCKED,
	CLOSE_VOLUNTARY,
	STREAM_HTTP,
	STREAM_TCP,
	STREAM_UDP,
	WispClient,
	type WispCarrierFactory,
	type WispCapabilities,
	type WispStreamHandlers,
	type WispWebTransportConfig,
} from './wisp-client.js';
import {
	hasWasmSimd,
	loadTlsWasm,
	WasmTlsStream,
	type WasmTlsLoadOptions,
} from './tls-wasm.js';

export { hasWasmSimd, loadTlsWasm, WasmTlsStream, type WasmTlsLoadOptions };

export interface EchCacheEntry {
	key: string;
	ech: Uint8Array | null;
	until: number;
	answer?: ArrayBuffer | null;
}

export interface EchCache {
	load(): Promise<EchCacheEntry[]>;
	put(entry: EchCacheEntry): void;
}

export interface RawDuplexStream {
	read: ReadableStream<Uint8Array>;
	write: WritableStream<Uint8Array>;
}

export interface EpoxyClientHooks {
	connect_udp(url: string): Promise<RawDuplexStream>;
	connect_tcp(url: string): Promise<RawDuplexStream>;
	connect_tls(url: string): Promise<RawDuplexStream>;
}

export type RawHeaders = [string, string][];
export type WebSocketDataType = Blob | ArrayBuffer | string;
export type FetchBodyType = ReadableStream<Uint8Array> | ArrayBuffer | Blob | string;

export interface TransferrableResponse {
	body: FetchBodyType;
	headers: RawHeaders;
	status: number;
	statusText: string;
	httpVersion?: string;
}

export interface ProxyTransport {
	init: () => Promise<void>;
	ready: boolean;
	meta?: () => Record<string, unknown>;
	connect: (
		url: URL,
		protocols: string[],
		requestHeaders: RawHeaders,
		onopen: (protocol: string, extensions: string) => void,
		onmessage: (data: WebSocketDataType) => void,
		onclose: (code: number, reason: string) => void,
		onerror: (error: string) => void,
	) => [(data: WebSocketDataType) => void, (code: number, reason: string) => void];
	request: (
		remote: URL,
		method: string,
		body: BodyInit | null,
		headers: RawHeaders,
		signal: AbortSignal | undefined,
	) => Promise<TransferrableResponse>;
}

export interface HolyWispTransportOptions {
	/** Wisp relay URL (`ws://`, `wss://`, `https://`) or Epoxy-style function-transport carrier. */
	wisp: string | WispCarrierFactory;
	/** Negotiate Wisp v2 (default true). */
	wisp_v2?: boolean;
	/** Attempt WebTransport (HTTP/3 QUIC) first with automatic WebSocket fallback. */
	webTransport?: boolean | WispWebTransportConfig;
	/**
	 * Hostnames (`example.com`, `*.rev.iq`, `*`) routed over holyWisp Wisp v2 extension
	 * 0xE5 (stream type 0x04) using server-side pooled HTTP/3 + HTTP/2 + HTTP/1.1.
	 * Defaults to `['*']` when `fallback` is not provided so `https://` works out of the box.
	 */
	transparentDomains?: string[];
	/** Optional fallback ProxyTransport (e.g. E2E TLS transport) for declined 0xE5 or `wss://`. */
	fallback?: ProxyTransport;
	/** Handshake timeout in ms (default 10000). */
	handshakeTimeoutMs?: number;
	/** Per-stream 0xE2 credit window in bytes (default 512 KiB). */
	streamCreditWindow?: number;
	/** Optional isolation partition tag. */
	partition?: string;
	/** DoH resolver URL for ECH + HTTPS DNS records (Epoxy `ech_dns` parity). */
	ech_dns?: string;
	/** Optional persistent ECH/HTTPS DNS cache (matches powerMouse `echCache.ts`). */
	ech_cache?: EchCache;
	/** Optional override URL for non-SIMD WASM TLS binary (`holywisp_tls.wasm`). */
	wasmUrl?: string;
	/** Optional override URL for SIMD128 WASM TLS binary (`holywisp_tls.simd.wasm`). */
	wasmSimdUrl?: string;
	/** Optional preloaded WASM TLS bytes. */
	wasmBytes?: Uint8Array | ArrayBuffer;
}

// 0xE5 Transparent HTTP/S TLV frame types (matches include/holywisp/thttp.h)
const TLV_REQ_HEAD = 0x01;
const TLV_REQ_BODY = 0x02;
const TLV_REQ_END = 0x03;
const TLV_RESP_HEAD = 0x11;
const TLV_RESP_BODY = 0x12;
const TLV_RESP_END = 0x13;
const TLV_ERROR = 0x14;
const REQ_FLAG_HTTPS = 0x01;
const REQ_FLAG_END_STREAM = 0x02;
const RESP_FLAG_END_STREAM = 0x01;

const BODY_CHUNK_SIZE = 32768;
const textEncoder = new TextEncoder();
const textDecoder = new TextDecoder();

const HOP_BY_HOP = new Set([
	'connection',
	'keep-alive',
	'proxy-connection',
	'transfer-encoding',
	'upgrade',
	'te',
]);

function normalizeHost(raw: string): string {
	let s = raw.trim().toLowerCase();
	if (s.startsWith('[') && s.endsWith(']')) s = s.slice(1, -1);
	while (s.endsWith('.')) s = s.slice(0, -1);
	return s;
}

export function compileDomainMatcher(patterns: readonly string[]): (hostname: string) => boolean {
	const exact = new Set<string>();
	const suffixes: string[] = [];
	let matchAll = false;
	for (const raw of patterns) {
		const norm = normalizeHost(raw);
		if (!norm) continue;
		if (norm === '*') {
			matchAll = true;
			continue;
		}
		if (norm.startsWith('*.')) {
			if (norm.length > 2) suffixes.push(norm.slice(1));
		} else if (norm.startsWith('.')) {
			if (norm.length > 1) suffixes.push(norm);
		} else {
			exact.add(norm);
		}
	}
	if (matchAll) return () => true;
	if (exact.size === 0 && suffixes.length === 0) return () => false;
	return (hostname: string): boolean => {
		const norm = normalizeHost(hostname);
		if (!norm) return false;
		if (exact.has(norm)) return true;
		for (let i = 0; i < suffixes.length; i++) {
			const sfx = suffixes[i]!;
			if (norm.length > sfx.length && norm.endsWith(sfx)) return true;
		}
		return false;
	};
}

function readU16LE(buf: Uint8Array, off: number): number {
	return ((buf[off] ?? 0) | ((buf[off + 1] ?? 0) << 8)) >>> 0;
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

function writeU16LE(buf: Uint8Array, off: number, val: number): void {
	buf[off] = val & 0xff;
	buf[off + 1] = (val >>> 8) & 0xff;
}

function writeU32LE(buf: Uint8Array, off: number, val: number): void {
	buf[off] = val & 0xff;
	buf[off + 1] = (val >>> 8) & 0xff;
	buf[off + 2] = (val >>> 16) & 0xff;
	buf[off + 3] = (val >>> 24) & 0xff;
}

function encodeTlv(type: number, payload: Uint8Array): Uint8Array {
	const out = new Uint8Array(5 + payload.byteLength);
	out[0] = type;
	writeU32LE(out, 1, payload.byteLength);
	out.set(payload, 5);
	return out;
}

function encodeThttpReqHead(
	remote: URL,
	method: string,
	headers: RawHeaders,
	endStream: boolean,
): Uint8Array {
	const methodBytes = textEncoder.encode(method.toUpperCase());
	const pathStr = (remote.pathname || '/') + (remote.search || '');
	const pathBytes = textEncoder.encode(pathStr);
	const cleanHeaders: Array<[Uint8Array, Uint8Array]> = [];
	for (const [k, v] of headers) {
		if (!k || HOP_BY_HOP.has(k.toLowerCase())) continue;
		cleanHeaders.push([textEncoder.encode(k), textEncoder.encode(v)]);
	}
	let len = 1 + 1 + methodBytes.byteLength + 2 + pathBytes.byteLength + 2;
	for (const [kb, vb] of cleanHeaders) len += 2 + kb.byteLength + 2 + vb.byteLength;

	const buf = new Uint8Array(len);
	let off = 0;
	buf[off++] = (remote.protocol === 'https:' ? REQ_FLAG_HTTPS : 0) | (endStream ? REQ_FLAG_END_STREAM : 0);
	buf[off++] = methodBytes.byteLength & 0xff;
	buf.set(methodBytes, off);
	off += methodBytes.byteLength;
	writeU16LE(buf, off, pathBytes.byteLength);
	off += 2;
	buf.set(pathBytes, off);
	off += pathBytes.byteLength;
	writeU16LE(buf, off, cleanHeaders.length);
	off += 2;
	for (const [kb, vb] of cleanHeaders) {
		writeU16LE(buf, off, kb.byteLength);
		off += 2;
		buf.set(kb, off);
		off += kb.byteLength;
		writeU16LE(buf, off, vb.byteLength);
		off += 2;
		buf.set(vb, off);
		off += vb.byteLength;
	}
	return encodeTlv(TLV_REQ_HEAD, buf);
}

function decodeThttpRespHead(payload: Uint8Array): {
	status: number;
	endStream: boolean;
	headers: RawHeaders;
} {
	if (payload.byteLength < 5) throw new Error('truncated thttp RESP_HEAD');
	const flags = payload[0] ?? 0;
	const status = readU16LE(payload, 1);
	const count = readU16LE(payload, 3);
	let off = 5;
	const headers: RawHeaders = [];
	for (let i = 0; i < count; i++) {
		if (off + 4 > payload.byteLength) break;
		const klen = readU16LE(payload, off);
		off += 2;
		if (off + klen + 2 > payload.byteLength) break;
		const key = textDecoder.decode(payload.subarray(off, off + klen));
		off += klen;
		const vlen = readU16LE(payload, off);
		off += 2;
		if (off + vlen > payload.byteLength) break;
		const val = textDecoder.decode(payload.subarray(off, off + vlen));
		off += vlen;
		headers.push([key, val]);
	}
	return { status, endStream: (flags & RESP_FLAG_END_STREAM) !== 0, headers };
}

async function readBodyBytes(body: BodyInit | null): Promise<Uint8Array | null> {
	if (body === null || body === undefined) return null;
	if (typeof body === 'string') return textEncoder.encode(body);
	if (body instanceof Uint8Array) return body;
	if (body instanceof ArrayBuffer) return new Uint8Array(body);
	if (ArrayBuffer.isView(body)) {
		return new Uint8Array(body.buffer, body.byteOffset, body.byteLength);
	}
	if (typeof Blob !== 'undefined' && body instanceof Blob) {
		return new Uint8Array(await body.arrayBuffer());
	}
	if (typeof ReadableStream !== 'undefined' && body instanceof ReadableStream) {
		const reader = body.getReader();
		const parts: Uint8Array[] = [];
		let total = 0;
		for (;;) {
			const { done, value } = await reader.read();
			if (done) break;
			if (!value) continue;
			const u8 = value instanceof Uint8Array ? value : new Uint8Array(value);
			parts.push(u8);
			total += u8.byteLength;
		}
		const merged = new Uint8Array(total);
		let off = 0;
		for (const p of parts) {
			merged.set(p, off);
			off += p.byteLength;
		}
		return merged;
	}
	return null;
}

function findCrlfCrlf(buf: Uint8Array): number {
	for (let i = 0; i + 3 < buf.byteLength; i++) {
		if (buf[i] === 13 && buf[i + 1] === 10 && buf[i + 2] === 13 && buf[i + 3] === 10) {
			return i + 4;
		}
	}
	return -1;
}

function concatU8(a: Uint8Array, b: Uint8Array): Uint8Array<ArrayBuffer> {
	const out = new Uint8Array(a.byteLength + b.byteLength);
	if (a.byteLength > 0) out.set(a, 0);
	if (b.byteLength > 0) out.set(b, a.byteLength);
	return out;
}

function randomBytes(n: number): Uint8Array {
	const out = new Uint8Array(n);
	const c = (globalThis as { crypto?: { getRandomValues?: (a: Uint8Array) => Uint8Array } }).crypto;
	if (c && typeof c.getRandomValues === 'function') {
		c.getRandomValues(out);
	} else {
		for (let i = 0; i < n; i++) out[i] = (Math.random() * 256) | 0;
	}
	return out;
}

function encodeBase64(bytes: Uint8Array): string {
	const alphabet = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
	let out = '';
	for (let i = 0; i < bytes.byteLength; i += 3) {
		const a = bytes[i] ?? 0;
		const b = i + 1 < bytes.byteLength ? (bytes[i + 1] ?? 0) : 0;
		const c = i + 2 < bytes.byteLength ? (bytes[i + 2] ?? 0) : 0;
		out += alphabet[a >> 2];
		out += alphabet[((a & 3) << 4) | (b >> 4)];
		out += i + 1 < bytes.byteLength ? alphabet[((b & 15) << 2) | (c >> 6)] : '=';
		out += i + 2 < bytes.byteLength ? alphabet[c & 63] : '=';
	}
	return out;
}

function buildMaskedWsFrame(opcode: number, payload: Uint8Array): Uint8Array {
	const mask = randomBytes(4);
	const len = payload.byteLength;
	let hlen = 2 + 4;
	if (len >= 126 && len <= 65535) hlen += 2;
	else if (len > 65535) hlen += 8;
	const out = new Uint8Array(hlen + len);
	out[0] = 0x80 | (opcode & 0x0f);
	let off = 2;
	if (len < 126) {
		out[1] = 0x80 | len;
	} else if (len <= 65535) {
		out[1] = 0x80 | 126;
		out[2] = (len >>> 8) & 0xff;
		out[3] = len & 0xff;
		off = 4;
	} else {
		out[1] = 0x80 | 127;
		const hi = Math.floor(len / 0x100000000);
		const lo = len >>> 0;
		out[2] = (hi >>> 24) & 0xff;
		out[3] = (hi >>> 16) & 0xff;
		out[4] = (hi >>> 8) & 0xff;
		out[5] = hi & 0xff;
		out[6] = (lo >>> 24) & 0xff;
		out[7] = (lo >>> 16) & 0xff;
		out[8] = (lo >>> 8) & 0xff;
		out[9] = lo & 0xff;
		off = 10;
	}
	out.set(mask, off);
	off += 4;
	for (let i = 0; i < len; i++) {
		out[off + i] = (payload[i] ?? 0) ^ (mask[i & 3] ?? 0);
	}
	return out;
}

export class HolyWispTransport implements ProxyTransport {
	public readonly fieldSupport = { httpVersion: true, partition: true, httpsAnswer: true } as const;
	private readonly opts: HolyWispTransportOptions;
	public readonly client: WispClient & EpoxyClientHooks;
	private readonly matchesTransparent: (hostname: string) => boolean;
	private refusedTransparentHosts = new Map<string, number>();
	// Per-origin HTTP/1.1 keep-alive Wisp TCP stream pool (plain HTTP).
	private kaPool = new Map<string, Array<{ sid: number; idleSince: number; setHandlers: (h: WispStreamHandlers) => void }>>();
	// Per-origin E2E WASM TLS keep-alive pool (HTTPS).
	private tlsKaPool = new Map<string, Array<{ tls: WasmTlsStream; idleSince: number }>>();
	private echMemory = new Map<string, EchCacheEntry>();
	private echLoaded = false;

	constructor(opts: HolyWispTransportOptions) {
		this.opts = opts;
		// Default transparentDomains to [] so normal HTTPS traffic stays strictly E2E encrypted
		// via our lazy WASM TLS 1.3/1.2 engine unless the caller explicitly allowlists ad/test hosts.
		const patterns = opts.transparentDomains ?? [];
		this.matchesTransparent = compileDomainMatcher(patterns);
		const baseClient = new WispClient({
			wisp: opts.wisp,
			...(opts.wisp_v2 !== undefined ? { wispV2: opts.wisp_v2 } : {}),
			...(opts.webTransport !== undefined ? { webTransport: opts.webTransport } : {}),
			...(opts.handshakeTimeoutMs !== undefined ? { handshakeTimeoutMs: opts.handshakeTimeoutMs } : {}),
			...(opts.streamCreditWindow !== undefined ? { streamCreditWindow: opts.streamCreditWindow } : {}),
			transparentHttp: true,
		});
		const self = this;
		this.client = Object.assign(baseClient, {
			connect_udp: (url: string) => self.connectRawStream(STREAM_UDP, url),
			connect_tcp: (url: string) => self.connectRawStream(STREAM_TCP, url),
			connect_tls: (url: string) => self.connectRawTlsStream(url),
		});
	}

	get ready(): boolean {
		return this.client.ready;
	}

	get capabilities(): WispCapabilities {
		return this.client.capabilities;
	}

	meta(): Record<string, unknown> {
		return {
			name: 'holywisp',
			carrier: this.client.capabilities.carrier,
			v2: this.client.capabilities.v2,
			transparentHttp: this.client.capabilities.transparentHttp,
			udp: this.client.capabilities.udp,
			...(this.opts.partition ? { partition: this.opts.partition } : {}),
		};
	}

	async init(): Promise<void> {
		await this.client.connect();
		if (this.opts.fallback && !this.opts.fallback.ready) {
			await this.opts.fallback.init();
		}
	}

	/** Open a raw Wisp UDP stream (`0x02`) for HTTP/3 or WebRTC-over-Wisp. */
	openUdpStream(host: string, port: number, handlers: WispStreamHandlers): number {
		return this.client.openStream(STREAM_UDP, host, port, handlers);
	}

	sendStreamData(streamId: number, data: Uint8Array): Promise<void> {
		return this.client.sendStreamData(streamId, data);
	}

	closeStream(streamId: number, reason: number = CLOSE_VOLUNTARY): void {
		this.client.closeStream(streamId, reason);
	}

	close(): void {
		for (const list of this.kaPool.values()) {
			for (const slot of list) this.client.closeStream(slot.sid, CLOSE_VOLUNTARY);
		}
		this.kaPool.clear();
		for (const list of this.tlsKaPool.values()) {
			for (const slot of list) slot.tls.close();
		}
		this.tlsKaPool.clear();
		this.client.close();
	}

	private wasmOpts(): WasmTlsLoadOptions {
		return {
			...(this.opts.wasmUrl ? { wasmUrl: this.opts.wasmUrl } : {}),
			...(this.opts.wasmSimdUrl ? { wasmSimdUrl: this.opts.wasmSimdUrl } : {}),
			...(this.opts.wasmBytes ? { wasmBytes: this.opts.wasmBytes } : {}),
		};
	}

	private async openTlsStream(host: string, port: number, offerH2 = false): Promise<WasmTlsStream> {
		if (!this.ready) await this.init();
		const wasm = await loadTlsWasm(this.wasmOpts());
		let curOnData: (d: Uint8Array) => void = () => {};
		let curOnClose: (r: number) => void = () => {};
		const sid = this.client.openStream(STREAM_TCP, host, port, {
			onData: (d) => curOnData(d),
			onClose: (r) => curOnClose(r),
		});
		const adapter = {
			send: (chunk: Uint8Array) => this.client.sendStreamData(sid, chunk),
			close: () => this.client.closeStream(sid, CLOSE_VOLUNTARY),
			setHandlers: (onData: (d: Uint8Array) => void, onClose: (r: number) => void) => {
				curOnData = onData;
				curOnClose = onClose;
			},
		};
		const tls = new WasmTlsStream(adapter, wasm, host, offerH2);
		await tls.ready;
		return tls;
	}

	private async connectRawStream(streamType: number, rawUrl: string): Promise<RawDuplexStream> {
		if (!this.ready) await this.init();
		const u = new URL(rawUrl);
		const port = u.port ? Number(u.port) : streamType === STREAM_UDP ? 443 : 80;
		let controller: ReadableStreamDefaultController<Uint8Array> | null = null;
		let sid = 0;
		const read = new ReadableStream<Uint8Array>({
			start: (c) => {
				controller = c;
			},
			cancel: () => {
				if (sid > 0) this.client.closeStream(sid, CLOSE_VOLUNTARY);
			},
		});
		sid = this.client.openStream(streamType, u.hostname, port, {
			onData: (chunk) => {
				try {
					controller?.enqueue(chunk.slice());
				} catch {
					// reader closed
				}
			},
			onClose: () => {
				try {
					controller?.close();
				} catch {
					// already closed
				}
			},
		});
		const write = new WritableStream<Uint8Array>({
			write: async (chunk) => {
				await this.client.sendStreamData(sid, chunk instanceof Uint8Array ? chunk : new Uint8Array(chunk));
			},
			close: () => {
				this.client.closeStream(sid, CLOSE_VOLUNTARY);
			},
			abort: () => {
				this.client.closeStream(sid, CLOSE_VOLUNTARY);
			},
		});
		return { read, write };
	}

	private async connectRawTlsStream(rawUrl: string): Promise<RawDuplexStream> {
		const u = new URL(rawUrl);
		const port = u.port ? Number(u.port) : 443;
		const tls = await this.openTlsStream(u.hostname, port, false);
		let controller: ReadableStreamDefaultController<Uint8Array> | null = null;
		const read = new ReadableStream<Uint8Array>({
			start: (c) => {
				controller = c;
			},
			cancel: () => {
				tls.close();
			},
		});
		tls.setHandlers(
			(chunk) => {
				try {
					controller?.enqueue(chunk);
				} catch {
					// reader closed
				}
			},
			() => {
				try {
					controller?.close();
				} catch {
					// already closed
				}
			},
		);
		const write = new WritableStream<Uint8Array>({
			write: async (chunk) => {
				await tls.send(chunk instanceof Uint8Array ? chunk : new Uint8Array(chunk));
			},
			close: () => tls.close(),
			abort: () => tls.close(),
		});
		return { read, write };
	}

	/**
	 * Resolve and cache the raw HTTPS (Type 65) DNS wire answer for `host` via `ech_dns`
	 * (Epoxy `httpsAnswer` parity for powerMouse's `Http3Transport` & `echCache`).
	 */
	async httpsAnswer(host: string, _headers?: RawHeaders): Promise<ArrayBuffer | null> {
		const key = normalizeHost(host);
		if (!this.echLoaded && this.opts.ech_cache) {
			this.echLoaded = true;
			try {
				const entries = await this.opts.ech_cache.load();
				for (const e of entries) this.echMemory.set(e.key, e);
			} catch {
				// ignore cache load errors
			}
		}
		const cached = this.echMemory.get(key);
		if (cached && cached.until > Date.now()) {
			return cached.answer ?? null;
		}
		if (!this.opts.ech_dns) return null;
		try {
			// Build minimal RFC 1035 DNS query for QTYPE=65 (HTTPS), QCLASS=1 (IN).
			const labels = key.split('.').filter(Boolean);
			let qlen = 12 + 5;
			for (const l of labels) qlen += 1 + l.length;
			const q = new Uint8Array(qlen);
			q[2] = 0x01; // RD=1
			q[5] = 0x01; // QDCOUNT=1
			let off = 12;
			for (const l of labels) {
				q[off++] = l.length;
				for (let i = 0; i < l.length; i++) q[off++] = l.charCodeAt(i);
			}
			q[off++] = 0;
			q[off++] = 0;
			q[off++] = 65; // QTYPE HTTPS
			q[off++] = 0;
			q[off++] = 1; // QCLASS IN
			const resp = await this.request(
				new URL(this.opts.ech_dns),
				'POST',
				q,
				[
					['content-type', 'application/dns-message'],
					['accept', 'application/dns-message'],
				],
				undefined,
			);
			if (resp.status !== 200) return null;
			const bytes = await readBodyBytes(resp.body as BodyInit);
			if (!bytes || bytes.byteLength < 12) return null;
			const ab = bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength) as ArrayBuffer;
			const entry: EchCacheEntry = { key, ech: null, until: Date.now() + 300_000, answer: ab };
			this.echMemory.set(key, entry);
			this.opts.ech_cache?.put(entry);
			return ab;
		} catch {
			return null;
		}
	}

	private shouldUseTransparent(remote: URL): boolean {
		if (!this.client.capabilities.transparentHttp) return false;
		if (!this.matchesTransparent(remote.hostname)) return false;
		const refusedUntil = this.refusedTransparentHosts.get(remote.hostname.toLowerCase());
		if (refusedUntil !== undefined && Date.now() < refusedUntil) return false;
		return true;
	}

	async request(
		remote: URL,
		method: string,
		body: BodyInit | null,
		headers: RawHeaders,
		signal: AbortSignal | undefined,
	): Promise<TransferrableResponse> {
		if (!this.ready) await this.init();
		if (signal?.aborted) throw new Error('Request aborted');

		if (this.shouldUseTransparent(remote)) {
			try {
				return await this.requestTransparent(remote, method, body, headers, signal);
			} catch (err) {
				const refused = err instanceof Error && err.message === 'THTTP_REFUSED';
				if (refused) {
					this.refusedTransparentHosts.set(remote.hostname.toLowerCase(), Date.now() + 60000);
					if (this.opts.fallback) {
						return this.opts.fallback.request(remote, method, body, headers, signal);
					}
					if (remote.protocol === 'http:') {
						return this.requestHttp1Tcp(remote, method, body, headers, signal);
					}
				}
				throw err;
			}
		}

		if (remote.protocol === 'https:') {
			if (this.opts.fallback) {
				return this.opts.fallback.request(remote, method, body, headers, signal);
			}
			return this.requestHttp1Tls(remote, method, body, headers, signal);
		}

		return this.requestHttp1Tcp(remote, method, body, headers, signal);
	}

	private async requestTransparent(
		remote: URL,
		method: string,
		body: BodyInit | null,
		headers: RawHeaders,
		signal: AbortSignal | undefined,
	): Promise<TransferrableResponse> {
		const port = remote.port ? Number(remote.port) : remote.protocol === 'https:' ? 443 : 80;
		const bodyBytes = await readBodyBytes(body);
		const endInHead = !bodyBytes || bodyBytes.byteLength === 0;

		let rxAcc = new Uint8Array(0);
		let headResolved = false;
		let bodyController: ReadableStreamDefaultController<Uint8Array> | null = null;
		let bodyClosed = false;
		let sid = 0;

		const closeBody = (err?: Error) => {
			if (bodyClosed) return;
			bodyClosed = true;
			if (!bodyController) return;
			try {
				if (err) bodyController.error(err);
				else bodyController.close();
			} catch {
				// ignore
			}
		};

		const bodyStream = new ReadableStream<Uint8Array>({
			start: (controller) => {
				bodyController = controller;
			},
			cancel: () => {
				bodyClosed = true;
				if (sid > 0) this.client.closeStream(sid, CLOSE_VOLUNTARY);
			},
		});

		const responsePromise = new Promise<TransferrableResponse>((resolve, reject) => {
			const onAbort = () => {
				if (sid > 0) this.client.closeStream(sid, CLOSE_VOLUNTARY);
				const err = new Error('Request aborted');
				if (!headResolved) {
					headResolved = true;
					reject(err);
				}
				closeBody(err);
			};
			if (signal) signal.addEventListener('abort', onAbort, { once: true });

			sid = this.client.openStream(STREAM_HTTP, remote.hostname, port, {
				onData: (chunk) => {
					rxAcc = concatU8(rxAcc, chunk);
					let off = 0;
					while (rxAcc.byteLength - off >= 5) {
						const tlvType = rxAcc[off] ?? 0;
						const tlvLen = readU32LE(rxAcc, off + 1);
						if (rxAcc.byteLength - off < 5 + tlvLen) break;
						const payload = rxAcc.subarray(off + 5, off + 5 + tlvLen);
						off += 5 + tlvLen;

						if (tlvType === TLV_RESP_HEAD && !headResolved) {
							try {
								const parsed = decodeThttpRespHead(payload);
								headResolved = true;
								if (signal) signal.removeEventListener('abort', onAbort);
								if (parsed.endStream) closeBody();
								resolve({
									status: parsed.status,
									statusText: '',
									headers: parsed.headers,
									body: bodyStream,
									httpVersion: 'h3',
								});
							} catch (err) {
								headResolved = true;
								reject(err instanceof Error ? err : new Error(String(err)));
							}
						} else if (tlvType === TLV_RESP_BODY) {
							if (!bodyClosed && bodyController && payload.byteLength > 0) {
								bodyController.enqueue(payload.slice());
							}
						} else if (tlvType === TLV_RESP_END) {
							closeBody();
						} else if (tlvType === TLV_ERROR) {
							const msg = textDecoder.decode(payload) || 'thttp upstream error';
							const err = new Error(msg);
							if (!headResolved) {
								headResolved = true;
								reject(err);
							}
							closeBody(err);
						}
					}
					if (off > 0) rxAcc = rxAcc.slice(off);
				},
				onClose: (reason) => {
					if (signal) signal.removeEventListener('abort', onAbort);
					if (!headResolved) {
						headResolved = true;
						if (reason === CLOSE_BLOCKED) {
							reject(new Error('THTTP_REFUSED'));
						} else {
							reject(new Error(`thttp stream closed before response head (0x${reason.toString(16)})`));
						}
					}
					closeBody();
				},
			});
		});

		await this.client.sendStreamData(sid, encodeThttpReqHead(remote, method, headers, endInHead));
		if (bodyBytes && bodyBytes.byteLength > 0) {
			for (let off = 0; off < bodyBytes.byteLength; off += BODY_CHUNK_SIZE) {
				const slice = bodyBytes.subarray(off, Math.min(off + BODY_CHUNK_SIZE, bodyBytes.byteLength));
				await this.client.sendStreamData(sid, encodeTlv(TLV_REQ_BODY, slice));
			}
			await this.client.sendStreamData(sid, encodeTlv(TLV_REQ_END, new Uint8Array(0)));
		}

		return responsePromise;
	}

	private async requestHttp1Tcp(
		remote: URL,
		method: string,
		body: BodyInit | null,
		headers: RawHeaders,
		signal: AbortSignal | undefined,
		allowReuse: boolean = true,
	): Promise<TransferrableResponse> {
		const port = remote.port ? Number(remote.port) : 80;
		const bodyBytes = await readBodyBytes(body);
		const pathStr = (remote.pathname || '/') + (remote.search || '');
		const hostHeader = remote.port ? `${remote.hostname}:${remote.port}` : remote.hostname;

		let headStr = `${method.toUpperCase()} ${pathStr} HTTP/1.1\r\n`;
		let hasHost = false;
		let hasCL = false;
		for (const [k, v] of headers) {
			const kl = k.toLowerCase();
			if (HOP_BY_HOP.has(kl)) continue;
			if (kl === 'host') hasHost = true;
			if (kl === 'content-length') hasCL = true;
			headStr += `${k}: ${v}\r\n`;
		}
		if (!hasHost) headStr += `Host: ${hostHeader}\r\n`;
		if (bodyBytes && bodyBytes.byteLength > 0 && !hasCL) {
			headStr += `Content-Length: ${bodyBytes.byteLength}\r\n`;
		}
		headStr += 'Connection: keep-alive\r\n\r\n';

		const originKey = `${remote.hostname.toLowerCase()}:${port}`;
		let acc = new Uint8Array(0);
		let headDone = false;
		let isChunked = false;
		let contentLen = -1;
		let keepAlive = true;
		let receivedBody = 0;
		let chunkAcc = new Uint8Array(0);
		let bodyController: ReadableStreamDefaultController<Uint8Array> | null = null;
		let bodyClosed = false;
		let sid = 0;
		let reused = false;
		let released = false;

		const parkOrCloseStream = (reusable: boolean) => {
			if (released || sid <= 0) return;
			released = true;
			const curSid = sid;
			if (reusable && keepAlive && this.ready) {
				let list = this.kaPool.get(originKey);
				if (!list) {
					list = [];
					this.kaPool.set(originKey, list);
				}
				if (list.length < 8) {
					const slot = {
						sid: curSid,
						idleSince: Date.now(),
						setHandlers: (h: WispStreamHandlers) => this.client.setStreamHandlers(curSid, h),
					};
					this.client.setStreamHandlers(curSid, {
						onData: () => {
							// Unexpected data while idle -> evict and close.
							const idx = list!.indexOf(slot);
							if (idx >= 0) list!.splice(idx, 1);
							this.client.closeStream(curSid, CLOSE_VOLUNTARY);
						},
						onClose: () => {
							const idx = list!.indexOf(slot);
							if (idx >= 0) list!.splice(idx, 1);
						},
					});
					list.push(slot);
					return;
				}
			}
			this.client.closeStream(curSid, CLOSE_VOLUNTARY);
		};

		const closeBody = (err?: Error) => {
			if (bodyClosed) return;
			bodyClosed = true;
			if (!bodyController) return;
			try {
				if (err) bodyController.error(err);
				else bodyController.close();
			} catch {
				// ignore
			}
		};

		const pushBody = (data: Uint8Array) => {
			if (bodyClosed || data.byteLength === 0) return;
			if (!isChunked) {
				let slice = data;
				if (contentLen >= 0) {
					const rem = contentLen - receivedBody;
					if (rem <= 0) {
						closeBody();
						return;
					}
					if (slice.byteLength > rem) slice = slice.subarray(0, rem);
				}
				receivedBody += slice.byteLength;
				if (bodyController) bodyController.enqueue(slice);
				if (contentLen >= 0 && receivedBody >= contentLen) {
					closeBody();
					parkOrCloseStream(true);
				}
				return;
			}
			// Incremental HTTP/1.1 chunked decoder.
			chunkAcc = concatU8(chunkAcc, data);
			for (;;) {
				let crlf = -1;
				for (let i = 0; i + 1 < chunkAcc.byteLength; i++) {
					if (chunkAcc[i] === 13 && chunkAcc[i + 1] === 10) {
						crlf = i;
						break;
					}
				}
				if (crlf < 0) break;
				const sizeLine = textDecoder.decode(chunkAcc.subarray(0, crlf)).split(';')[0]?.trim() ?? '';
				const chunkSize = parseInt(sizeLine, 16);
				if (!Number.isFinite(chunkSize) || chunkSize < 0) {
					closeBody(new Error('invalid chunked encoding'));
					return;
				}
				if (chunkSize === 0) {
					closeBody();
					parkOrCloseStream(true);
					return;
				}
				if (chunkAcc.byteLength < crlf + 2 + chunkSize + 2) break;
				const payload = chunkAcc.slice(crlf + 2, crlf + 2 + chunkSize);
				if (bodyController) bodyController.enqueue(payload);
				chunkAcc = chunkAcc.slice(crlf + 2 + chunkSize + 2);
			}
		};

		const bodyStream = new ReadableStream<Uint8Array>({
			start: (controller) => {
				bodyController = controller;
			},
			cancel: () => {
				bodyClosed = true;
				parkOrCloseStream(false);
			},
		});

		const respPromise = new Promise<TransferrableResponse>((resolve, reject) => {
			const onAbort = () => {
				parkOrCloseStream(false);
				const err = new Error('Request aborted');
				if (!headDone) {
					headDone = true;
					reject(err);
				}
				closeBody(err);
			};
			if (signal) signal.addEventListener('abort', onAbort, { once: true });

			const handlers: WispStreamHandlers = {
				onData: (chunk) => {
					if (!headDone) {
						acc = concatU8(acc, chunk);
						const end = findCrlfCrlf(acc);
						if (end < 0) return;
						headDone = true;
						if (signal) signal.removeEventListener('abort', onAbort);
						const headText = textDecoder.decode(acc.subarray(0, end - 4));
						const lines = headText.split('\r\n');
						const statusLine = lines[0] ?? 'HTTP/1.1 502 Bad Gateway';
						const m = /^HTTP\/\d\.\d\s+(\d{3})\s*(.*)$/.exec(statusLine);
						const status = m ? Number(m[1]) : 502;
						const statusText = m ? (m[2] ?? '') : '';
						const respHeaders: RawHeaders = [];
						for (let i = 1; i < lines.length; i++) {
							const line = lines[i]!;
							const idx = line.indexOf(':');
							if (idx <= 0) continue;
							const k = line.slice(0, idx).trim();
							const v = line.slice(idx + 1).trim();
							respHeaders.push([k, v]);
							const kl = k.toLowerCase();
							if (kl === 'transfer-encoding' && v.toLowerCase().includes('chunked')) isChunked = true;
							else if (kl === 'content-length') {
								const parsed = Number(v);
								if (Number.isFinite(parsed) && parsed >= 0) contentLen = parsed;
							} else if (kl === 'connection' && v.toLowerCase().includes('close')) {
								keepAlive = false;
							}
						}
						if (!isChunked && contentLen < 0) keepAlive = false;
						const tail = acc.subarray(end);
						acc = new Uint8Array(0);
						const noBody = method.toUpperCase() === 'HEAD' || status === 204 || status === 304 || contentLen === 0;
						if (noBody) {
							closeBody();
							parkOrCloseStream(true);
						}
						resolve({
							status,
							statusText,
							headers: respHeaders,
							body: bodyStream,
							httpVersion: 'http/1.1',
						});
						if (!noBody && tail.byteLength > 0) pushBody(tail);
					} else {
						pushBody(chunk);
					}
				},
				onClose: (reason) => {
					released = true;
					if (signal) signal.removeEventListener('abort', onAbort);
					if (!headDone) {
						headDone = true;
						reject(new Error(`HTTP/1.1 stream closed before response head (0x${reason.toString(16)})`));
					}
					closeBody();
				},
			};

			// Pop a warm idle keep-alive Wisp TCP stream for this origin if available.
			if (allowReuse) {
				const list = this.kaPool.get(originKey);
				const now = Date.now();
				while (list && list.length > 0) {
					const slot = list.pop()!;
					if (now - slot.idleSince > 30000) {
						this.client.closeStream(slot.sid, CLOSE_VOLUNTARY);
						continue;
					}
					if (this.client.setStreamHandlers(slot.sid, handlers)) {
						sid = slot.sid;
						reused = true;
						break;
					}
				}
			}
			if (sid <= 0) {
				sid = this.client.openStream(STREAM_TCP, remote.hostname, port, handlers);
			}
		});

		// Suppress unhandled rejection if sendStreamData fails before we await respPromise.
		respPromise.catch(() => {});
		try {
			await this.client.sendStreamData(sid, textEncoder.encode(headStr));
			if (bodyBytes && bodyBytes.byteLength > 0) {
				for (let off = 0; off < bodyBytes.byteLength; off += BODY_CHUNK_SIZE) {
					await this.client.sendStreamData(
						sid,
						bodyBytes.subarray(off, Math.min(off + BODY_CHUNK_SIZE, bodyBytes.byteLength)),
					);
				}
			}
			return await respPromise;
		} catch (err) {
			if (reused && !headDone && !signal?.aborted) {
				// Stale keep-alive socket closed by origin before response head: retry once on a fresh stream.
				return this.requestHttp1Tcp(remote, method, body, headers, signal, false);
			}
			throw err;
		}
	}

	private async requestHttp1Tls(
		remote: URL,
		method: string,
		body: BodyInit | null,
		headers: RawHeaders,
		signal: AbortSignal | undefined,
		allowReuse: boolean = true,
	): Promise<TransferrableResponse> {
		const port = remote.port ? Number(remote.port) : 443;
		const bodyBytes = await readBodyBytes(body);
		const pathStr = (remote.pathname || '/') + (remote.search || '');
		const hostHeader = remote.port ? `${remote.hostname}:${remote.port}` : remote.hostname;
		const poolKey = `${this.opts.partition ?? ''}|https://${remote.hostname.toLowerCase()}:${port}`;

		let reqHead = `${method.toUpperCase()} ${pathStr} HTTP/1.1\r\nHost: ${hostHeader}\r\nConnection: keep-alive\r\n`;
		let hasContentLength = false;
		for (const [k, v] of headers) {
			const kl = k.toLowerCase();
			if (kl === 'host' || HOP_BY_HOP.has(kl)) continue;
			if (kl === 'content-length') hasContentLength = true;
			reqHead += `${k}: ${v}\r\n`;
		}
		if (bodyBytes && bodyBytes.byteLength > 0 && !hasContentLength) {
			reqHead += `Content-Length: ${bodyBytes.byteLength}\r\n`;
		}
		reqHead += '\r\n';
		const headBytes = textEncoder.encode(reqHead);

		let tls: WasmTlsStream | null = null;
		let reused = false;
		const now = Date.now();
		if (allowReuse) {
			const list = this.tlsKaPool.get(poolKey);
			while (list && list.length > 0) {
				const slot = list.pop()!;
				if (now - slot.idleSince < 45_000) {
					tls = slot.tls;
					reused = true;
					break;
				}
				slot.tls.close();
			}
		}
		if (!tls) {
			tls = await this.openTlsStream(remote.hostname, port, false);
		}
		const activeTls = tls;

		let acc = new Uint8Array(0);
		let headDone = false;
		let bodyClosed = false;
		let bodyController: ReadableStreamDefaultController<Uint8Array> | null = null;
		let isChunked = false;
		let contentLength = -1;
		let bodyRead = 0;
		let connClose = false;
		let chunkNeed = -1;

		const finishBody = (err?: Error, reusable: boolean = false) => {
			if (bodyClosed) return;
			bodyClosed = true;
			if (reusable && !err && !connClose && !signal?.aborted) {
				activeTls.setHandlers(
					() => {},
					() => {
						const list = this.tlsKaPool.get(poolKey);
						if (list) {
							const idx = list.findIndex((x) => x.tls === activeTls);
							if (idx >= 0) list.splice(idx, 1);
						}
					},
				);
				let list = this.tlsKaPool.get(poolKey);
				if (!list) {
					list = [];
					this.tlsKaPool.set(poolKey, list);
				}
				if (list.length < 6) {
					list.push({ tls: activeTls, idleSince: Date.now() });
				} else {
					activeTls.close();
				}
			} else {
				activeTls.close();
			}
			try {
				if (err) bodyController?.error(err);
				else bodyController?.close();
			} catch {
				// ignore
			}
		};

		const bodyStream = new ReadableStream<Uint8Array>({
			start: (c) => {
				bodyController = c;
			},
			cancel: () => {
				finishBody(undefined, false);
			},
		});

		const drainBody = () => {
			if (bodyClosed) return;
			if (isChunked) {
				for (;;) {
					if (chunkNeed < 0) {
						let crlf = -1;
						for (let i = 0; i + 1 < acc.byteLength; i++) {
							if (acc[i] === 13 && acc[i + 1] === 10) {
								crlf = i;
								break;
							}
						}
						if (crlf < 0) return;
						const sizeLine = textDecoder.decode(acc.subarray(0, crlf)).split(';')[0]?.trim() ?? '';
						const sz = Number.parseInt(sizeLine, 16);
						if (!Number.isFinite(sz) || sz < 0) {
							finishBody(new Error('Invalid chunked encoding'));
							return;
						}
						acc = acc.slice(crlf + 2);
						if (sz === 0) {
							finishBody(undefined, true);
							return;
						}
						chunkNeed = sz;
					}
					if (acc.byteLength < chunkNeed + 2) return;
					const piece = acc.slice(0, chunkNeed);
					acc = acc.slice(chunkNeed + 2);
					chunkNeed = -1;
					if (piece.byteLength > 0) bodyController?.enqueue(piece);
				}
			} else if (contentLength >= 0) {
				const rem = contentLength - bodyRead;
				if (rem <= 0) {
					finishBody(undefined, true);
					return;
				}
				if (acc.byteLength > 0) {
					const take = Math.min(rem, acc.byteLength);
					const piece = acc.slice(0, take);
					acc = acc.slice(take);
					bodyRead += take;
					bodyController?.enqueue(piece);
					if (bodyRead >= contentLength) finishBody(undefined, true);
				}
			} else if (acc.byteLength > 0) {
				const piece = acc;
				acc = new Uint8Array(0);
				bodyController?.enqueue(piece);
			}
		};

		const respPromise = new Promise<TransferrableResponse>((resolve, reject) => {
			const onAbort = () => {
				const err = new Error('Request aborted');
				if (!headDone) {
					headDone = true;
					reject(err);
				}
				finishBody(err, false);
			};
			if (signal) signal.addEventListener('abort', onAbort, { once: true });

			activeTls.setHandlers(
				(chunk) => {
					acc = concatU8(acc, chunk);
					if (!headDone) {
						const end = findCrlfCrlf(acc);
						if (end < 0) return;
						const headText = textDecoder.decode(acc.subarray(0, end - 4));
						acc = acc.slice(end);
						const lines = headText.split('\r\n');
						const statusLine = lines[0] ?? '';
						const m = /^HTTP\/\d\.\d\s+(\d{3})\s*(.*)$/.exec(statusLine);
						if (!m) {
							headDone = true;
							reject(new Error(`Invalid HTTPS response: ${statusLine}`));
							finishBody(new Error('Invalid HTTPS response'), false);
							return;
						}
						const status = Number(m[1]);
						const statusText = m[2] ?? '';
						const respHeaders: RawHeaders = [];
						for (let i = 1; i < lines.length; i++) {
							const line = lines[i]!;
							const idx = line.indexOf(':');
							if (idx <= 0) continue;
							const k = line.slice(0, idx).trim();
							const v = line.slice(idx + 1).trim();
							respHeaders.push([k, v]);
							const kl = k.toLowerCase();
							if (kl === 'transfer-encoding' && v.toLowerCase().includes('chunked')) isChunked = true;
							else if (kl === 'content-length') contentLength = Number(v);
							else if (kl === 'connection' && v.toLowerCase().includes('close')) connClose = true;
						}
						headDone = true;
						if (signal) signal.removeEventListener('abort', onAbort);
						const noBody = method.toUpperCase() === 'HEAD' || status === 204 || status === 304 || contentLength === 0;
						if (noBody) finishBody(undefined, true);
						resolve({
							status,
							statusText,
							headers: respHeaders,
							body: bodyStream,
							httpVersion: activeTls.alpn,
						});
						if (!noBody) drainBody();
					} else {
						drainBody();
					}
				},
				() => {
					if (signal) signal.removeEventListener('abort', onAbort);
					if (!headDone) {
						headDone = true;
						reject(new Error('E2E TLS stream closed before response head'));
					}
					finishBody(undefined, false);
				},
			);
		});
		respPromise.catch(() => {});

		try {
			await activeTls.send(headBytes);
			if (bodyBytes && bodyBytes.byteLength > 0) {
				await activeTls.send(bodyBytes);
			}
			return await respPromise;
		} catch (err) {
			if (reused && !headDone && !signal?.aborted) {
				return this.requestHttp1Tls(remote, method, body, headers, signal, false);
			}
			throw err;
		}
	}

	connect(
		url: URL,
		protocols: string[],
		requestHeaders: RawHeaders,
		onopen: (protocol: string, extensions: string) => void,
		onmessage: (data: WebSocketDataType) => void,
		onclose: (code: number, reason: string) => void,
		onerror: (error: string) => void,
	): [(data: WebSocketDataType) => void, (code: number, reason: string) => void] {
		const isTls = url.protocol === 'wss:';
		if (isTls && this.opts.fallback) {
			return this.opts.fallback.connect(url, protocols, requestHeaders, onopen, onmessage, onclose, onerror);
		}

		const port = url.port ? Number(url.port) : isTls ? 443 : 80;
		const pathStr = (url.pathname || '/') + (url.search || '');
		const hostHeader = url.port ? `${url.hostname}:${url.port}` : url.hostname;
		const wsKey = encodeBase64(randomBytes(16));

		let reqStr =
			`GET ${pathStr} HTTP/1.1\r\n` +
			`Host: ${hostHeader}\r\n` +
			`Upgrade: websocket\r\n` +
			`Connection: Upgrade\r\n` +
			`Sec-WebSocket-Key: ${wsKey}\r\n` +
			`Sec-WebSocket-Version: 13\r\n`;
		if (protocols.length > 0) {
			reqStr += `Sec-WebSocket-Protocol: ${protocols.join(', ')}\r\n`;
		}
		for (const [k, v] of requestHeaders) {
			const kl = k.toLowerCase();
			if (
				kl === 'host' ||
				kl === 'upgrade' ||
				kl === 'connection' ||
				kl === 'sec-websocket-key' ||
				kl === 'sec-websocket-version' ||
				kl === 'sec-websocket-protocol'
			) {
				continue;
			}
			reqStr += `${k}: ${v}\r\n`;
		}
		reqStr += '\r\n';

		let acc = new Uint8Array(0);
		let upgraded = false;
		let closed = false;
		let sid = 0;
		let tlsStream: WasmTlsStream | null = null;
		const sendRaw = (bytes: Uint8Array): Promise<void> => {
			if (tlsStream) return tlsStream.send(bytes);
			if (sid > 0) return this.client.sendStreamData(sid, bytes);
			return Promise.resolve();
		};
		const closeRaw = () => {
			if (tlsStream) {
				tlsStream.close();
				tlsStream = null;
			} else if (sid > 0) {
				this.client.closeStream(sid, CLOSE_VOLUNTARY);
				sid = 0;
			}
		};

		const parseFrames = () => {
			while (acc.byteLength >= 2) {
				const b0 = acc[0] ?? 0;
				const b1 = acc[1] ?? 0;
				const opcode = b0 & 0x0f;
				const masked = (b1 & 0x80) !== 0;
				let plen = b1 & 0x7f;
				let off = 2;
				if (plen === 126) {
					if (acc.byteLength < 4) return;
					plen = ((acc[2] ?? 0) << 8) | (acc[3] ?? 0);
					off = 4;
				} else if (plen === 127) {
					if (acc.byteLength < 10) return;
					const hi = readU32LE(new Uint8Array([acc[5] ?? 0, acc[4] ?? 0, acc[3] ?? 0, acc[2] ?? 0]), 0);
					const lo = readU32LE(new Uint8Array([acc[9] ?? 0, acc[8] ?? 0, acc[7] ?? 0, acc[6] ?? 0]), 0);
					plen = hi * 0x100000000 + lo;
					off = 10;
				}
				const maskLen = masked ? 4 : 0;
				if (acc.byteLength < off + maskLen + plen) return;
				const payload = acc.slice(off + maskLen, off + maskLen + plen);
				if (masked) {
					const m = acc.subarray(off, off + 4);
					for (let i = 0; i < payload.byteLength; i++) {
						payload[i] = (payload[i] ?? 0) ^ (m[i & 3] ?? 0);
					}
				}
				acc = acc.slice(off + maskLen + plen);

				if (opcode === 0x01) {
					onmessage(textDecoder.decode(payload));
				} else if (opcode === 0x02) {
					onmessage(payload.buffer.slice(payload.byteOffset, payload.byteOffset + payload.byteLength));
				} else if (opcode === 0x09) {
					void sendRaw(buildMaskedWsFrame(0x0a, payload)).catch(() => {});
				} else if (opcode === 0x08) {
					let code = 1000;
					let reason = '';
					if (payload.byteLength >= 2) {
						code = ((payload[0] ?? 0) << 8) | (payload[1] ?? 0);
						reason = textDecoder.decode(payload.subarray(2));
					}
					if (!closed) {
						closed = true;
						closeRaw();
						onclose(code, reason);
					}
					return;
				}
			}
		};

		const onChunk = (chunk: Uint8Array) => {
			acc = concatU8(acc, chunk);
			if (!upgraded) {
				const end = findCrlfCrlf(acc);
				if (end < 0) return;
				const headText = textDecoder.decode(acc.subarray(0, end - 4));
				const lines = headText.split('\r\n');
				if (!lines[0]?.includes(' 101 ')) {
					if (!closed) {
						closed = true;
						closeRaw();
						onerror(`WebSocket upgrade failed: ${lines[0] ?? 'unknown'}`);
					}
					return;
				}
				let proto = '';
				let exts = '';
				for (let i = 1; i < lines.length; i++) {
					const l = lines[i]!;
					const idx = l.indexOf(':');
					if (idx <= 0) continue;
					const k = l.slice(0, idx).trim().toLowerCase();
					const v = l.slice(idx + 1).trim();
					if (k === 'sec-websocket-protocol') proto = v;
					else if (k === 'sec-websocket-extensions') exts = v;
				}
				upgraded = true;
				acc = acc.slice(end);
				onopen(proto, exts);
			}
			if (upgraded && acc.byteLength > 0) parseFrames();
		};
		const onUnderlyingClose = () => {
			if (!closed) {
				closed = true;
				onclose(1006, 'connection closed');
			}
		};

		if (isTls) {
			void this.openTlsStream(url.hostname, port, false)
				.then((t) => {
					if (closed) {
						t.close();
						return;
					}
					tlsStream = t;
					t.setHandlers(onChunk, onUnderlyingClose);
					return t.send(textEncoder.encode(reqStr));
				})
				.catch((err) => {
					if (!closed) {
						closed = true;
						onerror(err instanceof Error ? err.message : String(err));
					}
				});
		} else {
			sid = this.client.openStream(STREAM_TCP, url.hostname, port, {
				onData: onChunk,
				onClose: onUnderlyingClose,
			});
			void this.client.sendStreamData(sid, textEncoder.encode(reqStr)).catch((err) => {
				if (!closed) {
					closed = true;
					onerror(err instanceof Error ? err.message : String(err));
				}
			});
		}

		const send = (data: WebSocketDataType) => {
			if (closed || (!tlsStream && sid <= 0)) return;
			if (typeof data === 'string') {
				void sendRaw(buildMaskedWsFrame(0x01, textEncoder.encode(data))).catch(() => {});
			} else if (data instanceof ArrayBuffer) {
				void sendRaw(buildMaskedWsFrame(0x02, new Uint8Array(data))).catch(() => {});
			} else if (typeof Blob !== 'undefined' && data instanceof Blob) {
				void data.arrayBuffer().then((ab) => {
					if (!closed && (tlsStream || sid > 0)) {
						void sendRaw(buildMaskedWsFrame(0x02, new Uint8Array(ab))).catch(() => {});
					}
				});
			}
		};

		const close = (code: number, reason: string) => {
			if (closed) return;
			closed = true;
			const rbytes = textEncoder.encode(reason || '');
			const payload = new Uint8Array(2 + rbytes.byteLength);
			payload[0] = (code >>> 8) & 0xff;
			payload[1] = code & 0xff;
			payload.set(rbytes, 2);
			if (tlsStream || sid > 0) {
				void sendRaw(buildMaskedWsFrame(0x08, payload)).finally(() => {
					closeRaw();
					onclose(code, reason || '');
				});
			} else {
				onclose(code, reason || '');
			}
		};

		return [send, close];
	}
}

export interface DedicatedUdpSocket {
	readonly carrier: 'webtransport' | 'websocket';
	send: (datagram: Uint8Array) => void;
	/** 0-RTT lobby/port switch via 2-byte [port u16 LE] control message. */
	switchPort: (port: number) => void;
	close: () => void;
}

/**
 * Open a 0-byte-overhead dedicated raw UDP protocol socket (e.g. `https://play.krunk.io/knet/?port=21015`),
 * bypassing Wisp multiplexing/framing completely. Uses WebTransport QUIC DATAGRAM when available
 * and automatically falls back to binary WebSocket frames on Safari / UDP-blocked networks.
 */
export async function openDedicatedUdp(
	endpointUrl: string,
	port: number,
	handlers: {
		onDatagram: (pkt: Uint8Array) => void;
		onClose?: (reason: string) => void;
	},
	opts?: { timeoutMs?: number; webTransport?: boolean },
): Promise<DedicatedUdpSocket> {
	const u = new URL(endpointUrl);
	u.searchParams.set('port', String(port));
	const timeoutMs = opts?.timeoutMs ?? 3000;

	type WTDatagramCtor = new (url: string) => {
		ready: Promise<void>;
		closed: Promise<unknown>;
		close: () => void;
		datagrams: {
			readable: ReadableStream<Uint8Array>;
			writable: WritableStream<Uint8Array>;
		};
		createBidirectionalStream: () => Promise<{
			writable: WritableStream<Uint8Array>;
		}>;
	};
	const WT = (globalThis as unknown as { WebTransport?: WTDatagramCtor }).WebTransport;
	if (opts?.webTransport !== false && typeof WT === 'function') {
		try {
			const wtUrl = u.href.replace(/^wss:\/\//, 'https://').replace(/^ws:\/\//, 'http://');
			const wt = new WT(wtUrl);
			await Promise.race([
				wt.ready,
				new Promise<never>((_, rej) => setTimeout(() => rej(new Error('WT timeout')), timeoutMs)),
			]);
			const dgramWriter = wt.datagrams.writable.getWriter();
			const dgramReader = wt.datagrams.readable.getReader();
			const ctrlStream = await wt.createBidirectionalStream();
			const ctrlWriter = ctrlStream.writable.getWriter();
			let closed = false;
			void (async () => {
				try {
					for (;;) {
						const { done, value } = await dgramReader.read();
						if (done) break;
						if (value && value.byteLength > 0) handlers.onDatagram(value);
					}
				} finally {
					if (!closed) {
						closed = true;
						handlers.onClose?.('webtransport closed');
					}
				}
			})();
			return {
				carrier: 'webtransport',
				send: (pkt: Uint8Array) => {
					if (!closed) void dgramWriter.write(pkt).catch(() => {});
				},
				switchPort: (newPort: number) => {
					if (closed) return;
					const b = new Uint8Array(2);
					b[0] = newPort & 0xff;
					b[1] = (newPort >>> 8) & 0xff;
					void ctrlWriter.write(b).catch(() => {});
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
			};
		} catch {
			// Fall back to binary WebSocket for Safari / UDP-blocked networks.
		}
	}

	const WS = (globalThis as unknown as { WebSocket?: typeof WebSocket }).WebSocket;
	if (typeof WS !== 'function') throw new Error('WebSocket unavailable');
	const wsUrl = u.href.replace(/^https:\/\//, 'wss://').replace(/^http:\/\//, 'ws://');
	const ws = new WS(wsUrl);
	ws.binaryType = 'arraybuffer';
	await new Promise<void>((res, rej) => {
		const t = setTimeout(() => {
			try {
				ws.close();
			} catch {
				// ignore
			}
			rej(new Error('WS timeout'));
		}, timeoutMs);
		ws.onopen = () => {
			clearTimeout(t);
			res();
		};
		ws.onerror = () => {
			clearTimeout(t);
			rej(new Error(`WS connect failed: ${wsUrl}`));
		};
	});
	let closed = false;
	ws.onmessage = (ev: MessageEvent) => {
		if (ev.data instanceof ArrayBuffer) handlers.onDatagram(new Uint8Array(ev.data));
		else if (ArrayBuffer.isView(ev.data)) {
			handlers.onDatagram(new Uint8Array(ev.data.buffer, ev.data.byteOffset, ev.data.byteLength));
		}
	};
	ws.onclose = (ev: CloseEvent) => {
		if (!closed) {
			closed = true;
			handlers.onClose?.(ev.reason || `ws closed (${ev.code})`);
		}
	};
	return {
		carrier: 'websocket',
		send: (pkt: Uint8Array) => {
			if (!closed && ws.readyState === 1) ws.send(pkt as Uint8Array<ArrayBuffer>);
		},
		switchPort: (newPort: number) => {
			if (closed || ws.readyState !== 1) return;
			const b = new Uint8Array(2);
			b[0] = newPort & 0xff;
			b[1] = (newPort >>> 8) & 0xff;
			ws.send(b);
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
	};
}

export { WispClient } from './wisp-client.js';
export type { WispCarrierFactory, WispCapabilities, WispClientOptions, WispPipe } from './wisp-client.js';
export default HolyWispTransport;
