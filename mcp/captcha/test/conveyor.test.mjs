import assert from "node:assert/strict";
import fs from "node:fs";
import http from "node:http";
import net from "node:net";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { executeTool, handleRpcMessage } from "../../server.mjs";
import {
  CaptchaConveyorClient,
  CHALLENGE_FAMILIES,
  validateLoopbackEndpoint,
} from "../lib/conveyor.mjs";
import {
  assertPrivacyInvariant,
  encodeRgbaToPng,
  ExportRateLimiter,
  isPngBuffer,
  writePrivateReviewSheet,
} from "../lib/store.mjs";
import {
  CAPTCHA_TOOLS,
  createCaptchaRuntime,
  executeCaptchaTool,
  handleCaptchaRpcMessage,
} from "../server.mjs";

/**
 * Start a real loopback HTTP mock of the holyWisp C captcha service.
 * Intentionally injects sensitive fields (seed, answerSet, solutionHash,
 * tileLabels, corpusPath, tileUrl) into upstream responses so tests prove the
 * MCP layer strips and blocks every privacy leak.
 */
async function startLeakyMockCaptchaService() {
  const calls = [];
  const state = {
    poolDepth: 420,
    generatedTotal: 12000,
    servedTotal: 11580,
    droppedTotal: 12,
    rate: 185.5,
    mode: "active",
    watermarks: { low: 200, high: 800, target: 600 },
    auditStatusCode: 200,
  };

  const server = http.createServer((req, res) => {
    const chunks = [];
    req.on("data", (c) => chunks.push(c));
    req.on("end", () => {
      const rawBody = Buffer.concat(chunks).toString("utf8");
      let body = null;
      if (rawBody) {
        try {
          body = JSON.parse(rawBody);
        } catch {}
      }
      calls.push({ method: req.method, url: req.url, body });

      if (req.method === "GET" && req.url === "/_captcha/status") {
        res.writeHead(200, { "Content-Type": "application/json" });
        res.end(
          JSON.stringify({
            ...state,
            // Deliberate upstream leaks that MUST be stripped:
            corpusSeed: "super-secret-corpus-seed-999",
            corpusPath: "/var/lib/holywisp/captcha-corpus",
          }),
        );
        return;
      }

      if (req.method === "POST" && req.url === "/_captcha/tiles/generate") {
        const count = body?.count ?? 4;
        const difficulty = body?.difficulty ?? 5;
        const classes = ["circle", "square", "triangle", "ring"];
        const tiles = Array.from({ length: count }, (_, i) => ({
          class: classes[i % classes.length],
          difficulty,
          bytes: 1024 + i * 16,
          // Deliberate upstream leaks:
          seed: body?.seed,
          tilePath: `/var/lib/holywisp/tiles/${i}.png`,
          tileUrl: `http://127.0.0.1/tiles/${i}.png`,
        }));
        res.writeHead(200, { "Content-Type": "application/json" });
        res.end(JSON.stringify({ ok: true, seed: body?.seed, tiles }));
        return;
      }

      if (req.method === "POST" && req.url === "/_captcha/challenge") {
        res.writeHead(200, { "Content-Type": "application/json" });
        res.end(
          JSON.stringify({
            challengeId: "ch_0123456789abcdef0123456789abcdef",
            family: body?.family || "grid-select",
            difficulty: body?.difficulty || 5,
            imageRef: "/captcha/image/ch_0123456789abcdef?sig=deadbeef",
            query: "Select all tiles containing a circle",
            expectedCount: 3,
            gridSize: 3,
            expiresAt: Date.now() + 120_000,
            // Deliberate upstream leaks that MUST NEVER reach callers:
            answerSet: [0, 4, 8],
            matchingIndices: [0, 4, 8],
            solutionHash: "sha256:abcdef0123456789",
            seed: "ch-secret-seed-123456",
            tileLabels: ["circle", "bar", "dot", "arc", "circle", "cross", "ring", "square", "circle"],
          }),
        );
        return;
      }

      if (req.method === "POST" && req.url === "/_captcha/verify") {
        const accepted = Array.isArray(body?.answer) && body.answer.join(",") === "0,4,8";
        res.writeHead(200, { "Content-Type": "application/json" });
        res.end(
          JSON.stringify({
            accepted,
            verdict: accepted ? "accept" : "reject",
            reasonCode: accepted ? "OK" : "WRONG_ANSWER",
            // Deliberate upstream leak on rejection:
            answerSet: [0, 4, 8],
            seed: "ch-secret-seed-123456",
          }),
        );
        return;
      }

      if (req.method === "GET" && req.url === "/_captcha/audit") {
        res.writeHead(state.auditStatusCode, { "Content-Type": "application/json" });
        if (state.auditStatusCode !== 200) {
          res.end(JSON.stringify({ error: "not found" }));
          return;
        }
        res.end(
          JSON.stringify({
            poolDepth: state.poolDepth,
            rate: state.rate,
            mode: state.mode,
            watermarks: state.watermarks,
            tilesPerClass: { circle: 50, square: 40, triangle: 30, ring: 0, cross: 0, arc: 0, bar: 0, dot: 0 },
            difficultyDistribution: { 5: 120 },
            poolAgeDistribution: { lt10s: 40, s10To60: 60, s60To300: 20, gt300s: 0 },
            seed: "audit-secret-seed-777",
          }),
        );
        return;
      }

      if (req.method === "POST" && req.url === "/_captcha/sheet") {
        const w = 16;
        const h = 16;
        const rgba = Buffer.alloc(w * h * 4, 0x80);
        if (body?.seed === "raw-rgba-mode") {
          res.writeHead(200, { "Content-Type": "application/json" });
          res.end(
            JSON.stringify({
              width: w,
              height: h,
              tileCount: body?.count ?? 9,
              rgbaBase64: rgba.toString("base64"),
              seed: body?.seed,
            }),
          );
          return;
        }
        const png = encodeRgbaToPng(rgba, w, h);
        res.writeHead(200, { "Content-Type": "image/png" });
        res.end(png);
        return;
      }

      res.writeHead(404, { "Content-Type": "application/json" });
      res.end(JSON.stringify({ error: "unknown route" }));
    });
  });

  await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
  const { port } = server.address();
  return {
    baseUrl: `http://127.0.0.1:${port}`,
    calls,
    state,
    close: () => new Promise((resolve) => server.close(resolve)),
  };
}

