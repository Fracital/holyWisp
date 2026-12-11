/*
 * holyWisp for Node.js: run the server as a child process and hand it WebSocket upgrades.
 *
 *   const wisp = new holyWisp({ port: 6001 });
 *   await wisp.start(4);
 *   httpServer.on("upgrade", (req, socket, head) => wisp.route(req, socket, head));
 *
 * The shape is wispurr's Node wrapper, with one difference underneath. wispurr starts N
 * processes on N ports and deals upgrades out between them. holyWisp is one process with N
 * worker threads behind one port, which the kernel balances, so the rate limits, the reputation
 * table and the DNS cache are one set shared by every worker instead of N independent ones.
 */
import { spawn, type ChildProcess } from "node:child_process";
import { randomBytes } from "node:crypto";
import * as dgram from "node:dgram";
import * as fs from "node:fs";
import { request, type IncomingMessage, type ServerResponse } from "node:http";
import * as net from "node:net";
import * as os from "node:os";
import * as path from "node:path";
import { createInterface } from "node:readline";
import type { Duplex } from "node:stream";
import {
	bindHost,
	PROXY_SECRET_HEADER,
	redactor,
	trustedHeaders,
	workerArgs,
	type holyWispConfig,
	type holyWispOptions,
} from "./config.js";
import { Logger } from "./logger.js";
import { bundledBinary, platformKey } from "./path.js";
import { startTransparentHook, type TransparentHook } from "./thttp.js";

export type {
	FilterList,
	FloodProtectionConfig,
	LogLevel,
	PortEntry,
	ReputationConfig,
	ReputationEvent,
	TransparentDecision,
	TransparentRequest,
	TransparentRequestHandler,
	holyWispConfig,
	holyWispOptions,
} from "./config.js";

/** A count per way a stream ended, by Wisp close reason (`streamEnds` in {@link holyWispStats}). */
export type holyWispStatsReasons = {
	/** 0x02, the remote ended it. */
	voluntary: number;
	/** 0x03. */
	networkError: number;
	/** 0x41. */
	invalid: number;
	/** 0x42. */
	unreachable: number;
	/** 0x43. */
	noResponse: number;
	/** 0x44. */
	refused: number;
	/** 0x48. */
	blocked: number;
	/** 0x49. */
	throttled: number;
	/** 0x01 and every reason not named above. */
	other: number;
};

/**
 * A timing histogram: how many, their sum in microseconds, and one count per bucket. Bucket `i`
 * holds the times up to `timing.boundsMs[i]` (and above the bound before it); the last bucket,
 * one more than there are bounds, holds the rest.
 */
export type holyWispStatsHistogram = { count: number; sumUs: number; buckets: number[] };

/**
 * `GET /stats` of the running server: every field `src/server/stats.c` writes. The server only
 * ever adds fields, never renames or moves one. Counters are totals since the start unless they
 * say "now".
 */
