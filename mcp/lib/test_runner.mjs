/**
 * First-class multi-runner test driver and suite orchestrator for holyWisp and sibling repos.
 * Supports CTest, Cargo, Node test runner (`node --test`), npm/pnpm/vitest/jest/tsx scripts,
 * config validation suites, and live edge/library smoke suites.
 */
import { spawn } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { scanBackboneAnomalies } from "./anomalies.mjs";
import { inspectLoadedLibsHealth } from "./backbone_ops.mjs";
import { allocatePort } from "./dev_manager.mjs";
import { formatFailureReport, tailLines } from "./diagnostics.mjs";
import { configTest, edgeStatus } from "./edge.mjs";
import { runCommand } from "./exec.mjs";
import { getMergedProjects, HOLYWISP_RELEASE_BIN, HOLYWISP_REPO, resolveProject } from "./registry.mjs";
import { createTheme, getTermWidth, renderResponsiveTable, shouldUseColor } from "./tui.mjs";

export const BACKBONE_SUITES = ["config-edge", "config-infra", "edge-smoke", "libs-health", "anomalies"];

export const NAMED_SUITES = {
  quick: [
    { project: "holywisp", suite: "default", filter: "test_log|test_config|test_nginx_conf|test_app_framework", label: "holywisp:core-c" },
    { suite: "mcp", label: "holywisp:mcp" },
    { suite: "config-edge", label: "config:edge" },
    { suite: "edge-smoke", label: "edge:smoke" },
  ],
  core: [
    { project: "holywisp", suite: "default", label: "holywisp:ctest-release" },
    { suite: "mcp", label: "holywisp:mcp" },
    { suite: "config-edge", label: "config:edge" },
  ],
  edge: [
    { suite: "config-edge", label: "config:edge" },
    { suite: "edge-smoke", label: "edge:smoke" },
    { suite: "libs-health", label: "edge:libs-health" },
    { suite: "anomalies", label: "edge:anomalies" },
  ],
  apps: [
    { project: "powermouse", suite: "so", label: "powermouse:stomp-edge" },
    { project: "holt", suite: "default", label: "holt:ctest" },
    { project: "fg", suite: "default", label: "fg:ctest" },
  ],
  web: [
    { project: "fracital", suite: "default", label: "fracital:test" },
    { project: "vibeos", suite: "default", label: "vibeos:check" },
  ],
  mcp: [{ suite: "mcp", label: "holywisp:mcp" }],
  all: [
    { project: "holywisp", suite: "default", label: "holywisp:ctest-release" },
    { suite: "mcp", label: "holywisp:mcp" },
    { suite: "config-edge", label: "config:edge" },
    { suite: "edge-smoke", label: "edge:smoke" },
    { suite: "libs-health", label: "edge:libs-health" },
    { project: "powermouse", suite: "so", label: "powermouse:stomp-edge" },
    { project: "holt", suite: "default", label: "holt:ctest" },
    { project: "fg", suite: "default", label: "fg:ctest" },
    { project: "fracital", suite: "default", label: "fracital:test" },
    { project: "vibeos", suite: "default", label: "vibeos:check" },
  ],
};

