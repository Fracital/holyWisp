/**
 * Lazy WASM E2E TLS 1.3/1.2 engine loader (`holywisp_tls.wasm` + `holywisp_tls.simd.wasm`).
 *
 * Zero SharedArrayBuffer, zero COOP/COEP, automatic SIMD128 detection with non-SIMD baseline
 * fallback for iOS/macOS Safari, Android, and older WebViews. Instantiated lazily ONLY when
 * an E2E `https://`, `wss://`, or `connect_tls()` connection is requested.
 */

export interface WispTcpAdapter {
  send(chunk: Uint8Array): Promise<void>;
  close(): void;
  setHandlers(onData: (chunk: Uint8Array) => void, onClose: (reason: number) => void): void;
}

interface TlsWasmExports {
  memory: WebAssembly.Memory;
  hw_alloc(len: number): number;
  hw_dealloc(ptr: number, len: number): void;
  hw_tls_new(hostPtr: number, hostLen: number, alpnFlags: number, echPtr: number, echLen: number): number;
  hw_tls_free(id: number): void;
  hw_tls_feed_net(id: number, ptr: number, len: number): number;
  hw_tls_pull_net(id: number, outPtr: number, outCap: number): number;
  hw_tls_write_app(id: number, ptr: number, len: number): number;
  hw_tls_read_app(id: number, outPtr: number, outCap: number): number;
  hw_tls_is_handshaking(id: number): number;
  hw_tls_alpn(id: number): number;
  hw_tls_close(id: number): void;
  hw_tls_last_error(id: number, outPtr: number, outCap: number): number;
}

export interface WasmTlsLoadOptions {
  /** Override URL or path to the non-SIMD .wasm binary. */
  wasmUrl?: string;
  /** Override URL or path to the SIMD128 .wasm binary. */
  wasmSimdUrl?: string;
  /** Pre-loaded WASM bytes (skips fetch/fs completely). */
  wasmBytes?: Uint8Array | ArrayBuffer;
}

const enc = new TextEncoder();
const dec = new TextDecoder();

// Minimal valid WASM module containing a v128.const instruction to detect SIMD128 support.
const SIMD_PROBE = new Uint8Array([
  0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00, 0x01, 0x05, 0x01, 0x60, 0x00, 0x01, 0x7b, 0x03,
  0x02, 0x01, 0x00, 0x0a, 0x0a, 0x01, 0x08, 0x00, 0x41, 0x00, 0xfd, 0x0f, 0x26, 0x0b,
]);

let simdSupportedCache: boolean | null = null;
export function hasWasmSimd(): boolean {
  if (simdSupportedCache !== null) return simdSupportedCache;
  try {
    simdSupportedCache = typeof WebAssembly !== 'undefined' && WebAssembly.validate(SIMD_PROBE);
  } catch {
    simdSupportedCache = false;
  }
  return simdSupportedCache;
}

let cachedExportsPromise: Promise<TlsWasmExports> | null = null;

function fillRandom(dst: Uint8Array): number {
  const c = (globalThis as { crypto?: Crypto }).crypto;
  if (c && typeof c.getRandomValues === 'function') {
    for (let off = 0; off < dst.length; off += 65536) {
      const take = Math.min(65536, dst.length - off);
      const tmp = new Uint8Array(take);
      c.getRandomValues(tmp);
      dst.set(tmp, off);
    }
    return 0;
  }
  return -1;
}

async function loadWasmBytes(opts?: WasmTlsLoadOptions): Promise<ArrayBuffer | Uint8Array> {
  if (opts?.wasmBytes) return opts.wasmBytes;
  const useSimd = hasWasmSimd();
  const filename = useSimd ? 'holywisp_tls.simd.wasm' : 'holywisp_tls.wasm';
  const overrideUrl = useSimd ? (opts?.wasmSimdUrl ?? opts?.wasmUrl) : opts?.wasmUrl;

  if (overrideUrl) {
    const res = await fetch(overrideUrl);
    if (!res.ok) throw new Error(`Failed to fetch WASM TLS (${res.status}): ${overrideUrl}`);
    return await res.arrayBuffer();
  }

  // Node.js fallback: read directly from ../wasm/<filename>
  if (typeof process !== 'undefined' && process.versions?.node) {
    const fs = await import('node:fs/promises');
    const path = await import('node:path');
    const url = await import('node:url');
    const dir = path.dirname(url.fileURLToPath(import.meta.url));
    const wasmPath = path.resolve(dir, '..', 'wasm', filename);
    return await fs.readFile(wasmPath);
  }

  // Browser default: relative to module URL (`../wasm/<filename>`).
  const resolved = new URL(`../wasm/${filename}`, import.meta.url).toString();
  const res = await fetch(resolved);
  if (!res.ok) throw new Error(`Failed to fetch WASM TLS (${res.status}): ${resolved}`);
  return await res.arrayBuffer();
}