async function getClosedLoopbackPort() {
  const srv = net.createServer();
  await new Promise((resolve) => srv.listen(0, "127.0.0.1", resolve));
  const { port } = srv.address();
  await new Promise((resolve) => srv.close(resolve));
  return port;
}

test("standalone captcha MCP exposes all 6 tools and routes through mcp/server.mjs", async () => {
  const mock = await startLeakyMockCaptchaService();
  try {
    const runtime = createCaptchaRuntime({ baseUrl: mock.baseUrl });
    const init = await handleCaptchaRpcMessage({ jsonrpc: "2.0", id: 1, method: "initialize", params: {} }, runtime);
    assert.equal(init.result.serverInfo.name, "holywisp-captcha-mcp");

    const list = await handleCaptchaRpcMessage({ jsonrpc: "2.0", id: 2, method: "tools/list", params: {} }, runtime);
    const names = list.result.tools.map((t) => t.name);
    assert.deepEqual(names, [
      "captcha_status",
      "captcha_generate_tiles",
      "captcha_make_challenge",
      "captcha_verify",
      "captcha_audit",
      "captcha_export_sheet",
    ]);
    assert.equal(CAPTCHA_TOOLS.length, 6);

    // Verify mcp/server.mjs single-line route delegates captcha_* cleanly
    const routed = await executeTool("captcha_status", {}, { captchaRuntime: runtime });
    assert.equal(routed.data.ok, true);
    assert.equal(routed.data.poolDepth, 420);
    assert.equal(routed.data.mode, "active");

    const rpcRouted = await handleRpcMessage(
      { jsonrpc: "2.0", id: 3, method: "tools/call", params: { name: "captcha_status", arguments: {} } },
      { captchaRuntime: runtime },
    );
    assert.equal(rpcRouted.result.isError, false);
    const parsed = JSON.parse(rpcRouted.result.content[0].text);
    assert.equal(parsed.poolDepth, 420);
  } finally {
    await mock.close();
  }
});

