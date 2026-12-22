#!/usr/bin/env node
/**
 * Cross-platform holyWisp CLI frontend:
 *   holywisp list [--json] [--local-only] [--remote-only] [--watch [SEC]] [--width N] [--color|--no-color]
 *   holywisp stats [--json] [--url URL] [--local PORT] [--watch [SEC]] [--width N] [--color|--no-color]
 *   holywisp graph [all|traffic|domains|system] [--window 10m|24h|7d] [--url URL] [--watch [SEC]] [--width N] [--height N] [--color|--no-color] [--json]
 *   holywisp links [FILTER] [--private|--public] [--width N] [--color|--no-color] [--json]
 *   holywisp filter <check|bulkcheck|vendors|extensions> [ARGS] [--vendor V] [--nocache] [--expanded] [--format json|discord] [--width N] [--color|--no-color] [--json]
 *   holywisp audit [--lines N] [--action ACT] [--user USER] [--days N] [--json]
 *   holywisp anomalies [--since EXPR] [--persist] [--json]
 *   holywisp libs [--no-probe] [--json]
 *   holywisp test [--list [proj]] | [<target> [--suite S] [--filter RE] [--worktree DIR] [--accelerate] [--parallel N] [--concurrency N] [--fail-fast] [--json]]
 *   holywisp update [--check] [--force] [--quiet] [--json] [--source DIR] [--repo OWNER/REPO] [--branch BRANCH]
 *   holywisp version [--json]
 *   holywisp mcp
 *   holywisp help
 */
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { renderAnomaliesReport, scanBackboneAnomalies } from "./lib/anomalies.mjs";
import { readEdgeAudit, renderAuditTable } from "./lib/audit.mjs";
import { inspectLoadedLibsHealth, renderLibsHealthTable } from "./lib/backbone_ops.mjs";
import {
  createBackupClient,
  DEFAULT_BACKUP_HOST,
  DEFAULT_EXPLORER_BIND,
  DEFAULT_EXPLORER_PORT,
  formatBytes,
  renderBackupStatusText,
  renderSnapshotsText,
  startBackupExplorerServer,
} from "./lib/backup.mjs";
import {
  cutoverTunnelToDirectEdge,
  DEFAULT_EDGE_IP,
  deployPages,
  deployWorker,
  findZoneForHostname,
  getCloudflareStatus,
  listDnsRecords,
  listTunnelDnsRecords,
  listZones,
  syncCredsToEdge,
  upsertDnsRecord,
} from "./lib/cloudflare.mjs";
import { installBashCompletion, readBashCompletion } from "./lib/completion.mjs";
import { DevServerManager } from "./lib/dev_manager.mjs";
import { fetchEdgeSiteLinks, fetchWispStats, listBackboneServices, renderPm2Table, renderStatsDashboard } from "./lib/edge.mjs";
import {
  bulkCheckFilterUrls,
  checkFilterUrl,
  DEFAULT_FILTER_API_BASE,
  fetchFilterExtensions,
  fetchFilterVendors,
  renderFilterBulkCheck,
  renderFilterCheck,
  renderFilterExtensions,
  renderFilterVendors,
} from "./lib/filter.mjs";
import { fetchGraphData, renderGraphDashboard } from "./lib/graph.mjs";
import {
  DEFAULT_NPM_REGISTRY,
  fetchPackageInfo,
  fetchRegistryCatalog,
  pruneRegistry,
  publishPackage,
  renderRegistryBrowseTable,
  searchRegistry,
  syncConsumers,
} from "./lib/npm_registry.mjs";
import { createTheme, shouldUseColor } from "./lib/tui.mjs";
import {
  autoDetectAuth,
  clearAuthCache,
  rbacDeployStatic,
  rbacDomainAdd,
  rbacDomainList,
  rbacDomainRemove,
  rbacDomainSwitch,
  rbacDomainTransfer,
  rbacDomainVerify,
  rbacKeyAdd,
  rbacKeyRemove,
  rbacLogs,
  rbacReload,
  rbacSiteDelete,
  rbacSiteEdit,
  rbacSiteList,
  rbacSiteRead,
  rbacSiteRestart,
  rbacSiteRollback,
  rbacSiteToggle,
  rbacSiteUpsert,
  rbacUserGrant,
  rbacUserList,
  rbacUserRevoke,
  rbacWhoami,
} from "./lib/rbac.mjs";
import { discoverSuites, NAMED_SUITES, runSingleTest, runTestSuite } from "./lib/test_runner.mjs";
import { checkAndUpdate, getInstallPaths, maybeTriggerBackgroundUpdate, readInstallState } from "./lib/updater.mjs";

const THIS_FILE = path.resolve(fileURLToPath(import.meta.url));
const MCP_DIR = path.dirname(THIS_FILE);
const args = process.argv.slice(2);
const sub = args[0];

const hasFlag = (name) => args.includes(name);
const getOpt = (name, fallback = null) => {
  const idx = args.indexOf(name);
  return idx !== -1 && args[idx + 1] != null ? args[idx + 1] : fallback;
};

const NATIVE_PASSTHROUGH_CMDS = new Set([
  "bake",
  "build",
  "dev",
  "preview",
  "vault-invite",
  "enable",
  "disable",
  "vendor-update",
  "pm-build",
  "pm-verify",
  "pm-deploy",
]);

function parseColorOpt() {
  if (hasFlag("--no-color")) return false;
  if (hasFlag("--color")) return true;
  return null;
}

function parseWidthOpt() {
  const raw = getOpt("--width", null);
  if (raw == null) return null;
  const n = Number.parseInt(raw, 10);
  return Number.isFinite(n) && n > 0 ? n : null;
}

function parseHeightOpt() {
  const raw = getOpt("--height", null);
  if (raw == null) return null;
  const n = Number.parseInt(raw, 10);
  return Number.isFinite(n) && n > 0 ? n : null;
}

function parseWatchSec() {
  const watchIdx = args.indexOf("--watch");
  if (watchIdx === -1) return 0;
  const next = args[watchIdx + 1];
  const parsed = next && !next.startsWith("-") ? Number.parseInt(next, 10) : 2;
  return Math.max(1, Number.isFinite(parsed) && parsed > 0 ? parsed : 2);
}

