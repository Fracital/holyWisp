import assert from "node:assert/strict";
import crypto from "node:crypto";
import fs from "node:fs";
import http from "node:http";
import os from "node:os";
import path from "node:path";
import test from "node:test";
import { analyzeWispData, classifyLogLines } from "../lib/anomalies.mjs";
import { getClientIdentity, renderAuditTable } from "../lib/audit.mjs";
import { renderLibsHealthTable } from "../lib/backbone_ops.mjs";
import { parseDiagnostics } from "../lib/diagnostics.mjs";
import { runCommand } from "../lib/exec.mjs";
import { applyConfigEdits, buildActiveSlotReloadLines, buildBlueGreenReplaceCmd, buildSiteConfigTemplate, collectExtBundles, computeBackupAge, configApply, configEdit, configRead, deploySingleCall, filterStandbyEdgeUnits, isSecretEnvKey, parseSiteLinksFromConfigs, probeUrls, redactEnvContent, renderDivideContainersTable, renderPm2Table, renderSiteLinksTable, renderStatsDashboard, validateEdgeRelPath, validateEnvContent, verifyDeployProfile } from "../lib/edge.mjs";
import { FILTER_VENDOR_SLUGS, renderFilterBulkCheck, renderFilterCheck, renderFilterExtensions, renderFilterVendors } from "../lib/filter.mjs";
import { renderGraphDashboard } from "../lib/graph.mjs";
import { PROJECTS } from "../lib/registry.mjs";
import { discoverSuites, parseTestSummary } from "../lib/test_runner.mjs";
import { createTheme, renderBrailleChart, renderResponsiveTable, renderSparkline, visibleWidth } from "../lib/tui.mjs";
import { createRuntime, executeTool, handleRpcMessage, HOLYWISP_TOOLS } from "../server.mjs";

test("MCP initialize and tools/list expose all 64 tools", async () => {
  const notifications = [];
  const runtime = createRuntime((method, params) => notifications.push({ method, params }));

  const init = await handleRpcMessage({ jsonrpc: "2.0", id: 1, method: "initialize", params: {} }, runtime);
  assert.equal(init.result.serverInfo.name, "holywisp-mcp");

  const list = await handleRpcMessage({ jsonrpc: "2.0", id: 2, method: "tools/list", params: {} }, runtime);
  assert.equal(list.result.tools.length, 64);
  assert.equal(HOLYWISP_TOOLS.length, 64);
  const names = new Set(list.result.tools.map((t) => t.name));
  for (const required of [
    "hw_list",
    "hw_stats",
    "hw_graph",
    "hw_filter_check",
    "hw_filter_bulkcheck",
    "hw_filter_vendors",
    "hw_rbac",
    "hw_service_control",
    "hw_service_add",
    "hw_service_delete",
    "hw_config_read",
    "hw_config_apply",
    "hw_config_edit",
    "hw_config_delete",
    "hw_audit",
    "hw_anomalies",
    "hw_cloak",
    "hw_domain",
    "hw_linkbot",
    "hw_libs_health",
    "hw_test",
    "hw_test_list",
    "hw_test_suite",
    "hw_deploy",
    "hw_verify",
    "hw_ship",
    "hw_dev_start",
    "hw_worktree_create",
    "hw_worktree_cleanup",
    "hw_logs",
    "hw_cf_status",
    "hw_cf_pages",
    "hw_pm_list",
    "hw_pm_deploy",
    "hw_cf_deploy",
    "hw_cf_dns",
    "hw_cf_sync_creds",
    "hw_cf_cutover",
  ]) {
    assert.ok(names.has(required), `missing tool ${required}`);
  }
});

test("diagnostics parser extracts GCC, Cargo, tsc, CMake, Vite, and holyWisp errors", () => {
  const gcc = parseDiagnostics("src/server/main.c:42:9: error: expected ';' before 'return'");
  assert.equal(gcc.category, "compile");
  assert.equal(gcc.errorCount, 1);
  assert.equal(gcc.diagnostics[0].file, "src/server/main.c");
  assert.equal(gcc.diagnostics[0].line, 42);

  const cargo = parseDiagnostics("error[E0308]: mismatched types\n  --> src/ready.rs:19:5");
  assert.equal(cargo.category, "compile");
  assert.equal(cargo.diagnostics[0].code, "E0308");
  assert.equal(cargo.diagnostics[0].file, "src/ready.rs");
  assert.equal(cargo.diagnostics[0].line, 19);

  const tsc = parseDiagnostics("src/app.ts(10,3): error TS2322: Type 'string' is not assignable to type 'number'.");
  assert.equal(tsc.category, "typecheck");
  assert.equal(tsc.diagnostics[0].code, "TS2322");

  const cmake = parseDiagnostics("CMake Error at CMakeLists.txt:15 (add_executable):\n  Cannot find source file");
  assert.equal(cmake.category, "compile");
  assert.equal(cmake.diagnostics[0].file, "CMakeLists.txt");

  const vite = parseDiagnostics("Unexpected token\nfile: /tmp/src/App.tsx:7:12");
  assert.equal(vite.category, "bundler");
  assert.equal(vite.diagnostics[0].file, "/tmp/src/App.tsx");

  const hw = parseDiagnostics("holywisp -t: unknown directive 'foo' in /tmp/site.conf:8");
  assert.equal(hw.category, "config");
  assert.equal(hw.diagnostics[0].line, 8);
});

test("pm2 table and stats dashboard render expected sections", () => {
  const table = renderPm2Table([
    { id: 0, name: "abulxt-edge-wisp", scope: "edge", mode: "systemd", pid: 1234, uptime: "02:10", restarts: 1, status: "online", cpuPct: 4.2, memMb: 38.5, endpoint: "edge" },
    { id: 1, name: "kn-rentd", scope: "edge", mode: "systemd", pid: 1235, uptime: "02:10", restarts: 0, status: "online", cpuPct: 1.3, memMb: 11.5, endpoint: "edge" },
  ]);
  assert.match(table, /abulxt-edge-wisp/);
  assert.match(table, /38\.5 MB/);
  assert.match(table, /4\.2%/);
  assert.match(table, /TOTAL \(2 svc\)/);
  assert.match(table, /5\.5%/);
  assert.match(table, /50\.0 MB/);

  const stats = renderStatsDashboard(
    {
      now: { downBps: 41677680, upBps: 859724, sessionsActive: 96, streamsActive: 391 },
      peak24h: { bps: 2758836176 },
      totals: { h5: { bytes: 1024 * 1024 * 1024, sessions: 313 }, d7: { bytes: 2e9, sessions: 500 }, d30: { bytes: 3e9, sessions: 900 }, all: { bytes: 4e9, sessions: 1200 } },
      clients: { today: 93, d30: 93 },
      byodDomains: 18,
      sites: [{ site: "edge", city: "Ashburn", country: "US", up: true, downBps: 1000, upBps: 500, sessionsActive: 10, streamsActive: 20 }],
      domains: [{ key: "wispbaby", label: "wisp.baby", downBps: 1000, upBps: 200, sessionsActive: 5 }],
    },
    {
      serverUptime: { seconds: 86400, formatted: "1d 0h 0m" },
      serviceUptime: { seconds: 3600, formatted: "1h 0m 0s" },
      system: {
        cpuPct: 14.2,
        cores: 16,
        loadAvg: [1.1, 0.9, 0.7],
        memTotalBytes: 32 * 1024 ** 3,
        memUsedBytes: 8 * 1024 ** 3,
        memPct: 25.0,
        swapTotalBytes: 0,
        swapUsedBytes: 0,
        diskTotalBytes: 100 * 1024 ** 3,
        diskUsedBytes: 40 * 1024 ** 3,
        diskPct: 40.0,
        psi: { cpu: 0.1, io: 0.02, memory: 0.0 },
      },
      process: { pid: 4242, cpuPct: 21.5, rssBytes: 128 * 1024 ** 2, cgroupBytes: 150 * 1024 ** 2, threads: 18, fds: 256 },
      runtime: {
        connections: { active: 80, total: 4000, webSocket: { active: 40, total: 90 }, webTransport: { active: 6, total: 13 }, httpReplies: 6100 },
        streams: { active: 180, total: 1700 },
        bytes: { in: 1024 * 1024, out: 10 * 1024 * 1024 },
        refused: { connectionRate: 0, connectionLimit: 0, reputation: 0 },
        blocked: { filter: 1, egress: 2 },
        throttled: { source: 0, dest: 0, syns: 0, lookups: 0 },
        queueBudget: { pauses: 0 },
      },
    },
  );
  assert.match(stats, /Host CPU:/);
  assert.match(stats, /Host Mem:/);
  assert.match(stats, /holyWisp:/);
  assert.match(stats, /Combined:/);
  assert.match(stats, /Overall Runtime/);
  assert.match(stats, /Conns:/);
  assert.match(stats, /Defense:/);
  assert.match(stats, /Sessions: 96/);
  assert.match(stats, /wisp\.baby/);
});