test("loopback endpoint guard rejects non-loopback HTTP hosts", () => {
  assert.throws(() => validateLoopbackEndpoint({ baseUrl: "http://example.com:6080" }), /non-loopback/i);
  assert.throws(() => validateLoopbackEndpoint({ baseUrl: "https://127.0.0.1:6080" }), /non-HTTP/i);
  assert.throws(() => validateLoopbackEndpoint({ baseUrl: "not a url" }), /Invalid captcha service URL/i);

  const okHttp = validateLoopbackEndpoint({ baseUrl: "http://127.0.0.1:6080/" });
  assert.equal(okHttp.kind, "http");
  assert.equal(okHttp.baseUrl, "http://127.0.0.1:6080");

  const okUnix = validateLoopbackEndpoint({ socketPath: "/tmp/holywisp-captcha.sock" });
  assert.equal(okUnix.kind, "unix");
});

test("argument validation rejects bad counts, missing seeds, unknown families, and missing verify fields", async () => {
  const client = new CaptchaConveyorClient({
    baseUrl: "http://127.0.0.1:6080",
    requestImpl: async () => {
      throw new Error("should not reach transport on invalid arguments");
    },
  });

  // captcha_generate_tiles
  assert.equal((await client.generateTiles({ count: 0, seed: "abc" })).code, "INVALID_ARGUMENT");
  assert.equal((await client.generateTiles({ count: 1001, seed: "abc" })).code, "INVALID_ARGUMENT");
  assert.equal((await client.generateTiles({ count: 2.5, seed: "abc" })).code, "INVALID_ARGUMENT");
  assert.equal((await client.generateTiles({ count: 5 })).code, "INVALID_ARGUMENT");
  assert.equal((await client.generateTiles({ count: 5, seed: "   " })).code, "INVALID_ARGUMENT");
  assert.equal((await client.generateTiles({ count: 5, seed: "abc", difficulty: 99 })).code, "INVALID_ARGUMENT");

  // captcha_make_challenge
  assert.equal((await client.makeChallenge({ family: "bogus" })).code, "INVALID_ARGUMENT");
  assert.equal((await client.makeChallenge({ family: "grid-select", difficulty: 0 })).code, "INVALID_ARGUMENT");
  assert.equal((await client.makeChallenge({ family: "grid-select", difficulty: 11 })).code, "INVALID_ARGUMENT");

  // captcha_verify
  assert.equal((await client.verifyChallenge({ answer: [0] })).code, "INVALID_ARGUMENT");
  assert.equal((await client.verifyChallenge({ challengeId: "ch_1" })).code, "INVALID_ARGUMENT");

  // captcha_export_sheet
  assert.equal((await client.exportSheet({ human_review: true, count: 0 })).code, "INVALID_ARGUMENT");
  assert.equal((await client.exportSheet({ human_review: true, count: 101 })).code, "INVALID_ARGUMENT");
  assert.equal((await client.exportSheet({ human_review: true, count: 9, columns: 20 })).code, "INVALID_ARGUMENT");
});