function printUsage(stream = process.stdout) {
  const theme = createTheme(shouldUseColor({ color: parseColorOpt(), isTTY: Boolean(stream.isTTY) }));
  stream.write(
    [
      `${theme.accent("holyWisp CLI")}`,
      `${theme.bold("Usage:")}`,
      `  ${theme.cyan("holywisp list")} [--json] [--local-only] [--remote-only] [--watch [SEC]] [--width N] [--color|--no-color]`,
      `  ${theme.cyan("holywisp stats")} [--json] [--url URL] [--local PORT] [--watch [SEC]] [--width N] [--color|--no-color]`,
      `  ${theme.cyan("holywisp graph")} [all|traffic|domains|system] [--window 10m|24h|7d] [--url URL] [--watch [SEC]] [--width N] [--height N] [--color|--no-color] [--json]`,
      `  ${theme.cyan("holywisp links")} [FILTER] [--private|--public] [--width N] [--color|--no-color] [--json]`,
      `  ${theme.cyan("holywisp filter")} <check|bulkcheck|vendors|extensions> [ARGS] [--vendor V] [--nocache] [--expanded] [--format json|discord] [--width N] [--color|--no-color] [--json]`,
      `  ${theme.cyan("holywisp audit")} [--lines N] [--action ACT] [--user USER] [--days N] [--width N] [--color|--no-color] [--json]`,
      `  ${theme.cyan("holywisp anomalies")} [--since EXPR] [--persist] [--width N] [--color|--no-color] [--json]`,
      `  ${theme.cyan("holywisp libs")} [--no-probe] [--width N] [--color|--no-color] [--json]`,
      `  ${theme.cyan("holywisp test")} [--list [proj]] | [<target> [--suite S] [--filter RE] [--worktree DIR] [--accelerate] [--parallel N] [--concurrency N] [--fail-fast] [--width N] [--color|--no-color] [--json]]`,
      `  ${theme.cyan("holywisp auth")} [--reset] [--host H] [-i KEY] [--json]`,
      `  ${theme.cyan("holywisp whoami")} [--host H] [-i KEY] [--json]`,
      `  ${theme.cyan("holywisp site")} <list|read|create|update|edit|rollback|delete|enable|disable|logs|reload|restart> [ARGS] [--host H] [-i KEY] [--json]`,
      `  ${theme.cyan("holywisp domain")} <list|add|remove|switch|verify|transfer> [ARGS] [--host H] [-i KEY] [--json]`,
      `  ${theme.cyan("holywisp deploy-static")} <site> <dir> [--host H] [-i KEY] [--json]`,
      `  ${theme.cyan("holywisp rbac")} <list|grant|revoke|add-key|remove-key> [ARGS] [--host H] [-i KEY] [--json]`,
      `  ${theme.cyan("holywisp backup")} [explore|status|snapshots|ls|find|cat|pull|check] [ARGS] [--host H] [-i KEY] [--port N] [--bind ADDR] [--local] [--json]`,
      `  ${theme.cyan("holywisp pm")} <list|ls|info|search|build|verify|deploy|publish|sync|prune> [ARGS] [--registry URL] [--tag T] [--dry-run] [--width N] [--color|--no-color] [--json]`,
      `  ${theme.cyan("holywisp npm")} <browse|list|info|search|publish|sync|prune> [ARGS] [--registry URL] [--tag T] [--channel C] [--keep N] [--dry-run] [--apply] [--width N] [--color|--no-color] [--json]`,
      `  ${theme.cyan("holywisp cf")} <deploy|dns|cutover|sync-creds|status> [ARGS] [--config FILE] [--edge-ip IP] [--no-proxy] [--dry-run] [--json]`,
      `  ${theme.cyan("holywisp update")} [--check] [--force] [--quiet] [--json] [--source DIR] [--repo OWNER/REPO] [--branch BRANCH]`,
      `  ${theme.cyan("holywisp version")} [--json]`,
      `  ${theme.cyan("holywisp completion")} [bash | install [--dir DIR] [--json]]`,
      `  ${theme.cyan("holywisp mcp")}`,
      `  ${theme.cyan("holywisp help")}`,
      "",
      `${theme.bold("Environment:")}`,
      `  ${theme.gray("HOLYWISP_NO_AUTO_UPDATE=1")}   disable background update check on CLI startup`,
      `  ${theme.gray("HOLYWISP_HOME=<dir>")}         standalone CLI home (default: ~/.holywisp)`,
      `  ${theme.gray("HOLYWISP_EDGE_HOST=<host>")}   SSH host for edge commands (default: edge)`,
      `  ${theme.gray("HOLYWISP_SSH_KEY=<path>")}     SSH private key path for edge RBAC auth`,
      `  ${theme.gray("HOLYWISP_BIN=<path>")}         native holywisp binary for server/C flags`,
      `  ${theme.gray("NO_COLOR=1 / FORCE_COLOR=1")}  override automatic ANSI color detection`,
      "",
    ].join("\n"),
  );
}

function findNativeBinary() {
  const exe = process.platform === "win32" ? "holywisp.exe" : "holywisp";
  const exeAlt = process.platform === "win32" ? "holywisp-bin.exe" : "holywisp-bin";
  const paths = getInstallPaths();
  const candidates = [
    process.env.HOLYWISP_BIN,
    path.join(paths.homeDir, "bin", exeAlt),
    path.join(paths.binDir, exeAlt),
    path.join(MCP_DIR, "..", "build", "release", exe),
    path.join(MCP_DIR, "..", "build", "debug", exe),
    fs.existsSync("/home/dev/src/holyWisp/build/release/holywisp")
      ? "/home/dev/src/holyWisp/build/release/holywisp"
      : null,
  ].filter(Boolean);

  for (const cand of candidates) {
    try {
      const resolved = fs.realpathSync(cand);
      if (resolved === THIS_FILE) continue;
      if (!fs.statSync(resolved).isFile()) continue;
      // Avoid recursing back into a shell/Node shim wrapping cli.mjs.
      const head = fs.readFileSync(resolved, { encoding: "utf8", flag: "r" }).slice(0, 256);
      if (head.includes("cli.mjs") || head.startsWith("#!/usr/bin/env node")) continue;
      return resolved;
    } catch {}
  }
  return null;
}

function tryNativePassthrough(rawArgs) {
  if (!rawArgs.length) return false;
  const first = rawArgs[0];
  if (!first.startsWith("-") && !NATIVE_PASSTHROUGH_CMDS.has(first)) {
    return false;
  }
  if (first === "--help" || first === "-h" || first === "-help") {
    return false;
  }
  const bin = findNativeBinary();
  if (!bin) {
    process.stderr.write(
      `holywisp: '${first}' requires the native holywisp server binary (set HOLYWISP_BIN or build from source).\n`,
    );
    process.exit(1);
  }
  const res = spawnSync(bin, rawArgs, { stdio: "inherit", windowsHide: false });
  if (res.error) {
    process.stderr.write(`holywisp: failed executing ${bin}: ${res.error.message}\n`);
    process.exit(1);
  }
  process.exit(res.status ?? 1);
}