test("hw_dev_start serves static directory via holywisp and hw_dev_stop cleans up", async (t) => {
  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "hw-mcp-dev-"));
  t.after(() => fs.rmSync(tmp, { recursive: true, force: true }));
  fs.writeFileSync(path.join(tmp, "index.html"), "<h1>holywisp-mcp-ok</h1>\n");

  const notifications = [];
  const runtime = createRuntime((method, params) => notifications.push({ method, params }));

  const started = await handleRpcMessage(
    {
      jsonrpc: "2.0",
      id: 10,
      method: "tools/call",
      params: { name: "hw_dev_start", arguments: { project: "static", rootDir: tmp, readyPath: "/" } },
    },
    runtime,
  );
  const startPayload = JSON.parse(started.result.content[0].text);
  assert.equal(startPayload.ok, true, `hw_dev_start failed: ${started.result.content[0].text}`);

  t.after(async () => {
    await runtime.devManager.stop(startPayload.id);
    for (const ext of [".json", ".log"]) {
      try {
        fs.unlinkSync(`/tmp/holywisp-mcp/dev/${startPayload.id}${ext}`);
      } catch {}
    }
  });

  const resp = await fetch(`${startPayload.url}/`);
  assert.equal(resp.status, 200);
  const html = await resp.text();
  assert.match(html, /holywisp-mcp-ok/);

  const logs = await handleRpcMessage(
    { jsonrpc: "2.0", id: 11, method: "tools/call", params: { name: "hw_dev_logs", arguments: { id: startPayload.id } } },
    runtime,
  );
  assert.equal(logs.result.isError, false);

  const stopped = await handleRpcMessage(
    { jsonrpc: "2.0", id: 12, method: "tools/call", params: { name: "hw_dev_stop", arguments: { id: startPayload.id } } },
    runtime,
  );
  const stopPayload = JSON.parse(stopped.result.content[0].text);
  assert.equal(stopPayload.ok, true);
  assert.equal(stopPayload.stopped, true);
});

test("worktree lifecycle handles create, list, dirty refusal, and forced cleanup", async (t) => {
  const repo = fs.mkdtempSync(path.join(os.tmpdir(), "hw-mcp-wt-"));
  t.after(() => fs.rmSync(repo, { recursive: true, force: true }));

  await runCommand("git", ["init", "-b", "master", repo]);
  await runCommand("git", ["-C", repo, "config", "user.email", "test@example.com"]);
  await runCommand("git", ["-C", repo, "config", "user.name", "Test"]);
  await runCommand("git", ["-C", repo, "remote", "add", "origin", "git@github.com:Fracital/test-repo.git"]);
  fs.writeFileSync(path.join(repo, "README.md"), "init\n");
  await runCommand("git", ["-C", repo, "add", "README.md"]);
  await runCommand("git", ["-C", repo, "commit", "-m", "init"]);

  const runtime = createRuntime(() => {});

  const created = await handleRpcMessage(
    {
      jsonrpc: "2.0",
      id: 20,
      method: "tools/call",
      params: { name: "hw_worktree_create", arguments: { repoPath: repo, name: "feat-alpha" } },
    },
    runtime,
  );
  const createdJson = JSON.parse(created.result.content[0].text);
  assert.equal(createdJson.ok, true);
  assert.ok(fs.existsSync(createdJson.path));

  fs.writeFileSync(path.join(createdJson.path, "dirty.txt"), "uncommitted\n");
  fs.mkdirSync(path.join(createdJson.path, "target"), { recursive: true });
  fs.writeFileSync(path.join(createdJson.path, "target", "artifact.bin"), "x");

  const listed = await handleRpcMessage(
    { jsonrpc: "2.0", id: 21, method: "tools/call", params: { name: "hw_worktree_list", arguments: { repoPath: repo } } },
    runtime,
  );
  const listedJson = JSON.parse(listed.result.content[0].text);
  assert.equal(listedJson.count, 2);

  const refusedCleanup = await handleRpcMessage(
    { jsonrpc: "2.0", id: 22, method: "tools/call", params: { name: "hw_worktree_cleanup", arguments: { path: createdJson.path } } },
    runtime,
  );
  assert.equal(refusedCleanup.result.isError, true);

  const forcedCleanup = await handleRpcMessage(
    {
      jsonrpc: "2.0",
      id: 23,
      method: "tools/call",
      params: { name: "hw_worktree_cleanup", arguments: { path: createdJson.path, force: true, removeBranch: true } },
    },
    runtime,
  );
  const forcedJson = JSON.parse(forcedCleanup.result.content[0].text);
  assert.equal(forcedJson.ok, true);
  assert.equal(forcedJson.branchDeleted, true);
  assert.equal(fs.existsSync(createdJson.path), false);
});

test("hw_deploy dryRun emits MCP progress notifications", async () => {
  const notifications = [];
  const runtime = createRuntime((method, params) => notifications.push({ method, params }));

  const res = await handleRpcMessage(
    {
      jsonrpc: "2.0",
      id: 30,
      method: "tools/call",
      params: {
        _meta: { progressToken: "tok-1" },
        name: "hw_deploy",
        arguments: { target: "vibeos", dryRun: true },
      },
    },
    runtime,
  );
  const payload = JSON.parse(res.result.content[0].text);
  assert.equal(payload.ok, true);
  assert.equal(payload.dryRun, true);
  const progressEvents = notifications.filter((n) => n.method === "notifications/progress");
  assert.ok(progressEvents.length >= 3, `expected >=3 progress events, got ${progressEvents.length}`);
  assert.equal(progressEvents[0].params.progressToken, "tok-1");
});