export function parseTestSummary(runner, stdout = "", stderr = "") {
  const combined = `${stdout}\n${stderr}`;
  let passed = 0;
  let failed = 0;
  let skipped = 0;
  const failedTests = [];

  if (runner === "ctest") {
    const m = /(\d+)% tests passed,\s+(\d+) tests failed out of (\d+)/.exec(combined);
    if (m) {
      failed = Number(m[2]);
      const total = Number(m[3]);
      passed = Math.max(0, total - failed);
    }
    for (const line of combined.split("\n")) {
      const fm = /^\s*\d+\/\d+\s+Test\s+#\d+:\s+(\S+)\s+\.*\*\*\*Failed/.exec(line);
      if (fm) failedTests.push(fm[1]);
    }
    return { passed, failed, skipped, failedTests };
  }

  if (runner === "node-test") {
    const pm = /^ℹ\s+pass\s+(\d+)/m.exec(combined);
    const fm = /^ℹ\s+fail\s+(\d+)/m.exec(combined);
    const sm = /^ℹ\s+(?:skipped|cancelled)\s+(\d+)/m.exec(combined);
    passed = pm ? Number(pm[1]) : 0;
    failed = fm ? Number(fm[1]) : 0;
    skipped = sm ? Number(sm[1]) : 0;
    for (const line of combined.split("\n")) {
      const nm = /^✖\s+(.+?)\s+\([\d.]+ms\)\s*$/.exec(line.trim());
      if (nm) failedTests.push(nm[1]);
    }
    return { passed, failed, skipped, failedTests };
  }

  if (runner === "cargo") {
    for (const line of combined.split("\n")) {
      const cm = /^test result:\s+\S+\.\s+(\d+) passed;\s+(\d+) failed;\s+(\d+) ignored/.exec(line.trim());
      if (cm) {
        passed += Number(cm[1]);
        failed += Number(cm[2]);
        skipped += Number(cm[3]);
      }
      const ff = /^test\s+(\S+)\s+\.\.\.\s+FAILED$/.exec(line.trim());
      if (ff) failedTests.push(ff[1]);
    }
    return { passed, failed, skipped, failedTests };
  }

  // Vitest / Jest / generic JS output
  const vit = /Tests\s+(?:(\d+) failed\s+\|\s+)?(\d+) passed/i.exec(combined);
  if (vit) {
    failed = vit[1] ? Number(vit[1]) : 0;
    passed = Number(vit[2]);
    return { passed, failed, skipped, failedTests };
  }

  return { passed, failed, skipped, failedTests };
}

export function discoverSuites({ project = null, repoPath = null } = {}) {
  const discovered = [];
  const projectsToScan = project
    ? [resolveProject(project)].filter(Boolean)
    : repoPath
      ? [{ name: path.basename(path.resolve(repoPath)), repo: path.resolve(repoPath), tests: {} }]
      : Object.values(getMergedProjects());

  for (const proj of projectsToScan) {
    const root = repoPath && !project ? path.resolve(repoPath) : proj.repo;
    if (!root || !fs.existsSync(root)) continue;

    const entrySuites = [];
    for (const [k, cmdArr] of Object.entries(proj.tests || {})) {
      const cmd0 = cmdArr[0];
      const runner = cmd0 === "ctest" ? "ctest" : cmd0 === "cargo" ? "cargo" : "script";
      entrySuites.push({ name: k, runner, command: cmdArr.join(" "), configured: true });
    }

    // Auto-detect extra runners in the directory
    const seenCmds = new Set(entrySuites.map((s) => s.command));
    for (const cdir of ["build/release", "build/debug", "build-c-release", "server/build-c"]) {
      const full = path.join(root, cdir);
      if (fs.existsSync(path.join(full, "CTestTestfile.cmake"))) {
        const cmdStr = `ctest --test-dir ${cdir} --output-on-failure`;
        if (!seenCmds.has(cmdStr) && !entrySuites.some((s) => s.command.includes(cdir))) {
          entrySuites.push({ name: `ctest:${path.basename(cdir)}`, runner: "ctest", dir: cdir, command: cmdStr });
        }
      }
    }

    for (const cargoSub of [".", "rust/stomp-edge", "rust"]) {
      const manifest = path.join(root, cargoSub, "Cargo.toml");
      if (fs.existsSync(manifest)) {
        const rel = cargoSub === "." ? "Cargo.toml" : `${cargoSub}/Cargo.toml`;
        if (!entrySuites.some((s) => s.command.includes(rel) || (cargoSub === "." && s.runner === "cargo"))) {
          entrySuites.push({ name: cargoSub === "." ? "cargo" : `cargo:${cargoSub}`, runner: "cargo", manifest: rel, command: `cargo test --manifest-path ${rel}` });
        }
      }
    }

    if (fs.existsSync(path.join(root, "mcp/test/server.test.mjs"))) {
      entrySuites.push({ name: "mcp", runner: "node-test", command: "node --test mcp/test/server.test.mjs" });
    }

    let browserSuites = [];
    const suitesSubdir = path.join(root, "test/suites");
    if (fs.existsSync(suitesSubdir)) {
      browserSuites = fs
        .readdirSync(suitesSubdir)
        .filter((f) => f.endsWith(".mjs"))
        .map((f) => f.slice(0, -4))
        .sort();
      if (proj.name === "powermouse") {
        entrySuites.push({
          name: "fast",
          runner: "accelerated-playwright",
          command: "STOMP_SHARED_BROWSER=1 PARALLEL=8 RERUN=0 HOLYWISP_TEST_WISP_URL=ws://127.0.0.1:<free>/ node test/run.mjs",
          suiteCount: browserSuites.length,
        });
      }
    }

    const pkgPath = path.join(root, "package.json");
    if (fs.existsSync(pkgPath)) {
      try {
        const scripts = JSON.parse(fs.readFileSync(pkgPath, "utf8")).scripts || {};
        const pm = fs.existsSync(path.join(root, "pnpm-lock.yaml")) ? "pnpm" : "npm";
        for (const [sName, sCmd] of Object.entries(scripts)) {
          if (/^(test|check|lint|typecheck|stomp:test|check:types|check:prose)/i.test(sName)) {
            if (!entrySuites.some((e) => e.name === sName || e.command === `${pm} run ${sName}` || (sName === "test" && e.command === `${pm} test`))) {
              entrySuites.push({
                name: sName,
                runner: "script",
                command: sName === "test" ? `${pm} test` : `${pm} run ${sName}`,
                script: String(sCmd).slice(0, 120),
              });
            }
          }
        }
      } catch {}
    }

    discovered.push({
      project: proj.name,
      repo: root,
      suites: entrySuites,
      ...(browserSuites.length > 0 ? { browserSuites } : {}),
    });
  }

  return {
    ok: true,
    namedSuites: Object.fromEntries(Object.entries(NAMED_SUITES).map(([k, v]) => [k, v.map((s) => s.label)])),
    backboneSuites: BACKBONE_SUITES,
    projects: discovered,
  };
}