async function runList() {
  const json = hasFlag("--json");
  const localOnly = hasFlag("--local-only");
  const remoteOnly = hasFlag("--remote-only");
  const width = parseWidthOpt();
  const color = parseColorOpt();
  const watchSec = parseWatchSec();
  const devManager = new DevServerManager();
  let lastRes = null;

  const paint = (res) => {
    if (watchSec > 0) process.stdout.write("\x1b[2J\x1b[H");
    const rendered = renderPm2Table(res.rows, {
      width,
      color,
      edgeHost: res.hostUsage?.edge || null,
      serverUptime: res.serverUptime || null,
      clientPingMs: res.clientPingMs ?? null,
      ctMetrics: res.ctMetrics || null,
      backupStatus: res.backupStatus || null,
      serviceStorage: res.serviceStorage || null,
    });
    process.stdout.write(`${rendered}\n`);
    if (res.remoteError) {
      process.stderr.write(`warning: remote edge query: ${res.remoteError}\n`);
    }
  };

  const printOnce = async () => {
    const res = await listBackboneServices({
      includeLocal: !remoteOnly,
      includeRemote: !localOnly,
      devManager,
      width,
      color,
    });
    lastRes = res;
    if (json) {
      process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
    } else {
      paint(res);
    }
    return res.ok;
  };

  const ok = await printOnce();
  if (!watchSec) {
    process.exit(ok ? 0 : 1);
  }
  if (!json) {
    process.stdout.on("resize", () => {
      if (lastRes) paint(lastRes);
    });
  }
  setInterval(() => {
    void printOnce();
  }, watchSec * 1000);
}

async function runStats() {
  const json = hasFlag("--json");
  const url = getOpt("--url", "https://wisp.baby/live");
  const localPort = getOpt("--local", null);
  const width = parseWidthOpt();
  const color = parseColorOpt();
  const watchSec = parseWatchSec();
  let lastRes = null;

  const paint = (res) => {
    if (watchSec > 0) process.stdout.write("\x1b[2J\x1b[H");
    const formatted = renderStatsDashboard(res.data, {
      serverUptime: res.serverUptime,
      serviceUptime: res.serviceUptime,
      system: res.system,
      process: res.process,
      runtime: res.runtime,
      clientPingMs: res.clientPingMs ?? null,
      backupStatus: res.backupStatus || null,
      width,
      color,
    });
    process.stdout.write(`${formatted}\n`);
  };

  const printOnce = async () => {
    const res = await fetchWispStats({ url, localPort, width, color });
    if (!res.ok) {
      if (json) process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
      else process.stderr.write(`holywisp stats: ${res.error}\n`);
      return false;
    }
    lastRes = res;
    if (json) {
      process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
    } else {
      paint(res);
    }
    return true;
  };

  const ok = await printOnce();
  if (!watchSec) {
    process.exit(ok ? 0 : 1);
  }
  if (!json) {
    process.stdout.on("resize", () => {
      if (lastRes) paint(lastRes);
    });
  }
  setInterval(() => {
    void printOnce();
  }, watchSec * 1000);
}

async function runGraph() {
  const json = hasFlag("--json");
  const url = getOpt("--url", "https://wisp.baby/live");
  const win = getOpt("--window", "10m");
  const width = parseWidthOpt();
  const height = parseHeightOpt();
  const color = parseColorOpt();
  const watchSec = parseWatchSec();

  const valFlags = new Set(["--url", "--window", "--width", "--height", "--watch"]);
  let mode = "all";
  for (let i = 1; i < args.length; i++) {
    if (valFlags.has(args[i])) {
      i++;
      continue;
    }
    if (!args[i].startsWith("-")) {
      mode = args[i];
      break;
    }
  }

  const historyBuffer = { cpu: [], mem: [], ioPsi: [], netMbps: [] };
  const MAX_HIST = 120;
  let lastData = null;

  const paint = (data) => {
    if (watchSec > 0) process.stdout.write("\x1b[2J\x1b[H");
    const rendered = renderGraphDashboard(data, {
      mode,
      window: win,
      width,
      height,
      color,
      historyBuffer: watchSec > 0 ? historyBuffer : null,
    });
    process.stdout.write(`${rendered}\n`);
  };

  const printOnce = async () => {
    const res = await fetchGraphData({ mode, window: win, url });
    if (!res.ok) {
      if (json) process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
      else process.stderr.write(`holywisp graph: failed (${res.liveError || res.historyError || res.systemError || "no data"})\n`);
      return false;
    }
    const h = res.system?.host;
    if (h) {
      historyBuffer.cpu.push(Number(h.cpuPct || 0));
      historyBuffer.mem.push(Number(h.memPct || 0));
      historyBuffer.ioPsi.push(Number(h.psi?.io || 0));
      historyBuffer.netMbps.push(Number(h.net?.rxMbps || 0) + Number(h.net?.txMbps || 0));
      for (const arr of Object.values(historyBuffer)) {
        if (arr.length > MAX_HIST) arr.splice(0, arr.length - MAX_HIST);
      }
    }
    lastData = res;
    if (json) {
      process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
    } else {
      paint(res);
    }
    return true;
  };

  const ok = await printOnce();
  if (!watchSec) {
    process.exit(ok ? 0 : 1);
  }
  if (!json) {
    process.stdout.on("resize", () => {
      if (lastData) paint(lastData);
    });
  }
  setInterval(() => {
    void printOnce();
  }, watchSec * 1000);
}

async function runFilterCmd() {
  const op = (args[1] || "vendors").toLowerCase();
  const json = hasFlag("--json");
  const width = parseWidthOpt();
  const color = parseColorOpt();
  const baseUrl = getOpt("--api-base", DEFAULT_FILTER_API_BASE);
  const nocache = hasFlag("--nocache");
  const expanded = hasFlag("--expanded");
  const showms = !hasFlag("--no-ms");
  const format = getOpt("--format", "json");

  if (op === "vendors") {
    const res = await fetchFilterVendors({ baseUrl });
    if (json || !res.ok) {
      process.stdout.write(`${JSON.stringify(res.ok ? res.data : res, null, 2)}\n`);
    } else {
      process.stdout.write(`${renderFilterVendors(res.data, { width, color })}\n`);
    }
    process.exit(res.ok ? 0 : 1);
  }

  if (op === "extensions") {
    const res = await fetchFilterExtensions({ baseUrl });
    if (json || !res.ok) {
      process.stdout.write(`${JSON.stringify(res.ok ? res.data : res, null, 2)}\n`);
    } else {
      process.stdout.write(`${renderFilterExtensions(res.data, { width, color })}\n`);
    }
    process.exit(res.ok ? 0 : 1);
  }

  if (op === "check") {
    const targetUrl = args[2] && !args[2].startsWith("-") ? args[2] : getOpt("--url", null);
    if (!targetUrl) {
      process.stderr.write("Usage: holywisp filter check <url> [--vendor SLUG|all] [--nocache] [--expanded] [--format json|discord] [--json]\n");
      process.exit(1);
    }
    const vendor = getOpt("--vendor", "all");
    const res = await checkFilterUrl({ url: targetUrl, vendor, nocache, showms, expanded, format, baseUrl });
    if (json || format === "discord" || !res.ok) {
      process.stdout.write(`${JSON.stringify(res.ok ? res.data : res, null, 2)}\n`);
    } else {
      process.stdout.write(`${renderFilterCheck(res.data, { width, color })}\n`);
    }
    process.exit(res.ok ? 0 : 1);
  }

  if (op === "bulkcheck") {
    const rawUrls = args[2] && !args[2].startsWith("-") ? args[2] : getOpt("--urls", null);
    if (!rawUrls) {
      process.stderr.write("Usage: holywisp filter bulkcheck <url1,url2,...> [--page N] [--page-size N] [--nocache] [--expanded] [--format json|discord] [--json]\n");
      process.exit(1);
    }
    const page = Number.parseInt(getOpt("--page", "1"), 10) || 1;
    const pageSize = Number.parseInt(getOpt("--page-size", "5"), 10) || 5;
    const res = await bulkCheckFilterUrls({ urls: rawUrls, page, pageSize, nocache, showms, expanded, format, baseUrl });
    if (json || format === "discord" || !res.ok) {
      process.stdout.write(`${JSON.stringify(res.ok ? res.data : res, null, 2)}\n`);
    } else {
      process.stdout.write(`${renderFilterBulkCheck(res.data, { width, color })}\n`);
    }
    process.exit(res.ok ? 0 : 1);
  }

  process.stderr.write(`holywisp filter: unknown subcommand '${op}' (expected check, bulkcheck, vendors, or extensions)\n`);
  process.exit(1);
}

