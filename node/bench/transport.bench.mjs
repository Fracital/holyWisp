// holyWisp Transport Benchmark Suite: measures throughput (MB/s), latency (p50/p95/p99 ms),
// and stream churn (req/s) against the real compiled holywisp C11 server binary.
import http from 'node:http';
import { spawn } from 'node:child_process';
import { resolve } from 'node:path';
import { existsSync } from 'node:fs';
import { performance } from 'node:perf_hooks';
import HolyWispTransport from '../dist/transport.js';

const BIN_REL = resolve(import.meta.dirname, '../../build/release/holywisp');
const BIN_DBG = resolve(import.meta.dirname, '../../build/debug/holywisp');
const BIN = existsSync(BIN_REL) ? BIN_REL : BIN_DBG;

if (!existsSync(BIN)) {
	console.error(`No holywisp binary found at ${BIN_REL} or ${BIN_DBG}`);
	process.exit(1);
}

const BULK_CHUNK = Buffer.alloc(256 * 1024, 0x41); // 256 KiB payload

function startOrigin() {
	return new Promise((res) => {
		const srv = http.createServer((req, resp) => {
			if (req.url === '/bulk') {
				resp.writeHead(200, {
					'Content-Type': 'application/octet-stream',
					'Content-Length': BULK_CHUNK.byteLength,
				});
				resp.end(BULK_CHUNK);
				return;
			}
			resp.writeHead(200, { 'Content-Type': 'text/plain', 'Content-Length': 2 });
			resp.end('ok');
		});
		srv.listen(0, '127.0.0.1', () => res({ srv, port: srv.address().port }));
	});
}

function startHolyWisp() {
	return new Promise((res, rej) => {
		const proc = spawn(
			BIN,
			[
				'--host',
				'127.0.0.1',
				'--port',
				'0',
				'--workers',
				'2',
				'--allow-loopback',
				'on',
				'--allow-direct-ip',
				'on',
				'--flood-protection',
				'off',
			],
			{ stdio: ['ignore', 'pipe', 'pipe'] },
		);
		let out = '';
		const onData = (c) => {
			out += c.toString('utf8');
			const m = /listening on 127\.0\.0\.1:(\d+)/.exec(out);
			if (m) res({ proc, port: Number(m[1]) });
		};
		proc.stdout.on('data', onData);
		proc.stderr.on('data', onData);
		proc.on('exit', (code) => rej(new Error(`holywisp exited (${code}): ${out}`)));
	});
}

async function drainBody(body) {
	let bytes = 0;
	const reader = body.getReader();
	for (;;) {
		const { done, value } = await reader.read();
		if (done) break;
		if (value) bytes += value.byteLength;
	}
	return bytes;
}

const { srv, port: originPort } = await startOrigin();
const { proc, port: wispPort } = await startHolyWisp();

try {
	const transport = new HolyWispTransport({
		wisp: `ws://127.0.0.1:${wispPort}/`,
		transparentDomains: [],
	});
	await transport.init();

	// 1. Latency benchmark (100 sequential small GETs)
	const latencies = [];
	const pingUrl = new URL(`http://127.0.0.1:${originPort}/ping`);
	for (let i = 0; i < 100; i++) {
		const t0 = performance.now();
		const r = await transport.request(pingUrl, 'GET', null, [], undefined);
		await drainBody(r.body);
		latencies.push(performance.now() - t0);
	}
	latencies.sort((a, b) => a - b);
	const p50 = latencies[50];
	const p95 = latencies[95];
	const p99 = latencies[99];

	// 2. Concurrent stream churn (200 requests, concurrency 16)
	const churnStart = performance.now();
	const churnTotal = 200;
	let churnDone = 0;
	await Promise.all(
		Array.from({ length: 16 }, async () => {
			while (churnDone < churnTotal) {
				churnDone++;
				const r = await transport.request(pingUrl, 'GET', null, [], undefined);
				await drainBody(r.body);
			}
		}),
	);
	const churnSec = (performance.now() - churnStart) / 1000;
	const churnRps = churnTotal / churnSec;

	// 3. Bulk download throughput (32 x 256 KiB = 8 MiB, concurrency 4)
	const bulkUrl = new URL(`http://127.0.0.1:${originPort}/bulk`);
	const bulkStart = performance.now();
	let bulkBytes = 0;
	let bulkLeft = 32;
	await Promise.all(
		Array.from({ length: 4 }, async () => {
			while (bulkLeft > 0) {
				bulkLeft--;
				const r = await transport.request(bulkUrl, 'GET', null, [], undefined);
				bulkBytes += await drainBody(r.body);
			}
		}),
	);
	const bulkSec = (performance.now() - bulkStart) / 1000;
	const bulkMBs = bulkBytes / (1024 * 1024) / bulkSec;

	console.log(`holywisp/transport benchmark (${BIN.includes('release') ? 'Release' : 'Debug'} binary):`);
	console.log(`  Latency (100x GET):     p50=${p50.toFixed(2)}ms  p95=${p95.toFixed(2)}ms  p99=${p99.toFixed(2)}ms`);
	console.log(`  Churn (200x, c=16):     ${churnRps.toFixed(1)} req/s`);
	console.log(`  Throughput (8 MiB c=4): ${bulkMBs.toFixed(1)} MiB/s`);

	transport.close();
} finally {
	proc.kill('SIGKILL');
	srv.closeAllConnections();
	srv.close();
}