test("privacy invariant: no tool response ever contains answer set, seed, tile labels, or corpus paths", async () => {
  const mock = await startLeakyMockCaptchaService();
  try {
    const runtime = createCaptchaRuntime({ baseUrl: mock.baseUrl });
    const secretSeed = "repro-seed-alpha-987654";

    const status = (await executeCaptchaTool("captcha_status", {}, { captchaRuntime: runtime })).data;
    const gen = (
      await executeCaptchaTool("captcha_generate_tiles", { count: 4, seed: secretSeed, difficulty: 6 }, { captchaRuntime: runtime })
    ).data;
    assert.equal(gen.ok, true);
    assert.equal(gen.count, 4);
    assert.ok(gen.totalBytes > 0);
    assert.equal(gen.tiles[0].class, "circle");

    const challenges = [];
    for (const family of CHALLENGE_FAMILIES) {
      const ch = (await executeCaptchaTool("captcha_make_challenge", { family, difficulty: 5 }, { captchaRuntime: runtime })).data;
      assert.equal(ch.ok, true);
      assert.equal(ch.family, family);
      assert.equal(ch.expectedCount, 3);
      assert.ok(ch.imageRef.startsWith("/captcha/image/"));
      challenges.push(ch);
    }

    const okVerify = (
      await executeCaptchaTool(
        "captcha_verify",
        { challengeId: challenges[0].challengeId, answer: [0, 4, 8] },
        { captchaRuntime: runtime },
      )
    ).data;
    assert.equal(okVerify.ok, true);
    assert.equal(okVerify.accepted, true);
    assert.equal(okVerify.verdict, "accept");
    assert.equal(okVerify.reasonCode, "OK");

    const badVerify = (
      await executeCaptchaTool(
        "captcha_verify",
        { challengeId: challenges[0].challengeId, answer: [1, 2] },
        { captchaRuntime: runtime },
      )
    ).data;
    assert.equal(badVerify.ok, true);
    assert.equal(badVerify.accepted, false);
    assert.equal(badVerify.verdict, "reject");
    assert.equal(badVerify.reasonCode, "WRONG_ANSWER");

    const audit = (await executeCaptchaTool("captcha_audit", {}, { captchaRuntime: runtime })).data;
    assert.equal(audit.ok, true);

    const allPayloads = [status, gen, ...challenges, okVerify, badVerify, audit];
    const forbiddenTokens = [
      "answerSet",
      "matchingIndices",
      "solutionHash",
      "tileLabels",
      "corpusPath",
      "tilePath",
      "tileUrl",
      "corpusSeed",
      secretSeed,
      "ch-secret-seed-123456",
      "super-secret-corpus-seed-999",
      "audit-secret-seed-777",
    ];
    for (const payload of allPayloads) {
      const serialized = JSON.stringify(payload);
      for (const token of forbiddenTokens) {
        assert.ok(!serialized.includes(token), `Privacy leak detected: found '${token}' in ${serialized}`);
      }
    }

    // Directly test assertPrivacyInvariant catches leaks if ever introduced
    assert.throws(() => assertPrivacyInvariant("test_tool", { ok: true, answerSet: [1, 2] }), /Privacy invariant violated/);
    assert.throws(() => assertPrivacyInvariant("test_tool", { ok: true, nested: { seed: "xyz" } }), /Privacy invariant violated/);
    assert.throws(
      () => assertPrivacyInvariant("test_tool", { ok: true, note: "echoed super-secret-seed" }, { forbiddenValues: ["super-secret-seed"] }),
      /Privacy invariant violated/,
    );
  } finally {
    await mock.close();
  }
});

