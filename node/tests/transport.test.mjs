import test from 'node:test';
import assert from 'node:assert/strict';
import http from 'node:http';
import crypto from 'node:crypto';
import { spawn } from 'node:child_process';
import { resolve } from 'node:path';
import { existsSync } from 'node:fs';
import HolyWispTransport, { compileDomainMatcher } from '../dist/transport.js';

const BIN = resolve(import.meta.dirname, '../../build/debug/holywisp');

async function readStreamText(body) {
	if (typeof body === 'string') return body;
	if (body instanceof ArrayBuffer) return Buffer.from(body).toString('utf8');
	const reader = body.getReader();
	const chunks = [];
	for (;;) {
		const { done, value } = await reader.read();
		if (done) break;
		if (value) chunks.push(Buffer.from(value));
	}
	return Buffer.concat(chunks).toString('utf8');
}

function startLocalEchoServer() {
	return new Promise((resolveServer) => {
		const srv = http.createServer((req, res) => {
			if (req.url === '/chunked') {
				res.writeHead(200, { 'Content-Type': 'text/plain', 'Transfer-Encoding': 'chunked' });
				res.write('hello ');
				setTimeout(() => {
					res.end('holywisp-chunked');
				}, 10);
				return;
			}
			const parts = [];
			req.on('data', (c) => parts.push(c));
			req.on('end', () => {
				const body = Buffer.concat(parts).toString('utf8');
				const payload = JSON.stringify({
					method: req.method,
					url: req.url,
					xTest: req.headers['x-test'] ?? null,
					body,
				});
				res.writeHead(200, {
					'Content-Type': 'application/json',
					'Content-Length': Buffer.byteLength(payload),
				});
				res.end(payload);
			});
		});

		// Minimal RFC 6455 echo upgrade handler for testing HolyWispTransport.connect()
		srv.on('upgrade', (req, socket) => {
			const key = req.headers['sec-websocket-key'];
			const accept = crypto
				.createHash('sha1')
				.update(`${key}258EAFA5-E914-47DA-95CA-C5AB0DC85B11`)
				.digest('base64');
			socket.write(
				'HTTP/1.1 101 Switching Protocols\r\n' +
					'Upgrade: websocket\r\n' +
					'Connection: Upgrade\r\n' +
					`Sec-WebSocket-Accept: ${accept}\r\n` +
					'Sec-WebSocket-Protocol: chat\r\n\r\n',
			);
			let acc = Buffer.alloc(0);
			socket.on('data', (chunk) => {
				acc = Buffer.concat([acc, chunk]);
				while (acc.length >= 6) {
					const opcode = acc[0] & 0x0f;
					const len = acc[1] & 0x7f;
					if (acc.length < 6 + len) break;
					const mask = acc.subarray(2, 6);
					const payload = Buffer.alloc(len);
					for (let i = 0; i < len; i++) payload[i] = acc[6 + i] ^ mask[i & 3];
					acc = acc.subarray(6 + len);
					if (opcode === 0x08) {
						socket.end(Buffer.from([0x88, 0x02, 0x03, 0xe8]));
						return;
					}
					const out = Buffer.alloc(2 + len);
					out[0] = 0x80 | opcode;
					out[1] = len;
					payload.copy(out, 2);
					socket.write(out);
				}
			});
		});

		srv.listen(0, '127.0.0.1', () => {
			const addr = srv.address();
			resolveServer({ srv, port: addr.port });
		});
	});
}

function startHolyWisp(extraArgs = []) {
	return new Promise((resolveProc, rejectProc) => {
		const proc = spawn(
			BIN,
			[
				'--host',
				'127.0.0.1',
				'--port',
				'0',
				'--workers',
				'1',
				'--allow-loopback',
				'on',
				'--allow-direct-ip',
				'on',
				...extraArgs,
			],
			{ stdio: ['ignore', 'pipe', 'pipe'] },
		);
		let out = '';
		const onLine = (chunk) => {
			out += chunk.toString('utf8');
			const m = /listening on 127\.0\.0\.1:(\d+)/.exec(out);
			if (m) {
				resolveProc({ proc, port: Number(m[1]) });
			}
		};
		proc.stdout.on('data', onLine);
		proc.stderr.on('data', onLine);
		proc.on('exit', (code) => rejectProc(new Error(`holywisp exited early (${code}): ${out}`)));
	});
}

test('compileDomainMatcher matches exact, wildcard, and catch-all', () => {
	const m = compileDomainMatcher(['httpbin.org', '*.rev.iq', '.doubleclick.net']);
	assert.equal(m('httpbin.org'), true);
	assert.equal(m('HTTPBIN.ORG.'), true);
	assert.equal(m('cdn.rev.iq'), true);
	assert.equal(m('rev.iq'), false);
	assert.equal(m('ad.doubleclick.net'), true);
	assert.equal(m('evil.example.com'), false);

	const all = compileDomainMatcher(['*']);
	assert.equal(all('anything.example.com'), true);
});

