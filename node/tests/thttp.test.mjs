// Transparent HTTP/S streams (Wisp v2 extension 0xE5, stream type 0x04) through the Node wrapper.
import assert from "node:assert/strict";
import { once } from "node:events";
import { createServer } from "node:http";
import test from "node:test";
import { workerArgs } from "../dist/config.js";
import holyWisp from "../dist/index.js";
import { binary, CLOSE, CONNECT, DATA, front, INFO, packet, wsClient } from "./helpers.mjs";

const STREAM_HTTP = 0x04;
const EXT_THTTP = 0xe5;
const REQ_HEAD = 0x01;
const REQ_END = 0x03;
const RESP_HEAD = 0x11;
const RESP_BODY = 0x12;
const RESP_END = 0x13;
const RESP_ERROR = 0x14;
const CLOSE_VOLUNTARY = 0x02;
const CLOSE_BLOCKED = 0x48;

function buildClientInfo() {
	// major=2, minor=0, ext 0xE5 len=2 [ver=1, flags=0x03]
	const payload = Buffer.from([2, 0, EXT_THTTP, 2, 0, 0, 0, 1, 0x03]);
	return packet(INFO, 0, payload);
}

function buildHttpConnect(stream, host, port) {
	const body = Buffer.alloc(3 + Buffer.byteLength(host));
	body[0] = STREAM_HTTP;
	body.writeUInt16LE(port, 1);
	body.write(host, 3);
	return packet(CONNECT, stream, body);
}

function encodeTlv(type, payload = Buffer.alloc(0)) {
	const head = Buffer.alloc(5);
	head[0] = type;
	head.writeUInt32LE(payload.length, 1);
	return Buffer.concat([head, payload]);
}

function encodeReqHead(method, path, headers = [], flags = 0) {
	const m = Buffer.from(method, "utf8");
	const p = Buffer.from(path, "utf8");
	const parts = [Buffer.from([flags, m.length]), m];
	const pl = Buffer.alloc(2);
	pl.writeUInt16LE(p.length, 0);
	parts.push(pl, p);
	const hc = Buffer.alloc(2);
	hc.writeUInt16LE(headers.length, 0);
	parts.push(hc);
	for (const [k, v] of headers) {
		const kb = Buffer.from(k, "utf8");
		const vb = Buffer.from(v, "utf8");
		const nl = Buffer.alloc(2);
		nl.writeUInt16LE(kb.length, 0);
		const vl = Buffer.alloc(2);
		vl.writeUInt16LE(vb.length, 0);
		parts.push(nl, kb, vl, vb);
	}
	return encodeTlv(REQ_HEAD, Buffer.concat(parts));
}

function parseTlvStream(buf) {
	const frames = [];
	let off = 0;
	while (off + 5 <= buf.length) {
		const type = buf[off];
		const len = buf.readUInt32LE(off + 1);
		off += 5;
		frames.push({ type, payload: buf.subarray(off, off + len) });
		off += len;
	}
	return frames;
}

function parseRespHead(payload) {
	let off = 0;
	const flags = payload[off++];
	const status = payload.readUInt16LE(off);
	off += 2;
	const protoLen = payload[off++];
	const proto = payload.subarray(off, off + protoLen).toString("utf8");
	off += protoLen;
	const count = payload.readUInt16LE(off);
	off += 2;
	const headers = [];
	for (let i = 0; i < count; i++) {
		const nl = payload.readUInt16LE(off);
		off += 2;
		const name = payload.subarray(off, off + nl).toString("utf8");
		off += nl;
		const vl = payload.readUInt16LE(off);
		off += 2;
		const val = payload.subarray(off, off + vl).toString("utf8");
		off += vl;
		headers.push([name, val]);
	}
	return { flags, status, proto, headers };
}

function hasExt(infoPayload, extId) {
	let off = 2; // major, minor
	while (off + 5 <= infoPayload.length) {
		const id = infoPayload[off];
		const len = infoPayload.readUInt32LE(off + 1);
		if (id === extId) return true;
		off += 5 + len;
	}
	return false;
}

test("config maps transparent HTTP/S options to CLI flags", () => {
	const { args } = workerArgs(
		{
			transparentDomains: ["*.rev.iq", "httpbin.org"],
			transparentTimeoutMs: 15000,
			transparentInsecure: true,
			onTransparentRequest: () => true,
		},
		{ port: 6001, workers: 1, transparentBackend: "http://127.0.0.1:43210" },
	);
	assert.ok(args.includes("--transparent-domain=*.rev.iq"));
	assert.ok(args.includes("--transparent-domain=httpbin.org"));
	assert.ok(args.includes("--transparent-timeout-ms=15000"));
	assert.ok(args.includes("--transparent-insecure=true"));
	assert.ok(args.includes("--transparent-backend=http://127.0.0.1:43210"));

	assert.throws(
		() =>
			workerArgs(
				// @ts-expect-error runtime validation check
				{ onTransparentRequest: "not-a-function" },
				{ port: 6001, workers: 1 },
			),
		TypeError,
	);
});