export type holyWispStats = {
	uptimeSeconds: number;
	connections: {
		/** Every accepted socket and WebTransport CONNECT, the /health and /stats polls included. */
		total: number;
		active: number;
		/** Connections now on the worker that has the fewest and on the one that has the most. */
		perWorkerMin: number;
		perWorkerMax: number;
		/** Of those, the Wisp clients, by transport. */
		webSocket: { total: number; active: number };
		webTransport: { total: number; active: number };
		/** ... and the ones answered with plain HTTP (/health, /stats, pages, refusals). */
		httpReplies: number;
	};
	streams: { total: number; active: number };
	/** Bytes relayed: `in` is client to remote, `out` is remote to client. */
	bytes: { in: number; out: number };
	refused: { connectionRate: number; connectionLimit: number; reputation: number };
	blocked: { filter: number; egress: number };
	/** `lookups`: CONNECTs over a client's share of the resolver (max-pending-lookups-per-ip). */
	throttled: { source: number; dest: number; syns: number; lookups: number };
	/** server-queue-max: bytes held of it now, and connections paused for it so far. */
	queueBudget: { held: number; pauses: number };
	/** Streams sent through a WARP tunnel, unmarked, refused, and unmarked for warp-bypass-host. */
	udpWarp: { marked: number; direct: number; refused: number; bypassed: number };
	tcpWarp: { marked: number; direct: number; refused: number; bypassed: number };
	/** TCP streams through the upstream proxy, and dialled here although one is set (proxy-only-to). */
	tcpRoute: { proxied: number; direct: number };
	synSignatures: number;
	wsClosedViolations: number;
	authFailures: number;
	dnsCacheEntries: number;
	reputation: { sources: number; destinations: number };
	webTransport: {
		sessions: { total: number; active: number };
		/** Handshakes in progress now. */
		handshakes: number;
		retries: number;
		/** Turned away by the per-worker or per-address handshake cap. */
		refusedHandshakes: number;
		/** Datagrams for no connection, and Wisp packets in datagrams that are not UDP DATA. */
		dropped: number;
		/** Summed over the sessions that have ended; `srttUsSum / sessionsEnded` is the mean RTT. */
		quic: {
			sessionsEnded: number;
			packetsSent: number;
			packetsReceived: number;
			packetsLost: number;
			spuriousLost: number;
			bytesSent: number;
			bytesReceived: number;
			congestionEvents: number;
			ptos: number;
			srttUsSum: number;
		};
	};
	/** The server's version, with the suffix of a prerelease build. */
	version: string;
	/** Relay pipes open now (Linux): busy bulk streams hold one each. */
	relayPipes: number;
	// Virtual LAN (0xE6): rooms, members, open vLAN streams, datagrams dropped.
	vlan: { rooms: number; members: number; streams: number; dropped: number };
	/** The WARP state file as the workers were last given it (once a second). */
	warpState: {
		configured: boolean;
		canMark: boolean;
		usable: boolean;
		state: "off" | "noCapability" | "ok" | "missing" | "unreadable" | "malformed" | "stale";
		/** Seconds since the file was last rewritten, null when there is none to be had. */
		ageSeconds: number | null;
		/** Tunnels usable now, per family. */
		tunnels: { v4: number; v6: number };
	};
	/**
	 * Why streams ended: closed by the server once open (`ended`), before they opened (`failed`),
	 * or refused before there was a stream (`refused`); and closed by the client, or by the end
	 * of its connection, before or after they opened.
	 */
	streamEnds: {
		ended: holyWispStatsReasons;
		failed: holyWispStatsReasons;
		refused: holyWispStatsReasons;
		clientClose: { beforeOpen: number; afterOpen: number };
		connectionEnd: { beforeOpen: number; afterOpen: number };
	};
	timing: {
		/** The buckets' upper bounds, in milliseconds. */
		boundsMs: number[];
		resolve: holyWispStatsHistogram;
		tcpConnect: holyWispStatsHistogram;
		tcpFirstByte: holyWispStatsHistogram;
		proxiedConnect: holyWispStatsHistogram;
		proxiedFirstByte: holyWispStatsHistogram;
		udpFirstByte: holyWispStatsHistogram;
	};
	/** One per udp-warp-marks entry, by position; `name` is the router's, while its state lists it. */
	warpTunnels: {
		index: number;
		name: string | null;
		tcp: {
			streams: number;
			connectFailed: number;
			connect: holyWispStatsHistogram;
			firstByte: holyWispStatsHistogram;
		};
		udp: { streams: number; firstByte: holyWispStatsHistogram };
	}[];
	/**
	 * Every worker by index, whichever one answered: what it holds, and how long ago its loop last
	 * came round (its heartbeat runs every half second, so a well worker is under a second; a
	 * stuck one grows from then on). `streams` and `queuedBytes` are as of that heartbeat.
	 */
	workers: {
		index: number;
		state: "starting" | "running" | "draining" | "drained" | "stopped";
		connections: number;
		streams: number;
		bytesIn: number;
		bytesOut: number;
		/** Queued toward its clients and toward their remotes, what server-queue-max bounds. */
		queuedBytes: number;
		/** null before its first heartbeat. */
		loopAgeMs: number | null;
		/** How late each heartbeat ran: how long the loop was busy with other work first. */
		loopLag: holyWispStatsHistogram;
	}[];
	liveness: {
		/** The stalest worker's loopAgeMs: the one number to alarm on. */
		workerLoopAgeMaxMs: number | null;
		/** The maintenance thread comes round once a second; null when it is not running. */
		maintenanceAgeMs: number | null;
		/** worker-watchdog-s (0 = off). */
		watchdogSeconds: number;
	};
	/** A drain under way (SIGTERM with drain-timeout-s) and the most it has left. */
	drain: { draining: boolean; leftMs: number | null; timeoutSeconds: number };
	/**
	 * What the process's cgroup is charged (Linux, cgroup v2; kernel buffers included) and the
	 * tightest memory.max over it, null when unknown or none; and server-queue-max as it is in
	 * force, held to half of that memory.max.
	 */
	memory: { cgroupBytes: number | null; cgroupMaxBytes: number | null; serverQueueMax: number };
};

const READY_TIMEOUT_MS = 10_000;
// How long a server must stay alive after its port first answered before it counts as ready. One
// that lost its port to another process is gone within a few milliseconds of starting.
const READY_SETTLE_MS = 30;
const MAX_WORKERS = 1024;
const PROXY_SECRET_BYTES = 32;
// How many ephemeral ports to try for one whose UDP half is free as well (see freePort()).
const FREE_PORT_ATTEMPTS = 32;
// Where a page looks for the WebTransport listener's description: the root of the origin that
// serves the relay's WebSocket (examples/wisp-webclient.html, STomp).
const WT_JSON_PATH = "/webtransport.json";
const WT_JSON_TIMEOUT_MS = 5000;
const SECRET_HEADER = PROXY_SECRET_HEADER.toLowerCase();
// The server keeps 511 bytes of a header value and drops the rest without a word, so a list that
// is cut loses its right-hand end: the entries the proxies wrote. See forwardedList().
const FORWARDED_MAX_BYTES = 400;
// autoRestart: the wait before the first attempt, its ceiling, and how long a server must have
// stayed up for its next death to count as a first one again.
const RESTART_MIN_MS = 100;
const RESTART_MAX_MS = 5000;
const RESTART_SETTLED_MS = 10_000;