async function runAudit() {
  const json = hasFlag("--json");
  const lines = Number(getOpt("--lines", "50")) || 50;
  const action = getOpt("--action", null);
  const user = getOpt("--user", null);
  const sinceDays = Number(getOpt("--days", "7")) || 7;
  const width = parseWidthOpt();
  const color = parseColorOpt();
  const res = await readEdgeAudit({ lines, action, user, sinceDays });
  if (json) {
    process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
  } else if (res.ok) {
    const tbl = renderAuditTable(res.entries || [], { width, color });
    process.stdout.write(`Audit Log (${res.auditFile}, retention=${res.retentionDays}d, matched=${res.totalMatched}):\n${tbl}\n`);
  } else {
    process.stderr.write(`holywisp audit: ${res.error}\n`);
  }
  process.exit(res.ok ? 0 : 1);
}

async function runAnomalies() {
  const json = hasFlag("--json");
  const since = getOpt("--since", "15 min ago");
  const persistAudit = hasFlag("--persist");
  const width = parseWidthOpt();
  const color = parseColorOpt();
  const res = await scanBackboneAnomalies({ since, persistAudit });
  if (json) {
    process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
  } else {
    process.stdout.write(`${renderAnomaliesReport(res, { width, color })}\n`);
  }
  process.exit(res.severity === "critical" ? 2 : 0);
}