export function loadTlsWasm(opts?: WasmTlsLoadOptions): Promise<TlsWasmExports> {
  if (cachedExportsPromise) return cachedExportsPromise;
  cachedExportsPromise = (async () => {
    const bytes = await loadWasmBytes(opts);
    let memRef: WebAssembly.Memory | null = null;
    const imports: WebAssembly.Imports = {
      env: {
        hw_random(ptr: number, len: number): number {
          if (!memRef) return -1;
          const view = new Uint8Array(memRef.buffer, ptr, len);
          return fillRandom(view);
        },
        hw_now_ms(): number {
          return Date.now();
        },
      },
    };
    const { instance } = await WebAssembly.instantiate(bytes as BufferSource, imports);
    const exports = instance.exports as unknown as TlsWasmExports;
    memRef = exports.memory;
    return exports;
  })();
  cachedExportsPromise.catch(() => {
    cachedExportsPromise = null;
  });
  return cachedExportsPromise;
}

const SCRATCH_CAP = 32768;

/**
 * Full E2E encrypted TLS 1.3/1.2 stream running inside WASM (`rustls` + `webpki-roots`)
 * over a raw `WispTcpStream`.
 */
export class WasmTlsStream {
  readonly tcp: WispTcpAdapter;
  private wasm: TlsWasmExports;
  private id: number;
  private scratchPtr: number;
  private onDataCb: ((chunk: Uint8Array) => void) | null = null;
  private onCloseCb: ((reason: number) => void) | null = null;
  private closed = false;
  private hsResolve: (() => void) | null = null;
  private hsReject: ((err: Error) => void) | null = null;
  readonly ready: Promise<void>;
  alpn: '1.1' | '2' = '1.1';

  constructor(
    tcp: WispTcpAdapter,
    wasm: TlsWasmExports,
    host: string,
    offerH2: boolean,
    echConfig?: Uint8Array | null,
  ) {
    this.tcp = tcp;
    this.wasm = wasm;
    this.scratchPtr = wasm.hw_alloc(SCRATCH_CAP);

    const hostBytes = enc.encode(host);
    const hostPtr = wasm.hw_alloc(hostBytes.length);
    new Uint8Array(wasm.memory.buffer, hostPtr, hostBytes.length).set(hostBytes);

    let echPtr = 0;
    let echLen = 0;
    if (echConfig && echConfig.length > 0) {
      echLen = echConfig.length;
      echPtr = wasm.hw_alloc(echLen);
      new Uint8Array(wasm.memory.buffer, echPtr, echLen).set(echConfig);
    }

    const alpnFlags = offerH2 ? 3 : 2; // bit0=h2, bit1=http/1.1
    this.id = wasm.hw_tls_new(hostPtr, hostBytes.length, alpnFlags, echPtr, echLen);
    wasm.hw_dealloc(hostPtr, hostBytes.length);
    if (echPtr) wasm.hw_dealloc(echPtr, echLen);

    if (this.id === 0) {
      wasm.hw_dealloc(this.scratchPtr, SCRATCH_CAP);
      this.scratchPtr = 0;
      throw new Error(`WASM TLS init failed for ${host}`);
    }

    this.ready = new Promise<void>((resolve, reject) => {
      this.hsResolve = resolve;
      this.hsReject = reject;
    });

    tcp.setHandlers(
      (netData) => this.handleNetData(netData),
      (reason) => this.handleTcpClose(reason),
    );

    // Flush initial ClientHello immediately.
    void this.flushNetOut();
  }