// Children of every instance. A server left behind by a dead parent would keep its port and keep
// relaying with nobody in charge of it, so none is: they are killed when this process exits, and
// when a signal is about to end it (Node dies of SIGINT/SIGTERM/SIGHUP without running `exit`
// handlers). A process killed outright (SIGKILL, OOM) can do neither; for that the server watches
// the pipe on its stdin (`stop-on-stdin-eof`) and stops by itself when the kernel closes it.
const live = new Set<ChildProcess>();
const fatalSignals = ["SIGINT", "SIGTERM", "SIGHUP"] as const;

function onExit(): void {
	for (const orphan of live) orphan.kill("SIGKILL");
}

function onSignal(signal: NodeJS.Signals): void {
	// The application has its own handler: shutting down, and when, is its decision. It ends in
	// stop() or in an exit, which onExit() covers.
	if (process.listenerCount(signal) > 1) return;
	for (const child of live) terminate(child);
	unhook();
	// With our handler gone the signal does what it would have done without this module.
	process.kill(process.pid, signal);
}

/**
 * Ask a server to shut down. Windows has no SIGTERM (kill() there ends the process on the spot,
 * with nothing saved), so the request is the one it does have: its stdin closing.
 */
function terminate(child: ChildProcess): void {
	if (process.platform === "win32") child.stdin?.end();
	else child.kill("SIGTERM");
}

function unhook(): void {
	process.removeListener("exit", onExit);
	for (const signal of fatalSignals) process.removeListener(signal, onSignal);
}

function track(child: ChildProcess): void {
	if (live.size === 0) {
		process.on("exit", onExit);
		for (const signal of fatalSignals) process.on(signal, onSignal);
	}
	live.add(child);
}

function untrack(child: ChildProcess): void {
	if (live.delete(child) && live.size === 0) unhook();
}

/**
 * The address of a socket's peer in the form the server parses, or undefined when there is none
 * to give. Node reports IPv4 peers of a dual-stack listener as `::ffff:a.b.c.d` and link-local
 * IPv6 peers with their zone (`fe80::1%eth0`); the server knows neither form, and takes a header
 * it cannot parse for no header at all.
 */
function plainAddress(address: string | undefined): string | undefined {
	if (!address) return undefined;
	const zone = address.indexOf("%");
	const bare = zone < 0 ? address : address.slice(0, zone);
	const mapped = /^::ffff:(\d+\.\d+\.\d+\.\d+)$/i.exec(bare);
	const plain = mapped ? (mapped[1] as string) : bare;
	return net.isIP(plain) !== 0 ? plain : undefined;
}

/**
 * The X-Forwarded-For value for a request from a trusted proxy: what it sent, then the proxy
 * itself. The server reads the list from the right and stops at the first address that is not a
 * trusted hop, so when the list is too long for it the left-hand end is what can go; cut on the
 * right, as the server would, the answer would be an entry the client wrote.
 */
function forwardedList(received: readonly string[], peer: string): string {
	const entries = received
		.flatMap((value) => value.split(","))
		.map((entry) => entry.trim())
		.filter((entry) => entry !== "");
	const kept = [peer];
	let bytes = Buffer.byteLength(peer);
	for (let i = entries.length - 1; i >= 0; i--) {
		const entry = entries[i] as string;
		bytes += Buffer.byteLength(entry) + 2;
		if (bytes > FORWARDED_MAX_BYTES) break;
		kept.unshift(entry);
	}
	return kept.join(", ");
}

/** Answer an upgrade that will not be routed, and close. */
function refuse(socket: Duplex, status: string): void {
	if (socket.destroyed) return;
	socket.on("error", () => socket.destroy());
	socket.end(`HTTP/1.1 ${status}\r\nConnection: close\r\nContent-Length: 0\r\n\r\n`, () => socket.destroy());
}

function family(address: string): "ipv4" | "ipv6" {
	return net.isIPv6(address) ? "ipv6" : "ipv4";
}

function blockList(entries: readonly string[]): net.BlockList {
	const set = new net.BlockList();
	for (const entry of entries) {
		const [address = "", prefix, ...rest] = entry.split("/");
		if (!net.isIP(address) || rest.length > 0) {
			throw new TypeError(`holyWisp: trustedProxies: '${entry}' is not an address or CIDR`);
		}
		if (prefix === undefined) {
			set.addAddress(address, family(address));
			continue;
		}
		const bits = Number(prefix);
		if (!/^\d+$/.test(prefix) || bits > (net.isIPv6(address) ? 128 : 32)) {
			throw new TypeError(`holyWisp: trustedProxies: '${entry}' is not an address or CIDR`);
		}
		set.addSubnet(address, bits, family(address));
	}
	return set;
}

/** Whether a UDP socket can bind `port` on `host`. Only a port in use or refused counts as taken. */
function udpFree(port: number, host: string): Promise<boolean> {
	return new Promise((resolve) => {
		const probe = dgram.createSocket(net.isIPv6(host) ? "udp6" : "udp4");
		probe.unref();
		probe.on("error", (err: NodeJS.ErrnoException) => {
			try {
				probe.close();
			} catch {
				// Not open after all: nothing to close.
			}
			// Anything else (a name that does not resolve, say) is the server's to report.
			resolve(err.code !== "EADDRINUSE" && err.code !== "EACCES");
		});
		probe.bind({ port, address: host, exclusive: true }, () => probe.close(() => resolve(true)));
	});
}