test('HolyWispTransport end-to-end HTTP/1.1, chunked, WebSocket, and WebTransport->WS fallback', { skip: !existsSync(BIN) }, async () => {
	const { srv, port: echoPort } = await startLocalEchoServer();
	const { proc, port: wispPort } = await startHolyWisp();
	try {
		// Enable webTransport: true even in Node (no WebTransport global) to verify automatic WS fallback!
		const transport = new HolyWispTransport({
			wisp: `ws://127.0.0.1:${wispPort}/`,
			webTransport: true,
			transparentDomains: [],
		});
		assert.equal(transport.fieldSupport.httpVersion, true);
		await transport.init();
		assert.equal(transport.ready, true);
		assert.equal(transport.capabilities.v2, true);
		assert.equal(transport.capabilities.carrier, 'websocket');

		// 1. HTTP/1.1 POST with headers & body
		const r1 = await transport.request(
			new URL(`http://127.0.0.1:${echoPort}/hello?a=1`),
			'POST',
			'ping-body',
			[['X-Test', 'holyWisp-epoxy-compat']],
			undefined,
		);
		assert.equal(r1.status, 200);
		const j1 = JSON.parse(await readStreamText(r1.body));
		assert.equal(j1.method, 'POST');
		assert.equal(j1.url, '/hello?a=1');
		assert.equal(j1.xTest, 'holyWisp-epoxy-compat');
		assert.equal(j1.body, 'ping-body');

		// 2. Chunked HTTP/1.1 streaming response
		const r2 = await transport.request(
			new URL(`http://127.0.0.1:${echoPort}/chunked`),
			'GET',
			null,
			[],
			undefined,
		);
		assert.equal(r2.status, 200);
		assert.equal(await readStreamText(r2.body), 'hello holywisp-chunked');

		// 3. RFC 6455 WebSocket over Wisp TCP (text + binary echo)
		const wsDone = new Promise((resolveWs, rejectWs) => {
			let sendFn;
			let closeFn;
			const received = [];
			[sendFn, closeFn] = transport.connect(
				new URL(`ws://127.0.0.1:${echoPort}/ws`),
				['chat'],
				[],
				(proto) => {
					assert.equal(proto, 'chat');
					sendFn('hello-ws');
					sendFn(new Uint8Array([1, 2, 3, 4]).buffer);
				},
				(data) => {
					received.push(data);
					if (received.length === 2) {
						closeFn(1000, 'done');
					}
				},
				(code) => {
					resolveWs({ code, received });
				},
				(err) => rejectWs(new Error(err)),
			);
		});
		const wsRes = await wsDone;
		assert.equal(wsRes.received[0], 'hello-ws');
		assert.deepEqual(Array.from(new Uint8Array(wsRes.received[1])), [1, 2, 3, 4]);

		transport.close();
	} finally {
		proc.kill('SIGKILL');
		srv.closeAllConnections();
		srv.close();
	}
});

test('openPipeCarrier does not drop pre-buffered WISP_INFO / WISP_CONTINUE packets (CarrierTransport / ShardedTransport)', async () => {
	// Simulate CarrierTransport / ShardedTransport returning a WispPipe whose readable stream
	// ALREADY has the relay's initial WISP_INFO + WISP_CONTINUE packets queued before connect() attaches onPacket().
	const infoPkt = new Uint8Array([0x05, 0, 0, 0, 0, 2, 0]); // INFO v2.0 on stream 0
	const contPkt = new Uint8Array([0x03, 0, 0, 0, 0, 128, 0, 0, 0]); // CONTINUE(128) on stream 0
	const sent = [];

	const transport = new HolyWispTransport({
		wisp: async () => ({
			read: new ReadableStream({
				start(ctrl) {
					ctrl.enqueue(infoPkt);
					ctrl.enqueue(contPkt);
				},
			}),
			write: new WritableStream({
				write(chunk) {
					sent.push(new Uint8Array(chunk));
				},
			}),
		}),
		connectTimeoutMs: 2000,
	});

	await transport.init();
	assert.equal(transport.ready, true);
	assert.equal(transport.capabilities.carrier, 'pipe');
	assert.equal(transport.capabilities.v2, true);
	// Client should have answered INFO v2.0 with its own INFO packet.
	assert.ok(sent.length >= 1 && sent[0][0] === 0x05, 'client replied with WISP_INFO');
	transport.close();
});