  setHandlers(onData: (chunk: Uint8Array) => void, onClose: (reason: number) => void): void {
    this.onDataCb = onData;
    this.onCloseCb = onClose;
  }

  private lastError(): string {
    if (!this.id || !this.scratchPtr) return 'TLS closed';
    const n = this.wasm.hw_tls_last_error(this.id, this.scratchPtr, 1024);
    if (n <= 0) return 'TLS error';
    return dec.decode(new Uint8Array(this.wasm.memory.buffer, this.scratchPtr, n));
  }

  private async flushNetOut(): Promise<void> {
    if (this.closed || !this.id) return;
    while (!this.closed && this.id) {
      const n = this.wasm.hw_tls_pull_net(this.id, this.scratchPtr, SCRATCH_CAP);
      if (n <= 0) break;
      const chunk = new Uint8Array(this.wasm.memory.buffer, this.scratchPtr, n).slice();
      await this.tcp.send(chunk);
    }
  }

  private handleNetData(netData: Uint8Array): void {
    if (this.closed || !this.id) return;
    let off = 0;
    while (off < netData.length && !this.closed) {
      const take = Math.min(netData.length - off, SCRATCH_CAP);
      new Uint8Array(this.wasm.memory.buffer, this.scratchPtr, take).set(
        netData.subarray(off, off + take),
      );
      const rc = this.wasm.hw_tls_feed_net(this.id, this.scratchPtr, take);
      if (rc < 0) {
        const msg = this.lastError();
        this.fail(new Error(`TLS error: ${msg}`));
        return;
      }
      off += take;
    }

    void this.flushNetOut();

    if (this.hsResolve && this.wasm.hw_tls_is_handshaking(this.id) === 0) {
      this.alpn = this.wasm.hw_tls_alpn(this.id) === 2 ? '2' : '1.1';
      const r = this.hsResolve;
      this.hsResolve = null;
      this.hsReject = null;
      r();
    }

    // Drain any decrypted application plaintext.
    while (!this.closed && this.id) {
      const n = this.wasm.hw_tls_read_app(this.id, this.scratchPtr, SCRATCH_CAP);
      if (n > 0) {
        const plain = new Uint8Array(this.wasm.memory.buffer, this.scratchPtr, n).slice();
        this.onDataCb?.(plain);
      } else if (n === -2) {
        this.close();
        return;
      } else {
        break;
      }
    }
  }

  private handleTcpClose(reason: number): void {
    if (this.closed) return;
    if (this.hsReject) {
      const rej = this.hsReject;
      this.hsResolve = null;
      this.hsReject = null;
      rej(new Error(`TCP closed during TLS handshake (reason=${reason})`));
    }
    this.cleanup();
    this.onCloseCb?.(reason);
  }

  private fail(err: Error): void {
    if (this.hsReject) {
      const rej = this.hsReject;
      this.hsResolve = null;
      this.hsReject = null;
      rej(err);
    }
    this.close();
  }

  async send(plain: Uint8Array): Promise<void> {
    if (this.closed || !this.id) throw new Error('TLS stream closed');
    let off = 0;
    while (off < plain.length) {
      const take = Math.min(plain.length - off, SCRATCH_CAP);
      new Uint8Array(this.wasm.memory.buffer, this.scratchPtr, take).set(
        plain.subarray(off, off + take),
      );
      const rc = this.wasm.hw_tls_write_app(this.id, this.scratchPtr, take);
      if (rc < 0) throw new Error(`TLS write failed: ${this.lastError()}`);
      off += take;
      await this.flushNetOut();
    }
  }

  close(): void {
    if (this.closed) return;
    if (this.id) {
      this.wasm.hw_tls_close(this.id);
      void this.flushNetOut();
    }
    this.cleanup();
    this.tcp.close();
    this.onCloseCb?.(0x01);
  }

  private cleanup(): void {
    this.closed = true;
    if (this.id) {
      this.wasm.hw_tls_free(this.id);
      this.id = 0;
    }
    if (this.scratchPtr) {
      this.wasm.hw_dealloc(this.scratchPtr, SCRATCH_CAP);
      this.scratchPtr = 0;
    }
  }
}
