#!/usr/bin/env node
/**
 * CLI frontend for:
 *   holywisp list [--json] [--local-only] [--remote-only]
 *   holywisp stats [--json] [--url URL] [--local PORT] [--watch [SEC]]
 *   holywisp audit [--lines N] [--action ACT] [--user USER] [--days N] [--json]
 *   holywisp anomalies [--since EXPR] [--persist] [--json]
 *   holywisp libs [--no-probe] [--json]
 *   holywisp test [--list [proj]] | [<target> [--suite S] [--filter RE] [--worktree DIR] [--accelerate] [--parallel N] [--concurrency N] [--fail-fast] [--json]]
 */
import { scanBackboneAnomalies } from "./lib/anomalies.mjs";
import { readEdgeAudit } from "./lib/audit.mjs";
import { inspectLoadedLibsHealth } from "./lib/backbone_ops.mjs";
import { DevServerManager } from "./lib/dev_manager.mjs";
import { fetchWispStats, listBackboneServices } from "./lib/edge.mjs";
import { discoverSuites, NAMED_SUITES, runSingleTest, runTestSuite } from "./lib/test_runner.mjs";

const args = process.argv.slice(2);
const sub = args[0];

const hasFlag = (name) => args.includes(name);
const getOpt = (name, fallback = null) => {
  const idx = args.indexOf(name);
  return idx !== -1 && args[idx + 1] != null ? args[idx + 1] : fallback;
};

async function runList() {
  const json = hasFlag("--json");
  const localOnly = hasFlag("--local-only");
  const remoteOnly = hasFlag("--remote-only");
  const devManager = new DevServerManager();
  const res = await listBackboneServices({
    includeLocal: !remoteOnly,
    includeRemote: !localOnly,
    devManager,
  });
  if (json) {
    process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
  } else {
    process.stdout.write(`${res.table}\n`);
    if (res.remoteError) {
      process.stderr.write(`warning: remote edge query: ${res.remoteError}\n`);
    }
  }
  process.exit(res.ok ? 0 : 1);
}

async function runStats() {
  const json = hasFlag("--json");
  const url = getOpt("--url", "https://wisp.baby/live");
  const localPort = getOpt("--local", null);
  const watchIdx = args.indexOf("--watch");
  const watchSec =
    watchIdx !== -1
      ? Math.max(1, Number.parseInt(args[watchIdx + 1] || "2", 10) || 2)
      : 0;

  const printOnce = async () => {
    const res = await fetchWispStats({ url, localPort });
    if (!res.ok) {
      if (json) process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
      else process.stderr.write(`holywisp stats: ${res.error}\n`);
      return false;
    }
    if (json) {
      process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
    } else {
      if (watchSec > 0) process.stdout.write("\x1b[2J\x1b[H");
      process.stdout.write(`${res.formatted}\n`);
    }
    return true;
  };

  const ok = await printOnce();
  if (!watchSec) {
    process.exit(ok ? 0 : 1);
  }
  setInterval(() => {
    void printOnce();
  }, watchSec * 1000);
}

async function runAudit() {
  const json = hasFlag("--json");
  const lines = Number(getOpt("--lines", "50")) || 50;
  const action = getOpt("--action", null);
  const user = getOpt("--user", null);
  const sinceDays = Number(getOpt("--days", "7")) || 7;
  const res = await readEdgeAudit({ lines, action, user, sinceDays });
  if (json) {
    process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
  } else if (res.ok) {
    process.stdout.write(`Audit Log (${res.auditFile}, retention=${res.retentionDays}d, matched=${res.totalMatched}):\n${res.table}\n`);
  } else {
    process.stderr.write(`holywisp audit: ${res.error}\n`);
  }
  process.exit(res.ok ? 0 : 1);
}

async function runAnomalies() {
  const json = hasFlag("--json");
  const since = getOpt("--since", "15 min ago");
  const persistAudit = hasFlag("--persist");
  const res = await scanBackboneAnomalies({ since, persistAudit });
  if (json) {
    process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
  } else {
    process.stdout.write(`${res.formatted}\n`);
  }
  process.exit(res.severity === "critical" ? 2 : 0);
}