test("hw_service_add and hw_service_delete manage custom registry services and validate dryRuns", async (t) => {
  const tmpSvcFile = path.join(os.tmpdir(), `hw-mcp-services-${process.pid}.json`);
  const prevEnv = process.env.HOLYWISP_MCP_SERVICES_FILE;
  process.env.HOLYWISP_MCP_SERVICES_FILE = tmpSvcFile;
  t.after(() => {
    if (prevEnv === undefined) delete process.env.HOLYWISP_MCP_SERVICES_FILE;
    else process.env.HOLYWISP_MCP_SERVICES_FILE = prevEnv;
    try {
      fs.unlinkSync(tmpSvcFile);
    } catch {}
  });

  const runtime = createRuntime(() => {});

  const addReg = await handleRpcMessage(
    {
      jsonrpc: "2.0",
      id: 40,
      method: "tools/call",
      params: {
        name: "hw_service_add",
        arguments: {
          kind: "registry",
          name: "qa-custom-app",
          repo: "/tmp/qa-custom-app",
          description: "QA test custom registry service",
          healthUrls: ["https://qa.example.com/health"],
        },
      },
    },
    runtime,
  );
  assert.equal(addReg.result.isError, false);

  const listSvc = await handleRpcMessage(
    { jsonrpc: "2.0", id: 41, method: "tools/call", params: { name: "hw_services_list", arguments: {} } },
    runtime,
  );
  const summary = JSON.parse(listSvc.result.content[0].text);
  assert.ok(summary.projects.some((p) => p.name === "qa-custom-app" && p.custom === true));

  const delReg = await handleRpcMessage(
    {
      jsonrpc: "2.0",
      id: 42,
      method: "tools/call",
      params: { name: "hw_service_delete", arguments: { kind: "registry", name: "qa-custom-app" } },
    },
    runtime,
  );
  assert.equal(delReg.result.isError, false);

  const dryUnit = await handleRpcMessage(
    {
      jsonrpc: "2.0",
      id: 43,
      method: "tools/call",
      params: {
        name: "hw_service_add",
        arguments: {
          kind: "systemd",
          name: "hw-qa-dry",
          execStart: "/bin/true",
          dryRun: true,
        },
      },
    },
    runtime,
  );
  const dryUnitJson = JSON.parse(dryUnit.result.content[0].text);
  assert.equal(dryUnitJson.ok, true);
  assert.match(dryUnitJson.unitContent, /# managed-by: holywisp-mcp/);

  const refuseCore = await handleRpcMessage(
    {
      jsonrpc: "2.0",
      id: 44,
      method: "tools/call",
      params: { name: "hw_service_delete", arguments: { kind: "systemd", name: "abulxt-edge-wisp.service" } },
    },
    runtime,
  );
  assert.equal(refuseCore.result.isError, true);
});

test("anomaly detector, audit table, libs table, and protected config delete checks work", async () => {
  const wispRes = analyzeWispData(
    {
      stale: true,
      ts: Date.now() - 90_000,
      now: { downBps: 500_000_000, upBps: 10_000_000, sessionsActive: 600, streamsActive: 18000 },
      peak24h: { bps: 550_000_000 },
      totals: { h5: { bytes: 500 }, d7: { bytes: 400 }, d30: { bytes: 1000 } },
      sites: [{ site: "edge", up: true }],
      domains: [{ key: "fracital", downBps: 100_000_000, sessionsActive: 10 }],
      tail: { sites: { edge: [10_000_000, 12_000_000, 11_000_000] } },
    },
    2200,
  );
  const kinds = new Set(wispRes.findings.map((f) => f.kind));
  assert.ok(kinds.has("wisp_stale_sample"));
  assert.ok(kinds.has("traffic_influx"));
  assert.ok(kinds.has("wisp_data_inconsistency"));
  assert.ok(kinds.has("wisp_totals_inconsistency"));
  assert.ok(kinds.has("slow_connectivity"));

  const classified = classifyLogLines([
    "[warn] flood: limit exceeded for 1.2.3.4",
    "[error] tls handshake failed",
    "[error] upstream 502 Bad Gateway",
  ]);
  assert.equal(classified.attackCount, 1);
  assert.equal(classified.authTlsCount, 1);
  assert.equal(classified.errorCount, 1);

  const benignRouterDisconnect = classifyLogLines([
    "2026-12-18T06:36:46+00:00 edge python3[13843]: 2026-12-18 06:36:46,101 edge-router INFO connect pogothere.xyz:443 (shady) failed:",
  ]);
  assert.equal(benignRouterDisconnect.attackCount, 0);
  assert.deepEqual(benignRouterDisconnect.attackSamples, []);

  const attackFiltered = classifyLogLines([
    "2026-12-18T06:36:46+00:00 edge python3[13843]: 2026-12-18 06:36:46,101 edge-router INFO connect pogothere.xyz:443 (shady) failed:",
    "2026-12-18T06:36:46+00:00 edge python3[13843]: 2026-12-18 06:36:46,101 edge-router INFO connect example.com:443 (flood) failed:",
    "[warn] flood: burst from 1.2.3.4",
    "[warn] rate-limit hit for 1.2.3.4",
    "HTTP/1.1 429 Too Many Requests",
    "[warn] egress deny 10.0.0.1:443",
  ]);
  assert.equal(attackFiltered.attackCount, 4);
  assert.equal(
    attackFiltered.attackSamples.some((line) => line.includes("edge-router INFO connect")),
    false,
  );

  const actor = getClientIdentity();
  assert.ok(actor.user && actor.hostname);
  const auditTbl = renderAuditTable([
    { ts: "2026-12-18T05:00:00Z", action: "config_edit", target: "vibeos.conf", ok: true, requestIp: "172.16.5.20", user: "dev", hostname: "devbox", desktop: "headless", summary: "ok" },
  ]);
  assert.match(auditTbl, /172\.16\.5\.20/);

  const libsTbl = renderLibsHealthTable([
    { file: "libhw_holt.so", loadedInProcess: true, staleDeletedMapping: false, hasAbiV1: true, hasHealthV1: false, status: "healthy", httpStatus: 200, sizeBytes: 189416, healthEndpoint: "https://fracit.al/_holt/health" },
  ]);
  assert.match(libsTbl, /libhw_holt\.so/);

  const runtime = createRuntime(() => {});
  const refusedDel = await handleRpcMessage(
    { jsonrpc: "2.0", id: 50, method: "tools/call", params: { name: "hw_config_delete", arguments: { file: "holywisp.conf" } } },
    runtime,
  );
  assert.equal(refusedDel.result.isError, true);

  const ctestSum = parseTestSummary("ctest", "100% tests passed, 0 tests failed out of 42");
  assert.equal(ctestSum.passed, 42);
  assert.equal(ctestSum.failed, 0);

  const nodeSum = parseTestSummary("node-test", "ℹ pass 9\nℹ fail 1\n✖ bad case (1.2ms)\n");
  assert.equal(nodeSum.passed, 9);
  assert.equal(nodeSum.failed, 1);
  assert.deepEqual(nodeSum.failedTests, ["bad case"]);

  const cargoSum = parseTestSummary("cargo", "test result: ok. 14 passed; 0 failed; 2 ignored;");
  assert.equal(cargoSum.passed, 14);
  assert.equal(cargoSum.skipped, 2);

  const suiteList = discoverSuites({ project: "holywisp" });
  assert.equal(suiteList.ok, true);
  assert.ok(suiteList.projects[0].suites.some((s) => s.name === "mcp"));
});

test("vibeos targeted modes, rsync-release dry-run, and verifyDeployProfile checks", async (t) => {
  const vibe = PROJECTS.vibeos;
  for (const bMode of ["wasm", "cli", "snapshots", "precompress", "quick", "web"]) {
    assert.ok(vibe.builds[bMode], `Missing vibeos build mode '${bMode}'`);
  }
  assert.ok(vibe.dev.native, "Missing vibeos.dev.native");
  assert.equal(vibe.deploy.modes.web.kind, "rsync-release");
  assert.equal(vibe.deploy.modes.quick.kind, "rsync-release");
  for (const dMode of ["web", "quick", "wasm", "cli", "native", "snapshots"]) {
    assert.ok(vibe.deploy.modes[dMode], `Missing vibeos deploy mode '${dMode}'`);
  }

  // Exercise hw_deploy dryRun across targeted vibeos modes against a temp tree
  const tmpRepo = fs.mkdtempSync(path.join(os.tmpdir(), "hw-vibeos-dry-"));
  t.after(() => fs.rmSync(tmpRepo, { recursive: true, force: true }));
  fs.mkdirSync(path.join(tmpRepo, "dist/native"), { recursive: true });
  fs.mkdirSync(path.join(tmpRepo, "public/vibedos-wasm"), { recursive: true });
  fs.mkdirSync(path.join(tmpRepo, "public/vibebox"), { recursive: true });
  fs.mkdirSync(path.join(tmpRepo, "public/vibedos-states"), { recursive: true });
  fs.writeFileSync(path.join(tmpRepo, "dist/index.html"), "<html>ok</html>\n");
  fs.writeFileSync(path.join(tmpRepo, "dist/native/session.json"), '{"base":"/native/v/test/"}');
  fs.writeFileSync(path.join(tmpRepo, "public/vibedos-wasm/vibe-core.wasm"), Buffer.from([0x00, 0x61, 0x73, 0x6d]));
  fs.writeFileSync(path.join(tmpRepo, "public/vibebox/manifest.json"), '{"name":"vibebox"}');
  fs.writeFileSync(path.join(tmpRepo, "public/vibedos-states/manifest.json"), "{}");

  const runtime = createRuntime(() => {});
  for (const mode of ["web", "quick", "wasm", "cli", "native", "snapshots"]) {
    const res = await handleRpcMessage(
      {
        jsonrpc: "2.0",
        id: `dry-${mode}`,
        method: "tools/call",
        params: { name: "hw_deploy", arguments: { target: "vibeos", mode, worktreePath: tmpRepo, dryRun: true } },
      },
      runtime,
    );
    const parsed = JSON.parse(res.result.content[0].text);
    assert.equal(parsed.ok, true, `hw_deploy dryRun failed for vibeos:${mode}: ${res.result.content[0].text}`);
    assert.equal(parsed.dryRun, true);
  }

  // Exercise verifyDeployProfile("vibeos") pass + COOP/COEP fail cases
  let coopVal = "same-origin";
  const srv = http.createServer((req, res) => {
    res.setHeader("Cross-Origin-Opener-Policy", coopVal);
    res.setHeader("Cross-Origin-Embedder-Policy", "credentialless");
    if (req.url === "/") {
      res.writeHead(200, { "Content-Type": "text/html" });
      res.end("<html>ok</html>");
    } else if (req.url === "/vibebox/manifest.json" || req.url === "/native/v/abc/apps-catalog.json") {
      res.writeHead(200, { "Content-Type": "application/json" });
      res.end('{"ok":true}');
    } else if (req.url === "/native/session.json") {
      res.writeHead(200, { "Content-Type": "application/json" });
      res.end('{"base":"/native/v/abc/"}');
    } else if (req.url === "/vibedos-wasm/vibe-core.wasm") {
      res.writeHead(200, { "Content-Type": "application/wasm", "Content-Length": "4" });
      if (req.method !== "HEAD") res.write(Buffer.from([0x00, 0x61, 0x73, 0x6d]));
      res.end();
    } else {
      res.writeHead(404);
      res.end();
    }
  });
  srv.on("upgrade", (req, socket) => {
    const key = req.headers["sec-websocket-key"];
    const accept = crypto.createHash("sha1").update(`${key}258EAFA5-E914-47DA-95CA-C5AB0DC85B11`).digest("base64");
    socket.write(
      "HTTP/1.1 101 Switching Protocols\r\n" +
        "Upgrade: websocket\r\n" +
        "Connection: Upgrade\r\n" +
        `Sec-WebSocket-Accept: ${accept}\r\n` +
        "Sec-WebSocket-Protocol: wisp-v2\r\n\r\n",
    );
    socket.destroy();
  });
  await new Promise((r) => srv.listen(0, "127.0.0.1", r));
  t.after(() => srv.close());
  const port = srv.address().port;
  const baseUrl = `http://127.0.0.1:${port}`;

  const passProfile = await verifyDeployProfile("vibeos", { baseUrl });
  assert.equal(passProfile.ok, true, `verifyDeployProfile should pass: ${JSON.stringify(passProfile)}`);
  assert.equal(passProfile.checks.length, 6);

  coopVal = "unsafe-none";
  const failProfile = await verifyDeployProfile("vibeos", { baseUrl });
  assert.equal(failProfile.ok, false);
  assert.match(failProfile.checks[0].error, /COOP=/);

  const cliProfile = await verifyDeployProfile("vibeos-cli", { baseUrl });
  assert.equal(cliProfile.ok, true);
  assert.equal(cliProfile.checks.length, 1);

  const nativeProfile = await verifyDeployProfile("vibeos-native", { baseUrl });
  assert.equal(nativeProfile.ok, true);
  assert.equal(nativeProfile.checks.length, 2);
});

test("tui widgets, responsive widths, list/containers, and graph dashboard render cleanly", () => {
  const plainTheme = createTheme(false);
  const colorTheme = createTheme(true);

  const spark = renderSparkline([1, 3, 7, 2, 9, 4, 6], 12, plainTheme);
  assert.equal(visibleWidth(spark), 12);

  const brailleLines = renderBrailleChart({
    series: [
      { label: "edge", values: [10, 25, 40, 22, 68, 55, 80, 45], colorFn: colorTheme.cyan },
      { label: "wisp.baby", values: [5, 10, 14, 9, 20, 18, 28, 12], colorFn: colorTheme.magenta },
    ],
    width: 72,
    height: 6,
    yFormat: (v) => `${v.toFixed(0)}M`,
    xLabels: ["-10m", "-5m", "now"],
    theme: colorTheme,
  });
  assert.ok(brailleLines.length >= 8);
  assert.ok(brailleLines.some((l) => l.includes("\x1b[")));

  const sampleRows = [
    {
      id: 0,
      name: "abulxt-edge-router",
      scope: "edge",
      pid: 775560,
      uptime: "1d 4h",
      restarts: 0,
      status: "online",
      cpuPct: 12.4,
      memMb: 420.5,
      conns: 142,
      mbps: 88.25,
      diskMBs: 1.4,
      ioDelayMs: 2.3,
      rttMs: 14.2,
      storageBytes: 24 * 1024 * 1024,
      bottleneck: "ok",
    },
    {
      id: 1,
      name: "kn-gameserver@1",
      scope: "edge",
      pid: 12345,
      uptime: "12h",
      restarts: 1,
      status: "online",
      cpuPct: 4.1,
      memMb: 128.0,
      conns: 18,
      mbps: 3.1,
      diskMBs: 0.0,
      ioDelayMs: 0.0,
      rttMs: 2.1,
      storageBytes: 150 * 1024 * 1024,
      bottleneck: "ok",
    },
  ];
  for (const w of [60, 100, 150]) {
    const tbl = renderPm2Table(sampleRows, { width: w, color: false });
    assert.ok(!/Local Host:/i.test(tbl), "Local Host banner should be removed");
    for (const line of tbl.split("\n")) {
      assert.ok(visibleWidth(line) <= w, `line exceeded width ${w}: ${visibleWidth(line)} '${line}'`);
    }
  }
  const colorTbl = renderPm2Table(sampleRows, { width: 140, color: true });
  assert.ok(colorTbl.includes("\x1b["));

  const respTbl = renderResponsiveTable({
    columns: [
      { key: "a", title: "name", priority: 1 },
      { key: "b", title: "metric", priority: 1 },
      { key: "c", title: "secondary", priority: 2 },
      { key: "d", title: "detail-very-long-col", priority: 3 },
    ],
    rows: [{ a: "svc-one", b: "99%", c: "12ms", d: "extra-info-string" }],
    width: 60,
    theme: plainTheme,
  });
  for (const line of respTbl.split("\n")) {
    assert.ok(visibleWidth(line) <= 60);
  }

  const ctMetrics = {
    node: "divide",
    host: { cpuPct: 8.5, memUsedMB: 48000, memTotalMB: 128000, rootUsedGB: 595, rootTotalGB: 842 },
    containerList: [
      { vmid: 201, name: "edge", status: "running", cpuPct: 5.2, memUsedMB: 1200, memMaxMB: 14336, diskUsedGB: 6.0, diskMaxGB: 19.5, uptimeSec: 86400, psi: { ioSome: "0.10", cpuSome: "0.20" } },
      { vmid: 224, name: "achroma", status: "running", cpuPct: 1.0, memUsedMB: 512, memMaxMB: 4096, diskUsedGB: 3.1, diskMaxGB: 20.0, uptimeSec: 3600, psi: { ioSome: "0.00", cpuSome: "0.00" } },
    ],
  };
  const backupStatus = {
    status: "ok",
    snapshotId: "ac0a4082beef",
    snapshotCount: 14,
    finishedAt: new Date(Date.now() - 120_000).toISOString(),
    nextRunHint: "nightly 03:45 UTC",
    containers: {
      "201": { status: "ok", stagedBytes: 512 * 1024 * 1024 },
      "224": { status: "ok", stagedBytes: 128 * 1024 * 1024 },
    },
  };
  const serviceStorage = {
    groups: { vibeos: 1.8 * 1024 ** 3, krunknative: 320 * 1024 ** 2, systemya: 290 * 1024 ** 2 },
    totalBytes: 2.4 * 1024 ** 3,
  };
  const ctRendered = renderDivideContainersTable(ctMetrics, backupStatus, serviceStorage, { width: 120, color: false });
  assert.match(ctRendered, /Divide Containers/);
  assert.match(ctRendered, /ac0a4082/);
  assert.match(ctRendered, /achroma/);
  assert.match(ctRendered, /Edge Service Storage/);
  assert.match(ctRendered, /vibeos/);

  const graphData = {
    mode: "all",
    window: "10m",
    xLabels: ["-10m", "-5m", "now"],
    traffic: {
      seriesMbps: [20, 35, 60, 48, 92, 74, 85, 50],
      liveNowMbps: 50,
      summary: { now: 50, avg: 58, p95: 92, max: 92, min: 20, count: 8 },
      sessionsActive: 47,
      streamsActive: 285,
      peak24hMbps: 180,
    },
    domains: [
      { key: "wispbaby", label: "wisp.baby", liveMbps: 12.5, avgMbps: 10, peakMbps: 22, sharePct: 62, sessionsActive: 8, seriesMbps: [8, 12, 18, 11, 14] },
      { key: "abstract", label: "Abstract", liveMbps: 7.5, avgMbps: 6, peakMbps: 14, sharePct: 38, sessionsActive: 6, seriesMbps: [4, 7, 10, 8, 9] },
    ],
    system: {
      serverUptime: { formatted: "2d 3h" },
      clientPingMs: 8.4,
      host: {
        cpuPct: 18.2,
        iowaitPct: 0.4,
        loadAvg: [1.1, 0.9, 0.7],
        memUsedBytes: 2 * 1024 ** 3,
        memTotalBytes: 14 * 1024 ** 3,
        memPct: 14.3,
        diskUsedBytes: 6 * 1024 ** 3,
        diskTotalBytes: 20 * 1024 ** 3,
        diskPct: 30.0,
        psi: { cpu: 0.1, io: 0.05, memory: 0.0 },
        net: { rxMbps: 42.1, txMbps: 39.8, iface: "eth0", dropsPerSec: 0 },
        diskIo: { readMBs: 0.4, writeMBs: 1.2, iops: 45, busyPct: 2.0 },
        ping: { dbMs: 0.08, amphMs: 0.15, wanMs: 1.8 },
        bottleneck: "HEALTHY",
      },
      ctMetrics,
      backupStatus,
    },
  };
  for (const m of ["all", "traffic", "domains", "system"]) {
    const out = renderGraphDashboard(graphData, { mode: m, window: "10m", width: 100, height: 30, color: false });
    assert.ok(out.length > 40, `graph mode ${m} should render non-empty dashboard`);
  }
  const watchOut = renderGraphDashboard(graphData, {
    mode: "system",
    width: 96,
    height: 30,
    color: true,
    historyBuffer: { cpu: [12, 18, 22], mem: [14, 14, 15], ioPsi: [0.05, 0.2, 0.1], netMbps: [40, 82, 65] },
  });
  assert.match(watchOut, /CPU %/);
  assert.match(watchOut, /Edge Net Mbps/);
});

test("holt healthAcceptStatuses, holywisp fast tier, probeUrls, and waitMs auto-detach work", async (t) => {
  assert.deepEqual(PROJECTS.holt.deploy.modes.so.healthAcceptStatuses, [200, 403]);
  assert.deepEqual(PROJECTS.holt.deploy.modes.web.healthAcceptStatuses, [200, 403]);
  assert.ok(Array.isArray(PROJECTS.holywisp.tests.fast) && PROJECTS.holywisp.tests.fast.includes("-E"));

  const srv = http.createServer((_req, res) => {
    res.writeHead(403, { "Content-Type": "text/plain" });
    res.end("forbidden");
  });
  await new Promise((r) => srv.listen(0, "127.0.0.1", r));
  t.after(() => srv.close());
  const url = `http://127.0.0.1:${srv.address().port}/_holt/health`;

  const strict = await probeUrls([url], { retries: 1, retryDelayMs: 10 });
  assert.equal(strict[0].ok, false);
  assert.equal(strict[0].status, 403);

  const accepted = await probeUrls([url], { retries: 1, retryDelayMs: 10, acceptStatuses: [200, 403] });
  assert.equal(accepted[0].ok, true);
  assert.equal(accepted[0].status, 403);

  const runtime = createRuntime(() => {});
  const detached = await deploySingleCall({
    target: "holywisp",
    mode: "binary",
    dryRun: true,
    waitMs: 5,
    jobManager: runtime.jobManager,
  });
  assert.equal(detached.ok, true);
  assert.ok(detached.jobId);
});

test("filter renderers and 22 vendor slugs match Holt Filter API schema", () => {
  assert.equal(FILTER_VENDOR_SLUGS.length, 22);
  assert.ok(FILTER_VENDOR_SLUGS.includes("goguardian"));
  assert.ok(FILTER_VENDOR_SLUGS.includes("drewcotech-horizon"));
  assert.ok(FILTER_VENDOR_SLUGS.includes("zscaler"));

  const sampleCheck = {
    inputUrl: "example.org",
    canonicalUrl: "https://example.org/",
    host: "example.org",
    cached: false,
    blocked: 1,
    total: 2,
    roleScore: 97,
    maxRoleScore: 585,
    classification: "yellow",
    results: [
      { vendor: "goguardian", displayName: "GoGuardian", verdict: "allow", category: "Education", elapsedMs: 12, source: "probe", roleWeight: 189 },
      { vendor: "securly", displayName: "Securly", verdict: "block", category: "Proxy", elapsedMs: 8, source: "cache", roleWeight: 97 },
    ],
  };
  const checkOut = renderFilterCheck(sampleCheck, { width: 100, color: false });
  assert.match(checkOut, /Holt Filter Check/);
  assert.match(checkOut, /GoGuardian/);
  assert.match(checkOut, /Securly/);
  assert.match(checkOut, /1\/2 blocked/);

  const bulkOut = renderFilterBulkCheck({ totalUrls: 1, page: 1, pageSize: 1, totalPages: 1, items: [sampleCheck] }, { width: 100, color: false });
  assert.match(bulkOut, /Holt Bulk Filter Check/);

  const vendorsOut = renderFilterVendors(
    { count: 1, vendors: [{ slug: "securly", displayName: "Securly", roleWeight: 97, defaultEnabled: true, description: "Check against Securly" }] },
    { width: 100, color: false },
  );
  assert.match(vendorsOut, /securly/);

  const extOut = renderFilterExtensions({ count: 0, extensions: [] }, { width: 80, color: false });
  assert.match(extOut, /0 loaded/);
});

test("computeBackupAge and backup age rendering cover fresh, aging, stale, and error states", () => {
  const nowMs = Date.parse("2026-12-19T02:30:48Z");

  const fresh = computeBackupAge({ status: "ok", finishedAt: "2026-12-18T23:50:48Z" }, nowMs);
  assert.equal(fresh.ageShort, "2h40m");
  assert.equal(fresh.ageDetailed, "2h 40m ago");
  assert.equal(fresh.finishedUtc, "2026-12-18 23:50 UTC");
  assert.equal(fresh.freshness, "fresh");
  assert.equal(fresh.tone, "green");

  const aging = computeBackupAge({ status: "ok", finishedAt: "2026-12-17T20:30:48Z" }, nowMs);
  assert.equal(aging.ageShort, "1d6h");
  assert.equal(aging.ageDetailed, "1d 6h ago");
  assert.equal(aging.freshness, "aging");
  assert.equal(aging.tone, "yellow");

  const stale = computeBackupAge({ status: "ok", finishedAt: "2026-12-16T02:30:48Z" }, nowMs);
  assert.equal(stale.ageShort, "3d");
  assert.equal(stale.ageDetailed, "3d ago");
  assert.equal(stale.freshness, "stale");
  assert.equal(stale.tone, "red");

  const errored = computeBackupAge({ status: "error", finishedAt: "2026-12-18T23:50:48Z" }, nowMs);
  assert.equal(errored.freshness, "stale");
  assert.equal(errored.tone, "red");

  const backupStatus = {
    status: "ok",
    snapshotId: "ac0a4082beef",
    snapshotCount: 3,
    finishedAt: "2026-12-18T23:50:48Z",
    nextRunHint: "nightly 03:45 UTC (divide-backup.timer)",
    terpdb: { status: "ok", bytes: 2503605266 },
    containers: {
      "201": { status: "ok", stagedBytes: 340 * 1024 * 1024 },
    },
  };
  const ctMetrics = {
    node: "divide",
    host: { cpuPct: 4.0, memUsedMB: 16000, memTotalMB: 64000, rootUsedGB: 100, rootTotalGB: 500 },
    containerList: [
      { vmid: 201, name: "edge", status: "running", cpuPct: 2.0, memUsedMB: 1024, memMaxMB: 8192, diskUsedGB: 5.0, diskMaxGB: 20.0, uptimeSec: 7200, psi: { ioSome: 0, cpuSome: 0 } },
    ],
  };

  const ctWide = renderDivideContainersTable(ctMetrics, backupStatus, null, { width: 110, color: false, nowMs });
  assert.match(ctWide, /ok 2h40m \(340M\)/);
  assert.match(ctWide, /\[OK\] 2h 40m ago/);
  assert.match(ctWide, /2026-12-18 23:50 UTC/);
  assert.match(ctWide, /snap=ac0a4082 \(3 snaps\)/);
  assert.match(ctWide, /db=ok 2\.3G/);

  const ctNarrow = renderDivideContainersTable(ctMetrics, backupStatus, null, { width: 70, color: false, nowMs });
  assert.match(ctNarrow, /2h 40m ago/);
  assert.match(ctNarrow, /2026-12-18 23:50 UTC/);

  const pm2Color = renderPm2Table(
    [
      {
        id: 0,
        name: "abulxt-edge-wisp",
        scope: "edge",
        status: "online",
        backup: { status: "ok", age: "3d", freshness: "stale" },
      },
    ],
    { width: 160, color: true, backupStatus, nowMs },
  );
  assert.ok(pm2Color.includes(createTheme(true).red("ok 3d"))); // stale red ANSI
  assert.match(pm2Color, /BAK/);

  const pm2Narrow = renderPm2Table(
    [{ id: 0, name: "abulxt-edge-wisp", scope: "edge", status: "online" }],
    { width: 70, color: false, backupStatus, nowMs },
  );
  assert.match(pm2Narrow, /BAK \[OK\]/);

  const statsOut = renderStatsDashboard(
    { now: { downBps: 1e6, upBps: 5e5, sessionsActive: 1, streamsActive: 2 } },
    { backupStatus, width: 100, color: false, nowMs },
  );
  assert.match(statsOut, /Backup: \[OK\]/);
  assert.match(statsOut, /2026-12-18 23:50 UTC/);

  const graphOut = renderGraphDashboard(
    {
      mode: "system",
      window: "10m",
      system: {
        host: { cpuPct: 10, memPct: 20, memUsedBytes: 1e9, memTotalBytes: 5e9, psi: { cpu: 0, io: 0, memory: 0 } },
        backupStatus,
      },
    },
    { mode: "system", width: 100, color: false, nowMs },
  );
  assert.match(graphOut, /BAK \[OK\]/);
  assert.match(graphOut, /snap ac0a4082/);
});

test("buildBlueGreenReplaceCmd and filterStandbyEdgeUnits enforce zero-downtime replacement", () => {
  const binCmd = buildBlueGreenReplaceCmd({
    remotePath: "/opt/abulxt-wisp/holywisp",
    remoteTmp: "/opt/abulxt-wisp/holywisp.new",
    remotePrev: "/opt/abulxt-wisp/holywisp.prev",
    chmod: "0755",
    isBinary: true,
  });
  assert.match(binCmd, /"\$TMP" -t --config/);
  assert.match(binCmd, /abulxt-edge-wisp-green\.service/);
  assert.match(binCmd, /ready-green\.pid/);
  assert.match(binCmd, /http:\/\/127\.0\.0\.1:6001\/health/);
  assert.match(binCmd, /systemctl stop "\$OLD_UNIT"/);
  assert.match(binCmd, /mv "\$PREV" "\$DEST"/);

  const soCmd = buildBlueGreenReplaceCmd({
    remotePath: "/usr/lib/holywisp/apps/libhw_holt.so",
    remoteTmp: "/usr/lib/holywisp/apps/libhw_holt.so.new",
    remotePrev: "/usr/lib/holywisp/apps/libhw_holt.so.prev",
    chmod: "0755",
    isSo: true,
  });
  assert.match(soCmd, /readelf -h "\$TMP"/);
  assert.match(soCmd, /\/opt\/abulxt-wisp\/holywisp.*-t --config/);

  const blueOnline = [
    { unit: "abulxt-edge-wisp.service", status: "online" },
    { unit: "abulxt-edge-wisp-green.service", status: "inactive" },
    { unit: "abulxt-edge-router.service", status: "online" },
  ];
  assert.deepEqual(
    filterStandbyEdgeUnits(blueOnline).map((r) => r.unit),
    ["abulxt-edge-wisp.service", "abulxt-edge-router.service"],
  );

  const greenOnline = [
    { unit: "abulxt-edge-wisp.service", status: "inactive" },
    { unit: "abulxt-edge-wisp-green.service", status: "online" },
    { unit: "abulxt-edge-router.service", status: "online" },
  ];
  assert.deepEqual(
    filterStandbyEdgeUnits(greenOnline).map((r) => r.unit),
    ["abulxt-edge-wisp-green.service", "abulxt-edge-router.service"],
  );
});

test("renderBrailleChart preserves distinct colors for overlapping multi-site series", () => {
  const colorTheme = createTheme(true);
  const lines = renderBrailleChart({
    series: [
      { label: "edge total", values: [100, 100, 100, 100, 100, 100], colorFn: colorTheme.cyan },
      { label: "Fracital", values: [60, 60, 60, 60, 60, 60], colorFn: colorTheme.magenta },
      { label: "wisp.baby", values: [25, 25, 25, 25, 25, 25], colorFn: colorTheme.green },
    ],
    width: 60,
    height: 8,
    theme: colorTheme,
  });
  const plotOnly = lines.slice(0, 8).join("\n");
  assert.ok(plotOnly.includes("\x1b[38;5;45m"), "primary cyan curve should be visible");
  assert.ok(plotOnly.includes("\x1b[38;5;177m"), "magenta site curve should be visible");
  assert.ok(plotOnly.includes("\x1b[38;5;84m"), "green site curve should be visible");
});

test("buildSiteConfigTemplate defaults *.int.eli.gift to private ACL and allows opt-in public", () => {
  const privCfg = buildSiteConfigTemplate({ name: "mytest", proxyPass: "http://172.16.5.218:3000" });
  assert.match(privCfg, /server_name mytest\.int\.eli\.gift;/);
  assert.match(privCfg, /allow 172\.16\.8\.0\/24;/);
  assert.match(privCfg, /allow 172\.16\.5\.0\/24;/);
  assert.match(privCfg, /deny all;/);

  const pubOverride = buildSiteConfigTemplate({
    name: "mytest",
    proxyPass: "http://172.16.5.218:3000",
    visibility: "public",
  });
  assert.match(pubOverride, /server_name mytest\.int\.eli\.gift;/);
  assert.ok(!pubOverride.includes("deny all;"));

  const normalPub = buildSiteConfigTemplate({
    name: "demo",
    serverNames: ["demo.fracit.al"],
    proxyPass: "http://127.0.0.1:8080",
  });
  assert.ok(!normalPub.includes("deny all;"));
});

test("parseSiteLinksFromConfigs and renderSiteLinksTable pair internal and public URLs", () => {
  const entries = [
    {
      file: "int.eli.gift.conf",
      content: [
        "server {",
        "    listen 443;",
        "    server_name vault.int.eli.gift;",
        "    allow 172.16.8.0/24;",
        "    deny all;",
        "    location / {",
        "        proxy_pass https://127.0.0.1:443;",
        "        proxy_ssl_name v.eli.gift;",
        "        proxy_set_header Host v.eli.gift;",
        "    }",
        "}",
        "server {",
        "    listen 443;",
        "    server_name dev.int.eli.gift;",
        "    deny all;",
        "    location / {",
        "        proxy_pass http://172.16.5.218:3000;",
        "    }",
        "}",
        "server {",
        "    listen 443;",
        "    server_name int.eli.gift *.int.eli.gift;",
        "    deny all;",
        "    location / {",
        "        proxy_pass http://172.16.5.218:3000;",
        "    }",
        "}",
      ].join("\n"),
    },
    {
      file: "vault.conf",
      content: "server {\n    listen 443;\n    server_name v.eli.gift;\n}\n",
    },
    {
      file: "fracital.conf",
      content: "server {\n    listen 443;\n    server_name fracit.al www.fracit.al;\n}\n",
    },
  ];
  const links = parseSiteLinksFromConfigs(entries);
  const vault = links.find((l) => l.name === "vault");
  assert.equal(vault.internalUrl, "https://vault.int.eli.gift/");
  assert.equal(vault.publicUrl, "https://v.eli.gift/");
  assert.equal(vault.visibility, "private");
  const frac = links.find((l) => l.publicUrl === "https://fracit.al/");
  assert.equal(frac.visibility, "public");

  const rendered = renderSiteLinksTable(links, { width: 120, color: false });
  assert.match(rendered, /holyWisp Edge Links/);
  assert.match(rendered, /https:\/\/vault\.int\.eli\.gift\//);
  assert.match(rendered, /\[PRIVATE\]/);
  assert.match(rendered, /\[PUBLIC\]/);
  assert.match(rendered, /https:\/\/fracit\.al\//);

  const fgLinks = parseSiteLinksFromConfigs([
    {
      file: "int.eli.gift.conf",
      content: [
        "server {",
        "    listen 443;",
        "    server_name fg.int.eli.gift flyinggorilla.int.eli.gift;",
        "    # public-url: https://pages.eli.gift/fg/",
        "    deny all;",
        "    location / {",
        "        proxy_pass https://127.0.0.1:443;",
        "        proxy_ssl_name fg.fracit.al;",
        "    }",
        "}",
      ].join("\n"),
    },
  ]);
  assert.equal(fgLinks[0].publicUrl, "https://pages.eli.gift/fg/");
  const missingDnsOut = renderSiteLinksTable(fgLinks, {
    width: 110,
    color: false,
    wildcardDns: { ok: false, ips: [], expected: "91.199.82.174" },
  });
  assert.match(missingDnsOut, /\[MISSING\]/);
  assert.match(missingDnsOut, /'\*\.int' A 91\.199\.82\.174/);
});

test("buildActiveSlotReloadLines resolves blue/green slots and fails loudly when neither is active", () => {
  const edgeLines = buildActiveSlotReloadLines("abulxt-edge-wisp.service", "HUP").join("\n");
  assert.match(edgeLines, /abulxt-edge-wisp-green\.service/);
  assert.match(edgeLines, /abulxt-edge-wisp\.service/);
  assert.match(edgeLines, /neither abulxt-edge-wisp\.service nor abulxt-edge-wisp-green\.service is active/);
  assert.match(edgeLines, /exit 1/);
  assert.match(edgeLines, /systemctl kill -s HUP "\$TARGET_UNIT"/);
  assert.match(edgeLines, /systemctl is-active --quiet "\$TARGET_UNIT"/);

  const otherLines = buildActiveSlotReloadLines("custom-app.service", "USR1").join("\n");
  assert.match(otherLines, /systemctl kill -s USR1 'custom-app\.service'/);
  assert.match(otherLines, /systemctl is-active --quiet 'custom-app\.service'/);
});

test("registry configures vibeos SIGHUP reload and powermouse web/so/all deploy modes", () => {
  assert.equal(PROJECTS.vibeos.deploy.modes.web.reloadUnit, "abulxt-edge-wisp.service");
  assert.equal(PROJECTS.vibeos.deploy.modes.quick.reloadUnit, "abulxt-edge-wisp.service");
  assert.ok(PROJECTS.powermouse.builds.web);
  assert.equal(PROJECTS.powermouse.deploy.modes.web.kind, "rsync-release");
  assert.equal(PROJECTS.powermouse.deploy.modes.web.releaseBase, "/srv/edge-sites/powermouse");
  assert.equal(PROJECTS.powermouse.deploy.modes.web.reloadUnit, "abulxt-edge-wisp.service");
  assert.equal(PROJECTS.powermouse.deploy.modes.all.kind, "multi");
  assert.deepEqual(PROJECTS.powermouse.deploy.modes.all.steps, ["so", "web"]);
});

test("holt extensions deploy mode collects staging and live bundles and dry-runs cleanly", async () => {
  assert.equal(PROJECTS.holt.deploy.defaultMode, "all");
  assert.deepEqual(PROJECTS.holt.deploy.modes.all.steps, ["extensions", "so"]);
  assert.equal(PROJECTS.holt.deploy.modes.extensions.kind, "rsync-ext-bundles");
  assert.equal(PROJECTS.holt.deploy.modes.extensions.remoteDir, "/opt/holt/extensions");

  const tmpRoot = fs.mkdtempSync(path.join(os.tmpdir(), "hw-ext-bundles-"));
  try {
    const liveDir = path.join(tmpRoot, "extensions");
    const stagingDir = path.join(tmpRoot, "extensions-staging");
    fs.mkdirSync(path.join(liveDir, "smoothwall", "mini-blocklist-data", "assets"), { recursive: true });
    fs.writeFileSync(path.join(liveDir, "smoothwall", "manifest.json"), '{"version":"3.2.8"}');
    fs.mkdirSync(path.join(liveDir, "goguardian"), { recursive: true });
    fs.writeFileSync(path.join(liveDir, "goguardian", "manifest.json"), '{"version":"4.0.0"}');
    fs.mkdirSync(path.join(stagingDir, "goguardian"), { recursive: true });
    fs.writeFileSync(path.join(stagingDir, "goguardian", "manifest.json"), '{"version":"4.1.253"}');
    fs.mkdirSync(path.join(stagingDir, "imtlazarus", "bl"), { recursive: true });
    fs.writeFileSync(path.join(stagingDir, "imtlazarus", "manifest.json"), '{"version":"26.13"}');
    fs.mkdirSync(path.join(stagingDir, ".bundle-leftover"), { recursive: true });
    fs.writeFileSync(path.join(stagingDir, ".bundle-leftover", "manifest.json"), '{"version":"0.0.1"}');
    fs.mkdirSync(path.join(stagingDir, "no-manifest"), { recursive: true });

    const collected = collectExtBundles([liveDir, stagingDir]);
    assert.deepEqual(
      collected.map((b) => b.name),
      ["goguardian", "imtlazarus", "smoothwall"],
    );
    const gg = collected.find((b) => b.name === "goguardian");
    assert.equal(gg.sourceDir, stagingDir);
  } finally {
    fs.rmSync(tmpRoot, { recursive: true, force: true });
  }

  const runtime = createRuntime();
  const dryRes = await deploySingleCall({
    target: "holt",
    mode: "extensions",
    dryRun: true,
    jobManager: runtime.jobManager,
  });
  assert.equal(dryRes.ok, true);
  assert.equal(dryRes.dryRun, true);
  assert.equal(dryRes.sync.kind, "rsync-ext-bundles");
  assert.equal(dryRes.sync.remoteDir, "edge:/opt/holt/extensions");
  assert.ok(dryRes.sync.bundleCount >= 2, "should find staging and live extension bundles");
  const names = new Set(dryRes.sync.bundles.map((b) => b.name));
  assert.ok(names.has("imtlazarus"), "imtlazarus bundle must be included");
  assert.ok(names.has("smoothwall"), "smoothwall bundle must be included");
  assert.ok(!dryRes.sync.bundles.some((b) => b.name.startsWith(".")), "dot-directories must be skipped");

  assert.equal(PROJECTS.holt.deploy.modes["imtlazarus-list"].kind, "rsync-file");
  const imtDryRes = await deploySingleCall({
    target: "holt",
    mode: "imtlazarus-list",
    dryRun: true,
    jobManager: runtime.jobManager,
  });
  assert.equal(imtDryRes.ok, true);
  assert.equal(imtDryRes.dryRun, true);
  assert.equal(imtDryRes.sync.kind, "rsync-file");
  assert.equal(imtDryRes.sync.remotePath, "edge:/opt/holt/extensions/imtlazarus/bl/categories.js");
  assert.ok(imtDryRes.sync.bytes > 0, "imtlazarus categories.js must be non-empty");
  assert.ok(!imtDryRes.sync.rsyncCommand.includes("--delete"), "single-file sync must not pass --delete");
});

test("executeTool supports hw_cf_status and hw_cf_pages dryRun via mock fetchImpl", async () => {
  const prevTok = process.env.CLOUDFLARE_API_TOKEN;
  process.env.CLOUDFLARE_API_TOKEN = "cf-test-token";
  try {
    const mockFetch = async () => ({
      ok: true,
      status: 200,
      text: async () => JSON.stringify({ success: true, result: [{ id: "z1", name: "eli.gift", status: "active" }] }),
      json: async () => ({ success: true, result: [{ id: "z1", name: "eli.gift", status: "active" }] }),
    });
    const statusRes = await executeTool("hw_cf_status", {}, { fetchImpl: mockFetch });
    assert.equal(statusRes.data.ok, true);
    assert.equal(statusRes.data.engine, "js");
    assert.equal(statusRes.data.zoneCount, 1);
    assert.equal(typeof statusRes.data.durationMs, "number");

    const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "hw-cf-pages-"));
    fs.writeFileSync(path.join(tmpDir, "index.html"), "<h1>ok</h1>");
    try {
      const pagesRes = await executeTool(
        "hw_cf_pages",
        { dir: tmpDir, project: "pm-eli-gift", domain: "pm.eli.gift", dryRun: true },
        { fetchImpl: mockFetch },
      );
      assert.equal(pagesRes.data.ok, true);
      assert.equal(pagesRes.data.dryRun, true);
      assert.equal(pagesRes.data.fileCount, 1);
      assert.equal(pagesRes.data.liveAt, "https://pm.eli.gift/");
    } finally {
      fs.rmSync(tmpDir, { recursive: true, force: true });
    }
  } finally {
    if (prevTok === undefined) delete process.env.CLOUDFLARE_API_TOKEN;
    else process.env.CLOUDFLARE_API_TOKEN = prevTok;
  }
});

test(".env config support: path validation, secret redaction, line-preserving edits, dryRun, apply and rollback", async () => {
  // 1. Path validation: accept .conf, .toml, .env; reject traversal, absolute paths, and other extensions
  assert.equal(validateEdgeRelPath("fracital.env"), "fracital.env");
  assert.equal(validateEdgeRelPath("edge.env"), "edge.env");
  assert.equal(validateEdgeRelPath("fg.env"), "fg.env");
  assert.equal(validateEdgeRelPath("kewl.env"), "kewl.env");
  assert.equal(validateEdgeRelPath("krunknative.env"), "krunknative.env");
  assert.equal(validateEdgeRelPath("almond-vpn.env"), "almond-vpn.env");
  assert.equal(validateEdgeRelPath("sites-available/vibeos.conf"), "sites-available/vibeos.conf");
  assert.equal(validateEdgeRelPath("cloudflare.toml"), "cloudflare.toml");

  for (const bad of [
    "../etc/shadow",
    "sites-available/../../etc/passwd.env",
    "/etc/holywisp/fracital.env",
    "/etc/passwd",
    "\\etc\\holywisp\\fracital.env",
    "rbac.json",
    "kewl-admin-mfa.key",
    "fracital.env.bak",
    "fracital.sh",
    "",
  ]) {
    assert.throws(() => validateEdgeRelPath(bad), `expected validateEdgeRelPath to reject '${bad}'`);
  }

  // 2. Reading a .env file redacts secret values while keeping key names and non-secret values visible
  const sampleEnv = [
    "# Fracital edge environment",
    "HOLT_DNSFILTER_URL=https://dns.example.invalid",
    "HOLT_DNSFILTER_TOKEN=test-token-abc123",
    "FRACITAL_WISP_GATE_KEY=test-gate-key-xyz",
    "SESSION_SECRET=test-secret-999",
    "DB_PASSWORD=test-pass-456",
    "AUTH_JWT=test-jwt-789",
    "LOG_LEVEL=info",
    "",
  ].join("\n");

  const readRes = await configRead({
    file: "fracital.env",
    _sshRun: async (_host, cmd) => {
      assert.match(cmd, /cat '\/etc\/holywisp\/fracital\.env'/);
      return { ok: true, exitCode: 0, durationMs: 1, stdout: sampleEnv, stderr: "" };
    },
  });
  assert.equal(readRes.ok, true);
  assert.equal(readRes.path, "/etc/holywisp/fracital.env");
  assert.equal(readRes.redacted, true);
  assert.equal(readRes.redactedCount, 5);
  assert.equal(readRes.redactionSummary, "5 secret values redacted");
  assert.deepEqual(readRes.redactedKeys, [
    "HOLT_DNSFILTER_TOKEN",
    "FRACITAL_WISP_GATE_KEY",
    "SESSION_SECRET",
    "DB_PASSWORD",
    "AUTH_JWT",
  ]);
  assert.match(readRes.content, /^HOLT_DNSFILTER_URL=https:\/\/dns\.example\.invalid$/m);
  assert.match(readRes.content, /^HOLT_DNSFILTER_TOKEN=\[REDACTED\]$/m);
  assert.match(readRes.content, /^FRACITAL_WISP_GATE_KEY=\[REDACTED\]$/m);
  assert.match(readRes.content, /^SESSION_SECRET=\[REDACTED\]$/m);
  assert.match(readRes.content, /^DB_PASSWORD=\[REDACTED\]$/m);
  assert.match(readRes.content, /^AUTH_JWT=\[REDACTED\]$/m);
  assert.match(readRes.content, /^LOG_LEVEL=info$/m);
  for (const leaked of ["test-token-abc123", "test-gate-key-xyz", "test-secret-999", "test-pass-456", "test-jwt-789"]) {
    assert.equal(readRes.content.includes(leaked), false, `secret value '${leaked}' leaked in configRead output`);
  }

  // Verify secret key detection helper directly
  assert.equal(isSecretEnvKey("HOLT_DNSFILTER_TOKEN"), true);
  assert.equal(isSecretEnvKey("LOG_LEVEL"), false);
  assert.equal(redactEnvContent("FOO=bar\n").redactionSummary, "0 secret values redacted");

  // 3. Editing a .env file preserves all other lines (including untouched secrets) and supports [REDACTED] targeting
  const appliedPayloads = [];
  const appliedScripts = [];
  const editRes = await configEdit({
    file: "fracital.env",
    edits: [
      { target: "HOLT_DNSFILTER_TOKEN=[REDACTED]", replacement: "HOLT_DNSFILTER_TOKEN=test-token-rotated-456" },
      { target: "LOG_LEVEL=info", replacement: "LOG_LEVEL=debug" },
    ],
    dryRun: true,
    _skipAudit: true,
    _sshRun: async (_host, cmd, _timeout, extra) => {
      if (cmd.startsWith("cat ")) {
        return { ok: true, exitCode: 0, durationMs: 1, stdout: sampleEnv, stderr: "" };
      }
      appliedScripts.push(cmd);
      appliedPayloads.push(extra?.input || "");
      return { ok: true, exitCode: 0, durationMs: 2, stdout: "syntax is ok", stderr: "" };
    },
  });
  assert.equal(editRes.ok, true);
  assert.equal(editRes.dryRun, true);
  assert.equal(editRes.targetPath, "/etc/holywisp/fracital.env");
  assert.equal(appliedPayloads.length, 1);
  const editedEnv = appliedPayloads[0];
  assert.match(editedEnv, /^# Fracital edge environment$/m);
  assert.match(editedEnv, /^HOLT_DNSFILTER_URL=https:\/\/dns\.example\.invalid$/m);
  assert.match(editedEnv, /^HOLT_DNSFILTER_TOKEN=test-token-rotated-456$/m);
  assert.match(editedEnv, /^FRACITAL_WISP_GATE_KEY=test-gate-key-xyz$/m);
  assert.match(editedEnv, /^SESSION_SECRET=test-secret-999$/m);
  assert.match(editedEnv, /^DB_PASSWORD=test-pass-456$/m);
  assert.match(editedEnv, /^AUTH_JWT=test-jwt-789$/m);
  assert.match(editedEnv, /^LOG_LEVEL=debug$/m);
  // dryRun must load staged *.env from "$STAGE", not live /etc/holywisp
  assert.match(appliedScripts[0], /for f in "\$STAGE"\/\*\.env;/);

  // 4. applyConfigEdits does not corrupt sibling keys when one key is a prefix of another
  const prefixEnv = "API_TOKEN=test-token-1\nAPI_TOKEN_V2=test-token-2\n";
  const prefixEdit = applyConfigEdits(
    prefixEnv,
    [{ target: "API_TOKEN=[REDACTED]", replacement: "API_TOKEN=test-token-new" }],
    { isEnv: true, filePath: "/etc/holywisp/fracital.env" },
  );
  assert.equal(prefixEdit.ok, true);
  assert.equal(prefixEdit.content, "API_TOKEN=test-token-new\nAPI_TOKEN_V2=test-token-2\n");

  // 5. Invalid .env syntax is rejected before touching edge
  assert.equal(validateEnvContent("GOOD_KEY=val\n").ok, true);
  assert.equal(validateEnvContent("BROKEN LINE WITHOUT EQUALS\n").ok, false);
  const badApply = await configApply({
    file: "fracital.env",
    content: "NOT A VALID ENV LINE\n",
    _skipAudit: true,
    _sshRun: async () => {
      throw new Error("should not call ssh for invalid .env content");
    },
  });
  assert.equal(badApply.ok, false);
  assert.match(badApply.error, /Invalid \.env line 1/);

  // 6. configApply backup (.prev), permission preservation (0600 default), and rollback on validation failure
  let capturedApplyScript = "";
  const rollbackRes = await configApply({
    file: "fracital.env",
    content: "HOLT_DNSFILTER_TOKEN=test-token-abc123\n",
    dryRun: false,
    reload: true,
    _skipAudit: true,
    _sshRun: async (_host, cmd) => {
      capturedApplyScript = cmd;
      return { ok: false, exitCode: 1, durationMs: 5, stdout: "", stderr: "holywisp -t failed" };
    },
  });
  assert.equal(rollbackRes.ok, false);
  assert.equal(rollbackRes.rolledBack, true);
  assert.equal(rollbackRes.targetPath, "/etc/holywisp/fracital.env");
  assert.match(capturedApplyScript, /PREV="\$\{DEST\}\.prev"/);
  assert.match(capturedApplyScript, /if \[ -f "\$DEST" \]; then cp -a "\$DEST" "\$PREV"; HAD_PREV=1; fi/);
  assert.match(capturedApplyScript, /if \[ "\$HAD_PREV" -eq 1 \]; then mv "\$PREV" "\$DEST"; else rm -f "\$DEST"; fi/);
  assert.match(capturedApplyScript, /chmod 0600 "\$NEW"/);

  // 7. configApply mid-flight SSH timeout must not report rolledBack: true
  const timeoutRes = await configApply({
    file: "fracital.env",
    content: "HOLT_DNSFILTER_TOKEN=test-token-abc123\n",
    dryRun: false,
    reload: true,
    _skipAudit: true,
    _sshRun: async () => ({
      ok: false,
      exitCode: 124,
      durationMs: 20_001,
      stdout: "",
      stderr: "Process timed out after 20000ms",
    }),
  });
  assert.equal(timeoutRes.ok, false);
  assert.equal(timeoutRes.rolledBack, false);
  assert.equal(timeoutRes.timedOut, true);
});