function resolveRunnerCommand(proj, root, suite, filter) {
  if (suite === "mcp" && (!proj || proj.name === "holywisp")) {
    const args = ["--test", path.join(root || HOLYWISP_REPO, "mcp/test/server.test.mjs")];
    if (filter) args.unshift("--test-name-pattern", filter);
    return { runner: "node-test", cmd: process.execPath, args, cwd: root || HOLYWISP_REPO };
  }

  if (proj?.tests?.[suite]) {
    const [cmd, ...base] = proj.tests[suite];
    const args = [...base];
    const runner = cmd === "ctest" ? "ctest" : cmd === "cargo" ? "cargo" : "script";
    if (filter) {
      if (runner === "ctest") args.push("-R", filter);
      else if (runner === "cargo") args.push(filter);
      else args.push("--", filter);
    }
    return { runner, cmd, args, cwd: root };
  }

  if (suite?.startsWith("ctest:")) {
    const sub = suite.slice(6);
    const args = ["--test-dir", path.join(root, sub), "--output-on-failure"];
    if (filter) args.push("-R", filter);
    return { runner: "ctest", cmd: "ctest", args, cwd: root };
  }

  if (suite === "cargo" || suite?.startsWith("cargo:")) {
    const sub = suite === "cargo" ? "." : suite.slice(6);
    const args = ["test", "--manifest-path", path.join(root, sub, "Cargo.toml")];
    if (filter) args.push(filter);
    return { runner: "cargo", cmd: "cargo", args, cwd: root };
  }

  const pkgPath = path.join(root, "package.json");
  if (fs.existsSync(pkgPath)) {
    const scripts = JSON.parse(fs.readFileSync(pkgPath, "utf8")).scripts || {};
    if (scripts[suite]) {
      const pm = fs.existsSync(path.join(root, "pnpm-lock.yaml")) ? "pnpm" : "npm";
      const args = suite === "test" ? ["test"] : ["run", suite];
      if (filter) args.push("--", filter);
      return { runner: "script", cmd: pm, args, cwd: root };
    }
  }

  throw new Error(`No test suite '${suite}' found for '${proj?.name || root}'. Use hw_test_list to inspect available suites.`);
}