/**
 * The first free port at or above `from` on `host`; any free port when `from` is 0. With `udpHost`
 * the port must be free for UDP there too, where the WebTransport listener takes the same number:
 * Windows reserves ranges of ports (Hyper-V's, WinNAT's) for one protocol and not the other, and a
 * server whose UDP bind is refused does not start.
 */
async function freePort(from: number, host: string | undefined, udpHost?: string): Promise<number> {
	const tryPort = async (port: number) => {
		const bound = await new Promise<number | undefined>((resolve, reject) => {
			const probe = net.createServer();
			probe.unref();
			probe.on("error", (err: NodeJS.ErrnoException) => {
				if (err.code === "EADDRINUSE" || err.code === "EACCES") resolve(undefined);
				else reject(err);
			});
			probe.listen({ port, host, exclusive: true }, () => {
				const bound = (probe.address() as net.AddressInfo).port;
				probe.close(() => resolve(bound));
			});
		});
		if (bound === undefined || udpHost === undefined) return bound;
		return (await udpFree(bound, udpHost)) ? bound : undefined;
	};
	if (from === 0) {
		// An ephemeral TCP port promises nothing about UDP: ask again until both halves are free.
		for (let attempt = 0; attempt < FREE_PORT_ATTEMPTS; attempt++) {
			const port = await tryPort(0);
			if (port !== undefined) return port;
		}
	} else {
		for (let candidate = from; candidate <= 65535; candidate++) {
			const port = await tryPort(candidate);
			if (port !== undefined) return port;
		}
	}
	throw new Error(`holyWisp: no available port at or above ${from}`);
}

function httpGet(host: string, port: number, path: string, timeoutMs: number): Promise<{ status: number; body: string }> {
	return new Promise((resolve, reject) => {
		const req = request({ host, port, path, agent: false, timeout: timeoutMs }, (res) => {
			let body = "";
			res.setEncoding("utf8");
			res.on("data", (chunk: string) => (body += chunk));
			res.on("end", () => resolve({ status: res.statusCode ?? 0, body }));
			res.on("error", reject);
		});
		req.once("timeout", () => req.destroy(new Error("timed out")));
		// on, not once: a request can emit a second error (a reset after the timeout destroyed
		// it), and an 'error' with no listener throws in the process that embeds this wrapper.
		// The promise settles once either way.
		req.on("error", reject);
		req.end();
	});
}

/** Let what is already written reach the peer, then close; do not wait on a peer that never reads. */
function finish(stream: Duplex, hadError: boolean): void {
	if (hadError || stream.destroyed) {
		stream.destroy();
		return;
	}
	const linger = setTimeout(() => stream.destroy(), 5000);
	linger.unref();
	stream.end(() => {
		clearTimeout(linger);
		stream.destroy();
	});
}

export class holyWisp {
	/** The options this instance was built with, plus the wrapper's own defaults. */
	readonly config: holyWispConfig;
	private child: ChildProcess | undefined;
	private boundPort: number | undefined;
	/**
	 * The secret the running server was started with (`trusted-proxy-secret`), which route() sends
	 * so that the server believes it and nobody else on loopback. A new one for every server
	 * process, set together with `boundPort`. A `#` field: it is not in `console.log(wisp)`.
	 */
	#proxySecret: string | undefined;
	/** Whether the "no peer address" case has been explained in the log yet. */
	private warnedNoPeer = false;
	private starting = false;
	/** start() was called and neither stop() nor kill() since: a server that exits is restarted. */
	private wanted = false;
	private workers = 1;
	/** The port the last server had, so that a restart comes back where it was. */
	private lastPort: number | undefined;
	private readySince = 0;
	private restartTimer: ReturnType<typeof setTimeout> | undefined;
	private restartDelay = RESTART_MIN_MS;
	/** A restart in flight. Never rejects. */
	private relaunch: Promise<void> | undefined;
	private restartCount = 0;
	private readonly logger: Logger;
	/** Header names the server reads a client address from, in its order. */
	private readonly headers: string[];
	private readonly headerSet: Set<string>;
	/** The caller's reverse proxies: peers whose forwarding headers are passed on, not replaced. */
	private readonly trusted: net.BlockList;
	/** Local `/_thttp/decide` hook server when `onTransparentRequest` is configured. */
	private thttpHook: TransparentHook | undefined;

	constructor(options: holyWispOptions = {}) {
		const { onTransparentRequest, ...cloneable } = options;
		const given = structuredClone(cloneable);
		// After the spread: `host: undefined` is an own property too, and would replace a default
		// that came first. The server would then bind every interface.
		this.config = {
			...given,
			...(onTransparentRequest !== undefined ? { onTransparentRequest } : {}),
			host: bindHost(given),
		};
		this.logger = new Logger(this.config.logLevel ?? "warn");
		this.headers = trustedHeaders(this.config);
		this.headerSet = new Set(this.headers.map((header) => header.toLowerCase()));
		this.trusted = blockList(this.config.parseRealIP === false ? [] : (this.config.trustedProxies ?? []));
		this.basePort();
		// Reject a bad option here, where the mistake is, instead of at start().
		workerArgs(this.config, { port: 1, workers: 1 });
	}