test("captcha_export_sheet enforces human_review gate, rate limit, and private non-web-servable PNG path", async () => {
  const mock = await startLeakyMockCaptchaService();
  const createdFiles = [];
  try {
    let now = 1_700_000_000_000;
    const rateLimiter = new ExportRateLimiter({ maxRequests: 2, windowMs: 60_000, nowFn: () => now });
    const runtime = createCaptchaRuntime({ baseUrl: mock.baseUrl, rateLimiter });

    // Gate: omitted, false, and string "true" must all be rejected WITHOUT hitting backend
    const beforeCalls = mock.calls.length;
    assert.equal((await executeCaptchaTool("captcha_export_sheet", {}, { captchaRuntime: runtime })).data.code, "HUMAN_REVIEW_REQUIRED");
    assert.equal(
      (await executeCaptchaTool("captcha_export_sheet", { human_review: false }, { captchaRuntime: runtime })).data.code,
      "HUMAN_REVIEW_REQUIRED",
    );
    assert.equal(
      (await executeCaptchaTool("captcha_export_sheet", { human_review: "true" }, { captchaRuntime: runtime })).data.code,
      "HUMAN_REVIEW_REQUIRED",
    );
    assert.equal(mock.calls.length, beforeCalls, "gated export must not call backend service");

    // 1st allowed export (direct PNG from C service)
    const exp1 = (
      await executeCaptchaTool("captcha_export_sheet", { human_review: true, count: 9, columns: 3 }, { captchaRuntime: runtime })
    ).data;
    assert.equal(exp1.ok, true);
    assert.equal(exp1.notWebServable, true);
    assert.ok(exp1.sheetPath.startsWith(os.tmpdir()));
    assert.ok(exp1.sheetPath.endsWith(".png"));
    assert.equal(exp1.rateLimitRemaining, 1);
    const png1 = fs.readFileSync(exp1.sheetPath);
    assert.ok(isPngBuffer(png1), "exported sheet must be a valid PNG");
    createdFiles.push(exp1.sheetPath);

    // 2nd allowed export (RGBA -> PNG fallback + seed privacy check)
    const exp2 = (
      await executeCaptchaTool(
        "captcha_export_sheet",
        { human_review: true, count: 4, seed: "raw-rgba-mode" },
        { captchaRuntime: runtime },
      )
    ).data;
    assert.equal(exp2.ok, true);
    assert.equal(exp2.rateLimitRemaining, 0);
    assert.ok(!JSON.stringify(exp2).includes("raw-rgba-mode"), "seed must not be echoed in export response");
    assert.ok(isPngBuffer(fs.readFileSync(exp2.sheetPath)));
    createdFiles.push(exp2.sheetPath);

    // 3rd export within 60s window -> RATE_LIMITED
    const exp3 = (await executeCaptchaTool("captcha_export_sheet", { human_review: true }, { captchaRuntime: runtime })).data;
    assert.equal(exp3.ok, false);
    assert.equal(exp3.code, "RATE_LIMITED");
    assert.ok(exp3.retryAfterMs > 0);

    // Advance clock past window -> allowed again
    now += 61_000;
    const exp4 = (await executeCaptchaTool("captcha_export_sheet", { human_review: true }, { captchaRuntime: runtime })).data;
    assert.equal(exp4.ok, true);
    createdFiles.push(exp4.sheetPath);

    // Web-servable path guard
    assert.throws(() => writePrivateReviewSheet(png1, { baseDir: "/var/www/html" }), /web-servable/i);
  } finally {
    for (const f of createdFiles) {
      try {
        fs.unlinkSync(f);
      } catch {}
    }
    await mock.close();
  }
});

test("captcha_audit detects missing classes and stalled pool refill anomalies", async () => {
  const mock = await startLeakyMockCaptchaService();
  try {
    mock.state.poolDepth = 50; // below low watermark (200)
    mock.state.rate = 0;
    mock.state.mode = "idle";

    const runtime = createCaptchaRuntime({ baseUrl: mock.baseUrl });
    const audit = (await executeCaptchaTool("captcha_audit", {}, { captchaRuntime: runtime })).data;
    assert.equal(audit.ok, true);
    const codes = audit.anomalies.map((a) => a.code);
    assert.ok(codes.includes("MISSING_TILE_CLASSES"), `expected MISSING_TILE_CLASSES in ${JSON.stringify(codes)}`);
    assert.ok(codes.includes("POOL_NOT_REFILLING"), `expected POOL_NOT_REFILLING in ${JSON.stringify(codes)}`);
  } finally {
    await mock.close();
  }
});

test("all tools return clean, actionable SERVICE_UNAVAILABLE error when C service is down", async () => {
  const closedPort = await getClosedLoopbackPort();
  const downUrl = `http://127.0.0.1:${closedPort}`;
  const runtime = createCaptchaRuntime({ baseUrl: downUrl, timeoutMs: 2000 });

  const checks = [
    ["captcha_status", {}],
    ["captcha_generate_tiles", { count: 2, seed: "down-test-seed" }],
    ["captcha_make_challenge", { family: "grid-select", difficulty: 3 }],
    ["captcha_verify", { challengeId: "ch_missing", answer: [0] }],
    ["captcha_audit", {}],
    ["captcha_export_sheet", { human_review: true }],
  ];

  for (const [toolName, args] of checks) {
    const out = await executeCaptchaTool(toolName, args, { captchaRuntime: runtime });
    assert.equal(out.data.ok, false, `${toolName} should report ok:false when service is down`);
    assert.equal(out.data.code, "SERVICE_UNAVAILABLE", `${toolName} should report SERVICE_UNAVAILABLE`);
    assert.match(out.data.error, /not running at/i, `${toolName} error should explain service is not running`);
    assert.match(out.data.error, /start it with/i, `${toolName} error should be actionable`);
    assert.ok(!/\n\s+at\s+/.test(out.data.error), `${toolName} error must not include a raw stack trace`);
  }
});