export async function runSingleTest({
  project = null,
  repoPath = null,
  suite = "default",
  filter = null,
  accelerated = false,
  parallel = null,
  env = null,
  onLine = null,
} = {}) {
  const t0 = Date.now();

  if (suite === "config-edge") {
    const res = await configTest({ target: "edge" });
    return { ...res, project: "backbone", suite, runner: "holywisp -t", passed: res.ok ? 1 : 0, failed: res.ok ? 0 : 1, skipped: 0 };
  }
  if (suite === "config-infra") {
    const res = await configTest({ target: "infra" });
    return { ...res, project: "backbone", suite, runner: "check-holywisp-configs", passed: res.ok ? 1 : 0, failed: res.ok ? 0 : 1, skipped: 0 };
  }
  if (suite === "edge-smoke") {
    const res = await edgeStatus({ includeSites: true, checkUrls: true });
    const hcs = res.healthChecks || [];
    const failedUrls = hcs.filter((h) => !h.ok);
    const inactiveUnits = Object.entries(res.units || {}).filter(([, st]) => st !== "active");
    const ok = Boolean(res.ok && failedUrls.length === 0 && inactiveUnits.length === 0);
    return {
      ok,
      project: "backbone",
      suite,
      runner: "edge-smoke",
      durationMs: Date.now() - t0,
      passed: hcs.length - failedUrls.length,
      failed: failedUrls.length + inactiveUnits.length,
      skipped: 0,
      failedTests: [...failedUrls.map((f) => f.url), ...inactiveUnits.map(([u]) => u)],
      summary: ok
        ? `Edge healthy: ${hcs.length}/${hcs.length} HTTPS checks OK, ${Object.keys(res.units || {}).length} core units active`
        : `Edge check failed: units=[${inactiveUnits.map(([u, s]) => `${u}:${s}`).join(",")}] urls=[${failedUrls.map((f) => `${f.url}:${f.status}`).join(",")}]`,
      details: res,
    };
  }
  if (suite === "libs-health") {
    const res = await inspectLoadedLibsHealth({ checkEndpoints: true });
    const ok = Boolean(res.ok && res.unhealthyCount === 0);
    return {
      ok,
      project: "backbone",
      suite,
      runner: "libs-health",
      durationMs: Date.now() - t0,
      passed: (res.count || 0) - (res.unhealthyCount || 0),
      failed: res.unhealthyCount || 0,
      skipped: 0,
      failedTests: (res.libs || []).filter((l) => l.status === "unhealthy" || l.status === "stale-reload-needed").map((l) => l.file),
      summary: `${(res.count || 0) - (res.unhealthyCount || 0)}/${res.count || 0} edge .so libraries healthy`,
    };
  }
  if (suite === "anomalies") {
    const res = await scanBackboneAnomalies({ since: "15 min ago", persistAudit: false });
    const ok = res.severity !== "critical";
    return {
      ok,
      project: "backbone",
      suite,
      runner: "anomalies",
      durationMs: Date.now() - t0,
      passed: ok ? 1 : 0,
      failed: ok ? 0 : res.findings.filter((f) => f.severity === "critical").length,
      skipped: 0,
      summary: res.summary,
    };
  }

  const proj = project ? resolveProject(project) : repoPath ? resolveProject(repoPath) : suite === "mcp" ? resolveProject("holywisp") : null;
  const root = repoPath ? path.resolve(repoPath) : proj?.repo;
  if (!root) {
    throw new Error(`Provide a known \`project\`, \`repoPath\`, or backbone suite (${BACKBONE_SUITES.join(", ")}).`);
  }

  let relayProc = null;
  let extraEnv = { ...process.env, ...(env || {}) };
  let resolved;

  try {
    if (proj?.name === "powermouse" && (accelerated || suite === "fast")) {
      const bin = fs.existsSync(HOLYWISP_RELEASE_BIN) ? HOLYWISP_RELEASE_BIN : "holywisp";
      const port = await allocatePort("127.0.0.1");
      relayProc = spawn(
        bin,
        ["--host", "127.0.0.1", "--port", String(port), "--workers", "4", "--allow-loopback", "on", "--allow-private", "on", "--allow-direct-ip", "on"],
        { cwd: root, stdio: "ignore" },
      );
      await new Promise((r) => setTimeout(r, 200));
      const filterArgs = filter ? String(filter).split(/\s+/).filter(Boolean) : [];
      resolved = {
        runner: "accelerated-playwright",
        cmd: process.execPath,
        args: ["test/run.mjs", ...filterArgs],
        cwd: root,
      };
      extraEnv = {
        ...extraEnv,
        STOMP_SHARED_BROWSER: extraEnv.STOMP_SHARED_BROWSER ?? "1",
        PARALLEL: String(parallel || extraEnv.PARALLEL || 8),
        RERUN: extraEnv.RERUN ?? "0",
        HOLYWISP_BIN: bin,
        HOLYWISP_TEST_WISP_URL: `ws://127.0.0.1:${port}/`,
      };
    } else {
      resolved = resolveRunnerCommand(proj, root, suite, filter);
    }

    const res = await runCommand(resolved.cmd, resolved.args, {
      cwd: resolved.cwd,
      env: extraEnv,
      timeoutMs: 600_000,
      onLine,
    });

    const parsed = parseTestSummary(resolved.runner, res.stdout, res.stderr);
    if (!res.ok) {
      return {
        ...formatFailureReport({
          stage: "test",
          command: [resolved.cmd, ...resolved.args],
          exitCode: res.exitCode,
          signal: res.signal,
          durationMs: res.durationMs,
          stdout: res.stdout,
          stderr: res.stderr,
          category: "test",
        }),
        project: proj?.name || path.basename(root),
        suite,
        runner: resolved.runner,
        worktreePath: root,
        ...parsed,
      };
    }

    return {
      ok: true,
      project: proj?.name || path.basename(root),
      suite,
      runner: resolved.runner,
      worktreePath: root,
      durationMs: res.durationMs,
      passed: parsed.passed || 1,
      failed: parsed.failed,
      skipped: parsed.skipped,
      summary: `${parsed.passed || "all"} passed in ${res.durationMs}ms`,
      stdoutTail: tailLines(res.stdout, 20),
    };
  } finally {
    if (relayProc) {
      try {
        relayProc.kill("SIGTERM");
      } catch {}
    }
  }
}