	get isRunning(): boolean {
		return this.child !== undefined && this.boundPort !== undefined;
	}

	/** The port the server listens on, once started. */
	get port(): number | undefined {
		return this.boundPort;
	}

	/** The same as a list, for wispurr parity: empty when stopped, one entry when running. */
	get ports(): readonly number[] {
		return this.boundPort === undefined ? [] : [this.boundPort];
	}

	get pid(): number | undefined {
		return this.child?.pid;
	}

	/** How many times `autoRestart` has brought the server back since `start()`. */
	get restarts(): number {
		return this.restartCount;
	}

	/** Where this process reaches the server: loopback when it listens on every interface. */
	private get workerHost(): string {
		const host = bindHost(this.config);
		if (host === "0.0.0.0") return "127.0.0.1";
		return host === "::" ? "::1" : host;
	}

	private basePort(): number {
		const port = Array.isArray(this.config.port) ? this.config.port[0] : this.config.port;
		const base = port ?? 6001;
		if (!Number.isInteger(base) || base < 0 || base > 65535) {
			throw new RangeError("holyWisp: port must be an integer between 0 and 65535");
		}
		return base;
	}

	/** Where the WebTransport listener binds UDP on the TCP port's number; undefined if it does not. */
	private udpHost(): string | undefined {
		const wt = this.config.webTransport;
		if (!wt) return undefined;
		if (typeof wt !== "object") return bindHost(this.config);
		if (wt.port) return undefined;
		return wt.host || bindHost(this.config);
	}

	private binary(): string {
		const chosen = this.config.binary ?? process.env["HOLYWISP_BIN"];
		const binary = chosen ?? bundledBinary;
		if (fs.existsSync(binary)) return binary;
		if (chosen) throw new Error(`holyWisp: no binary at ${chosen}`);
		throw new Error(
			`holyWisp: this package has no prebuilt server for ${platformKey}. ` +
				"Build holyWisp from source and point the `binary` option (or HOLYWISP_BIN) at it.",
		);
	}

	/**
	 * Start the server with `workers` worker threads (0 = one per CPU) and resolve once it
	 * answers on its port.
	 */
	async start(workers: number = 1): Promise<this> {
		if (!Number.isInteger(workers) || workers < 0 || workers > MAX_WORKERS) {
			throw new RangeError(`holyWisp: worker count must be an integer from 0 (one per CPU) to ${MAX_WORKERS}`);
		}
		if (this.child || this.starting || this.wanted) {
			throw new Error("holyWisp: already running; stop it before starting again");
		}
		this.starting = true;
		this.wanted = true;
		this.workers = workers;
		this.lastPort = undefined;
		this.restartDelay = RESTART_MIN_MS;
		this.restartCount = 0;
		try {
			await this.launch();
			return this;
		} catch (err) {
			this.wanted = false;
			throw err;
		} finally {
			this.starting = false;
		}
	}

	/** Run one server process and wait until it answers. The caller has set `wanted`. */
	private async launch(): Promise<void> {
		const workers = this.workers;
		let secretsDir: string | undefined;
		let hook: TransparentHook | undefined;
		try {
			const binary = this.binary();
			const port = await freePort(this.lastPort ?? this.basePort(), bindHost(this.config), this.udpHost());
			// Every server process gets a secret of its own; route() learns it once that server is up.
			const proxySecret = randomBytes(PROXY_SECRET_BYTES).toString("hex");
			if (this.config.onTransparentRequest) {
				hook = await startTransparentHook(this.config.onTransparentRequest, proxySecret);
			}
			const { args, secrets, ignored, sensitive } = workerArgs(this.config, {
				port,
				workers,
				proxySecret,
				...(hook ? { transparentBackend: hook.url } : {}),
			});
			for (const option of ignored) this.logger.warn(`ignoring ${option}`);
			// Whatever the server says about its config is said about this file. None of its values
			// may come back out through a log line or an Error.
			const redact = redactor(sensitive);

			// The secret and the passwords go through a file only this user can read, not the
			// argument list, which any local user can see. The server reads it once at startup.
			secretsDir = fs.mkdtempSync(path.join(os.tmpdir(), "holywisp-"));
			const file = path.join(secretsDir, "secrets.conf");
			fs.writeFileSync(file, secrets.join("\n") + "\n", { mode: 0o600 });
			args.unshift("--config", file);

			// stdin is a pipe nothing is ever written to: see `stop-on-stdin-eof` in config.ts.
			const child = spawn(binary, args, { stdio: ["pipe", "ignore", "pipe"], windowsHide: true });
			await new Promise<void>((resolve, reject) => {
				child.once("spawn", resolve);
				child.once("error", reject);
			});
			child.stdin!.on("error", () => {});
			if (!this.wanted) {
				child.kill("SIGKILL");
				throw new Error("holyWisp: stopped while starting");
			}
			track(child);

			// What it said last, for the error if it dies before it is ready.
			const recent: string[] = [];
			createInterface({ input: child.stderr! }).on("line", (line) => {
				recent.push(redact(line));
				if (recent.length > 20) recent.shift();
				this.logger.server(line, redact);
			});
			child.on("error", (err) => this.logger.error(`server process error: ${err.message}`));
			child.once("close", (code, signal) => {
				untrack(child);
				const how = `server exited with code ${code}, signal ${signal ?? "none"}`;
				// It was up and nobody asked it to stop. (One that dies before it is ready is the
				// business of whoever is waiting for it in waitReady.)
				const died = this.child === child && this.boundPort !== undefined && this.wanted;
				if (died) this.logger.error(`${how}, unasked`);
				else if (code === 0 || signal === "SIGTERM" || signal === "SIGKILL") this.logger.info(how);
				else this.logger.error(how);
				if (this.child === child) {
					this.child = undefined;
					this.boundPort = undefined;
				}
				if (!died) return;
				if (this.config.autoRestart === false) {
					this.wanted = false;
					return;
				}
				if (Date.now() - this.readySince >= RESTART_SETTLED_MS) this.restartDelay = RESTART_MIN_MS;
				this.scheduleRestart();
			});

			this.child = child;
			try {
				await this.waitReady(child, port, recent);
			} catch (err) {
				child.kill("SIGKILL");
				if (this.child === child) this.child = undefined;
				throw err;
			}
			this.#proxySecret = proxySecret;
			this.thttpHook?.close();
			this.thttpHook = hook;
			hook = undefined;
			this.boundPort = port;
			this.lastPort = port;
			this.readySince = Date.now();
			this.logger.info(`listening on ${this.workerHost}:${port}, ${workers || "one per CPU"} worker(s)`);
		} finally {
			hook?.close();
			if (secretsDir) fs.rmSync(secretsDir, { recursive: true, force: true });
		}
	}