test("transparent HTTP/S e2e with onTransparentRequest hook and X-Real-IP stamping", async (t) => {
	// Loopback HTTP echo server returning JSON of method, url, headers.
	let upstreamHits = 0;
	const echoSrv = createServer((req, res) => {
		upstreamHits++;
		const body = JSON.stringify({ method: req.method, url: req.url, headers: req.headers });
		res.writeHead(200, { "Content-Type": "application/json", "Content-Length": Buffer.byteLength(body) });
		res.end(body);
	});
	echoSrv.listen(0, "127.0.0.1");
	await once(echoSrv, "listening");
	t.after(() => new Promise((r) => echoSrv.close(r)));
	const echoPort = echoSrv.address().port;

	const seenCalls = [];
	const wisp = new holyWisp({
		binary,
		port: 0,
		allowLoopbackIPs: true,
		allowDirectIP: true,
		transparentDomains: ["127.0.0.1", "*.rev.iq"],
		onTransparentRequest(req, clientIp) {
			seenCalls.push({ path: req.path, url: req.url, clientIp });
			if (req.path === "/deny") return false;
			if (req.path === "/short") {
				return {
					shortCircuit: true,
					status: 202,
					headers: { "X-Local": "yes" },
					body: "cached!",
				};
			}
			return {
				allow: true,
				headers: [...req.headers, ["X-Hook-Added", "ok"]],
			};
		},
	});
	await wisp.start(1);
	t.after(() => wisp.stop());

	const frontPort = await front(t, wisp);
	const { ws, next } = await wsClient(t, `ws://127.0.0.1:${frontPort}/`, ["wisp-v2"]);

	const info = await next();
	assert.equal(info.type, INFO);
	if (!hasExt(info.payload, EXT_THTTP)) {
		if (process.platform === "linux") {
			assert.fail("linux holywisp binary must be built with libcurl (0xE5 missing)");
		}
		t.skip("holywisp binary was built without libcurl (HW_HAVE_CURL=0)");
		return;
	}

	// Initial CONTINUE(0).
	await next();
	ws.send(buildClientInfo());

	// 1. Non-allowlisted host is rejected immediately with CLOSE 0x48.
	ws.send(buildHttpConnect(1, "example.com", 443));
	const blocked = await next();
	assert.equal(blocked.type, CLOSE);
	assert.equal(blocked.stream, 1);
	assert.equal(blocked.payload[0], CLOSE_BLOCKED);

	// 2. /deny -> hook returns false -> HW_THTTP_ERROR + CLOSE 0x48.
	ws.send(buildHttpConnect(2, "127.0.0.1", echoPort));
	ws.send(packet(DATA, 2, Buffer.concat([encodeReqHead("GET", "/deny"), encodeTlv(REQ_END)])));
	let sawErr = false;
	for (;;) {
		const pkt = await next();
		if (pkt.stream !== 2) continue;
		if (pkt.type === DATA) {
			const frames = parseTlvStream(pkt.payload);
			if (frames.some((f) => f.type === RESP_ERROR)) sawErr = true;
		} else if (pkt.type === CLOSE) {
			assert.equal(pkt.payload[0], CLOSE_BLOCKED);
			break;
		}
	}
	assert.ok(sawErr, "received HW_THTTP_ERROR on deny");

	// 3. /short -> hook short-circuits without hitting upstream.
	const hitsBeforeShort = upstreamHits;
	ws.send(buildHttpConnect(3, "127.0.0.1", echoPort));
	ws.send(packet(DATA, 3, Buffer.concat([encodeReqHead("GET", "/short"), encodeTlv(REQ_END)])));
	const shortChunks = [];
	for (;;) {
		const pkt = await next();
		if (pkt.stream !== 3) continue;
		if (pkt.type === DATA) shortChunks.push(pkt.payload);
		else if (pkt.type === CLOSE) {
			assert.equal(pkt.payload[0], CLOSE_VOLUNTARY);
			break;
		}
	}
	assert.equal(upstreamHits, hitsBeforeShort, "short-circuit did not dial upstream");
	const shortFrames = parseTlvStream(Buffer.concat(shortChunks));
	const sh = parseRespHead(shortFrames.find((f) => f.type === RESP_HEAD).payload);
	assert.equal(sh.status, 202);
	assert.deepEqual(sh.headers, [["X-Local", "yes"]]);
	const shortBody = Buffer.concat(shortFrames.filter((f) => f.type === RESP_BODY).map((f) => f.payload)).toString("utf8");
	assert.equal(shortBody, "cached!");

	// 4. /allow -> spoofed X-Real-IP/X-Forwarded-For stripped, verified X-Real-IP stamped, hook header added.
	ws.send(buildHttpConnect(4, "127.0.0.1", echoPort));
	ws.send(
		packet(
			DATA,
			4,
			Buffer.concat([
				encodeReqHead("GET", "/allow", [
					["X-Real-IP", "9.9.9.9"],
					["X-Forwarded-For", "8.8.8.8"],
					["X-Client", "hi"],
				]),
				encodeTlv(REQ_END),
			]),
		),
	);
	const allowChunks = [];
	for (;;) {
		const pkt = await next();
		if (pkt.stream !== 4) continue;
		if (pkt.type === DATA) allowChunks.push(pkt.payload);
		else if (pkt.type === CLOSE) {
			assert.equal(pkt.payload[0], CLOSE_VOLUNTARY);
			break;
		}
	}
	const allowFrames = parseTlvStream(Buffer.concat(allowChunks));
	const ah = parseRespHead(allowFrames.find((f) => f.type === RESP_HEAD).payload);
	assert.equal(ah.status, 200);
	assert.ok(allowFrames.some((f) => f.type === RESP_END));
	const echoed = JSON.parse(
		Buffer.concat(allowFrames.filter((f) => f.type === RESP_BODY).map((f) => f.payload)).toString("utf8"),
	);
	assert.equal(echoed.headers["x-real-ip"], "127.0.0.1");
	assert.equal(echoed.headers["x-forwarded-for"], undefined);
	assert.equal(echoed.headers["x-hook-added"], "ok");
	assert.equal(echoed.headers["x-client"], "hi");
	assert.equal(seenCalls.length, 3);
	assert.equal(seenCalls[2].clientIp, "127.0.0.1");
});