function pad(s, w, right = false) {
  const str = String(s ?? "-");
  if (str.length >= w) return str.slice(0, w);
  const spaces = " ".repeat(w - str.length);
  return right ? `${spaces}${str}` : `${str}${spaces}`;
}

export function renderTestSuiteTable(results = [], opts = {}) {
  const width = getTermWidth(opts.width ?? null);
  const theme = createTheme(shouldUseColor({ color: opts.color ?? null }));
  const columns = [
    { key: "label", title: "suite", priority: 1, format: (v, _r, t) => t.cyan(v) },
    { key: "runner", title: "runner", priority: 2 },
    {
      key: "status",
      title: "status",
      priority: 1,
      format: (v, _r, t) => (v === "PASS" ? t.green(v) : t.red(v)),
    },
    {
      key: "passed",
      title: "pass",
      align: "right",
      priority: 1,
      format: (v, _r, t) => (Number(v) > 0 ? t.green(v) : t.gray(v)),
    },
    {
      key: "failed",
      title: "fail",
      align: "right",
      priority: 1,
      format: (v, _r, t) => (Number(v) > 0 ? t.red(v) : t.gray(v)),
    },
    { key: "ms", title: "time", align: "right", priority: 2 },
    { key: "summary", title: "summary", priority: 3, maxWidth: 50 },
  ];
  const rows = results.map((r) => ({
    label: r.label || `${r.project}:${r.suite}`,
    runner: r.runner || "-",
    status: r.ok ? "PASS" : "FAIL",
    passed: String(r.passed ?? 0),
    failed: String(r.failed ?? 0),
    ms: `${r.durationMs ?? 0}ms`,
    summary: String(r.summary || "-").slice(0, 60),
  }));
  return renderResponsiveTable({ columns, rows, width, theme });
}