	private scheduleRestart(): void {
		const delay = this.restartDelay;
		this.restartDelay = Math.min(delay * 2, RESTART_MAX_MS);
		this.logger.warn(`restarting the server in ${delay} ms`);
		this.restartTimer = setTimeout(() => {
			this.restartTimer = undefined;
			this.relaunch = this.launch()
				.then(
					() => {
						this.restartCount++;
						this.logger.warn(`the server is back on port ${this.boundPort}`);
					},
					(err: Error) => {
						if (!this.wanted) return;
						this.logger.error(`restart failed: ${err.message}`);
						this.scheduleRestart();
					},
				)
				.finally(() => {
					this.relaunch = undefined;
				});
		}, delay);
	}

	/** stop() and kill(): nothing is to come back. True if a restart was pending or in flight. */
	private cancelRestart(): boolean {
		const pending = this.restartTimer !== undefined || this.relaunch !== undefined;
		this.wanted = false;
		clearTimeout(this.restartTimer);
		this.restartTimer = undefined;
		return pending;
	}

	/**
	 * Resolve once the server answers on its port. `recent` is what it wrote to stderr, already
	 * redacted.
	 *
	 * An answer on the port is not yet an answer from this server: the port was free when
	 * freePort() looked, and another process may have taken it since. The server then fails to
	 * bind and exits within milliseconds, so one that is still alive a moment after the port first
	 * answered, and answers again, is taken to be the one answering. That holds when the other
	 * process is a holyWisp server too: the workers' listeners are an SO_REUSEPORT group, which
	 * another server of the same user could join without an error, and so before it binds its
	 * group a server binds a plain listener once, which any holder of the port refuses
	 * (`listen_first` in server.c). Two servers started on one port at the same moment can still
	 * both pass that look. It narrows the window; it does not prove who holds the port, which only
	 * the server could (by reporting readiness on a channel of its own).
	 */
	private async waitReady(child: ChildProcess, port: number, recent: readonly string[]): Promise<void> {
		const deadline = Date.now() + READY_TIMEOUT_MS;
		let answered = false;
		while (Date.now() < deadline) {
			if (!this.wanted) throw new Error("holyWisp: stopped while starting");
			if (child.exitCode !== null || child.signalCode !== null) {
				// Let the last stderr lines arrive before quoting them.
				await new Promise((resolve) => setImmediate(resolve));
				const said = recent.length > 0 ? `: ${recent.join("\n")}` : "";
				throw new Error(
					`holyWisp: server exited before becoming ready (code ${child.exitCode}, ` +
						`signal ${child.signalCode ?? "none"})${said}`,
				);
			}
			const healthy = await httpGet(this.workerHost, port, "/health", 500).then(
				(res) => res.status === 200,
				() => false,
			);
			// The exit is looked at once more: the server may have gone while the port was answering.
			if (healthy && answered && child.exitCode === null && child.signalCode === null) return;
			answered = healthy;
			await new Promise((resolve) => setTimeout(resolve, healthy ? READY_SETTLE_MS : 20));
		}
		throw new Error(`holyWisp: server on port ${port} did not become ready within ${READY_TIMEOUT_MS / 1000} seconds`);
	}

