/*
 * Loopback policy-hook server for transparent HTTP/S streams (`onTransparentRequest`).
 *
 * When a caller sets `onTransparentRequest(req, clientIp)` in `holyWispOptions`, the wrapper
 * binds this local HTTP server on `127.0.0.1:0` and passes its URL to `holywisp` as
 * `--transparent-backend`. The C server POSTs request metadata to `/_thttp/decide` with the
 * per-process `X-HolyWisp-Proxy-Secret` header before dialing upstream.
 */
import { timingSafeEqual } from "node:crypto";
import { createServer, type IncomingMessage, type Server, type ServerResponse } from "node:http";
import type * as net from "node:net";
import {
	PROXY_SECRET_HEADER,
	type TransparentDecision,
	type TransparentRequest,
	type TransparentRequestHandler,
} from "./config.js";

const SECRET_HEADER = PROXY_SECRET_HEADER.toLowerCase();
const MAX_BODY_BYTES = 1024 * 1024;

export type TransparentHook = {
	readonly url: string;
	close(): void;
};

type DecideWireRequest = {
	method?: unknown;
	scheme?: unknown;
	host?: unknown;
	port?: unknown;
	path?: unknown;
	clientIp?: unknown;
	headers?: unknown;
};

type DecideWireResponse = {
	allow: boolean;
	shortCircuit?: boolean;
	status?: number;
	error?: string;
	headers?: [string, string][];
	bodyBase64?: string;
};

function secretMatches(received: string | string[] | undefined, expected: string): boolean {
	if (typeof received !== "string") return false;
	const a = Buffer.from(received, "utf8");
	const b = Buffer.from(expected, "utf8");
	return a.length === b.length && timingSafeEqual(a, b);
}

function normalizeHeaders(input: [string, string][] | Record<string, string>): [string, string][] {
	if (Array.isArray(input)) {
		return input.map(([k, v]) => [String(k), String(v)]);
	}
	return Object.entries(input).map(([k, v]) => [String(k), String(v)]);
}

function formatUrl(scheme: "http" | "https", host: string, port: number, path: string): string {
	const defaultPort = (scheme === "https" && port === 443) || (scheme === "http" && port === 80);
	const hostPart = host.includes(":") && !host.startsWith("[") ? `[${host}]` : host;
	return `${scheme}://${hostPart}${defaultPort ? "" : `:${port}`}${path}`;
}

function toWireDecision(decision: TransparentDecision): DecideWireResponse {
	if (decision === undefined || decision === true) {
		return { allow: true };
	}
	if (decision === false) {
		return { allow: false, status: 403 };
	}
	const allow = decision.allow ?? true;
	const out: DecideWireResponse = { allow };
	if (decision.shortCircuit) out.shortCircuit = true;
	if (decision.status !== undefined) out.status = decision.status;
	if (decision.error !== undefined) out.error = decision.error;
	if (decision.headers !== undefined) out.headers = normalizeHeaders(decision.headers);
	if (decision.body !== undefined) {
		const buf = typeof decision.body === "string" ? Buffer.from(decision.body, "utf8") : Buffer.from(decision.body);
		out.bodyBase64 = buf.toString("base64");
	}
	return out;
}

function readBody(req: IncomingMessage): Promise<string> {
	return new Promise((resolve, reject) => {
		const chunks: Buffer[] = [];
		let total = 0;
		req.on("data", (chunk: Buffer) => {
			total += chunk.length;
			if (total > MAX_BODY_BYTES) {
				req.destroy(new Error("body too large"));
				return;
			}
			chunks.push(chunk);
		});
		req.on("end", () => resolve(Buffer.concat(chunks).toString("utf8")));
		req.on("error", reject);
	});
}

function replyJson(res: ServerResponse, status: number, payload: unknown): void {
	const body = Buffer.from(JSON.stringify(payload), "utf8");
	res.writeHead(status, {
		"Content-Type": "application/json",
		"Content-Length": String(body.length),
		Connection: "close",
	});
	res.end(body);
}

export async function startTransparentHook(
	handler: TransparentRequestHandler,
	proxySecret: string,
): Promise<TransparentHook> {
	const server: Server = createServer((req, res) => {
		if (req.method !== "POST" || req.url !== "/_thttp/decide") {
			replyJson(res, 404, { allow: false, error: "not found" });
			return;
		}
		if (!secretMatches(req.headers[SECRET_HEADER], proxySecret)) {
			replyJson(res, 403, { allow: false, error: "forbidden" });
			return;
		}
		void (async () => {
			try {
				const raw = await readBody(req);
				const parsed = JSON.parse(raw) as DecideWireRequest;
				const scheme: "http" | "https" = parsed.scheme === "https" ? "https" : "http";
				const host = typeof parsed.host === "string" ? parsed.host : "";
				const port = typeof parsed.port === "number" ? parsed.port : scheme === "https" ? 443 : 80;
				const reqPath = typeof parsed.path === "string" ? parsed.path : "/";
				const method = typeof parsed.method === "string" ? parsed.method : "GET";
				const clientIp = typeof parsed.clientIp === "string" ? parsed.clientIp : "";
				const headers: [string, string][] = Array.isArray(parsed.headers)
					? parsed.headers
							.filter((h): h is [unknown, unknown] => Array.isArray(h) && h.length >= 2)
							.map(([k, v]) => [String(k), String(v)])
					: [];

				const tReq: TransparentRequest = {
					method,
					scheme,
					host,
					port,
					path: reqPath,
					url: formatUrl(scheme, host, port, reqPath),
					headers,
				};
				const decision = await handler(tReq, clientIp);
				replyJson(res, 200, toWireDecision(decision));
			} catch {
				replyJson(res, 200, { allow: false, status: 500, error: "transparent request handler failed" });
			}
		})();
	});
	server.unref();

	await new Promise<void>((resolve, reject) => {
		server.once("error", reject);
		server.listen({ host: "127.0.0.1", port: 0, exclusive: true }, () => {
			server.off("error", reject);
			resolve();
		});
	});

	const addr = server.address() as net.AddressInfo;
	return {
		url: `http://127.0.0.1:${addr.port}`,
		close() {
			try {
				server.close();
			} catch {
				// Already closed.
			}
		},
	};
}