export async function runTestSuite({
  suite = "quick",
  targets = null,
  concurrency = 2,
  failFast = false,
  jobManager = null,
  progressToken = null,
  callbackAgent = null,
  callbackUrl = null,
  asyncMode = false,
} = {}) {
  let plan = [];
  if (Array.isArray(targets) && targets.length > 0) {
    plan = targets.map((t) =>
      typeof t === "string"
        ? NAMED_SUITES[t]?.[0] || (BACKBONE_SUITES.includes(t) ? { suite: t, label: t } : { project: t, suite: "default", label: `${t}:default` })
        : { label: t.label || `${t.project || "backbone"}:${t.suite || "default"}`, ...t },
    );
  } else if (NAMED_SUITES[suite]) {
    plan = NAMED_SUITES[suite];
  } else if (BACKBONE_SUITES.includes(suite)) {
    plan = [{ suite, label: suite }];
  } else if (resolveProject(suite)) {
    const p = resolveProject(suite);
    plan = Object.keys(p.tests || {}).length > 0
      ? Object.keys(p.tests).map((sName) => ({ project: p.name, suite: sName, label: `${p.name}:${sName}` }))
      : [{ project: p.name, suite: "default", label: `${p.name}:default` }];
  } else {
    throw new Error(`Unknown test suite or project '${suite}'. Try: ${Object.keys(NAMED_SUITES).join(", ")}, or pass targets=[...].`);
  }

  const workers = Math.max(1, Math.min(3, Number(concurrency) || 2));
  const job = jobManager
    ? jobManager.createJob({
        kind: "test-suite",
        target: suite,
        mode: `c=${workers}`,
        callbackAgent,
        callbackUrl,
        progressToken,
      })
    : null;

  const execute = async () => {
    const t0 = Date.now();
    const results = new Array(plan.length);
    let nextIdx = 0;
    let completed = 0;
    let aborted = false;

    const runWorker = async () => {
      while (!aborted) {
        const idx = nextIdx++;
        if (idx >= plan.length) return;
        const item = plan[idx];
        const res = await runSingleTest({
          project: item.project || null,
          repoPath: item.worktreePath || item.repoPath || null,
          suite: item.suite || "default",
          filter: item.filter || null,
        }).catch((err) => ({
          ok: false,
          project: item.project || "unknown",
          suite: item.suite || "default",
          runner: "error",
          durationMs: 0,
          passed: 0,
          failed: 1,
          skipped: 0,
          summary: err?.message || String(err),
        }));
        results[idx] = { ...res, label: item.label || `${res.project}:${res.suite}` };
        completed++;
        if (failFast && !res.ok) aborted = true;
        if (jobManager && job) {
          const pct = Math.round((completed / plan.length) * 100);
          await jobManager.updateStage(
            job.jobId,
            results[idx].label,
            pct,
            100,
            `${results[idx].label}: ${res.ok ? "PASS" : "FAIL"} (${res.durationMs || 0}ms)`,
          );
        }
      }
    };

    await Promise.all(Array.from({ length: Math.min(workers, plan.length) }, () => runWorker()));

    const compact = results.filter(Boolean);
    const totalPassed = compact.reduce((a, r) => a + (r.passed || 0), 0);
    const totalFailed = compact.filter((r) => !r.ok).length;
    const allOk = totalFailed === 0 && compact.length === plan.length;
    const payload = {
      ok: allOk,
      jobId: job?.jobId || null,
      suite,
      suitesRun: compact.length,
      suitesPassed: compact.filter((r) => r.ok).length,
      suitesFailed: totalFailed,
      totalTestCasesPassed: totalPassed,
      durationMs: Date.now() - t0,
      results: compact,
      table: renderTestSuiteTable(compact),
      message: `${suite}: ${compact.filter((r) => r.ok).length}/${compact.length} suites passed in ${Date.now() - t0}ms`,
    };
    if (jobManager && job) {
      await jobManager.finishJob(job.jobId, allOk, allOk ? payload : { stage: "test-suite", category: "test", summary: payload.message });
    }
    return payload;
  };

  if (asyncMode && job) {
    void execute();
    return {
      ok: true,
      accepted: true,
      jobId: job.jobId,
      suite,
      status: "running",
      logPath: job.logPath,
    };
  }

  return execute();
}