	/**
	 * Hand a WebSocket upgrade to the server: the handler for an HTTP server's `upgrade` event.
	 *
	 * The server is told the address of `socket`'s peer, so its per-client limits and reputation
	 * apply to the real client and not to this process. Forwarding headers that came with the
	 * request are only passed on when that peer is one of `trustedProxies`; from anyone else they
	 * are a claim the client made about itself, and are dropped.
	 *
	 * What this function says about the client is written directly after the request line, before
	 * anything the client sent: the server reads the first header of a name and a bounded number
	 * of headers, and neither may be something a client can use to get its own word in first.
	 */
	route(req: IncomingMessage, socket: Duplex, head: Buffer): void {
		const port = this.boundPort;
		const secret = this.#proxySecret;
		if (port === undefined || secret === undefined) {
			this.logger.error("route() called while the server is not running");
			refuse(socket, "503 Service Unavailable");
			return;
		}

		// A front that listens on a Unix socket has no peer address to give. Whoever reaches it is a
		// local process that was let at the socket file, which is what loopback is: it is taken for
		// 127.0.0.1, so a proxy there is believed when trustedProxies lists that address, and
		// otherwise every client that arrives this way is one client to the server (said once in
		// the log, because it means one allowance and one reputation for all of them). An address
		// that is there but is not one, or a socket that is already gone, is refused: there is
		// nothing true to tell the server about it.
		const remote = (socket as Partial<net.Socket>).remoteAddress;
		let peer = plainAddress(remote);
		if (peer === undefined && remote === undefined && !socket.destroyed) {
			peer = "127.0.0.1";
			if (!this.warnedNoPeer && !this.trusted.check(peer, "ipv4")) {
				this.warnedNoPeer = true;
				this.logger.warn(
					"route() was given a socket with no peer address (a server on a Unix socket?): its clients all count " +
						"as 127.0.0.1. If a proxy is in front, list 127.0.0.1 in trustedProxies so its X-Forwarded-For is used.",
				);
			}
		}
		if (peer === undefined) {
			refuse(socket, "403 Forbidden");
			return;
		}
		const trustedPeer = this.trusted.check(peer, family(peer));
		// Ours: the proof that this is route() speaking, then who the client is.
		const own = [`${PROXY_SECRET_HEADER}: ${secret}`];
		// A trusted proxy's word, other than the list this hop adds itself to.
		const vouched: string[] = [];
		const forwardedFor: string[] = [];
		const rest: string[] = [];
		const raw = req.rawHeaders;
		for (let i = 0; i + 1 < raw.length; i += 2) {
			const name = raw[i] as string;
			const value = raw[i + 1] as string;
			const lower = name.toLowerCase();
			// Nobody but this function sends the secret header, whatever is in it.
			if (lower === SECRET_HEADER) continue;
			if (this.headerSet.has(lower)) {
				if (!trustedPeer) continue;
				if (lower === "x-forwarded-for") forwardedFor.push(value);
				else vouched.push(`${name}: ${value}`);
				continue;
			}
			rest.push(`${name}: ${value}`);
		}
		if (trustedPeer) {
			own.push(...vouched);
			// A hop in a chain of proxies: add the one we saw to the list, as a proxy does.
			if (this.headerSet.has("x-forwarded-for")) own.push(`X-Forwarded-For: ${forwardedList(forwardedFor, peer)}`);
		} else {
			own.push(`${this.headers[0]}: ${peer}`);
		}
		const lines = [`${req.method ?? "GET"} ${req.url ?? "/"} HTTP/1.1`, ...own, ...rest];

		const upstream = net.connect({ host: this.workerHost, port, noDelay: true });
		let connected = false;
		// Whether the server has said anything yet. Until it has, the client is still waiting for an
		// HTTP answer, and if the server goes away it gets one from here instead of a hang-up.
		let answered = false;
		const badGateway = () => {
			if (socket.destroyed) return;
			socket.end("HTTP/1.1 502 Bad Gateway\r\nConnection: close\r\nContent-Length: 0\r\n\r\n", () => socket.destroy());
		};
		socket.on("error", () => {
			upstream.destroy();
			socket.destroy();
		});
		socket.once("close", (hadError: boolean) => finish(upstream, hadError || !connected));
		upstream.on("error", (err) => {
			upstream.destroy();
			if (answered) {
				socket.destroy();
				return;
			}
			this.logger.error(`the server is not answering: ${err.message}`);
			badGateway();
		});
		upstream.once("close", (hadError) => {
			if (hadError) return; // the error handler above has dealt with the client
			if (answered) finish(socket, false);
			else badGateway();
		});
		upstream.once("connect", () => {
			connected = true;
			if (socket.destroyed) {
				upstream.destroy();
				return;
			}
			(socket as Partial<net.Socket>).setNoDelay?.(true);
			upstream.write(lines.join("\r\n") + "\r\n\r\n");
			if (head.length > 0) upstream.write(head);
			// From here it is bytes both ways; the 101 (or the refusal) is the server's own.
			upstream.once("data", () => {
				answered = true;
			});
			socket.pipe(upstream);
			upstream.pipe(socket);
		});
	}