async function runLibs() {
  const json = hasFlag("--json");
  const checkEndpoints = !hasFlag("--no-probe");
  const width = parseWidthOpt();
  const color = parseColorOpt();
  const res = await inspectLoadedLibsHealth({ checkEndpoints });
  if (json) {
    process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
  } else if (res.ok) {
    const tbl = renderLibsHealthTable(res.libs || [], { width, color });
    process.stdout.write(`Loaded App Libraries on ${res.host} (PID ${res.mainPid ?? "-"}):\n${tbl}\n`);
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

async function runUpdate() {
  const json = hasFlag("--json");
  const quiet = hasFlag("--quiet");
  const background = hasFlag("--background");
  try {
    const res = await checkAndUpdate({
      checkOnly: hasFlag("--check"),
      force: hasFlag("--force"),
      quiet,
      sourceDir: getOpt("--source", null),
      repo: getOpt("--repo", null),
      branch: getOpt("--branch", null),
      homeDir: getOpt("--home", null),
      binDir: getOpt("--bin-dir", null),
      apiBaseUrl: getOpt("--api-base", null),
      rawBaseUrl: getOpt("--raw-base", null),
    });
    if (!quiet) {
      if (json) {
        process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
      } else if (res.skipped) {
        process.stdout.write(`holywisp update: skipped (${res.message})\n`);
      } else if (res.upToDate) {
        process.stdout.write(`holywisp is up to date (${res.sha.slice(0, 12)})\n`);
      } else if (res.updateAvailable) {
        process.stdout.write(
          `holywisp update available: ${res.currentSha ? res.currentSha.slice(0, 12) : "none"} -> ${res.latestSha.slice(0, 12)}\n`,
        );
      } else if (res.updated) {
        process.stdout.write(
          `holywisp updated: ${res.previousSha ? res.previousSha.slice(0, 12) : "fresh"} -> ${String(res.sha).slice(0, 12)} (${res.fileCount} files -> ${res.mcpDir})\n`,
        );
      }
    }
    process.exit(res.ok ? 0 : 1);
  } catch (err) {
    if (!background) {
      if (json) {
        process.stdout.write(`${JSON.stringify({ ok: false, error: err.message }, null, 2)}\n`);
      } else {
        process.stderr.write(`holywisp update failed: ${err.message}\n`);
      }
    }
    process.exit(1);
  }
}

function runVersion() {
  const json = hasFlag("--json");
  const paths = getInstallPaths({
    homeDir: getOpt("--home", null),
    binDir: getOpt("--bin-dir", null),
  });
  const state = readInstallState(paths.versionFile);
  const info = {
    ok: true,
    mode: paths.isGitCheckout ? "git-checkout" : "standalone",
    sha: state?.sha || null,
    repo: state?.repo || null,
    branch: state?.branch || null,
    homeDir: paths.homeDir,
    mcpDir: paths.mcpDir,
    runningMcpDir: paths.runningMcpDir,
    binDir: paths.binDir,
    updatedAt: state?.updatedAt || null,
    lastCheckAt: state?.lastCheckAt ? new Date(state.lastCheckAt).toISOString() : null,
    node: process.version,
    platform: os.platform(),
    arch: os.arch(),
  };
  if (json) {
    process.stdout.write(`${JSON.stringify(info, null, 2)}\n`);
  } else {
    const shaLabel = info.sha ? info.sha.slice(0, 12) : info.mode;
    process.stdout.write(
      `holywisp-cli (${shaLabel}, ${info.mode}) node ${info.node} on ${info.platform}/${info.arch}\n` +
        `mcpDir: ${info.runningMcpDir}\n`,
    );
  }
  process.exit(0);
}

function runCompletion() {
  const mode = args[1] && !args[1].startsWith("-") ? args[1] : "bash";
  if (mode === "bash") {
    process.stdout.write(readBashCompletion(MCP_DIR));
    process.exit(0);
  }
  if (mode === "install") {
    const json = hasFlag("--json");
    const targetDir = getOpt("--dir", null);
    const homeDir = getOpt("--home", null);
    const res = installBashCompletion({ mcpDir: MCP_DIR, targetDir, homeDir });
    if (json) {
      process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
    } else if (res.skipped) {
      process.stdout.write(`holywisp completion install: skipped (${res.reason})\n`);
    } else {
      process.stdout.write(
        `Installed bash completion to ${res.path}\nOpen a new shell or run: source '${res.path}'\n`,
      );
    }
    process.exit(0);
  }
  process.stderr.write(`holywisp completion: unknown target '${mode}' (expected 'bash' or 'install')\n\n`);
  printUsage(process.stderr);
  process.exit(1);
}

function runMcp() {
  const serverPath = path.join(MCP_DIR, "server.mjs");
  const res = spawnSync(process.execPath, [serverPath, ...args.slice(1)], {
    stdio: "inherit",
    windowsHide: true,
  });
  if (res.error) {
    process.stderr.write(`holywisp mcp: ${res.error.message}\n`);
    process.exit(1);
  }
  process.exit(res.status ?? 0);
}

async function runAuth() {
  if (hasFlag("--reset")) {
    clearAuthCache();
  }
  const res = await autoDetectAuth({
    force: true,
    verifyExplicit: true,
    host: getOpt("--host", null),
    identityFile: getOpt("-i", getOpt("--identity", null)),
  });
  process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
  process.exit(res.ok ? 0 : 1);
}

async function runWhoami() {
  const host = getOpt("--host", null);
  const identityFile = getOpt("-i", getOpt("--identity", null));
  const res = await rbacWhoami({ host, identityFile });
  process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
  process.exit(res.ok ? 0 : 1);
}

async function runSiteCmd() {
  const op = args[1] || "list";
  const host = getOpt("--host", null);
  const identityFile = getOpt("-i", getOpt("--identity", null));
  const opts = { host, identityFile };
  let res;

  if (op === "list") {
    res = await rbacSiteList(opts);
  } else if (op === "read") {
    res = await rbacSiteRead({ site: args[2], ...opts });
  } else if (op === "create" || op === "update") {
    const site = args[2];
    const filePath = getOpt("--file", null);
    const content = filePath ? fs.readFileSync(filePath, "utf8") : getOpt("--content", null);
    const domainRaw = getOpt("--domains", getOpt("--domain", null));
    const serverNames = domainRaw
      ? domainRaw.split(",").map((s) => s.trim()).filter(Boolean)
      : null;
    res = await rbacSiteUpsert({
      site,
      content,
      serverNames,
      proxyPass: getOpt("--proxy", null),
      root: getOpt("--root", null),
      preset: getOpt("--preset", "auto"),
      dryRun: hasFlag("--dry-run"),
      enable: !hasFlag("--disable"),
      reload: !hasFlag("--no-reload"),
      ...opts,
    });
  } else if (op === "edit") {
    const site = args[2];
    const findStr = getOpt("--find", null);
    const replaceStr = getOpt("--replace", null);
    const dryRun = hasFlag("--dry-run");
    const reload = !hasFlag("--no-reload");
    if (findStr != null && replaceStr != null) {
      res = await rbacSiteEdit({
        site,
        edits: [{ target: findStr, replacement: replaceStr }],
        dryRun,
        reload,
        ...opts,
      });
    } else {
      const cur = await rbacSiteRead({ site, ...opts });
      if (!cur?.ok) {
        res = cur;
      } else {
        const tmpFile = path.join(os.tmpdir(), `holywisp-site-${site}-${process.pid}.conf`);
        fs.writeFileSync(tmpFile, cur.content || "", "utf8");
        const editor = process.env.EDITOR || process.env.VISUAL || (fs.existsSync("/usr/bin/nano") ? "nano" : "vi");
        try {
          const edRes = spawnSync(editor, [tmpFile], { stdio: "inherit" });
          if (edRes.status !== 0) {
            res = { ok: false, site, error: `Editor '${editor}' exited with status ${edRes.status}` };
          } else {
            const nextContent = fs.readFileSync(tmpFile, "utf8");
            if (nextContent === cur.content) {
              res = { ok: true, site, unchanged: true };
            } else {
              res = await rbacSiteUpsert({
                site,
                content: nextContent,
                enable: cur.enabled !== false,
                dryRun,
                reload,
                ...opts,
              });
            }
          }
        } finally {
          try {
            fs.unlinkSync(tmpFile);
          } catch {}
        }
      }
    }
  } else if (op === "rollback") {
    res = await rbacSiteRollback({
      site: args[2],
      reload: !hasFlag("--no-reload"),
      ...opts,
    });
  } else if (op === "restart") {
    res = await rbacSiteRestart({
      site: args[2] && !args[2].startsWith("-") ? args[2] : null,
      ...opts,
    });
  } else if (op === "delete") {
    res = await rbacSiteDelete({
      site: args[2],
      purge: hasFlag("--purge"),
      reload: !hasFlag("--no-reload"),
      ...opts,
    });
  } else if (op === "enable" || op === "disable") {
    res = await rbacSiteToggle({
      site: args[2],
      enabled: op === "enable",
      reload: !hasFlag("--no-reload"),
      ...opts,
    });
  } else if (op === "logs") {
    res = await rbacLogs({
      site: args[2] && !args[2].startsWith("-") ? args[2] : getOpt("--site", null),
      lines: Number.parseInt(getOpt("--lines", "80"), 10) || 80,
      ...opts,
    });
  } else if (op === "reload") {
    res = await rbacReload(opts);
  } else {
    process.stderr.write(`holywisp site: unknown op '${op}'\n`);
    process.exit(1);
  }

  process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
  process.exit(res.ok ? 0 : 1);
}

async function runDomainCmd() {
  const op = args[1] || "list";
  const host = getOpt("--host", null);
  const identityFile = getOpt("-i", getOpt("--identity", null));
  const opts = { host, identityFile };
  let res;

  if (op === "list") {
    res = await rbacDomainList(opts);
  } else if (op === "add") {
    res = await rbacDomainAdd({
      domain: args[2],
      site: getOpt("--site", null),
      proxyPass: getOpt("--proxy", null),
      root: getOpt("--root", null),
      preset: getOpt("--preset", "auto"),
      byod: hasFlag("--byod"),
      dryRun: hasFlag("--dry-run"),
      reload: !hasFlag("--no-reload"),
      ...opts,
    });
  } else if (op === "remove" || op === "delete") {
    res = await rbacDomainRemove({
      domain: args[2],
      site: getOpt("--site", null),
      reload: !hasFlag("--no-reload"),
      ...opts,
    });
  } else if (op === "switch") {
    res = await rbacDomainSwitch({
      domain: args[2] && !args[2].startsWith("-") ? args[2] : getOpt("--domain", null),
      site: getOpt("--site", null),
      proxyPass: getOpt("--proxy", null),
      root: getOpt("--root", null),
      preset: getOpt("--preset", "auto"),
      dryRun: hasFlag("--dry-run"),
      reload: !hasFlag("--no-reload"),
      ...opts,
    });
  } else if (op === "verify") {
    res = await rbacDomainVerify({ domain: args[2], ...opts });
  } else if (op === "transfer") {
    res = await rbacDomainTransfer({
      domain: args[2],
      toPrincipal: getOpt("--to", args[3]),
      ...opts,
    });
  } else {
    process.stderr.write(`holywisp domain: unknown op '${op}'\n`);
    process.exit(1);
  }

  process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
  process.exit(res.ok ? 0 : 1);
}

async function runDeployStaticCmd() {
  const site = args[1];
  const dir = args[2];
  if (!site || !dir) {
    process.stderr.write("Usage: holywisp deploy-static <site> <dir> [--host H] [-i KEY] [--json]\n");
    process.exit(1);
  }
  const res = await rbacDeployStatic({
    site,
    dir,
    host: getOpt("--host", null),
    identityFile: getOpt("-i", getOpt("--identity", null)),
  });
  process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
  process.exit(res.ok ? 0 : 1);
}

async function runRbacCmd() {
  const op = args[1] || "list";
  const host = getOpt("--host", null);
  const identityFile = getOpt("-i", getOpt("--identity", null));
  const opts = { host, identityFile };
  const csv = (flag) => {
    const val = getOpt(flag, null);
    return val ? val.split(",").map((s) => s.trim()).filter(Boolean) : [];
  };
  let res;

  if (op === "list") {
    res = await rbacUserList(opts);
  } else if (op === "grant") {
    const pubkeyFile = getOpt("--pubkey-file", null);
    const pubkey = pubkeyFile ? fs.readFileSync(pubkeyFile, "utf8").trim() : getOpt("--pubkey", null);
    const maxSitesRaw = getOpt("--max-sites", null);
    const perms = getOpt("--perms", null);
    res = await rbacUserGrant({
      principal: args[2],
      role: getOpt("--role", "tenant"),
      sites: csv("--sites"),
      sitePrefixes: csv("--prefixes"),
      maxSites: maxSitesRaw ? Number.parseInt(maxSitesRaw, 10) : null,
      allowedUpstreams: csv("--upstreams"),
      allowedStaticRoots: csv("--roots"),
      allowedDomains: csv("--domains"),
      allowCustomDomains: hasFlag("--allow-custom-domains"),
      permissions: perms ? perms.split(",").map((s) => s.trim()).filter(Boolean) : null,
      pubkey,
      ...opts,
    });
  } else if (op === "revoke") {
    res = await rbacUserRevoke({ principal: args[2], ...opts });
  } else if (op === "add-key") {
    const pubkeyFile = getOpt("--pubkey-file", null);
    const pubkey = pubkeyFile ? fs.readFileSync(pubkeyFile, "utf8").trim() : getOpt("--pubkey", null);
    res = await rbacKeyAdd({
      principal: getOpt("--principal", args[2] && !args[2].startsWith("ssh-") ? args[2] : null),
      pubkey: pubkey || (args[2] && args[2].startsWith("ssh-") ? args[2] : getOpt("--pubkey", null)),
      keyId: getOpt("--key-id", null),
      ...opts,
    });
  } else if (op === "remove-key") {
    res = await rbacKeyRemove({
      principal: getOpt("--principal", null),
      keyId: getOpt("--key-id", args[2]),
      ...opts,
    });
  } else {
    process.stderr.write(`holywisp rbac: unknown op '${op}'\n`);
    process.exit(1);
  }

  process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
  process.exit(res.ok ? 0 : 1);
}

async function runBackupCmd() {
  const op = args[1] && !args[1].startsWith("-") ? args[1] : "explore";
  const host = getOpt("--host", null);
  const sshKey = getOpt("-i", null);
  const local = args.includes("--local");
  const asJson = args.includes("--json");
  const client = createBackupClient({ host, local, sshKey });

  const positional = [];
  for (let i = 2; i < args.length; i += 1) {
    const a = args[i];
    if (a === "--host" || a === "-i" || a === "--port" || a === "--bind" || a === "--snapshot" || a === "--read-data-subset") {
      i += 1;
      continue;
    }
    if (a.startsWith("-")) continue;
    positional.push(a);
  }

  try {
    if (op === "explore" || op === "ui") {
      const portRaw = getOpt("--port", String(DEFAULT_EXPLORER_PORT));
      const port = Number.parseInt(portRaw, 10);
      const bind = getOpt("--bind", DEFAULT_EXPLORER_BIND);
      const srv = await startBackupExplorerServer({
        port: Number.isFinite(port) && port >= 0 ? port : DEFAULT_EXPLORER_PORT,
        bind,
        client,
      });
      process.stdout.write(`holyWisp Backup Explorer running at ${srv.url}\n`);
      process.stdout.write(`  Backend : ${local ? "local restic" : `auto SSH (${host || "divide / wisp.baby"})`}\n`);
      if (bind === "127.0.0.1" || bind === "localhost") {
        process.stdout.write(`  Tunnel  : ssh -L ${srv.port}:127.0.0.1:${srv.port} wisp.baby\n`);
      }
      const stop = () => {
        void srv.close().finally(() => process.exit(0));
      };
      process.on("SIGINT", stop);
      process.on("SIGTERM", stop);
      return;
    }

    if (op === "status") {
      const st = await client.getStatus();
      process.stdout.write(asJson ? `${JSON.stringify(st, null, 2)}\n` : renderBackupStatusText(st));
      process.exit(0);
    }

    if (op === "snapshots") {
      const snaps = await client.listSnapshots({ force: true });
      process.stdout.write(asJson ? `${JSON.stringify(snaps, null, 2)}\n` : renderSnapshotsText(snaps));
      process.exit(0);
    }

    if (op === "ls") {
      const snap = positional[0] || "latest";
      const dirPath = positional[1] || "/";
      const data = await client.listDir(snap, dirPath, { force: true });
      if (asJson) {
        process.stdout.write(`${JSON.stringify(data, null, 2)}\n`);
      } else {
        for (const e of data.entries) {
          const kind = e.type === "dir" ? "d" : "-";
          const sz = e.type === "dir" ? "-" : formatBytes(e.size);
          process.stdout.write(`${kind}  ${sz.padStart(9)}  ${e.path}\n`);
        }
      }
      process.exit(0);
    }

    if (op === "find") {
      const pattern = positional[0];
      const snap = getOpt("--snapshot", "latest");
      const data = await client.findFiles(snap, pattern);
      if (asJson) {
        process.stdout.write(`${JSON.stringify(data, null, 2)}\n`);
      } else {
        for (const m of data.matches) {
          process.stdout.write(`${formatBytes(m.size).padStart(9)}  ${m.path}\n`);
        }
      }
      process.exit(0);
    }

    if (op === "cat") {
      const snap = positional.length >= 2 ? positional[0] : "latest";
      const filePath = positional.length >= 2 ? positional[1] : positional[0];
      if (!filePath) {
        throw new Error("Usage: holywisp backup cat [snapshot] <path>");
      }
      const child = client.streamFile(snap, filePath);
      child.stdout.pipe(process.stdout);
      let stderrBuf = "";
      child.stderr.on("data", (chunk) => {
        stderrBuf += chunk.toString("utf8");
      });
      await new Promise((resolve, reject) => {
        child.on("error", reject);
        child.on("close", (code) => {
          if (code !== 0) reject(new Error(stderrBuf.trim() || `restic dump exited ${code}`));
          else resolve();
        });
      });
      process.exit(0);
    }

    if (op === "pull") {
      const [snap, targetPath, destPath] = positional;
      if (!snap || !targetPath || !destPath) {
        throw new Error("Usage: holywisp backup pull <snapshot> <path> <dest>");
      }
      const res = await client.pullPath(snap, targetPath, destPath);
      process.stdout.write(
        asJson
          ? `${JSON.stringify(res, null, 2)}\n`
          : `Pulled ${res.path} (${formatBytes(res.bytes)}) -> ${res.dest}\n`,
      );
      process.exit(0);
    }

    if (op === "check") {
      const subset = getOpt("--read-data-subset", "");
      const res = await client.checkRepo({ readDataSubset: subset });
      process.stdout.write(asJson ? `${JSON.stringify(res, null, 2)}\n` : `${res.output}\n`);
      process.exit(0);
    }

    process.stderr.write(`holywisp backup: unknown subcommand '${op}'\n`);
    process.exit(1);
  } catch (err) {
    process.stderr.write(`holywisp backup: ${err?.message || err}\n`);
    process.exit(1);
  }
}

tryNativePassthrough(args);

maybeTriggerBackgroundUpdate({ cliPath: THIS_FILE, args });

async function runLinks() {
  const json = hasFlag("--json");
  const width = parseWidthOpt();
  const color = parseColorOpt();
  const visibility = hasFlag("--private") ? "private" : hasFlag("--public") ? "public" : null;
  const valueFlags = new Set(["--width"]);
  let filter = null;
  for (let i = 1; i < args.length; i++) {
    const a = args[i];
    if (valueFlags.has(a)) {
      i++;
      continue;
    }
    if (!a.startsWith("-")) {
      filter = a;
      break;
    }
  }
  const res = await fetchEdgeSiteLinks({ width, color, filter, visibility });
  if (!res.ok) {
    if (json) process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
    else process.stderr.write(`holywisp links: ${res.error}\n`);
    process.exit(1);
  }
  if (json) process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
  else process.stdout.write(`${res.formatted}\n`);
}

async function runNpmCmd() {
  const op = args[1] || "browse";
  const json = hasFlag("--json");
  const registry = getOpt("--registry", DEFAULT_NPM_REGISTRY);
  const width = parseWidthOpt() ?? (process.stdout.columns || 100);
  const color = shouldUseColor({ color: parseColorOpt(), isTTY: Boolean(process.stdout.isTTY) });
  const dryRun = hasFlag("--dry-run");
  const apply = hasFlag("--apply");

  const valueFlags = new Set(["--registry", "--width", "--tag", "--channel", "--keep", "--package", "--size"]);
  const positionals = [];
  for (let i = 2; i < args.length; i++) {
    const a = args[i];
    if (valueFlags.has(a)) {
      i++;
      continue;
    }
    if (!a.startsWith("-")) positionals.push(a);
  }

  try {
    if (op === "browse" || op === "list") {
      const res = await fetchRegistryCatalog({ registry });
      if (!res.ok) {
        if (json) process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
        else process.stderr.write(`holywisp npm ${op}: ${res.error}\n`);
        process.exit(1);
      }
      if (json) process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
      else process.stdout.write(`${renderRegistryBrowseTable(res, { width, color })}\n`);
      return;
    }

    if (op === "info") {
      const pkgName = positionals[0];
      if (!pkgName) {
        process.stderr.write("holywisp npm info: package name is required\n");
        process.exit(1);
      }
      const version = getOpt("--version", null);
      const res = await fetchPackageInfo(pkgName, { registry, version });
      if (!res.ok) {
        if (json) process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
        else process.stderr.write(`holywisp npm info: ${res.error}\n`);
        process.exit(1);
      }
      process.stdout.write(`${JSON.stringify(res.package, null, 2)}\n`);
      return;
    }

    if (op === "search") {
      const query = positionals.join(" ");
      const size = Number.parseInt(getOpt("--size", "20"), 10) || 20;
      const res = await searchRegistry(query, { registry, size });
      if (!res.ok) {
        if (json) process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
        else process.stderr.write(`holywisp npm search: ${res.error}\n`);
        process.exit(1);
      }
      if (json) {
        process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
      } else if (!res.objects.length) {
        process.stdout.write("No packages matched.\n");
      } else {
        for (const obj of res.objects) {
          const p = obj.package || obj;
          process.stdout.write(`${p.name}@${p.version || "-"}${p.description ? ` - ${p.description}` : ""}\n`);
        }
      }
      return;
    }

    if (op === "publish") {
      const dir = positionals[0] || process.cwd();
      const tag = getOpt("--tag", "nightly");
      const nightly = !hasFlag("--no-nightly");
      const res = await publishPackage({ dir, registry, tag, nightly, dryRun });
      if (!res.ok) {
        if (json) process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
        else process.stderr.write(`holywisp npm publish: ${res.error}\n`);
        process.exit(1);
      }
      if (json) process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
      else {
        const prefix = res.dryRun ? "[dry-run] " : "";
        process.stdout.write(`${prefix}${res.name}@${res.version} (${res.tag}) -> ${res.url}\n`);
      }
      return;
    }

    if (op === "sync") {
      const channel = getOpt("--channel", "latest");
      const effectiveDryRun = dryRun || !apply;
      const res = await syncConsumers({ registry, channel, dryRun: effectiveDryRun, apply });
      if (!res.ok) {
        if (json) process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
        else process.stderr.write(`holywisp npm sync: ${res.error}\n`);
        process.exit(1);
      }
      if (json) {
        process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
      } else {
        process.stdout.write(
          `Scanned ${res.projects.length} repos (${res.totalUpdates} updates, channel=${res.channel}, dryRun=${res.dryRun})\n`,
        );
        for (const proj of res.projects) {
          if (!proj.updates?.length) continue;
          process.stdout.write(`  ${proj.name} (${proj.root}):\n`);
          for (const u of proj.updates) {
            process.stdout.write(`    ${u.package}: ${u.from} -> ${u.to}${u.applied ? " [applied]" : ""}\n`);
          }
        }
      }
      return;
    }

    if (op === "prune") {
      const keep = Number.parseInt(getOpt("--keep", "5"), 10) || 5;
      const packageName = getOpt("--package", positionals[0] || null);
      const effectiveDryRun = dryRun || !apply;
      const res = await pruneRegistry({ registry, packageName, keep, dryRun: effectiveDryRun });
      if (!res.ok) {
        if (json) process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
        else process.stderr.write(`holywisp npm prune: ${res.error}\n`);
        process.exit(1);
      }
      process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
      return;
    }

    process.stderr.write(`holywisp npm: unknown subcommand '${op}'\n`);
    process.exit(1);
  } catch (err) {
    process.stderr.write(`holywisp npm: ${err?.message || err}\n`);
    process.exit(1);
  }
}

async function runPmCmd() {
  const op = args[1] || "list";
  if (op === "build" || op === "verify" || op === "deploy") {
    const bin = findNativeBinary();
    if (!bin) {
      process.stderr.write(
        `holywisp pm ${op}: requires the native holywisp binary (set HOLYWISP_BIN, run holywisp update, or build from source).\n`,
      );
      process.exit(1);
    }
    const res = spawnSync(bin, ["pm", op, ...args.slice(2)], { stdio: "inherit", windowsHide: false });
    if (res.error) {
      process.stderr.write(`holywisp pm ${op}: failed executing ${bin}: ${res.error.message}\n`);
      process.exit(1);
    }
    process.exit(res.status ?? 1);
  }
  if (op === "ls") {
    args[1] = "list";
  }
  if (
    op === "list" ||
    op === "ls" ||
    op === "browse" ||
    op === "info" ||
    op === "search" ||
    op === "publish" ||
    op === "sync" ||
    op === "prune"
  ) {
    return runNpmCmd();
  }
  process.stderr.write(
    `holywisp pm: unknown subcommand '${op}' (expected list, ls, info, search, build, verify, deploy, or publish)\n`,
  );
  process.exit(1);
}

async function runCfCmd() {
  const op = args[1] || "status";
  const dryRun = hasFlag("--dry-run");
  const json = hasFlag("--json");

  const valueFlags = new Set(["--config", "--dir", "--account-id", "--zone", "--type", "--name", "--content", "--edge-ip", "--host", "--ttl"]);
  const positionals = [];
  for (let i = 2; i < args.length; i++) {
    const a = args[i];
    if (valueFlags.has(a)) {
      i++;
      continue;
    }
    if (!a.startsWith("-")) positionals.push(a);
  }

  try {
    let res;
    if (op === "status") {
      res = await getCloudflareStatus();
    } else if (op === "deploy") {
      res = await deployWorker({
        configPath: getOpt("--config", positionals[0] || null),
        dir: getOpt("--dir", null),
        accountId: getOpt("--account-id", null),
        dryRun,
      });
    } else if (op === "sync-creds") {
      res = await syncCredsToEdge({
        dryRun,
        ...(getOpt("--host", null) ? { host: getOpt("--host", null) } : {}),
      });
    } else if (op === "pages") {
      const dir = positionals[0] || getOpt("--dir", null);
      const projectName = getOpt("--project", null);
      if (!dir || !projectName) {
        process.stderr.write("Usage: holywisp cf pages <dir> --project NAME [--domain HOST] [--account ID] [--branch main] [--dry-run] [--json]\n");
        process.exit(1);
      }
      res = await deployPages({
        dir,
        projectName,
        customDomain: getOpt("--domain", null),
        accountId: getOpt("--account", null),
        branch: getOpt("--branch", "main"),
        dryRun: hasFlag("--dry-run"),
      });
    } else if (op === "cutover") {
      const hostname = positionals[0] || getOpt("--name", null);
      if (!hostname) {
        process.stderr.write("Usage: holywisp cf cutover <hostname> [--edge-ip IP] [--no-proxy] [--dry-run] [--json]\n");
        process.exit(1);
      }
      res = await cutoverTunnelToDirectEdge({
        hostname,
        edgeIp: getOpt("--edge-ip", DEFAULT_EDGE_IP),
        proxied: !hasFlag("--no-proxy"),
        dryRun,
      });
    } else if (op === "dns") {
      const subOp = positionals[0] || "list";
      if (subOp === "zones") {
        res = await listZones();
      } else if (subOp === "tunnels") {
        res = await listTunnelDnsRecords();
      } else if (subOp === "upsert") {
        const name = getOpt("--name", positionals[1] || null);
        const content = getOpt("--content", positionals[2] || null);
        if (!name || !content) {
          process.stderr.write("Usage: holywisp cf dns upsert --name HOST --content VALUE [--type A] [--no-proxy] [--json]\n");
          process.exit(1);
        }
        const zoneId = getOpt("--zone", null) || (await findZoneForHostname(name)).id;
        res = await upsertDnsRecord(zoneId, {
          type: getOpt("--type", "A"),
          name,
          content,
          proxied: !hasFlag("--no-proxy"),
          ttl: Number.parseInt(getOpt("--ttl", "1"), 10) || 1,
        });
      } else {
        const name = getOpt("--name", positionals[1] || null);
        const zoneId = getOpt("--zone", null) || (name ? (await findZoneForHostname(name)).id : null);
        res = zoneId ? await listDnsRecords(zoneId, { type: getOpt("--type", null), name }) : await listZones();
      }
    } else {
      process.stderr.write(`holywisp cf: unknown subcommand '${op}' (expected deploy, dns, cutover, sync-creds, or status)\n`);
      process.exit(1);
    }

    if (json || op !== "status") {
      process.stdout.write(`${JSON.stringify(res, null, 2)}\n`);
    } else {
      process.stdout.write(
        `Cloudflare (${res.authType}, source=${res.source}, zones=${res.zoneCount}, tunnelCnames=${res.tunnelRecords.length})\n`,
      );
      for (const z of res.zones) {
        process.stdout.write(`  zone: ${z.name} (${z.id}) [${z.status}]\n`);
      }
      for (const t of res.tunnelRecords) {
        process.stdout.write(`  tunnel: ${t.name} -> ${t.content}\n`);
      }
    }
    process.exit(res.ok ? 0 : 1);
  } catch (err) {
    process.stderr.write(`holywisp cf: ${err?.message || err}\n`);
    process.exit(1);
  }
}

if (sub === "list") {
  void runList();
} else if (sub === "stats") {
  void runStats();
} else if (sub === "graph") {
  void runGraph();
} else if (sub === "links" || sub === "urls") {
  void runLinks();
} else if (sub === "filter") {
  void runFilterCmd();
} else if (sub === "audit") {
  void runAudit();
} else if (sub === "anomalies") {
  void runAnomalies();
} else if (sub === "libs") {
  void runLibs();
} else if (sub === "test") {
  void runTest();
} else if (sub === "auth") {
  void runAuth();
} else if (sub === "whoami") {
  void runWhoami();
} else if (sub === "site") {
  void runSiteCmd();
} else if (sub === "domain") {
  void runDomainCmd();
} else if (sub === "deploy-static") {
  void runDeployStaticCmd();
} else if (sub === "rbac") {
  void runRbacCmd();
} else if (sub === "backup" || sub === "backups") {
  void runBackupCmd();
} else if (sub === "pm" || sub === "pkg") {
  void runPmCmd();
} else if (sub === "npm") {
  void runNpmCmd();
} else if (sub === "cf") {
  void runCfCmd();
} else if (sub === "update") {
  void runUpdate();
} else if (sub === "version") {
  runVersion();
} else if (sub === "completion") {
  runCompletion();
} else if (sub === "mcp") {
  runMcp();
} else if (!sub || sub === "help" || sub === "--help" || sub === "-h" || sub === "-help") {
  printUsage(process.stdout);
  process.exit(0);
} else {
  process.stderr.write(`holywisp: unknown subcommand '${sub}'\n\n`);
  printUsage(process.stderr);
  process.exit(1);
}