async function runLibs() {
  const json = hasFlag("--json");
  const checkEndpoints = !hasFlag("--no-probe");
  const res = await inspectLoadedLibsHealth({ checkEndpoints });
  if (json) {
    process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
  } else if (res.ok) {
    process.stdout.write(`Loaded App Libraries on ${res.host} (PID ${res.mainPid ?? "-"}):\n${res.table}\n`);
  } else {
    process.stderr.write(`holywisp libs: ${res.summary || "failed"}\n`);
  }
  process.exit(res.ok ? 0 : 1);
}

async function runTest() {
  const json = hasFlag("--json");
  const pos = [];
  const valFlags = new Set(["--suite", "--filter", "--worktree", "--concurrency", "--parallel"]);
  for (let i = 1; i < args.length; i++) {
    if (valFlags.has(args[i])) {
      i++;
      continue;
    }
    if (!args[i].startsWith("--")) pos.push(args[i]);
  }

  if (hasFlag("--list")) {
    const res = discoverSuites({ project: pos[0] || null });
    if (json) {
      process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
    } else {
      process.stdout.write(`Named suites: ${Object.keys(res.namedSuites).join(", ")}\n`);
      process.stdout.write(`Backbone suites: ${res.backboneSuites.join(", ")}\n\n`);
      for (const p of res.projects) {
        const sNames = p.suites.map((s) => `${s.name}(${s.runner})`).join(", ");
        const extra = p.browserSuites ? ` [${p.browserSuites.length} test/suites/*.mjs]` : "";
        process.stdout.write(`  ${p.project}: ${sNames || "(none)"}${extra}\n`);
      }
    }
    process.exit(0);
  }

  const target = pos[0] || "quick";
  const suiteOpt = getOpt("--suite", null);
  const filter = getOpt("--filter", null);
  const worktreePath = getOpt("--worktree", null);
  const concurrency = Number(getOpt("--concurrency", "2")) || 2;
  const parallel = getOpt("--parallel", null) ? Number(getOpt("--parallel", "8")) : null;
  const accelerated = hasFlag("--accelerate");
  const failFast = hasFlag("--fail-fast");

  let res;
  if (!suiteOpt && !accelerated && !worktreePath && !filter && (NAMED_SUITES[target] || target === "all")) {
    res = await runTestSuite({ suite: target, concurrency, failFast });
  } else if (NAMED_SUITES[target] && !worktreePath && !filter && !suiteOpt) {
    res = await runTestSuite({ suite: target, concurrency, failFast });
  } else if (!pos.length && !suiteOpt) {
    res = await runTestSuite({ suite: "quick", concurrency, failFast });
  } else if (target === "config-edge" || target === "config-infra" || target === "edge-smoke" || target === "libs-health" || target === "anomalies") {
    res = await runSingleTest({ suite: target });
  } else if (worktreePath || suiteOpt || filter || accelerated) {
    res = await runSingleTest({
      project: target === "quick" ? "holywisp" : target,
      repoPath: worktreePath,
      suite: suiteOpt || (accelerated ? "fast" : "default"),
      filter,
      accelerated,
      parallel,
    });
  } else {
    res = await runTestSuite({ suite: target, concurrency, failFast });
  }

  if (json) {
    process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
  } else if (res.table) {
    process.stdout.write(`${res.table}\n${res.message}\n`);
  } else {
    process.stdout.write(`${res.project}:${res.suite} [${res.runner}] -> ${res.ok ? "PASS" : "FAIL"} (${res.durationMs}ms): ${res.summary}\n`);
  }
  process.exit(res.ok ? 0 : 1);
}

if (sub === "list") {
  void runList();
} else if (sub === "stats") {
  void runStats();
} else if (sub === "audit") {
  void runAudit();
} else if (sub === "anomalies") {
  void runAnomalies();
} else if (sub === "libs") {
  void runLibs();
} else if (sub === "test") {
  void runTest();
} else {
  process.stderr.write(
    [
      "Usage:",
      "  holywisp list [--json] [--local-only] [--remote-only]",
      "  holywisp stats [--json] [--url URL] [--local PORT] [--watch [SEC]]",
      "  holywisp audit [--lines N] [--action ACT] [--user USER] [--days N] [--json]",
      "  holywisp anomalies [--since EXPR] [--persist] [--json]",
      "  holywisp libs [--no-probe] [--json]",
      "  holywisp test [--list [proj]] | [<target> [--suite S] [--filter RE] [--worktree DIR] [--accelerate] [--parallel N] [--concurrency N] [--fail-fast] [--json]]",
      "",
    ].join("\n"),
  );
  process.exit(1);
}