	/**
	 * Answer `GET /webtransport.json` on the app's own origin with the running server's: a handler
	 * for an HTTP server's `request` event (or connect and Express middleware) that returns true
	 * when it took the request and false when the request is for the app. A page looks for the
	 * description at the root of the origin that serves the WebSocket, which behind route() is the
	 * app's, not the server's port; without this it finds none and stays on the WebSocket.
	 *
	 * The server's answer is passed on whole, except an empty `url` (no `webTransport.url`), which
	 * means "this host, over HTTPS" to the page and would name the app's port: it becomes the
	 * listener's own address, `https://<webTransport.host or host>:<its port>/`, with the request's
	 * host name in place of a wildcard address. Nothing of the request is sent to the server, so
	 * there is no client address here to vouch for. Without `webTransport` it takes nothing.
	 */
	routeRequest(req: IncomingMessage, res: ServerResponse): boolean {
		if (!this.config.webTransport) return false;
		let pathname: string;
		try {
			pathname = new URL(req.url ?? "/", "http://localhost").pathname;
		} catch {
			return false;
		}
		if (pathname !== WT_JSON_PATH) return false;
		const reply = (status: number, body: string, extra: Record<string, string> = {}) => {
			if (res.headersSent || res.destroyed) return;
			res.writeHead(status, {
				"Content-Type": status === 200 ? "application/json" : "text/plain",
				"Cache-Control": "no-store",
				"Access-Control-Allow-Origin": "*",
				...extra,
			});
			res.end(req.method === "HEAD" ? undefined : body);
		};
		if (req.method !== "GET" && req.method !== "HEAD") {
			reply(405, "", { Allow: "GET, HEAD" });
			return true;
		}
		const port = this.boundPort;
		if (port === undefined) {
			reply(503, "");
			return true;
		}
		const listener = this.webTransportUrl(req, port);
		httpGet(this.workerHost, port, WT_JSON_PATH, WT_JSON_TIMEOUT_MS)
			.then(({ status, body }) => {
				if (status !== 200) throw new Error(`the server answered ${status}`);
				const info = JSON.parse(body) as { url?: unknown; hashes?: unknown };
				if (typeof info.url !== "string" || !Array.isArray(info.hashes)) throw new Error("not a description");
				if (info.url === "") info.url = listener;
				reply(200, JSON.stringify(info) + "\n");
			})
			.catch((err: Error) => {
				this.logger.error(`${WT_JSON_PATH}: ${err.message}`);
				reply(502, "");
			});
		return true;
	}

	/** The listener as a page reaches it: its bound address, or the name the page used for this one. */
	private webTransportUrl(req: IncomingMessage, port: number): string {
		const wt = typeof this.config.webTransport === "object" ? this.config.webTransport : {};
		let host = wt.host || bindHost(this.config);
		if (host === "0.0.0.0" || host === "::") {
			try {
				host = new URL(`http://${req.headers.host ?? ""}`).hostname || this.workerHost;
			} catch {
				host = this.workerHost;
			}
		}
		if (net.isIPv6(host)) host = `[${host}]`;
		return `https://${host}:${wt.port || port}/`;
	}

	/** The server's counters (`GET /stats`). */
	async stats(): Promise<holyWispStats> {
		if (this.boundPort === undefined) throw new Error("holyWisp: not running");
		const res = await httpGet(this.workerHost, this.boundPort, "/stats", 5000);
		if (res.status !== 200) throw new Error(`holyWisp: /stats answered ${res.status}`);
		return JSON.parse(res.body) as holyWispStats;
	}

	/**
	 * Ask the server to shut down (SIGTERM; on Windows, by closing its stdin) and kill it if it has
	 * not exited after `timeoutMs`. Cancels a pending restart.
	 */
	async stop(timeoutMs = 10_000): Promise<void> {
		if (!Number.isFinite(timeoutMs) || timeoutMs < 0) {
			throw new RangeError("holyWisp: stop timeout must be a non-negative number");
		}
		const pending = this.cancelRestart();
		// A restart that has already spawned its server: let it settle, then stop what it left.
		await this.relaunch;
		const child = this.child;
		if (!child) {
			this.thttpHook?.close();
			this.thttpHook = undefined;
			if (!pending) this.logger.warn("stop() called while the server is not running");
			return;
		}
		const exited =
			child.exitCode !== null || child.signalCode !== null
				? Promise.resolve()
				: new Promise<void>((resolve) => child.once("close", () => resolve()));
		terminate(child);
		let timer: ReturnType<typeof setTimeout> | undefined;
		const graceful = await Promise.race([
			exited.then(() => true),
			new Promise<boolean>((resolve) => {
				timer = setTimeout(() => resolve(false), timeoutMs);
			}),
		]);
		clearTimeout(timer);
		if (!graceful) {
			child.kill("SIGKILL");
			await exited;
		}
		if (this.child === child) {
			this.child = undefined;
			this.boundPort = undefined;
		}
		this.thttpHook?.close();
		this.thttpHook = undefined;
	}

	/** SIGKILL the server now. Cancels a pending restart. */
	kill(): void {
		const pending = this.cancelRestart();
		this.thttpHook?.close();
		this.thttpHook = undefined;
		const child = this.child;
		if (!child) {
			if (!pending) this.logger.warn("kill() called while the server is not running");
			return;
		}
		child.kill("SIGKILL");
		this.child = undefined;
		this.boundPort = undefined;
	}
}

export default holyWisp;
