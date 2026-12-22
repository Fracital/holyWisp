/**
 * Edge & backbone deployment, systemd service control, config inspection/validation/application,
 * service logs, pm2-style backbone listing, and wisp.baby stats dashboard.
 */
import crypto from "node:crypto";
import dns from "node:dns/promises";
import fs from "node:fs";
import net from "node:net";
import os from "node:os";
import path from "node:path";
import tls from "node:tls";
import { recordEdgeAudit } from "./audit.mjs";
import { deployWorker } from "./cloudflare.mjs";
import { formatFailureReport, parseDiagnostics, tailLines } from "./diagnostics.mjs";
import { runCommand } from "./exec.mjs";
import {
  createTheme,
  getTermWidth,
  renderBar,
  renderBox,
  renderHorizontalBarChart,
  renderResponsiveTable,
  renderSparkline,
  shouldUseColor,
  truncateVisible,
} from "./tui.mjs";
import {
  isRbacClientMode,
  rbacLogs,
  rbacReload,
  rbacSiteDelete,
  rbacSiteList,
  rbacSiteRead,
  rbacSiteRestart,
  rbacSiteToggle,
  rbacSiteUpsert,
  rbacStats,
} from "./rbac.mjs";
import {
  AMPH_HOST,
  CORE_EDGE_UNITS,
  deleteCustomService,
  EDGE_HOST,
  getMergedProjects,
  HOLYWISP_RELEASE_BIN,
  HOLYWISP_REPO,
  HOSTED_SERVICES,
  INFRA_REPO,
  PROJECTS,
  resolveProject,
  saveCustomService,
} from "./registry.mjs";

const SSH_OPTS = ["-o", "BatchMode=yes", "-o", "ConnectTimeout=5"];
const RSYNC_OPTS = ["-a", "--delete", "--inplace", "--no-compress"];
const EDGE_HOLYWISP_BIN = "/opt/abulxt-wisp/holywisp";
const EDGE_NGINX_CONF = "/etc/holywisp/holywisp.conf";
const EDGE_MAIN_CONF = "/etc/abulxt/holywisp.conf";
function buildLoadEnvSh(dir = "/etc/holywisp", { failOnExportError = false } = {}) {
  const dirExpr = dir === '"$STAGE"' ? '"$STAGE"' : shQuote(dir);
  const exportStmt = failOnExportError ? 'export "$k=$v" || exit 1' : 'export "$k=$v"';
  return `for f in ${dirExpr}/*.env; do [ -f "$f" ] || continue; while IFS= read -r line || [ -n "$line" ]; do case "$line" in ''|'#'*) continue;; *=*) k=\${line%%=*}; k=\${k#export }; v=\${line#*=}; v=\${v%$'\\r'}; ${exportStmt};; esac; done < "$f"; done`;
}

const LOAD_ENV_SH = buildLoadEnvSh("/etc/holywisp");

const SAFE_SITE_RE = /^[a-zA-Z0-9._-]+$/;
const SAFE_UNIT_RE = /^[a-zA-Z0-9@._-]+\.service$/;
const SAFE_CONF_REL_RE = /^[a-zA-Z0-9._/-]+$/;
const ALLOWED_EDGE_EXT_RE = /\.(conf|toml|env)$/;
const SECRET_ENV_KEY_RE =
  /(?:TOKEN|SECRET|PASSWORD|PASSWD|JWT|APIKEY|CREDENTIAL|PRIVATE_KEY|ACCESS_KEY|SIGNING_KEY|AUTH_KEY|ENCRYPTION_KEY|MASTER_KEY|SESSION_KEY|GATE_KEY|SHARED_KEY|WEBHOOK_URL|DATABASE_URL|REDIS_URL|CONNECTION_STRING|PGPASSWORD|MYSQL_PWD)|(?:^|_)(?:KEY|KEYS|PASS|PWD|AUTH|DSN|COOKIE|BEARER)(?:$|_)/i;
const ENV_LINE_RE = /^(\s*(?:export\s+)?)([A-Za-z_][A-Za-z0-9_]*)(\s*=\s*)(.*)$/;

function sshRun(host, remoteCmd, timeoutMs = 15_000, extra = {}) {
  return runCommand("ssh", [...SSH_OPTS, host, remoteCmd], { timeoutMs, ...extra });
}

function shQuote(s) {
  return `'${String(s).replace(/'/g, `'\\''`)}'`;
}

export function validateEdgeRelPath(rel) {
  const raw = String(rel || "").trim();
  if (!raw || raw.startsWith("/") || raw.startsWith("\\") || raw.includes("..") || !SAFE_CONF_REL_RE.test(raw)) {
    throw new Error(`Invalid relative config path under /etc/holywisp/: '${rel}'`);
  }
  if (!ALLOWED_EDGE_EXT_RE.test(raw)) {
    throw new Error(`Config path must end with .conf, .toml, or .env: '${rel}'`);
  }
  return raw;
}

export function isSecretEnvKey(key) {
  return SECRET_ENV_KEY_RE.test(String(key || "").trim());
}

export function redactEnvContent(content) {
  const src = String(content ?? "");
  const eol = src.includes("\r\n") ? "\r\n" : "\n";
  const lines = src.split(/\r?\n/);
  const redactedKeys = [];
  const outLines = lines.map((line) => {
    const trimmed = line.trim();
    if (!trimmed || trimmed.startsWith("#")) return line;
    const m = ENV_LINE_RE.exec(line);
    if (!m) return line;
    const [, prefix, key, eq, rawVal] = m;
    if (isSecretEnvKey(key) && rawVal.trim().length > 0) {
      redactedKeys.push(key);
      return `${prefix}${key}${eq}[REDACTED]`;
    }
    return line;
  });
  const count = redactedKeys.length;
  const redactionSummary =
    count === 0 ? "0 secret values redacted" : `${count} secret ${count === 1 ? "value" : "values"} redacted`;
  return {
    content: outLines.join(eol),
    redacted: count > 0,
    redactedCount: count,
    redactedKeys,
    redactionSummary,
  };
}

export function validateEnvContent(content) {
  if (typeof content !== "string" || !content.length) {
    return { ok: false, error: "Env file content must be a non-empty string." };
  }
  const lines = content.split(/\r?\n/);
  for (let i = 0; i < lines.length; i++) {
    const line = lines[i];
    const trimmed = line.trim();
    if (!trimmed || trimmed.startsWith("#")) continue;
    const eqIdx = line.indexOf("=");
    if (eqIdx === -1) {
      return { ok: false, error: `Invalid .env line ${i + 1}: expected KEY=VALUE (missing '=').` };
    }
    const rawKey = line.slice(0, eqIdx).trim().replace(/^export\s+/, "");
    if (!/^[A-Za-z_][A-Za-z0-9_]*$/.test(rawKey)) {
      return { ok: false, error: `Invalid .env key on line ${i + 1}: '${rawKey}'.` };
    }
  }
  return { ok: true };
}

export function applyConfigEdits(currentContent, edits, { isEnv = false, filePath = "" } = {}) {
  let nextContent = String(currentContent ?? "");
  for (let i = 0; i < edits.length; i++) {
    const { target, replacement } = edits[i] || {};
    if (typeof target !== "string" || !target.length || typeof replacement !== "string") {
      throw new Error(`Invalid edit at index ${i}: target and replacement strings are required.`);
    }
    if (isEnv && !target.includes("\n") && !target.includes("\r")) {
      const targetMatch = ENV_LINE_RE.exec(target);
      if (targetMatch) {
        const [, , targetKey, , targetVal] = targetMatch;
        const eol = nextContent.includes("\r\n") ? "\r\n" : "\n";
        const lines = nextContent.split(/\r?\n/);
        let matched = false;
        const isRedactedTarget = targetVal.trim() === "[REDACTED]";
        const updatedLines = lines.map((line) => {
          if (isRedactedTarget) {
            const lm = ENV_LINE_RE.exec(line);
            if (lm && lm[2] === targetKey) {
              matched = true;
              return replacement;
            }
            return line;
          }
          if (line === target) {
            matched = true;
            return replacement;
          }
          return line;
        });
        if (!matched) {
          const safeTarget = redactEnvContent(target).content.slice(0, 80);
          return {
            ok: false,
            stage: "config-edit",
            category: "config",
            file: filePath,
            summary: `Target text not found in ${filePath} for edit[${i}]: ${safeTarget}`,
          };
        }
        nextContent = updatedLines.join(eol);
        continue;
      }
    }
    if (!nextContent.includes(target)) {
      const safeTarget = isEnv ? redactEnvContent(target).content.slice(0, 80) : target.slice(0, 80);
      return {
        ok: false,
        stage: "config-edit",
        category: "config",
        file: filePath,
        summary: `Target text not found in ${filePath} for edit[${i}]: ${safeTarget}`,
      };
    }
    nextContent = nextContent.replaceAll(target, replacement);
  }
  return { ok: true, content: nextContent };
}

export function resolveUnitName(service) {
  if (!service) return "abulxt-edge-wisp.service";
  const key = String(service).trim();
  const hosted = HOSTED_SERVICES[key.toLowerCase()];
  if (hosted?.unit) return hosted.unit;
  const proj = resolveProject(key);
  if (proj?.unit) return proj.unit;
  if (SAFE_UNIT_RE.test(key)) return key;
  throw new Error(`Unknown service or unsafe unit name: '${service}'`);
}

function resolveServiceLogTarget(service) {
  if (!service) {
    return { service: "holywisp", unit: "abulxt-edge-wisp.service", host: EDGE_HOST, grep: null };
  }
  const key = String(service).trim();
  const hosted = HOSTED_SERVICES[key.toLowerCase()];
  if (hosted) {
    return {
      service: key,
      unit: hosted.unit,
      host: hosted.host || EDGE_HOST,
      grep: hosted.grep || null,
    };
  }
  const proj = resolveProject(key);
  if (proj) {
    return {
      service: proj.name,
      unit: proj.unit || "abulxt-edge-wisp.service",
      host: EDGE_HOST,
      grep: proj.logGrep || null,
    };
  }
  if (SAFE_UNIT_RE.test(key)) {
    return { service: key, unit: key, host: EDGE_HOST, grep: null };
  }
  throw new Error(`Unknown service '${service}'. Call hw_services_list to see valid service names.`);
}

export async function probeUrls(urls = [], { retries = 6, retryDelayMs = 500, acceptStatuses = null } = {}) {
  const acceptedSet = Array.isArray(acceptStatuses) && acceptStatuses.length > 0 ? new Set(acceptStatuses.map(Number)) : null;
  const results = [];
  for (const url of urls) {
    const t0 = Date.now();
    let last = null;
    for (let attempt = 1; attempt <= Math.max(1, retries); attempt++) {
      try {
        const resp = await fetch(url, {
          redirect: "manual",
          signal: AbortSignal.timeout(6000),
        });
        const ok = acceptedSet ? acceptedSet.has(resp.status) : resp.status >= 200 && resp.status < 400;
        last = { url, ok, status: resp.status, latencyMs: Date.now() - t0, attempts: attempt };
        if (ok || resp.status < 500) break;
      } catch (err) {
        const cause = err?.cause?.code || err?.cause?.message;
        const msg = err?.message || String(err);
        last = {
          url,
          ok: false,
          status: 0,
          error: cause ? `${msg} (${cause})` : msg,
          latencyMs: Date.now() - t0,
          attempts: attempt,
        };
      }
      if (attempt < retries) {
        await new Promise((r) => setTimeout(r, retryDelayMs));
      }
    }
    results.push(last);
  }
  return results;
}

export function probeWsUpgrade(urlStr, protocols = ["wisp-v2"], timeoutMs = 6000) {
  return new Promise((resolve) => {
    const t0 = Date.now();
    let parsed;
    try {
      parsed = new URL(urlStr);
    } catch (err) {
      resolve({ url: urlStr, ok: false, status: 0, error: err.message, latencyMs: 0 });
      return;
    }
    const isTls = parsed.protocol === "wss:" || parsed.protocol === "https:";
    const port = Number(parsed.port) || (isTls ? 443 : 80);
    const key = crypto.randomBytes(16).toString("base64");
    const protoLine = Array.isArray(protocols) && protocols.length > 0
      ? `Sec-WebSocket-Protocol: ${protocols.join(", ")}\r\n`
      : "";
    const reqHead =
      `GET ${parsed.pathname}${parsed.search} HTTP/1.1\r\n` +
      `Host: ${parsed.host}\r\n` +
      "Upgrade: websocket\r\n" +
      "Connection: Upgrade\r\n" +
      `Sec-WebSocket-Key: ${key}\r\n` +
      "Sec-WebSocket-Version: 13\r\n" +
      protoLine +
      "\r\n";

    let done = false;
    let buf = Buffer.alloc(0);
    const sock = isTls
      ? tls.connect(port, parsed.hostname, { servername: parsed.hostname, ALPNProtocols: ["http/1.1"] })
      : net.connect(port, parsed.hostname);

    const finish = (res) => {
      if (done) return;
      done = true;
      clearTimeout(timer);
      try {
        sock.destroy();
      } catch {}
      resolve({ url: urlStr, ...res, latencyMs: Date.now() - t0 });
    };

    const timer = setTimeout(() => {
      finish({ ok: false, status: 0, error: `WebSocket handshake timed out after ${timeoutMs}ms` });
    }, timeoutMs);
    timer.unref();

    const connectEvt = isTls ? "secureConnect" : "connect";
    sock.on(connectEvt, () => sock.write(reqHead));
    sock.on("data", (chunk) => {
      buf = Buffer.concat([buf, chunk]);
      const idx = buf.indexOf("\r\n\r\n");
      if (idx === -1) return;
      const head = buf.subarray(0, idx).toString("utf8");
      const firstLine = head.split("\r\n")[0] || "";
      const m = /^HTTP\/\d+\.\d+\s+(\d+)/.exec(firstLine);
      const status = m ? Number(m[1]) : 0;
      const protoMatch = /^Sec-WebSocket-Protocol:\s*(.+)$/im.exec(head);
      finish({
        ok: status === 101,
        status,
        protocol: protoMatch ? protoMatch[1].trim() : null,
        error: status === 101 ? undefined : `Unexpected status '${firstLine}'`,
      });
    });
    sock.on("error", (err) => finish({ ok: false, status: 0, error: err.message }));
    sock.on("close", () => finish({ ok: false, status: 0, error: "Connection closed before 101 headers" }));
  });
}

async function fetchProfileJson(url, timeoutMs) {
  const t0 = Date.now();
  try {
    const resp = await fetch(url, { redirect: "manual", signal: AbortSignal.timeout(timeoutMs) });
    if (!resp.ok) {
      return { url, ok: false, status: resp.status, error: `HTTP ${resp.status}`, latencyMs: Date.now() - t0 };
    }
    const text = await resp.text();
    const data = JSON.parse(text);
    return { url, ok: true, status: resp.status, bytes: text.length, data, latencyMs: Date.now() - t0 };
  } catch (err) {
    return { url, ok: false, status: 0, error: err?.message || String(err), latencyMs: Date.now() - t0 };
  }
}

async function fetchProfileAsset(url, timeoutMs) {
  const t0 = Date.now();
  try {
    const resp = await fetch(url, { method: "HEAD", redirect: "manual", signal: AbortSignal.timeout(timeoutMs) });
    if (!resp.ok) {
      return { url, ok: false, status: resp.status, error: `HTTP ${resp.status}`, latencyMs: Date.now() - t0 };
    }
    const lenHdr = resp.headers.get("content-length");
    const bytes = lenHdr !== null ? Number(lenHdr) : null;
    if (bytes !== null && (!Number.isFinite(bytes) || bytes <= 0)) {
      return { url, ok: false, status: resp.status, bytes, error: "Empty asset (Content-Length <= 0)", latencyMs: Date.now() - t0 };
    }
    return { url, ok: true, status: resp.status, bytes, latencyMs: Date.now() - t0 };
  } catch (err) {
    return { url, ok: false, status: 0, error: err?.message || String(err), latencyMs: Date.now() - t0 };
  }
}

async function checkDocIsolationHeaders(url, timeoutMs) {
  const t0 = Date.now();
  try {
    const resp = await fetch(url, { redirect: "manual", signal: AbortSignal.timeout(timeoutMs) });
    await resp.arrayBuffer();
    const coop = (resp.headers.get("cross-origin-opener-policy") || "").toLowerCase();
    const coep = (resp.headers.get("cross-origin-embedder-policy") || "").toLowerCase();
    const problems = [];
    if (!resp.ok) problems.push(`HTTP ${resp.status}`);
    if (coop !== "same-origin") problems.push(`COOP='${coop || "missing"}' (expected same-origin)`);
    if (coep !== "credentialless") problems.push(`COEP='${coep || "missing"}' (expected credentialless)`);
    return {
      url,
      ok: problems.length === 0,
      status: resp.status,
      coop,
      coep,
      error: problems.length ? problems.join("; ") : undefined,
      latencyMs: Date.now() - t0,
    };
  } catch (err) {
    return { url, ok: false, status: 0, error: err?.message || String(err), latencyMs: Date.now() - t0 };
  }
}

export async function verifyDeployProfile(profile, { baseUrl = "https://vibeos.fracit.al", timeoutMs = 6000 } = {}) {
  if (!profile) return { ok: true, profile: null, checks: [] };
  const origin = String(baseUrl).replace(/\/+$/, "");
  const wsOrigin = origin.replace(/^http/i, "ws");
  const checks = [];

  if (profile === "vibeos") {
    checks.push(await checkDocIsolationHeaders(`${origin}/`, timeoutMs));
    checks.push(await fetchProfileJson(`${origin}/vibebox/manifest.json`, timeoutMs));
    checks.push(await fetchProfileAsset(`${origin}/vibedos-wasm/vibe-core.wasm`, timeoutMs));
    const sess = await fetchProfileJson(`${origin}/native/session.json`, timeoutMs);
    checks.push(sess);
    if (sess.ok && typeof sess.data?.base === "string" && sess.data.base.startsWith("/")) {
      const catPath = `${sess.data.base.replace(/\/+$/, "")}/apps-catalog.json`;
      checks.push(await fetchProfileJson(`${origin}${catPath}`, timeoutMs));
    }
    checks.push(await probeWsUpgrade(`${wsOrigin}/wisp/`, ["wisp-v2"], timeoutMs));
  } else if (profile === "vibeos-wasm") {
    checks.push(await checkDocIsolationHeaders(`${origin}/`, timeoutMs));
    checks.push(await fetchProfileAsset(`${origin}/vibedos-wasm/vibe-core.wasm`, timeoutMs));
  } else if (profile === "vibeos-cli") {
    checks.push(await fetchProfileJson(`${origin}/vibebox/manifest.json`, timeoutMs));
  } else if (profile === "vibeos-native") {
    const sess = await fetchProfileJson(`${origin}/native/session.json`, timeoutMs);
    checks.push(sess);
    if (sess.ok && typeof sess.data?.base === "string" && sess.data.base.startsWith("/")) {
      const catPath = `${sess.data.base.replace(/\/+$/, "")}/apps-catalog.json`;
      checks.push(await fetchProfileJson(`${origin}${catPath}`, timeoutMs));
    }
  } else if (profile === "vibeos-snapshots") {
    checks.push(await fetchProfileJson(`${origin}/vibedos-states/manifest.json`, timeoutMs));
  }

  return {
    ok: checks.every((c) => c.ok),
    profile,
    checks,
  };
}

function formatBytes(bytes) {
  const n = Number(bytes || 0);
  if (!Number.isFinite(n) || n <= 0) return "0 B";
  const units = ["B", "KB", "MB", "GB", "TB"];
  let idx = 0;
  let val = n;
  while (val >= 1024 && idx < units.length - 1) {
    val /= 1024;
    idx++;
  }
  return `${val >= 100 || idx === 0 ? val.toFixed(0) : val.toFixed(2)} ${units[idx]}`;
}

function formatBps(bps) {
  const n = Number(bps || 0);
  if (!Number.isFinite(n) || n <= 0) return "0 bps";
  const units = ["bps", "Kbps", "Mbps", "Gbps"];
  let idx = 0;
  let val = n;
  while (val >= 1000 && idx < units.length - 1) {
    val /= 1000;
    idx++;
  }
  return `${val >= 100 ? val.toFixed(0) : val.toFixed(2)} ${units[idx]}`;
}

function padCell(str, width, align = "left") {
  const s = String(str ?? "");
  if (s.length >= width) return s.slice(0, width);
  const pad = " ".repeat(width - s.length);
  return align === "right" ? `${pad}${s}` : `${s}${pad}`;
}

function fmtMemMb(mb) {
  const val = Number(mb);
  if (!Number.isFinite(val)) return "-";
  return val >= 1024 ? `${(val / 1024).toFixed(2)} GB` : `${val.toFixed(1)} MB`;
}

function fmtMbps(mbps) {
  const val = Number(mbps);
  if (!Number.isFinite(val) || val < 0) return "-";
  if (val === 0) return "0.00";
  if (val >= 1000) return `${(val / 1000).toFixed(2)}G`;
  if (val >= 100) return `${val.toFixed(0)}M`;
  return `${val.toFixed(2)}M`;
}

function fmtDiskRate(mbs) {
  const val = Number(mbs);
  if (!Number.isFinite(val) || val < 0) return "-";
  if (val === 0) return "0.0";
  if (val < 0.01) return "<0.01";
  if (val >= 100) return `${val.toFixed(0)}`;
  return val.toFixed(2);
}

function fmtRtt(ms) {
  const val = Number(ms);
  if (!Number.isFinite(val) || val <= 0) return "-";
  if (val < 1) return `${val.toFixed(2)}ms`;
  if (val < 10) return `${val.toFixed(1)}ms`;
  return `${val.toFixed(0)}ms`;
}

function fmtIoDelay(ms) {
  const val = Number(ms);
  if (!Number.isFinite(val) || val < 0) return "-";
  if (val === 0) return "0ms";
  return val < 10 ? `${val.toFixed(1)}ms` : `${Math.round(val)}ms`;
}

function bottleneckTone(label) {
  const s = String(label || "ok").toLowerCase();
  if (s === "ok" || s === "healthy") return "green";
  if (s === "down" || s === "stopped" || s === "disk-full" || s === "mem-high" || s === "io-psi") return "red";
  if (s === "io-wait" || s === "cpu-hot" || s === "cpu-sat" || s === "fd-high" || s === "high-rtt") return "yellow";
  return "gray";
}

const CT_SERVICES_MAP = {
  "201": "holywisp, vault, kewl, krunk, wisp.baby",
  "213": "abulxt, abstract, holt, mailcow",
  "219": "terp.db (pg, maria, redis)",
  "223": "splash v3",
  "224": "achroma, sweep",
  "208": "github runners (ci)",
  "218": "devbox",
  "222": "snootbox",
};

export function computeBackupAge(backupStatus, nowMs = Date.now(), isoOverride = null) {
  const isoStr = isoOverride || backupStatus?.finishedAt || backupStatus?.startedAt || null;
  if (!isoStr) {
    return {
      finishedAt: null,
      finishedUtc: null,
      ageSeconds: null,
      ageShort: "-",
      ageDetailed: "unknown",
      freshness: "unknown",
      tone: "gray",
      badgeTone: "gray",
    };
  }
  const ts = Date.parse(isoStr);
  if (!Number.isFinite(ts)) {
    return {
      finishedAt: null,
      finishedUtc: null,
      ageSeconds: null,
      ageShort: "-",
      ageDetailed: "unknown",
      freshness: "unknown",
      tone: "gray",
      badgeTone: "gray",
    };
  }
  const ageSeconds = Math.max(0, Math.floor((nowMs - ts) / 1000));
  const days = Math.floor(ageSeconds / 86400);
  const hrs = Math.floor((ageSeconds % 86400) / 3600);
  const mins = Math.floor((ageSeconds % 3600) / 60);

  let ageShort;
  let ageDetailed;
  if (ageSeconds < 60) {
    ageShort = `${ageSeconds}s`;
    ageDetailed = `${ageSeconds}s ago`;
  } else if (ageSeconds < 3600) {
    ageShort = `${mins}m`;
    ageDetailed = `${mins}m ago`;
  } else if (ageSeconds < 86400) {
    ageShort = `${hrs}h${mins > 0 ? `${mins}m` : ""}`;
    ageDetailed = `${hrs}h${mins > 0 ? ` ${mins}m` : ""} ago`;
  } else {
    ageShort = `${days}d${hrs > 0 ? `${hrs}h` : ""}`;
    ageDetailed = `${days}d${hrs > 0 ? ` ${hrs}h` : ""} ago`;
  }

  const finishedUtc = `${new Date(ts).toISOString().slice(0, 16).replace("T", " ")} UTC`;
  const rawStatus = String(backupStatus?.status || "").toLowerCase();

  let freshness;
  let tone;
  let badgeTone;
  if (rawStatus === "error" || rawStatus === "failed" || ageSeconds > 48 * 3600) {
    freshness = "stale";
    tone = "red";
    badgeTone = "error";
  } else if (rawStatus === "warning" || ageSeconds > 26 * 3600) {
    freshness = "aging";
    tone = "yellow";
    badgeTone = "warn";
  } else {
    freshness = "fresh";
    tone = "green";
    badgeTone = "ok";
  }

  return {
    finishedAt: isoStr,
    finishedUtc,
    ageSeconds,
    ageShort,
    ageDetailed,
    freshness,
    tone,
    badgeTone,
  };
}

function fmtAgeShort(isoStr, nowMs = Date.now()) {
  if (!isoStr) return "-";
  const info = computeBackupAge(null, nowMs, isoStr);
  return info.ageSeconds == null ? "-" : info.ageDetailed;
}

function enrichBackupStatus(backupStatus, nowMs = Date.now()) {
  if (!backupStatus || typeof backupStatus !== "object") return null;
  const age = computeBackupAge(backupStatus, nowMs);
  return {
    ...backupStatus,
    ageSeconds: age.ageSeconds,
    ageFormatted: age.ageDetailed,
    ageShort: age.ageShort,
    finishedUtc: age.finishedUtc,
    freshness: age.freshness,
  };
}

export function formatBackupSummaryLine(backupStatus, theme, { width = 100, compact = false, nowMs = Date.now() } = {}) {
  const label = compact ? theme.cyan("BAK") : "Backup:";
  if (!backupStatus || typeof backupStatus !== "object") {
    return `${label} ${theme.gray("awaiting /var/lib/holywisp/backup-status.json")}`;
  }
  const age = computeBackupAge(backupStatus, nowMs);
  const rawStatus = String(backupStatus.status || "").toLowerCase();
  const badgeText =
    rawStatus === "error" || rawStatus === "failed"
      ? "ERR"
      : age.freshness === "stale"
        ? "STALE"
        : age.freshness === "aging"
          ? "AGING"
          : age.freshness === "fresh"
            ? "OK"
            : String(backupStatus.status || "UNKNOWN").toUpperCase();
  const ageColor = theme[age.tone] || theme.gray;
  const parts = [`${label} ${theme.badge(badgeText, age.badgeTone)} ${ageColor(age.ageDetailed)}`];
  if (age.finishedUtc && (width >= 76 || !compact)) {
    parts.push(theme.gray(`(${age.finishedUtc})`));
  }
  const snapId = backupStatus.snapshotId ? String(backupStatus.snapshotId).slice(0, 8) : null;
  if (snapId) {
    const countPart = width >= 96 && backupStatus.snapshotCount != null ? ` (${backupStatus.snapshotCount} snaps)` : "";
    parts.push(theme.gray(`snap ${snapId}${countPart}`));
  }
  const db = backupStatus.terpdb;
  if (db && typeof db === "object" && width >= 96) {
    const dbSt = String(db.status || "?").toLowerCase();
    const dbSize = db.bytes ? ` ${fmtBytesCompact(db.bytes)}` : "";
    const dbColor = dbSt === "ok" ? theme.green : dbSt === "warning" ? theme.yellow : theme.red;
    parts.push(dbColor(`db ${dbSt}${dbSize}`));
  }
  return parts.join("  ");
}

function fmtBytesCompact(bytes) {
  const n = Number(bytes || 0);
  if (!Number.isFinite(n) || n <= 0) return "-";
  const units = ["B", "K", "M", "G", "T"];
  let idx = 0;
  let val = n;
  while (val >= 1024 && idx < units.length - 1) {
    val /= 1024;
    idx++;
  }
  return `${val >= 100 || idx === 0 ? val.toFixed(0) : val.toFixed(1)}${units[idx]}`;
}

function matchServiceStorageBytes(name, storageGroups) {
  if (!storageGroups || !name) return null;
  const low = String(name).toLowerCase();
  if (low.includes("abulxt-edge") || low.includes("holywisp")) return storageGroups.holywisp ?? null;
  if (low.includes("kewl")) return storageGroups.kewl ?? null;
  if (low.includes("kn-") || low.includes("krunk")) return storageGroups.krunknative ?? null;
  if (low.includes("vibeos")) return storageGroups.vibeos ?? null;
  if (low.includes("systemya")) return storageGroups.systemya ?? null;
  if (low.includes("snooty")) return storageGroups.snootyrecords ?? null;
  if (low.includes("wispbaby")) return storageGroups.wispbaby ?? null;
  if (low.includes("blockshooter")) return storageGroups.blockshooter ?? null;
  return null;
}

export function renderDivideContainersTable(ctMetrics, backupStatus = null, serviceStorage = null, opts = {}) {
  const width = getTermWidth(opts.width ?? null);
  const theme = createTheme(shouldUseColor({ color: opts.color ?? null }));
  const sections = [];

  if (ctMetrics && Array.isArray(ctMetrics.containerList) && ctMetrics.containerList.length > 0) {
    const nowMs = opts.nowMs ?? Date.now();
    const bContainers = backupStatus?.containers || {};
    const globalAge = computeBackupAge(backupStatus, nowMs);
    const bGlobalSnap = backupStatus?.snapshotId ? String(backupStatus.snapshotId).slice(0, 8) : null;
    const h = ctMetrics.host || {};
    const hostTitle = `Divide Containers  [${ctMetrics.node || "divide"}]`;
    const hostSub = h.memTotalMB
      ? `CPU ${Number(h.cpuPct ?? 0).toFixed(1)}%  Mem ${(Number(h.memUsedMB || 0) / 1024).toFixed(1)}/${(Number(h.memTotalMB || 0) / 1024).toFixed(1)}G  Root ${Number(h.rootUsedGB ?? 0).toFixed(0)}/${Number(h.rootTotalGB ?? 0).toFixed(0)}G`
      : "";

    const ctRows = ctMetrics.containerList.map((ct) => {
      const id = String(ct.vmid);
      const bInfo = bContainers[id] || null;
      const memPct = ct.memMaxMB > 0 ? (Number(ct.memUsedMB || 0) / Number(ct.memMaxMB)) * 100 : 0;
      const diskPct = ct.diskMaxGB > 0 ? (Number(ct.diskUsedGB || 0) / Number(ct.diskMaxGB)) * 100 : 0;
      const psiIo = Number(ct.psi?.ioSome ?? 0);
      const psiCpu = Number(ct.psi?.cpuSome ?? 0);
      const ctAge = bInfo
        ? computeBackupAge(
            {
              status: bInfo.status || backupStatus?.status,
              finishedAt: bInfo.finishedAt || backupStatus?.finishedAt,
              startedAt: bInfo.startedAt || backupStatus?.startedAt,
            },
            nowMs,
          )
        : null;
      const bLabel = bInfo
        ? `${bInfo.status || "?"} ${ctAge.ageShort}${bInfo.stagedBytes && width >= 92 ? ` (${fmtBytesCompact(bInfo.stagedBytes)})` : ""}`
        : backupStatus
          ? "-"
          : "pending";
      return {
        vmid: id,
        name: ct.name || id,
        services: CT_SERVICES_MAP[id] || (Array.isArray(ct.tags) ? ct.tags.slice(0, 3).join(", ") : "-"),
        status: ct.status || "unknown",
        cpuPct: Number(ct.cpuPct ?? 0),
        cpuStr: `${Number(ct.cpuPct ?? 0).toFixed(1)}%`,
        memPct,
        memStr: `${(Number(ct.memUsedMB || 0) / 1024).toFixed(1)}/${(Number(ct.memMaxMB || 0) / 1024).toFixed(0)}G`,
        diskPct,
        diskStr: `${Number(ct.diskUsedGB || 0).toFixed(1)}/${Number(ct.diskMaxGB || 0).toFixed(0)}G`,
        psiIo,
        psiCpu,
        psiStr: `${psiIo.toFixed(1)}/${psiCpu.toFixed(1)}`,
        backupStatus: bInfo?.status || null,
        backupTone: ctAge?.tone || "gray",
        backupStr: bLabel,
        uptime: ct.uptimeSec != null ? formatDurationSeconds(ct.uptimeSec) : "-",
      };
    });

    const columns = [
      { key: "vmid", title: "ct", align: "right", priority: 1 },
      {
        key: "name",
        title: "name",
        align: "left",
        priority: 1,
        format: (v, r, t) => (r.status === "running" ? t.cyan(v) : t.gray(v)),
      },
      { key: "services", title: "services", align: "left", priority: 3, maxWidth: 26 },
      {
        key: "status",
        title: "state",
        align: "left",
        priority: 2,
        format: (v, _r, t) => (v === "running" ? t.green(v) : t.red(v)),
      },
      {
        key: "cpuStr",
        title: "cpu",
        align: "right",
        priority: 1,
        format: (v, r, t) => t.pctColor(r.cpuPct, 60, 85)(v),
      },
      {
        key: "memStr",
        title: "mem",
        align: "right",
        priority: 1,
        format: (v, r, t) => t.pctColor(r.memPct, 75, 90)(v),
      },
      {
        key: "diskStr",
        title: "disk",
        align: "right",
        priority: 1,
        format: (v, r, t) => t.pctColor(r.diskPct, 75, 90)(v),
      },
      {
        key: "psiStr",
        title: "psi io/c",
        align: "right",
        priority: 2,
        format: (v, r, t) => (r.psiIo >= 5 || r.psiCpu >= 15 ? t.red(v) : r.psiIo >= 1 ? t.yellow(v) : t.gray(v)),
      },
      {
        key: "backupStr",
        title: "backup",
        align: "left",
        priority: 2,
        format: (v, r, t) => (t[r.backupTone] ? t[r.backupTone](v) : t.gray(v)),
      },
      { key: "uptime", title: "uptime", align: "left", priority: 3 },
    ];

    const footerLines = [];
    if (backupStatus) {
      const rawStatus = String(backupStatus.status || "").toLowerCase();
      const bBadgeText =
        rawStatus === "error" || rawStatus === "failed"
          ? "ERR"
          : globalAge.freshness === "stale"
            ? "STALE"
            : globalAge.freshness === "aging"
              ? "AGING"
              : globalAge.freshness === "fresh"
                ? "OK"
                : String(backupStatus.status || "UNKNOWN").toUpperCase();
      const ageColor = theme[globalAge.tone] || theme.gray;
      const tsStr = globalAge.finishedUtc ? ` ${theme.gray(`(${globalAge.finishedUtc})`)}` : "";
      const snapStr = bGlobalSnap ? ` snap=${bGlobalSnap}` : "";
      const countStr = backupStatus.snapshotCount != null ? ` (${backupStatus.snapshotCount} snaps)` : "";
      const db = backupStatus.terpdb;
      const dbStr =
        db && typeof db === "object"
          ? ` db=${db.status || "?"}${db.bytes ? ` ${fmtBytesCompact(db.bytes)}` : ""}`
          : "";
      footerLines.push(
        `Backup: ${theme.badge(bBadgeText, globalAge.badgeTone)} ${ageColor(globalAge.ageDetailed)}${tsStr}${snapStr}${countStr}${dbStr} ${theme.gray(backupStatus.nextRunHint || "")}`.trimEnd(),
      );
    } else {
      footerLines.push(`Backup: ${theme.gray("awaiting /var/lib/holywisp/backup-status.json from divide-backup.timer")}`);
    }
    const ctTable = renderResponsiveTable({ columns, rows: ctRows, width, theme });
    sections.push(`${theme.bold(theme.cyan(hostTitle))}${hostSub ? `  ${theme.gray(hostSub)}` : ""}\n${ctTable}\n${footerLines.join("\n")}`);
  }

  if (serviceStorage && serviceStorage.groups && Number(serviceStorage.totalBytes || 0) > 0) {
    const entries = Object.entries(serviceStorage.groups)
      .filter(([, b]) => Number(b) > 0)
      .sort((a, b) => Number(b[1]) - Number(a[1]));
    const items = entries.map(([name, bytes], idx) => ({
      label: name,
      value: Number(bytes),
      valueLabel: formatBytes(bytes),
      colorFn: theme.seriesPalette[idx % theme.seriesPalette.length],
    }));
    sections.push(
      renderBox({
        title: "Edge Service Storage",
        subtitle: `total ${formatBytes(serviceStorage.totalBytes)}`,
        lines: renderHorizontalBarChart({ items, width: width - 4, theme }),
        width,
        theme,
        tone: "blue",
      }),
    );
  }

  return sections.join("\n");
}

function formatEdgeHostBanner(edgeHost, serverUptime, clientPingMs, width, theme, backupStatus = null, nowMs = Date.now()) {
  const lines = [];
  const upStr = serverUptime?.edge?.formatted || "n/a";
  const bneck = edgeHost?.bottleneck || (edgeHost ? "HEALTHY" : "UNKNOWN");
  const bTone = bottleneckTone(bneck);
  const title = `holyWisp Backbone  [${EDGE_HOST}]`;
  const subtitle = `uptime ${upStr}  ${bneck}`;
  const barW = width >= 110 ? 16 : width >= 82 ? 12 : 8;

  if (edgeHost) {
    const cpuPct = Number(edgeHost.cpuPct ?? 0);
    const iowait = Number(edgeHost.iowaitPct ?? 0);
    const loadStr = Array.isArray(edgeHost.loadAvg) ? edgeHost.loadAvg.map((v) => Number(v).toFixed(2)).join("/") : "n/a";
    const cpuLine =
      `${theme.cyan("CPU")} ${renderBar(cpuPct, barW, theme)} ${theme.pctColor(cpuPct)(`${cpuPct.toFixed(1)}%`)} ` +
      theme.gray(`(${edgeHost.cores ?? "?"}c load ${loadStr} iowait ${iowait.toFixed(1)}%)`);
    lines.push(cpuLine);

    const memPct = Number(edgeHost.memPct ?? 0);
    const diskPct = Number(edgeHost.diskPct ?? 0);
    if (width >= 96 && edgeHost.diskTotalBytes > 0) {
      lines.push(
        `${theme.magenta("MEM")} ${renderBar(memPct, barW, theme)} ${theme.pctColor(memPct)(`${memPct.toFixed(1)}%`)} ` +
          theme.gray(`${formatBytes(edgeHost.memUsedBytes)}/${formatBytes(edgeHost.memTotalBytes)}`) +
          `   ${theme.blue("DSK")} ${renderBar(diskPct, Math.max(6, barW - 2), theme)} ${theme.pctColor(diskPct)(`${diskPct.toFixed(1)}%`)} ` +
          theme.gray(`${formatBytes(edgeHost.diskUsedBytes)}/${formatBytes(edgeHost.diskTotalBytes)}`),
      );
    } else {
      lines.push(
        `${theme.magenta("MEM")} ${renderBar(memPct, barW, theme)} ${theme.pctColor(memPct)(`${memPct.toFixed(1)}%`)} ` +
          theme.gray(`${formatBytes(edgeHost.memUsedBytes)}/${formatBytes(edgeHost.memTotalBytes)}`),
      );
      if (edgeHost.diskTotalBytes > 0) {
        lines.push(
          `${theme.blue("DSK")} ${renderBar(diskPct, barW, theme)} ${theme.pctColor(diskPct)(`${diskPct.toFixed(1)}%`)} ` +
            theme.gray(`${formatBytes(edgeHost.diskUsedBytes)}/${formatBytes(edgeHost.diskTotalBytes)}`),
        );
      }
    }

    const net = edgeHost.net || {};
    const dio = edgeHost.diskIo || {};
    const psi = edgeHost.psi || {};
    const netPart = `${theme.cyan("NET")} ↓${theme.green(`${Number(net.rxMbps ?? 0).toFixed(1)}`)} ↑${theme.blue(`${Number(net.txMbps ?? 0).toFixed(1)}`)} Mbps` +
      (net.iface ? theme.gray(` (${net.iface})`) : "") +
      (Number(net.dropsPerSec || 0) > 0 ? theme.yellow(` drop ${Number(net.dropsPerSec).toFixed(1)}/s`) : "");
    const dioPart = `${theme.blue("IO")} R${Number(dio.readMBs ?? 0).toFixed(2)} W${Number(dio.writeMBs ?? 0).toFixed(2)} MB/s` +
      theme.gray(` (${Math.round(Number(dio.iops ?? 0))} IOPS${dio.busyPct != null ? ` ${Number(dio.busyPct).toFixed(0)}%` : ""})`);
    const psiStr = `PSI c=${Number(psi.cpu ?? 0).toFixed(2)} io=${Number(psi.io ?? 0).toFixed(2)} m=${Number(psi.memory ?? 0).toFixed(2)}`;
    const psiTone = Number(psi.io ?? 0) >= 5 || Number(psi.cpu ?? 0) >= 15 || Number(psi.memory ?? 0) >= 5 ? theme.red : Number(psi.io ?? 0) >= 1 ? theme.yellow : theme.gray;

    if (width >= 104) {
      lines.push(`${netPart}   ${dioPart}`);
      const ping = edgeHost.ping || {};
      const pingParts = [];
      if (clientPingMs != null) pingParts.push(`edge ${theme.rttColor(clientPingMs)(fmtRtt(clientPingMs))}`);
      if (ping.dbMs != null) pingParts.push(`db ${theme.rttColor(ping.dbMs)(fmtRtt(ping.dbMs))}`);
      if (ping.amphMs != null) pingParts.push(`amph ${theme.rttColor(ping.amphMs)(fmtRtt(ping.amphMs))}`);
      if (ping.wanMs != null) pingParts.push(`1.1.1.1 ${theme.rttColor(ping.wanMs)(fmtRtt(ping.wanMs))}`);
      lines.push(`${psiStr ? psiTone(psiStr) : ""}${pingParts.length ? `   ${theme.gray("PING")} ${pingParts.join("  ")}` : ""}`);
    } else {
      lines.push(netPart);
      lines.push(dioPart);
      lines.push(psiTone(psiStr));
      const ping = edgeHost.ping || {};
      const pingParts = [];
      if (clientPingMs != null) pingParts.push(`edge ${theme.rttColor(clientPingMs)(fmtRtt(clientPingMs))}`);
      if (ping.dbMs != null) pingParts.push(`db ${theme.rttColor(ping.dbMs)(fmtRtt(ping.dbMs))}`);
      if (ping.wanMs != null) pingParts.push(`wan ${theme.rttColor(ping.wanMs)(fmtRtt(ping.wanMs))}`);
      if (pingParts.length) lines.push(`${theme.gray("PING")} ${pingParts.join("  ")}`);
    }
  } else {
    lines.push(theme.gray(`Server Uptime: edge ${upStr}`));
    if (clientPingMs != null) lines.push(`${theme.gray("PING")} edge ${theme.rttColor(clientPingMs)(fmtRtt(clientPingMs))}`);
  }

  if (backupStatus) {
    lines.push(formatBackupSummaryLine(backupStatus, theme, { width, compact: true, nowMs }));
  }

  return renderBox({ title, subtitle, lines, width, theme, tone: bTone });
}

export function renderPm2Table(rows, opts = {}) {
  const width = getTermWidth(opts.width ?? null);
  const theme = createTheme(shouldUseColor({ color: opts.color ?? null }));

  const shaped = rows.map((r, idx) => ({
    id: String(r.id ?? idx),
    name: r.name || "-",
    scope: r.scope || "-",
    mode: r.mode || "-",
    pid: r.pid ? String(r.pid) : "-",
    uptime: r.uptime || "-",
    restarts: r.restarts != null ? Number(r.restarts) : 0,
    status: r.status || "unknown",
    cpuPct: r.cpuPct != null ? Number(r.cpuPct) : null,
    cpuStr: r.cpuPct != null ? `${Number(r.cpuPct).toFixed(1)}%` : "-",
    memMb: r.memMb != null ? Number(r.memMb) : null,
    memStr: r.memMb != null ? fmtMemMb(r.memMb) : "-",
    conns: r.conns != null ? Number(r.conns) : null,
    connsStr: r.conns != null ? String(r.conns) : "-",
    mbps: r.mbps != null ? Number(r.mbps) : null,
    mbpsStr: r.mbps != null ? fmtMbps(r.mbps) : "-",
    diskMBs: r.diskMBs != null ? Number(r.diskMBs) : null,
    diskStr: r.diskMBs != null ? `${fmtDiskRate(r.diskMBs)}M/s` : "-",
    ioDelayMs: r.ioDelayMs != null ? Number(r.ioDelayMs) : null,
    ioDelayStr: r.ioDelayMs != null ? fmtIoDelay(r.ioDelayMs) : "-",
    rttMs: r.rttMs != null ? Number(r.rttMs) : null,
    rttStr: r.rttMs != null ? fmtRtt(r.rttMs) : "-",
    storageBytes: r.storageBytes != null ? Number(r.storageBytes) : null,
    sizeStr: r.storageBytes != null ? fmtBytesCompact(r.storageBytes) : "-",
    backupStr: r.backup?.status ? `${r.backup.status}${r.backup.age ? ` ${r.backup.age}` : ""}` : "-",
    backupTone:
      r.backup?.freshness === "stale"
        ? "red"
        : r.backup?.freshness === "aging"
          ? "yellow"
          : r.backup?.freshness === "fresh"
            ? "green"
            : r.backup?.status === "ok"
              ? "green"
              : r.backup?.status === "warning"
                ? "yellow"
                : r.backup?.status === "error" || r.backup?.status === "failed"
                  ? "red"
                  : "gray",
    bottleneck: r.bottleneck || (r.status === "online" ? "ok" : "down"),
    endpoint: r.endpoint || "-",
  }));

  let totalRow = null;
  if (rows.length > 0) {
    const totalCpu = rows.reduce((acc, r) => acc + (Number(r.cpuPct) || 0), 0);
    const totalMemMb = rows.reduce((acc, r) => acc + (Number(r.memMb) || 0), 0);
    const totalRestarts = rows.reduce((acc, r) => acc + (Number(r.restarts) || 0), 0);
    const totalConns = rows.reduce((acc, r) => acc + (Number(r.conns) || 0), 0);
    const totalMbps = rows.reduce((acc, r) => acc + (Number(r.mbps) || 0), 0);
    const totalDisk = rows.reduce((acc, r) => acc + (Number(r.diskMBs) || 0), 0);
    const totalIoDelay = rows.reduce((acc, r) => acc + (Number(r.ioDelayMs) || 0), 0);
    const onlineCount = rows.filter((r) => r.status === "online").length;
    const scopes = [...new Set(rows.map((r) => r.scope).filter(Boolean))];
    totalRow = {
      id: "Σ",
      name: `TOTAL (${rows.length} svc)`,
      scope: scopes.length === 1 ? scopes[0] : "all",
      mode: "-",
      pid: "-",
      uptime: "-",
      restarts: totalRestarts,
      status: `${onlineCount}/${rows.length}`,
      cpuPct: totalCpu,
      cpuStr: `${totalCpu.toFixed(1)}%`,
      memMb: totalMemMb,
      memStr: fmtMemMb(totalMemMb),
      conns: totalConns,
      connsStr: String(totalConns),
      mbps: totalMbps,
      mbpsStr: fmtMbps(totalMbps),
      diskMBs: totalDisk,
      diskStr: `${fmtDiskRate(totalDisk)}M/s`,
      ioDelayMs: totalIoDelay,
      ioDelayStr: fmtIoDelay(totalIoDelay),
      rttMs: null,
      rttStr: "-",
      storageBytes: null,
      sizeStr: "-",
      backupStr: "-",
      backupTone: "gray",
      bottleneck: onlineCount === rows.length ? "ok" : `${rows.length - onlineCount} dn`,
      endpoint: "-",
    };
  }

  const columns = [
    { key: "id", title: "id", align: "right", priority: 2 },
    {
      key: "name",
      title: "service",
      align: "left",
      priority: 1,
      minWidth: 10,
      maxWidth: 28,
      format: (v, r, t) => (r.status === "online" ? t.cyan(v) : t.gray(v)),
      formatTotal: (v, _r, t) => t.white(v),
    },
    { key: "scope", title: "scope", align: "left", priority: 3 },
    { key: "pid", title: "pid", align: "right", priority: 3 },
    { key: "uptime", title: "uptime", align: "left", priority: 2 },
    {
      key: "restarts",
      title: "↺",
      align: "right",
      priority: 3,
      format: (v, _r, t) => (Number(v) > 3 ? t.yellow(String(v)) : String(v)),
    },
    {
      key: "status",
      title: "status",
      align: "left",
      priority: 1,
      format: (v, _r, t) => {
        if (v === "online") return t.green(v);
        if (v === "stopped" || v === "failed" || v === "inactive") return t.red(v);
        return t.yellow(v);
      },
      formatTotal: (v, _r, t) => t.green(v),
    },
    {
      key: "cpuStr",
      title: "cpu",
      align: "right",
      priority: 1,
      format: (v, r, t) => (r.cpuPct != null ? t.pctColor(r.cpuPct, 60, 90)(v) : v),
    },
    { key: "memStr", title: "mem", align: "right", priority: 1 },
    {
      key: "connsStr",
      title: "conns",
      align: "right",
      priority: 1,
      format: (v, r, t) => (Number(r.conns || 0) > 0 ? t.cyan(v) : t.gray(v)),
    },
    {
      key: "mbpsStr",
      title: "mbps",
      align: "right",
      priority: 1,
      format: (v, r, t) => (Number(r.mbps || 0) >= 10 ? t.green(v) : Number(r.mbps || 0) > 0 ? t.blue(v) : t.gray(v)),
    },
    {
      key: "diskStr",
      title: "disk/s",
      align: "right",
      priority: 2,
      format: (v, r, t) => (Number(r.diskMBs || 0) >= 5 ? t.yellow(v) : Number(r.diskMBs || 0) > 0 ? t.white(v) : t.gray(v)),
    },
    {
      key: "ioDelayStr",
      title: "io-wait",
      align: "right",
      priority: 3,
      format: (v, r, t) => (Number(r.ioDelayMs || 0) >= 20 ? t.red(v) : Number(r.ioDelayMs || 0) > 0 ? t.yellow(v) : t.gray(v)),
    },
    {
      key: "rttStr",
      title: "ping",
      align: "right",
      priority: 2,
      format: (v, r, t) => (r.rttMs != null ? t.rttColor(r.rttMs)(v) : t.gray(v)),
    },
    {
      key: "sizeStr",
      title: "size",
      align: "right",
      priority: 2,
      format: (v, r, t) => (Number(r.storageBytes || 0) > 0 ? t.magenta(v) : t.gray(v)),
    },
    {
      key: "bottleneck",
      title: "health",
      align: "left",
      priority: 2,
      format: (v, _r, t) => t.byTone(bottleneckTone(v))(v),
    },
    {
      key: "backupStr",
      title: "bak",
      align: "left",
      priority: 4,
      format: (v, r, t) => (t[r.backupTone] ? t[r.backupTone](v) : t.gray(v)),
    },
  ];

  const tableStr = renderResponsiveTable({ columns, rows: shaped, totalRow, width, theme });
  const parts = [];
  if (opts.edgeHost || opts.serverUptime || opts.clientPingMs != null || opts.backupStatus) {
    parts.push(
      formatEdgeHostBanner(
        opts.edgeHost,
        opts.serverUptime,
        opts.clientPingMs,
        width,
        theme,
        opts.backupStatus || null,
        opts.nowMs ?? Date.now(),
      ),
    );
  }
  parts.push(tableStr);
  if (opts.ctMetrics || opts.serviceStorage) {
    const extra = renderDivideContainersTable(opts.ctMetrics || null, opts.backupStatus || null, opts.serviceStorage || null, {
      width,
      color: opts.color ?? null,
      nowMs: opts.nowMs ?? Date.now(),
    });
    if (extra) parts.push(extra);
  }
  if (rows.some((r) => r.scope === EDGE_HOST)) {
    const linkHint =
      width >= 116
        ? `Links: https://holywisp.${INT_WILDCARD_DOMAIN}/  https://wispbaby.${INT_WILDCARD_DOMAIN}/  https://dev.${INT_WILDCARD_DOMAIN}/  ('holywisp links' for all)`
        : `Links: *.${INT_WILDCARD_DOMAIN} -> ${INT_WILDCARD_PUBLIC_IP} (run 'holywisp links')`;
    parts.push(theme.gray(truncateVisible(linkHint, width)));
  }
  return parts.join("\n");
}

function formatDurationSeconds(sec) {
  const s = Math.max(0, Math.floor(Number(sec) || 0));
  const days = Math.floor(s / 86400);
  const hrs = Math.floor((s % 86400) / 3600);
  const mins = Math.floor((s % 3600) / 60);
  const rem = s % 60;
  if (days > 0) return `${days}d ${hrs}h ${mins}m`;
  if (hrs > 0) return `${hrs}h ${mins}m ${rem}s`;
  if (mins > 0) return `${mins}m ${rem}s`;
  return `${rem}s`;
}

export function buildActiveSlotReloadLines(unit, sig = "HUP") {
  const signal = sig || "HUP";
  if (unit === "abulxt-edge-wisp.service" || unit === "abulxt-edge-wisp-green.service") {
    return [
      'if systemctl is-active --quiet abulxt-edge-wisp-green.service; then',
      '  TARGET_UNIT="abulxt-edge-wisp-green.service"',
      'elif systemctl is-active --quiet abulxt-edge-wisp.service; then',
      '  TARGET_UNIT="abulxt-edge-wisp.service"',
      "else",
      '  echo "ERROR: neither abulxt-edge-wisp.service nor abulxt-edge-wisp-green.service is active" >&2',
      "  exit 1",
      "fi",
      `systemctl kill -s ${signal} "$TARGET_UNIT"`,
      'systemctl is-active --quiet "$TARGET_UNIT"',
    ];
  }
  return [
    `systemctl kill -s ${signal} ${shQuote(unit)}`,
    `systemctl is-active --quiet ${shQuote(unit)}`,
  ];
}

export async function checkStaleDistWarning(sourceRoot, localDir) {
  const idxPath = path.join(localDir, "index.html");
  if (!fs.existsSync(idxPath)) return null;
  let indexMtimeSec = 0;
  try {
    indexMtimeSec = Math.floor(fs.statSync(idxPath).mtimeMs / 1000);
  } catch {
    return null;
  }
  const gitRes = await runCommand("git", ["-C", sourceRoot, "log", "-1", "--format=%ct %h"], { timeoutMs: 5000 });
  if (!gitRes.ok) return null;
  const [tsRaw, shaRaw] = gitRes.stdout.trim().split(/\s+/);
  const headCommitTs = Number(tsRaw);
  const headSha = shaRaw || "HEAD";
  if (!Number.isFinite(headCommitTs) || headCommitTs <= 0) return null;
  if (indexMtimeSec < headCommitTs) {
    const idxIso = new Date(indexMtimeSec * 1000).toISOString();
    const headIso = new Date(headCommitTs * 1000).toISOString();
    return `stale build warning: ${idxPath} (${idxIso}) predates commit ${headSha} (${headIso})`;
  }
  return null;
}

export function checkStaleBinaryArtifact(sourceRoot, localFile) {
  if (!fs.existsSync(localFile)) return null;
  let artMtimeMs = 0;
  try {
    artMtimeMs = fs.statSync(localFile).mtimeMs;
  } catch {
    return null;
  }
  const srcDirs = [
    path.join(sourceRoot, "src", "c"),
    path.join(sourceRoot, "server", "src", "c"),
    path.join(sourceRoot, "server", "include"),
  ].filter((d) => fs.existsSync(d));
  if (srcDirs.length === 0) return null;

  let newestFile = null;
  let newestMtimeMs = 0;
  const walk = (dir) => {
    let entries;
    try {
      entries = fs.readdirSync(dir, { withFileTypes: true });
    } catch {
      return;
    }
    for (const ent of entries) {
      const full = path.join(dir, ent.name);
      if (ent.isDirectory()) {
        walk(full);
      } else if (ent.isFile()) {
        try {
          const mt = fs.statSync(full).mtimeMs;
          if (mt > newestMtimeMs) {
            newestMtimeMs = mt;
            newestFile = full;
          }
        } catch {}
      }
    }
  };
  for (const srcDir of srcDirs) {
    walk(srcDir);
  }
  if (newestFile && newestMtimeMs > artMtimeMs) {
    const artIso = new Date(artMtimeMs).toISOString();
    const srcIso = new Date(newestMtimeMs).toISOString();
    return `stale binary artifact: ${localFile} (${artIso}) is older than ${newestFile} (${srcIso}); rebuild or pass build=true`;
  }
  return null;
}

export function buildBlueGreenReplaceCmd({
  remotePath = null,
  remoteTmp = null,
  remotePrev = null,
  chmod = "0755",
  isBinary = false,
  isSo = false,
  configPath = "/etc/abulxt/holywisp.conf",
  swapOnly = false,
  checkTimeoutS = 25,
  healthHosts = ["wisp.baby", "roblox.in.net"],
} = {}) {
  const lines = [
    "set -euo pipefail",
    'run_check() {',
    `  if command -v timeout >/dev/null 2>&1; then timeout -k 5 ${Number(checkTimeoutS) || 25} "$@"; else "$@"; fi`,
    "}",
  ];
  if (remotePath && remoteTmp && remotePrev) {
    lines.push(
      `TMP=${shQuote(remoteTmp)}`,
      `DEST=${shQuote(remotePath)}`,
      `PREV=${shQuote(remotePrev)}`,
      `chmod ${chmod} "$TMP"`,
    );
    if (isBinary) {
      lines.push(`run_check "$TMP" -t --config ${shQuote(configPath)} >/dev/null`);
    } else if (isSo) {
      lines.push(
        `if command -v readelf >/dev/null 2>&1; then readelf -h "$TMP" | grep -q 'Type:[[:space:]]*DYN'; fi`,
        `run_check ${shQuote(EDGE_HOLYWISP_BIN)} -t --config ${shQuote(configPath)} >/dev/null`,
      );
    }
    lines.push(
      'if [ -f "$DEST" ]; then cp -a "$DEST" "$PREV"; fi',
      'mv "$TMP" "$DEST"',
    );
  } else if (swapOnly && remotePath && remotePrev) {
    lines.push(
      `PREV=${shQuote(remotePrev)}`,
      `DEST=${shQuote(remotePath)}`,
      'test -f "$PREV"',
      'mv "$PREV" "$DEST"',
    );
  }

  const hostProbeSnippet = (Array.isArray(healthHosts) ? healthHosts : [])
    .filter((h) => /^[a-zA-Z0-9.-]+$/.test(h))
    .map(
      (h) =>
        `          if [ "$HOSTS_OK" -eq 1 ]; then code=$(curl -s -o /dev/null -w "%{http_code}" --max-time 3 --resolve ${h}:443:127.0.0.1 https://${h}/ || true); [ "$code" = "200" ] || HOSTS_OK=0; fi`,
    );

  lines.push(
    'BLUE="abulxt-edge-wisp.service"',
    'GREEN="abulxt-edge-wisp-green.service"',
    'if [ -f "/etc/systemd/system/$GREEN" ]; then',
    '  BLUE_ACT=0; GREEN_ACT=0',
    '  systemctl is-active --quiet "$BLUE" && BLUE_ACT=1 || true',
    '  systemctl is-active --quiet "$GREEN" && GREEN_ACT=1 || true',
    '  if [ "$BLUE_ACT" -eq 1 ] && [ "$GREEN_ACT" -eq 1 ]; then systemctl stop "$GREEN" || true; GREEN_ACT=0; fi',
    '  if [ "$BLUE_ACT" -eq 1 ] && [ "$GREEN_ACT" -eq 0 ]; then',
    '    OLD_UNIT="$BLUE"; NEW_UNIT="$GREEN"; NEW_READY="/run/holywisp/ready-green.pid"; OLD_READY="/run/holywisp/ready-blue.pid"',
    '  else',
    '    OLD_UNIT="$GREEN"; NEW_UNIT="$BLUE"; NEW_READY="/run/holywisp/ready-blue.pid"; OLD_READY="/run/holywisp/ready-green.pid"',
    '  fi',
    '  rm -f "$NEW_READY"',
    '  systemctl start "$NEW_UNIT"',
    '  READY_OK=0',
    '  NEW_PID=""',
    '  for _i in $(seq 1 120); do',
    '    if systemctl is-active --quiet "$NEW_UNIT"; then',
    '      NEW_PID=$(systemctl show "$NEW_UNIT" -p MainPID --value 2>/dev/null || true)',
    '      if [ -n "$NEW_PID" ] && [ "$NEW_PID" != "0" ] && [ -f "$NEW_READY" ] && [ "$(cat "$NEW_READY" 2>/dev/null || true)" = "$NEW_PID" ]; then',
    '        LISTEN_6001=0; LISTEN_443=0',
    '        ss -tlnp 2>/dev/null | grep -E "pid=$NEW_PID(,|\\))" | grep -q ":6001 " && LISTEN_6001=1 || true',
    '        ss -tlnp 2>/dev/null | grep -E "pid=$NEW_PID(,|\\))" | grep -q ":443 " && LISTEN_443=1 || true',
    '        if [ "$LISTEN_6001" -eq 1 ] && [ "$LISTEN_443" -eq 1 ] && curl -sf --max-time 3 http://127.0.0.1:6001/health >/dev/null; then',
    '          HOSTS_OK=1',
    ...hostProbeSnippet,
    '          if [ "$HOSTS_OK" -eq 1 ]; then',
    '            READY_OK=1',
    '            break',
    '          fi',
    '        fi',
    '      fi',
    '    else',
    '      break',
    '    fi',
    '    sleep 0.25',
    '  done',
    '  if [ "$READY_OK" -ne 1 ]; then',
    '    echo "blue/green replace failed: $NEW_UNIT did not become ready" >&2',
    '    journalctl -u "$NEW_UNIT" -n 25 --no-pager >&2 || true',
    '    systemctl stop "$NEW_UNIT" || true',
    '    if [ -n "${PREV:-}" ] && [ -f "${PREV:-}" ] && [ -n "${DEST:-}" ]; then mv "$PREV" "$DEST"; fi',
    '    exit 1',
    '  fi',
    '  printf "%s\\n" "$NEW_PID" > /run/holywisp/holywisp.pid.tmp',
    '  chmod 0644 /run/holywisp/holywisp.pid.tmp',
    '  mv /run/holywisp/holywisp.pid.tmp /run/holywisp/holywisp.pid',
    '  if [ "$OLD_UNIT" != "$NEW_UNIT" ] && systemctl is-active --quiet "$OLD_UNIT"; then',
    '    systemctl stop "$OLD_UNIT"',
    '  fi',
    '  rm -f "$OLD_READY"',
    '  systemctl show "$NEW_UNIT" -p Id -p ActiveState -p SubState -p MainPID -p MemoryCurrent -p NRestarts',
    'else',
    '  systemctl restart "$BLUE"',
    '  systemctl is-active --quiet "$BLUE"',
    '  systemctl show "$BLUE" -p Id -p ActiveState -p SubState -p MainPID -p MemoryCurrent -p NRestarts',
    'fi',
  );
  return lines.join("\n");
}

export function filterStandbyEdgeUnits(unitRows) {
  const list = Array.isArray(unitRows) ? unitRows : [];
  const blue = list.find((r) => r.unit === "abulxt-edge-wisp.service");
  const green = list.find((r) => r.unit === "abulxt-edge-wisp-green.service");
  if (!blue || !green) return list;
  const greenActive = green.status === "online";
  const blueActive = blue.status === "online";
  if (greenActive && !blueActive) {
    return list.filter((r) => r.unit !== "abulxt-edge-wisp.service");
  }
  if (blueActive && !greenActive) {
    return list.filter((r) => r.unit !== "abulxt-edge-wisp-green.service");
  }
  return list;
}

const EDGE_TELEMETRY_PY = `
import json, os, re, subprocess, time, urllib.request

def read_cpu():
    with open("/proc/stat") as f:
        p = [int(x) for x in f.readline().split()[1:]]
    iowait = p[4] if len(p) > 4 else 0
    idle = p[3] + iowait
    return idle, iowait, sum(p)

def read_psi(kind):
    some_v = None
    full_v = None
    try:
        with open("/proc/pressure/" + kind) as f:
            for line in f:
                if line.startswith("some ") or line.startswith("full "):
                    for tok in line.split():
                        if tok.startswith("avg10="):
                            v = float(tok.split("=", 1)[1])
                            if line.startswith("some "):
                                some_v = v
                            else:
                                full_v = v
    except Exception:
        pass
    return some_v, full_v

def read_net():
    out = {}
    try:
        with open("/proc/net/dev") as f:
            for line in f.readlines()[2:]:
                if ":" not in line:
                    continue
                name, rest = line.split(":", 1)
                name = name.strip()
                if name == "lo" or name.startswith(("veth", "docker", "br-")):
                    continue
                cols = rest.split()
                if len(cols) >= 12:
                    out[name] = (int(cols[0]), int(cols[8]), int(cols[3]) + int(cols[11]))
    except Exception:
        pass
    return out

def read_diskstats():
    out = {}
    try:
        with open("/proc/diskstats") as f:
            for line in f:
                p = line.split()
                if len(p) >= 10:
                    name = p[2]
                    rd_ops = int(p[3])
                    rd_sec = int(p[5])
                    wr_ops = int(p[7])
                    wr_sec = int(p[9])
                    io_ms = int(p[12]) if len(p) >= 13 else 0
                    out[name] = (rd_ops, rd_sec, wr_ops, wr_sec, io_ms)
    except Exception:
        pass
    return out

def read_rt_stats():
    try:
        with urllib.request.urlopen("http://127.0.0.1:6001/stats", timeout=1.5) as r:
            return json.loads(r.read().decode("utf-8"))
    except Exception:
        return None

def read_proc_io(pids):
    data = {}
    for pid in pids:
        try:
            rc = wc = rb = wb = 0
            with open("/proc/%d/io" % pid) as f:
                for line in f:
                    if line.startswith("rchar:"):
                        rc = int(line.split()[1])
                    elif line.startswith("wchar:"):
                        wc = int(line.split()[1])
                    elif line.startswith("read_bytes:"):
                        rb = int(line.split()[1])
                    elif line.startswith("write_bytes:"):
                        wb = int(line.split()[1])
            data[pid] = (rc, wc, rb, wb)
        except Exception:
            pass
    return data

def read_proc_blkio(pids):
    data = {}
    for pid in pids:
        try:
            with open("/proc/%d/stat" % pid) as f:
                txt = f.read()
            rp = txt.rfind(")")
            if rp == -1:
                continue
            fields = txt[rp + 2:].split()
            if len(fields) >= 40:
                data[pid] = int(fields[39])
        except Exception:
            pass
    return data

def start_ping(ip):
    try:
        return subprocess.Popen(
            ["ping", "-n", "-c", "1", "-W", "1", ip],
            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True
        )
    except Exception:
        return None

def finish_ping(proc):
    if proc is None:
        return None
    try:
        out, _ = proc.communicate(timeout=1.4)
        m = re.search(r"time=([0-9.]+)\\s*ms", out or "")
        return round(float(m.group(1)), 2) if m else None
    except Exception:
        try:
            proc.kill()
        except Exception:
            pass
        return None

want_procs = os.environ.get("HW_WANT_PROCS", "1") == "1"
want_pings = os.environ.get("HW_WANT_PINGS", "1") == "1"
want_storage = os.environ.get("HW_WANT_STORAGE", "0") == "1"
clk_tck = os.sysconf(os.sysconf_names["SC_CLK_TCK"]) if hasattr(os, "sysconf") else 100

ping_procs = {}
if want_pings:
    for key, ip in (("dbMs", "172.16.5.65"), ("amphMs", "172.16.5.3"), ("wanMs", "1.1.1.1")):
        ping_procs[key] = start_ping(ip)

target_pids = []
if want_procs:
    for entry in os.listdir("/proc"):
        if entry.isdigit():
            target_pids.append(int(entry))

t0 = time.monotonic()
i1, w1, tot1 = read_cpu()
n1 = read_net()
d1 = read_diskstats()
rt1 = read_rt_stats()
pio1 = read_proc_io(target_pids) if want_procs else {}
pblk1 = read_proc_blkio(target_pids) if want_procs else {}

time.sleep(0.25)

t1 = time.monotonic()
dt = max(0.05, t1 - t0)
i2, w2, tot2 = read_cpu()
n2 = read_net()
d2 = read_diskstats()
rt2 = read_rt_stats()
pio2 = read_proc_io(target_pids) if want_procs else {}
pblk2 = read_proc_blkio(target_pids) if want_procs else {}

dtot = tot2 - tot1
cpu_pct = round(((dtot - (i2 - i1)) / dtot) * 100.0, 1) if dtot > 0 else 0.0
iowait_pct = round(((w2 - w1) / dtot) * 100.0, 1) if dtot > 0 else 0.0

rx_bps = tx_bps = drops_ps = 0.0
best_iface = None
best_delta = -1
for iface, (r2, t_2, dr2) in n2.items():
    if iface not in n1:
        continue
    r1, t_1, dr1 = n1[iface]
    drx = max(0, r2 - r1)
    dtx = max(0, t_2 - t_1)
    ddrop = max(0, dr2 - dr1)
    rx_bps += (drx * 8.0) / dt
    tx_bps += (dtx * 8.0) / dt
    drops_ps += ddrop / dt
    if drx + dtx > best_delta:
        best_delta = drx + dtx
        best_iface = iface

phys_re = re.compile(r"^(sd[a-z]+|vd[a-z]+|nvme\\d+n\\d+|xvd[a-z]+|mmcblk\\d+)$")
def calc_disk(use_phys):
    r_sec = w_sec = ops = io_ms = 0
    for name, (ro2, rs2, wo2, ws2, ms2) in d2.items():
        if name not in d1:
            continue
        if use_phys and not phys_re.match(name):
            continue
        if not use_phys and name.startswith("ram"):
            continue
        ro1, rs1, wo1, ws1, ms1 = d1[name]
        r_sec += max(0, rs2 - rs1)
        w_sec += max(0, ws2 - ws1)
        ops += max(0, (ro2 - ro1) + (wo2 - wo1))
        io_ms += max(0, ms2 - ms1)
    return r_sec, w_sec, ops, io_ms

r_sec, w_sec, d_ops, d_ms = calc_disk(True)
if r_sec == 0 and w_sec == 0 and d_ops == 0:
    r_sec, w_sec, d_ops, d_ms = calc_disk(False)
disk_read_mbs = round((r_sec * 512.0) / (1024.0 * 1024.0 * dt), 2)
disk_write_mbs = round((w_sec * 512.0) / (1024.0 * 1024.0 * dt), 2)
disk_iops = round(d_ops / dt, 1)
disk_busy_pct = round(min(100.0, (d_ms / (dt * 1000.0)) * 100.0), 1)

with open("/proc/uptime") as f:
    up_sec = int(float(f.read().split()[0]))
mi = {}
with open("/proc/meminfo") as f:
    for line in f:
        k, v = line.split(":", 1)
        mi[k] = int(v.strip().split()[0]) * 1024
mem_total = mi.get("MemTotal", 0)
mem_avail = mi.get("MemAvailable", mi.get("MemFree", 0))
mem_used = max(0, mem_total - mem_avail)
mem_pct = round((mem_used / mem_total) * 100.0, 1) if mem_total > 0 else 0.0
swap_total = mi.get("SwapTotal", 0)
swap_used = max(0, swap_total - mi.get("SwapFree", 0))
sv = os.statvfs("/")
d_total = sv.f_blocks * sv.f_frsize
d_used = max(0, (sv.f_blocks - sv.f_bavail) * sv.f_frsize)
d_pct = round((d_used / d_total) * 100.0, 1) if d_total > 0 else 0.0

cpu_s, cpu_f = read_psi("cpu")
io_s, io_f = read_psi("io")
mem_s, mem_f = read_psi("memory")
pings = {k: finish_ping(p) for k, p in ping_procs.items()} if want_pings else {}

bottleneck = "HEALTHY"
if d_pct >= 92:
    bottleneck = "DISK-FULL"
elif mem_pct >= 90 or (mem_s or 0) >= 5:
    bottleneck = "MEM-HIGH"
elif (io_s or 0) >= 5:
    bottleneck = "IO-PSI"
elif iowait_pct >= 12 or (io_s or 0) >= 1.5:
    bottleneck = "IO-WAIT"
elif cpu_pct >= 88 or (cpu_s or 0) >= 15:
    bottleneck = "CPU-SAT"

rt_live_mbps = None
if rt1 and rt2:
    b1 = (rt1.get("bytes") or {})
    b2 = (rt2.get("bytes") or {})
    din = max(0, int(b2.get("in", 0)) - int(b1.get("in", 0)))
    dout = max(0, int(b2.get("out", 0)) - int(b1.get("out", 0)))
    rt_live_mbps = round(((din + dout) * 8.0) / (1e6 * dt), 2)

procs_out = {}
if want_procs:
    conns_map = {}
    rtts_map = {}
    pid_re = re.compile(r"pid=(\\d+)")
    rtt_re = re.compile(r"rtt:([0-9.]+)/")
    try:
        ss_tcp = subprocess.check_output(["ss", "-Htnpi"], text=True, stderr=subprocess.DEVNULL, timeout=3)
        cur_pids = []
        for line in ss_tcp.splitlines():
            if line and not line[0].isspace():
                cur_pids = [int(x) for x in set(pid_re.findall(line))]
                for pid in cur_pids:
                    conns_map[pid] = conns_map.get(pid, 0) + 1
            elif cur_pids:
                m = rtt_re.search(line)
                if m:
                    rv = float(m.group(1))
                    for pid in cur_pids:
                        rtts_map.setdefault(pid, []).append(rv)
    except Exception:
        pass
    try:
        ss_udp = subprocess.check_output(["ss", "-Hunp"], text=True, stderr=subprocess.DEVNULL, timeout=2)
        for line in ss_udp.splitlines():
            for pid in set(int(x) for x in pid_re.findall(line)):
                conns_map[pid] = conns_map.get(pid, 0) + 1
    except Exception:
        pass

    for pid in target_pids:
        c = conns_map.get(pid, 0)
        rs = rtts_map.get(pid)
        rtt_med = None
        if rs:
            rs.sort()
            rtt_med = round(rs[len(rs) // 2], 2)
        disk_mbs = 0.0
        net_mbps = 0.0
        if pid in pio1 and pid in pio2:
            rc1, wc1, rb1, wb1 = pio1[pid]
            rc2, wc2, rb2, wb2 = pio2[pid]
            d_disk = max(0, (rb2 - rb1) + (wb2 - wb1))
            d_char = max(0, (rc2 - rc1) + (wc2 - wc1))
            disk_mbs = round(d_disk / (1024.0 * 1024.0 * dt), 2)
            net_bytes = max(0, d_char - d_disk)
            net_mbps = round((net_bytes * 8.0) / (1e6 * dt), 2)
        io_delay_ms = 0.0
        if pid in pblk1 and pid in pblk2:
            d_ticks = max(0, pblk2[pid] - pblk1[pid])
            io_delay_ms = round((d_ticks * 1000.0) / max(1, clk_tck), 1)
        fds = None
        try:
            fds = len(os.listdir("/proc/%d/fd" % pid))
        except Exception:
            pass
        if c or rtt_med is not None or disk_mbs > 0 or net_mbps > 0 or io_delay_ms > 0 or fds is not None:
            procs_out[str(pid)] = {
                "conns": c,
                "rttMs": rtt_med,
                "diskMBs": disk_mbs,
                "mbps": net_mbps,
                "ioDelayMs": io_delay_ms,
                "fds": fds,
            }

proc_info = None
try:
    active_unit = "abulxt-edge-wisp.service"
    for cand in ("abulxt-edge-wisp.service", "abulxt-edge-wisp-green.service"):
        st = subprocess.run(["systemctl", "is-active", "--quiet", cand]).returncode
        if st == 0:
            active_unit = cand
            break
    sc = subprocess.check_output(
        ["systemctl", "show", active_unit, "-p", "MainPID", "-p", "MemoryCurrent", "--value"],
        text=True,
    ).strip().splitlines()
    mpid = int(sc[0]) if len(sc) > 0 and sc[0].isdigit() else 0
    cg_mem = int(sc[1]) if len(sc) > 1 and sc[1].isdigit() and int(sc[1]) < (1 << 60) else None
    if mpid > 0:
        ps_out = subprocess.check_output(["ps", "-o", "etimes=,pcpu=,rss=,nlwp=", "-p", str(mpid)], text=True).strip().split()
        extra = procs_out.get(str(mpid), {})
        fds = extra.get("fds")
        if fds is None:
            try:
                fds = len(os.listdir("/proc/%d/fd" % mpid))
            except Exception:
                pass
        proc_info = {
            "pid": mpid,
            "uptimeSec": int(ps_out[0]) if len(ps_out) > 0 else None,
            "cpuPct": float(ps_out[1]) if len(ps_out) > 1 else None,
            "rssBytes": int(ps_out[2]) * 1024 if len(ps_out) > 2 else None,
            "threads": int(ps_out[3]) if len(ps_out) > 3 else None,
            "cgroupBytes": cg_mem,
            "fds": fds,
            "conns": extra.get("conns"),
            "rttMs": extra.get("rttMs"),
            "diskMBs": extra.get("diskMBs"),
            "ioDelayMs": extra.get("ioDelayMs"),
            "mbps": rt_live_mbps if rt_live_mbps is not None else extra.get("mbps"),
        }
except Exception:
    pass

def read_json_file(path):
    try:
        with open(path) as f:
            return json.load(f)
    except Exception:
        return None

ct_metrics = read_json_file("/var/lib/holywisp/ct-metrics.json")
backup_status = read_json_file("/var/lib/holywisp/backup-status.json")
service_storage = None
if want_storage:
    storage_map = {
        "vibeos": ["/var/cache/holywisp/vibeos"],
        "systemya": ["/var/www/systemya"],
        "kewl": ["/var/www/kewl", "/var/www/kewl-admin", "/opt/kewl-bundles", "/opt/kewl-staging"],
        "krunknative": ["/opt/krunkbox", "/opt/krunknative-ai", "/opt/krunknative-brain", "/opt/krunknative-pages", "/opt/krunknative-svc", "/opt/krunknative-updates", "/opt/krunknative-web"],
        "snootyrecords": ["/var/www/snootyrecords"],
        "blockshooter": ["/var/www/blockshooter"],
        "wispbaby": ["/var/www/wispbaby", "/var/www/wispbaby-dist", "/var/cache/holywisp/wispbaby-history.bin"],
        "holywisp": ["/var/lib/holywisp", "/opt/abulxt-wisp"],
    }
    all_paths = [p for ps in storage_map.values() for p in ps if os.path.exists(p)]
    path_bytes = {}
    if all_paths:
        try:
            du_out = subprocess.check_output(["du", "-sb"] + all_paths, text=True, stderr=subprocess.DEVNULL, timeout=4)
            for line in du_out.splitlines():
                parts = line.split("\\t", 1)
                if len(parts) == 2 and parts[0].isdigit():
                    path_bytes[parts[1]] = int(parts[0])
        except Exception:
            pass
    groups = {}
    total_b = 0
    for grp, paths in storage_map.items():
        s = sum(path_bytes.get(p, 0) for p in paths)
        if s > 0:
            groups[grp] = s
            total_b += s
    service_storage = {"groups": groups, "totalBytes": total_b}

print(json.dumps({
    "serverUptimeSec": up_sec,
    "system": {
        "cpuPct": cpu_pct,
        "iowaitPct": iowait_pct,
        "cores": os.cpu_count() or 1,
        "loadAvg": [round(x, 2) for x in os.getloadavg()],
        "memTotalBytes": mem_total,
        "memUsedBytes": mem_used,
        "memAvailBytes": mem_avail,
        "memPct": mem_pct,
        "swapTotalBytes": swap_total,
        "swapUsedBytes": swap_used,
        "diskTotalBytes": d_total,
        "diskUsedBytes": d_used,
        "diskPct": d_pct,
        "psi": {"cpu": cpu_s, "io": io_s, "memory": mem_s, "cpuFull": cpu_f, "ioFull": io_f, "memFull": mem_f},
        "net": {
            "rxMbps": round(rx_bps / 1e6, 2),
            "txMbps": round(tx_bps / 1e6, 2),
            "iface": best_iface,
            "dropsPerSec": round(drops_ps, 1),
        },
        "diskIo": {
            "readMBs": disk_read_mbs,
            "writeMBs": disk_write_mbs,
            "iops": disk_iops,
            "busyPct": disk_busy_pct,
        },
        "ping": pings,
        "bottleneck": bottleneck,
    },
    "process": proc_info,
    "runtime": rt2,
    "runtimeLiveMbps": rt_live_mbps,
    "procs": procs_out if want_procs else None,
    "ctMetrics": ct_metrics,
    "backupStatus": backup_status,
    "serviceStorage": service_storage,
}))
`.trim();

function measureTcpRttMs(host = "wisp.baby", port = 443, timeoutMs = 1500) {
  return new Promise((resolve) => {
    const t0 = performance.now();
    const sock = net.connect(port, host);
    let done = false;
    const finish = (val) => {
      if (done) return;
      done = true;
      clearTimeout(timer);
      try {
        sock.destroy();
      } catch {}
      resolve(val);
    };
    const timer = setTimeout(() => finish(null), timeoutMs);
    timer.unref();
    sock.once("connect", () => finish(Number((performance.now() - t0).toFixed(2))));
    sock.once("error", () => finish(null));
  });
}

export async function fetchEdgeTelemetry({ wantProcs = false, wantPings = true, wantStorage = false, timeoutMs = 8000 } = {}) {
  const envPrefix = `HW_WANT_PROCS=${wantProcs ? 1 : 0} HW_WANT_PINGS=${wantPings ? 1 : 0} HW_WANT_STORAGE=${wantStorage ? 1 : 0}`;
  const [sshRes, clientPingMs] = await Promise.all([
    sshRun(EDGE_HOST, `${envPrefix} python3 -c ${shQuote(EDGE_TELEMETRY_PY)}`, timeoutMs).catch((err) => ({
      ok: false,
      stderr: err?.message || String(err),
    })),
    measureTcpRttMs("wisp.baby", 443, 1500).catch(() => null),
  ]);
  if (!sshRes?.ok || !sshRes.stdout?.trim()) {
    return {
      ok: false,
      error: sshRes?.stderr || sshRes?.stdout || "Failed to fetch edge telemetry",
      clientPingMs,
    };
  }
  try {
    const parsed = JSON.parse(sshRes.stdout.trim());
    return {
      ok: true,
      clientPingMs,
      serverUptime: Number.isFinite(parsed.serverUptimeSec)
        ? { seconds: parsed.serverUptimeSec, formatted: formatDurationSeconds(parsed.serverUptimeSec) }
        : null,
      system: parsed.system || null,
      process: parsed.process || null,
      runtime: parsed.runtime || null,
      runtimeLiveMbps: parsed.runtimeLiveMbps ?? null,
      procs: parsed.procs || {},
      ctMetrics: parsed.ctMetrics || null,
      backupStatus: enrichBackupStatus(parsed.backupStatus),
      serviceStorage: parsed.serviceStorage || null,
    };
  } catch (err) {
    return { ok: false, error: `Invalid telemetry JSON: ${err.message}`, clientPingMs };
  }
}

function classifyServiceBottleneck({ status, cpuPct, memMb, edgeMemTotalBytes, ioDelayMs, rttMs, fds }) {
  if (status !== "online") return "down";
  if (Number(ioDelayMs || 0) >= 20) return "io-wait";
  if (Number(cpuPct || 0) >= 90) return "cpu-hot";
  if (edgeMemTotalBytes > 0 && (Number(memMb || 0) * 1024 * 1024) / edgeMemTotalBytes >= 0.45) return "mem-high";
  if (Number(fds || 0) >= 40000) return "fd-high";
  if (Number(rttMs || 0) >= 180) return "high-rtt";
  return "ok";
}

export async function listBackboneServices({
  includeLocal = true,
  includeRemote = true,
  devManager = null,
  width = null,
  color = null,
} = {}) {
  const rows = [];
  let rowId = 0;
  let edgeUptimeSec = null;
  let edgeHost = null;
  let clientPingMs = null;
  let ctMetrics = null;
  let backupStatus = null;
  let serviceStorage = null;

  if (includeLocal) {
    const devList = devManager ? devManager.list({ includeStopped: true }) : [];
    const seenPids = new Set();

    for (const d of devList) {
      if (d.pid) seenPids.add(Number(d.pid));
    }

    const procByPid = new Map();
    if (process.platform === "win32") {
      const psWin = await runCommand(
        "powershell.exe",
        [
          "-NoProfile",
          "-Command",
          "Get-CimInstance Win32_Process | Select-Object ProcessId,WorkingSetSize,Name,CommandLine | ConvertTo-Json -Compress",
        ],
        { timeoutMs: 5000 },
      );
      if (psWin.ok && psWin.stdout.trim()) {
        try {
          const parsed = JSON.parse(psWin.stdout);
          const items = Array.isArray(parsed) ? parsed : [parsed];
          for (const item of items) {
            if (!item?.ProcessId) continue;
            const pid = Number(item.ProcessId);
            const memMb = Number(item.WorkingSetSize || 0) / (1024 * 1024);
            const comm = String(item.Name || "");
            const cmdline = String(item.CommandLine || "");
            procByPid.set(pid, { pid, cpuPct: 0, memMb, uptime: "-", comm, cmdline });
            if (
              !seenPids.has(pid) &&
              /^holywisp(\.exe)?$/i.test(comm) &&
              !cmdline.includes(" list") &&
              !cmdline.includes(" stats") &&
              !cmdline.includes(" graph") &&
              !cmdline.includes(" mcp")
            ) {
              const portMatch = /--port(?:=|\s+)(\d+)/.exec(cmdline);
              rows.push({
                id: rowId++,
                name: "holywisp-local",
                scope: "local",
                mode: "fork",
                pid,
                uptime: "-",
                restarts: 0,
                status: "online",
                cpuPct: 0,
                memMb: Number(memMb.toFixed(1)),
                conns: null,
                mbps: null,
                diskMBs: null,
                ioDelayMs: null,
                rttMs: null,
                fds: null,
                bottleneck: "ok",
                endpoint: portMatch ? `127.0.0.1:${portMatch[1]}` : "local",
              });
            }
          }
        } catch {}
      }
    } else {
      const psArgs =
        process.platform === "darwin"
          ? ["-eo", "pid=,pcpu=,rss=,etime=,comm=,command="]
          : ["-eo", "pid=,pcpu=,rss=,etime=,comm=,args="];
      const psRes = await runCommand("ps", psArgs, { timeoutMs: 5000 });
      if (psRes.ok) {
        for (const rawLine of psRes.stdout.split("\n")) {
          const line = rawLine.trim();
          if (!line) continue;
          const m = /^(\d+)\s+([0-9.]+)\s+(\d+)\s+(\S+)\s+(\S+)\s+(.*)$/.exec(line);
          if (!m) continue;
          const pid = Number(m[1]);
          const cpuPct = Number(m[2]);
          const memMb = Number(m[3]) / 1024;
          const uptime = m[4];
          const comm = m[5];
          const cmdline = m[6];
          procByPid.set(pid, { pid, cpuPct, memMb, uptime, comm, cmdline });

          if (
            !seenPids.has(pid) &&
            comm === "holywisp" &&
            !cmdline.includes(" list") &&
            !cmdline.includes(" stats") &&
            !cmdline.includes(" graph") &&
            !cmdline.includes(" mcp")
          ) {
            const portMatch = /--port(?:=|\s+)(\d+)/.exec(cmdline);
            rows.push({
              id: rowId++,
              name: "holywisp-local",
              scope: "local",
              mode: "fork",
              pid,
              uptime,
              restarts: 0,
              status: "online",
              cpuPct: Number(cpuPct.toFixed(1)),
              memMb: Number(memMb.toFixed(1)),
              conns: null,
              mbps: null,
              diskMBs: null,
              ioDelayMs: null,
              rttMs: null,
              fds: null,
              bottleneck: "ok",
              endpoint: portMatch ? `127.0.0.1:${portMatch[1]}` : "local",
            });
          }
        }
      }
    }

    for (const d of devList) {
      const p = d.pid ? procByPid.get(Number(d.pid)) : null;
      const status = d.running ? "online" : "stopped";
      rows.push({
        id: rowId++,
        name: d.id,
        scope: "local",
        mode: d.mode || "dev",
        pid: d.running ? d.pid : null,
        uptime: p?.uptime || (d.running ? "0s" : "-"),
        restarts: 0,
        status,
        cpuPct: p ? Number(p.cpuPct.toFixed(1)) : 0,
        memMb: p ? Number(p.memMb.toFixed(1)) : 0,
        conns: null,
        mbps: null,
        diskMBs: null,
        ioDelayMs: null,
        rttMs: null,
        fds: null,
        bottleneck: status === "online" ? "ok" : "down",
        endpoint: d.url || `127.0.0.1:${d.port}`,
        project: d.project,
        cwd: d.cwd,
      });
    }
  }

  if (includeRemote && isRbacClientMode()) {
    const [siteRes, statsRes] = await Promise.all([rbacSiteList(), rbacStats()]);
    if (siteRes?.ok && Array.isArray(siteRes.sites)) {
      const svcActive = Boolean(statsRes?.serviceActive);
      for (const s of siteRes.sites) {
        rows.push({
          id: rowId++,
          name: s.site,
          scope: `${siteRes.principal || "rbac"}`,
          mode: "rbac-site",
          pid: null,
          uptime: svcActive ? "active" : "-",
          restarts: 0,
          status: s.enabled ? (svcActive ? "online" : "enabled") : "disabled",
          cpuPct: null,
          memMb: null,
          conns: null,
          mbps: null,
          diskMBs: null,
          ioDelayMs: null,
          rttMs: null,
          bottleneck: s.enabled ? "ok" : "down",
          endpoint: EDGE_HOST,
        });
      }
      return {
        ok: true,
        rbac: true,
        principal: siteRes.principal || null,
        role: siteRes.role || null,
        count: rows.length,
        remoteError: null,
        serverUptime: { edge: null },
        clientPingMs: null,
        hostUsage: { edge: null },
        ctMetrics: null,
        backupStatus: null,
        serviceStorage: null,
        totals: {
          services: rows.length,
          online: rows.filter((r) => r.status === "online").length,
          stopped: rows.filter((r) => r.status !== "online").length,
          cpuPct: 0,
          memMb: 0,
          conns: 0,
          mbps: 0,
          diskMBs: 0,
          restarts: 0,
          byScope: {},
        },
        rows,
        table: renderPm2Table(rows, { width, color }),
      };
    }
    return {
      ok: false,
      rbac: true,
      count: rows.length,
      remoteError: siteRes?.error || "RBAC site.list failed",
      rows,
      table: renderPm2Table(rows, { width, color }),
    };
  }

  let remoteError = null;
  if (includeRemote) {
    const customUnits = Object.values(getMergedProjects())
      .map((p) => p.unit)
      .filter((u) => u && SAFE_UNIT_RE.test(u));
    const extraUnitsArg = customUnits.map(shQuote).join(" ");
    const remoteScript = [
      "MANAGED=$(grep -l '^# managed-by: holywisp-mcp$' /etc/systemd/system/*.service 2>/dev/null | xargs -r -n1 basename || true)",
      `UNITS=$( (systemctl list-units --type=service --all --no-legend --no-pager 'abulxt-*' 'cloudflared-*' 'edge-mail*' 'kewl-*' 'kn-*' 'hw-*' ${extraUnitsArg} | awk '{if ($1 ~ /\\.service$/) print $1}'; printf '%s\\n' $MANAGED) | awk 'NF && !seen[$0]++' )`,
      "for u in $UNITS; do",
      "  systemctl show \"$u\" --no-pager -p Id -p ActiveState -p SubState -p MainPID -p MemoryCurrent -p NRestarts",
      "  echo '---UNIT---'",
      "done",
      "echo '===PS==='",
      "ps -eo pid=,pcpu=,rss=,etime=",
      "echo '===TELE==='",
      `HW_WANT_PROCS=1 HW_WANT_PINGS=1 HW_WANT_STORAGE=1 python3 -c ${shQuote(EDGE_TELEMETRY_PY)} 2>/dev/null || true`,
    ].join("\n");

    const [sshRes, pingMs] = await Promise.all([
      sshRun(EDGE_HOST, remoteScript, 12_000),
      measureTcpRttMs("wisp.baby", 443, 1500).catch(() => null),
    ]);
    clientPingMs = pingMs;
    if (!sshRes.ok) {
      remoteError = sshRes.stderr || sshRes.stdout || "Failed to query edge units over SSH";
    } else {
      const [unitPart = "", psAndTele = ""] = sshRes.stdout.split("===PS===\n");
      const [psLines = "", telePart = ""] = psAndTele.split("===TELE===\n");
      let tele = null;
      if (telePart.trim()) {
        try {
          tele = JSON.parse(telePart.trim());
        } catch {}
      }
      if (tele && Number.isFinite(tele.serverUptimeSec)) {
        edgeUptimeSec = tele.serverUptimeSec;
      }
      edgeHost = tele?.system || null;
      ctMetrics = tele?.ctMetrics || null;
      backupStatus = enrichBackupStatus(tele?.backupStatus);
      serviceStorage = tele?.serviceStorage || null;
      const edgeBakCt = backupStatus?.containers?.["201"] || null;
      const edgeBackupAge = edgeBakCt
        ? computeBackupAge({
            status: edgeBakCt.status || backupStatus?.status,
            finishedAt: edgeBakCt.finishedAt || backupStatus?.finishedAt,
            startedAt: edgeBakCt.startedAt || backupStatus?.startedAt,
          })
        : null;
      const edgeBackupObj = edgeBakCt
        ? {
            status: edgeBakCt.status || backupStatus?.status || null,
            stagedBytes: edgeBakCt.stagedBytes ?? null,
            finishedAt: edgeBakCt.finishedAt || backupStatus?.finishedAt || null,
            finishedUtc: edgeBackupAge.finishedUtc,
            snapshotId: backupStatus?.snapshotId || null,
            age: edgeBackupAge.ageShort,
            ageDetailed: edgeBackupAge.ageDetailed,
            ageSeconds: edgeBackupAge.ageSeconds,
            freshness: edgeBackupAge.freshness,
          }
        : null;
      const procsTele = tele?.procs || {};
      const rtConnsActive = tele?.runtime?.connections?.active ?? null;
      const rtLiveMbps = tele?.runtimeLiveMbps ?? null;
      const edgeMemTotalBytes = Number(edgeHost?.memTotalBytes || 0);

      const procMap = new Map();
      for (const l of psLines.split("\n")) {
        const m = /^\s*(\d+)\s+([0-9.]+)\s+(\d+)\s+(\S+)\s*$/.exec(l);
        if (m) {
          procMap.set(Number(m[1]), {
            cpuPct: Number(m[2]),
            memMb: Number(m[3]) / 1024,
            etime: m[4],
          });
        }
      }

      for (const block of unitPart.split("---UNIT---\n")) {
        const props = {};
        for (const raw of block.split("\n")) {
          const eq = raw.indexOf("=");
          if (eq > 0) props[raw.slice(0, eq).trim()] = raw.slice(eq + 1).trim();
        }
        const unitId = props.Id;
        if (!unitId) continue;
        const activeState = props.ActiveState || "unknown";
        const subState = props.SubState || "unknown";
        const mainPid = Number.parseInt(props.MainPID, 10) || 0;
        const proc = mainPid > 0 ? procMap.get(mainPid) : null;
        const pTele = mainPid > 0 ? procsTele[String(mainPid)] || {} : {};
        let memMb = proc ? proc.memMb : 0;
        const memCur = Number(props.MemoryCurrent);
        if (!memMb && Number.isFinite(memCur) && memCur > 0 && memCur < 1e14) {
          memMb = memCur / (1024 * 1024);
        }
        const status = activeState === "active" ? (subState === "running" ? "online" : subState) : activeState || "stopped";
        const name = unitId.replace(/\.service$/, "");
        const isEdgeWisp =
          unitId === "abulxt-edge-wisp.service" ||
          unitId === "abulxt-edge-wisp-green.service" ||
          unitId === "abulxt-edge-router.service";
        const conns = isEdgeWisp && rtConnsActive != null ? Math.max(rtConnsActive, Number(pTele.conns || 0)) : (pTele.conns ?? 0);
        const mbps = isEdgeWisp && rtLiveMbps != null ? rtLiveMbps : (pTele.mbps ?? 0);
        const cpuPct = proc ? Number(proc.cpuPct.toFixed(1)) : 0;
        const diskMBs = pTele.diskMBs ?? 0;
        const ioDelayMs = pTele.ioDelayMs ?? 0;
        const rttMs = pTele.rttMs ?? null;
        const fds = pTele.fds ?? null;
        const bottleneck = classifyServiceBottleneck({
          status,
          cpuPct,
          memMb,
          edgeMemTotalBytes,
          ioDelayMs,
          rttMs,
          fds,
        });

        rows.push({
          id: rowId++,
          name,
          unit: unitId,
          scope: EDGE_HOST,
          mode: "systemd",
          pid: mainPid > 0 ? mainPid : null,
          uptime: proc?.etime || (activeState === "active" ? "up" : "-"),
          restarts: Number.parseInt(props.NRestarts, 10) || 0,
          status,
          cpuPct,
          memMb: Number(memMb.toFixed(1)),
          conns,
          mbps,
          diskMBs,
          ioDelayMs,
          rttMs,
          fds,
          ctId: "201",
          storageBytes: matchServiceStorageBytes(name, serviceStorage?.groups),
          backup: edgeBackupObj,
          bottleneck,
          endpoint: EDGE_HOST,
        });
      }
    }
  }

  const visibleRows = filterStandbyEdgeUnits(rows);
  if (visibleRows.length !== rows.length) {
    rows.length = 0;
    visibleRows.forEach((r, idx) => {
      r.id = idx;
      rows.push(r);
    });
  }

  const serverUptime = {
    edge: edgeUptimeSec !== null ? { seconds: edgeUptimeSec, formatted: formatDurationSeconds(edgeUptimeSec) } : null,
  };
  const onlineCount = rows.filter((r) => r.status === "online").length;
  const byScope = {};
  for (const r of rows) {
    const sc = r.scope || "unknown";
    if (!byScope[sc]) {
      byScope[sc] = { services: 0, online: 0, cpuPct: 0, memMb: 0, conns: 0, mbps: 0, diskMBs: 0, restarts: 0 };
    }
    byScope[sc].services += 1;
    if (r.status === "online") byScope[sc].online += 1;
    byScope[sc].cpuPct = Number((byScope[sc].cpuPct + (Number(r.cpuPct) || 0)).toFixed(1));
    byScope[sc].memMb = Number((byScope[sc].memMb + (Number(r.memMb) || 0)).toFixed(1));
    byScope[sc].conns += Number(r.conns) || 0;
    byScope[sc].mbps = Number((byScope[sc].mbps + (Number(r.mbps) || 0)).toFixed(2));
    byScope[sc].diskMBs = Number((byScope[sc].diskMBs + (Number(r.diskMBs) || 0)).toFixed(2));
    byScope[sc].restarts += Number(r.restarts) || 0;
  }
  const totals = {
    services: rows.length,
    online: onlineCount,
    stopped: rows.length - onlineCount,
    cpuPct: Number(rows.reduce((acc, r) => acc + (Number(r.cpuPct) || 0), 0).toFixed(1)),
    memMb: Number(rows.reduce((acc, r) => acc + (Number(r.memMb) || 0), 0).toFixed(1)),
    conns: rows.reduce((acc, r) => acc + (Number(r.conns) || 0), 0),
    mbps: Number(rows.reduce((acc, r) => acc + (Number(r.mbps) || 0), 0).toFixed(2)),
    diskMBs: Number(rows.reduce((acc, r) => acc + (Number(r.diskMBs) || 0), 0).toFixed(2)),
    restarts: rows.reduce((acc, r) => acc + (Number(r.restarts) || 0), 0),
    byScope,
  };

  return {
    ok: !remoteError || rows.length > 0,
    count: rows.length,
    remoteError,
    serverUptime,
    clientPingMs,
    hostUsage: { edge: edgeHost },
    ctMetrics,
    backupStatus,
    serviceStorage,
    totals,
    rows,
    table: renderPm2Table(rows, { width, color, edgeHost, serverUptime, clientPingMs, ctMetrics, backupStatus, serviceStorage }),
  };
}

async function sampleLocalHostMetrics() {
  const snap = () =>
    os.cpus().map((c) => {
      const t = c.times;
      const idle = t.idle;
      const total = t.user + t.nice + t.sys + t.idle + t.irq;
      return { idle, total };
    });
  const s1 = snap();
  await new Promise((r) => setTimeout(r, 150));
  const s2 = snap();
  let dIdle = 0;
  let dTotal = 0;
  for (let i = 0; i < Math.min(s1.length, s2.length); i++) {
    dIdle += Math.max(0, s2[i].idle - s1[i].idle);
    dTotal += Math.max(0, s2[i].total - s1[i].total);
  }
  const cpuPct = dTotal > 0 ? Number((((dTotal - dIdle) / dTotal) * 100).toFixed(1)) : 0;
  const memTotalBytes = os.totalmem();
  const memAvailBytes = os.freemem();
  const memUsedBytes = Math.max(0, memTotalBytes - memAvailBytes);
  const memPct = memTotalBytes > 0 ? Number(((memUsedBytes / memTotalBytes) * 100).toFixed(1)) : 0;
  return {
    uptimeSec: Math.floor(os.uptime()),
    system: {
      cpuPct,
      cores: s2.length || 1,
      loadAvg: os.loadavg().map((v) => Number(v.toFixed(2))),
      memTotalBytes,
      memUsedBytes,
      memAvailBytes,
      memPct,
      swapTotalBytes: 0,
      swapUsedBytes: 0,
      diskTotalBytes: null,
      diskUsedBytes: null,
      diskPct: null,
      psi: null,
    },
  };
}

function buildOverallSummary(data, runtime) {
  const now = data?.now || {};
  const peak = data?.peak24h || {};
  const totals = data?.totals || {};
  const clients = data?.clients || {};
  const downBps = Number(now.downBps || 0);
  const upBps = Number(now.upBps || 0);
  const rtConns = runtime?.connections || {};
  const rtStreams = runtime?.streams || {};
  const rtBytes = runtime?.bytes || {};
  const rtRef = runtime?.refused || {};
  const rtBlk = runtime?.blocked || {};
  const rtThr = runtime?.throttled || {};
  return {
    downBps,
    upBps,
    combinedBps: downBps + upBps,
    activeSessions: now.sessionsActive ?? rtConns.active ?? 0,
    activeStreams: now.streamsActive ?? rtStreams.active ?? 0,
    peak24hBps: Number(peak.bps || 0),
    byodDomains: data?.byodDomains ?? 0,
    clientsToday: clients.today ?? 0,
    clients30d: clients.d30 ?? 0,
    speedtestAllBytes: data?.speedtest?.all ?? data?.speedtestBytes ?? 0,
    totals: {
      h5Bytes: Number(totals.h5?.bytes || 0),
      h5Sessions: Number(totals.h5?.sessions || 0),
      d7Bytes: Number(totals.d7?.bytes || 0),
      d7Sessions: Number(totals.d7?.sessions || 0),
      d30Bytes: Number(totals.d30?.bytes || 0),
      d30Sessions: Number(totals.d30?.sessions || 0),
      allBytes: Number(totals.all?.bytes || 0),
      allSessions: Number(totals.all?.sessions || 0),
    },
    runtime: runtime
      ? {
          uptimeSeconds: runtime.uptimeSeconds ?? null,
          connectionsActive: rtConns.active ?? 0,
          connectionsTotal: rtConns.total ?? 0,
          streamsActive: rtStreams.active ?? 0,
          streamsTotal: rtStreams.total ?? 0,
          bytesIn: rtBytes.in ?? 0,
          bytesOut: rtBytes.out ?? 0,
          bytesTotal: Number(rtBytes.in || 0) + Number(rtBytes.out || 0),
          httpReplies: rtConns.httpReplies ?? 0,
          refusedTotal:
            Number(rtRef.connectionRate || 0) +
            Number(rtRef.connectionLimit || 0) +
            Number(rtRef.reputation || 0),
          blockedTotal: Number(rtBlk.filter || 0) + Number(rtBlk.egress || 0),
          throttledTotal:
            Number(rtThr.source || 0) +
            Number(rtThr.dest || 0) +
            Number(rtThr.syns || 0) +
            Number(rtThr.lookups || 0),
          queuePauses: Number(runtime?.queueBudget?.pauses || 0),
        }
      : null,
  };
}

export function renderStatsDashboard(data, meta = {}) {
  const width = getTermWidth(meta.width ?? null);
  const theme = createTheme(shouldUseColor({ color: meta.color ?? null }));
  const now = data.now || {};
  const peak = data.peak24h || {};
  const totals = data.totals || {};
  const clients = data.clients || {};
  const sys = meta.system || null;
  const proc = meta.process || null;
  const rt = meta.runtime || (data.connections || data.streams || data.bytes ? data : null);
  const barW = width >= 110 ? 16 : width >= 82 ? 12 : 8;

  const headerLines = [];
  if (meta.serverUptime || meta.serviceUptime) {
    headerLines.push(
      `${theme.gray("Server Uptime:")} ${theme.white(meta.serverUptime?.formatted || "n/a")}  ${theme.darkGray("│")}  ${theme.gray("holyWisp Service Uptime:")} ${theme.cyan(meta.serviceUptime?.formatted || "n/a")}`,
    );
  }
  if (sys) {
    const cpuPct = Number(sys.cpuPct ?? 0);
    const loadStr = Array.isArray(sys.loadAvg) ? sys.loadAvg.map((v) => Number(v).toFixed(2)).join("/") : "n/a";
    let cpuLine = `Host CPU:  ${renderBar(cpuPct, barW, theme)} ${theme.pctColor(cpuPct)(`${cpuPct.toFixed(1)}%`)} ${theme.gray(`(${sys.cores ?? "?"} cores, load ${loadStr})`)}`;
    if (sys.psi) {
      cpuLine += ` ${theme.darkGray("|")} PSI cpu=${Number(sys.psi.cpu ?? 0).toFixed(2)} io=${Number(sys.psi.io ?? 0).toFixed(2)} mem=${Number(sys.psi.memory ?? 0).toFixed(2)}`;
    }
    headerLines.push(cpuLine);

    const memPct = Number(sys.memPct ?? 0);
    let memLine = `Host Mem:  ${renderBar(memPct, barW, theme)} ${theme.pctColor(memPct)(`${memPct.toFixed(1)}%`)} ${theme.gray(`${formatBytes(sys.memUsedBytes)} / ${formatBytes(sys.memTotalBytes)}`)}`;
    if (sys.swapTotalBytes > 0) {
      memLine += ` ${theme.darkGray("|")} Swap ${formatBytes(sys.swapUsedBytes)}/${formatBytes(sys.swapTotalBytes)}`;
    }
    if (sys.diskTotalBytes > 0) {
      memLine += ` ${theme.darkGray("|")} Disk /: ${formatBytes(sys.diskUsedBytes)}/${formatBytes(sys.diskTotalBytes)} (${Number(sys.diskPct ?? 0).toFixed(1)}%)`;
    }
    headerLines.push(memLine);

    if (sys.net || sys.diskIo || sys.ping) {
      const extras = [];
      if (sys.net) {
        extras.push(`Net ↓${Number(sys.net.rxMbps ?? 0).toFixed(1)} ↑${Number(sys.net.txMbps ?? 0).toFixed(1)} Mbps`);
      }
      if (sys.diskIo) {
        extras.push(`IO R${Number(sys.diskIo.readMBs ?? 0).toFixed(1)} W${Number(sys.diskIo.writeMBs ?? 0).toFixed(1)} MB/s (${Math.round(Number(sys.diskIo.iops ?? 0))} IOPS)`);
      }
      const p = sys.ping || {};
      const pParts = [];
      if (meta.clientPingMs != null) pParts.push(`edge ${fmtRtt(meta.clientPingMs)}`);
      if (p.dbMs != null) pParts.push(`db ${fmtRtt(p.dbMs)}`);
      if (p.wanMs != null) pParts.push(`wan ${fmtRtt(p.wanMs)}`);
      if (pParts.length) extras.push(`Ping ${pParts.join(" ")}`);
      if (extras.length) headerLines.push(theme.gray(extras.join("  |  ")));
    }
  }
  if (proc) {
    const memParts = [];
    if (proc.rssBytes != null) memParts.push(`${formatBytes(proc.rssBytes)} RSS`);
    if (proc.cgroupBytes != null) memParts.push(`${formatBytes(proc.cgroupBytes)} cgroup`);
    const memStr = memParts.length > 0 ? memParts.join(" / ") : "n/a";
    const extras = [];
    if (proc.threads != null) extras.push(`Threads ${proc.threads}`);
    if (proc.fds != null) extras.push(`FDs ${proc.fds}`);
    if (proc.rttMs != null) extras.push(`Ping ${fmtRtt(proc.rttMs)}`);
    headerLines.push(
      `holyWisp:  CPU ${theme.pctColor(Number(proc.cpuPct ?? 0), 80, 150)(`${Number(proc.cpuPct ?? 0).toFixed(1)}%`)} ${theme.darkGray("|")} Mem ${theme.white(memStr)}${extras.length ? ` ${theme.darkGray("|")} ${theme.gray(extras.join(" | "))}` : ""}`,
    );
  }
  if (meta.backupStatus) {
    headerLines.push(formatBackupSummaryLine(meta.backupStatus, theme, { width, compact: false, nowMs: meta.nowMs ?? Date.now() }));
  }

  const sections = [
    renderBox({
      title: "holyWisp Backbone Telemetry (wisp.baby parity)",
      subtitle: sys?.bottleneck || "",
      lines: headerLines,
      width,
      theme,
      tone: sys?.bottleneck ? bottleneckTone(sys.bottleneck) : "cyan",
    }),
  ];

  if (data.now || data.totals) {
    const combinedBps = Number(now.downBps || 0) + Number(now.upBps || 0);
    const speedtestBytes = data.speedtest?.all ?? data.speedtestBytes ?? 0;
    const tLines = [
      `Down: ${theme.green(formatBps(now.downBps))}  ${theme.darkGray("|")}  Up: ${theme.blue(formatBps(now.upBps))}  ${theme.darkGray("|")}  Combined: ${theme.bold(theme.cyan(formatBps(combinedBps)))}  ${theme.darkGray("|")}  Sessions: ${theme.white(now.sessionsActive ?? 0)}  ${theme.darkGray("|")}  Streams: ${theme.white(now.streamsActive ?? 0)}`,
      `24h Peak: ${theme.magenta(formatBps(peak.bps))}  ${theme.darkGray("|")}  BYOD Domains: ${theme.white(data.byodDomains ?? 0)}  ${theme.darkGray("|")}  Clients (today/30d): ${clients.today ?? 0}/${clients.d30 ?? 0}  ${theme.darkGray("|")}  Speedtest: ${formatBytes(speedtestBytes)}`,
      `Totals: 5h ${formatBytes(totals.h5?.bytes)} (${totals.h5?.sessions ?? 0} sess) | 7d ${formatBytes(totals.d7?.bytes)} (${totals.d7?.sessions ?? 0} sess) | 30d ${formatBytes(totals.d30?.bytes)} (${totals.d30?.sessions ?? 0} sess) | All ${formatBytes(totals.all?.bytes)} (${totals.all?.sessions ?? 0} sess)`,
    ];
    const edgeTail = data.tail?.sites?.edge;
    const tailArr = Array.isArray(edgeTail)
      ? edgeTail
      : Array.isArray(edgeTail?.bps)
        ? edgeTail.bps
        : Array.isArray(edgeTail?.downBps)
          ? edgeTail.downBps
          : null;
    if (tailArr && tailArr.length >= 2) {
      const sparkW = Math.max(16, Math.min(64, width - 20));
      tLines.push(`Live Trend: ${renderSparkline(tailArr, sparkW, theme, { colorFn: theme.cyan })}`);
    }
    sections.push(renderBox({ title: "Overall Traffic", lines: tLines, width, theme, tone: "green" }));
  }

  if (rt) {
    const c = rt.connections || {};
    const ws = c.webSocket || {};
    const wt = c.webTransport || {};
    const st = rt.streams || {};
    const b = rt.bytes || {};
    const ref = rt.refused || {};
    const blk = rt.blocked || {};
    const thr = rt.throttled || {};
    const qb = rt.queueBudget || {};
    const refSum = Number(ref.connectionRate || 0) + Number(ref.connectionLimit || 0) + Number(ref.reputation || 0);
    const blkSum = Number(blk.filter || 0) + Number(blk.egress || 0);
    const thrSum = Number(thr.source || 0) + Number(thr.dest || 0) + Number(thr.syns || 0) + Number(thr.lookups || 0);
    const defTone = refSum > 50 || blkSum > 100 || thrSum > 50 ? theme.yellow : theme.green;
    const rLines = [
      `Conns:   ${theme.cyan(`${c.active ?? 0}`)} active / ${c.total ?? 0} total (WS ${ws.active ?? 0}/${ws.total ?? 0}, WT ${wt.active ?? 0}/${wt.total ?? 0}) | HTTP Replies: ${c.httpReplies ?? 0}`,
      `Streams: ${theme.magenta(`${st.active ?? 0}`)} active / ${st.total ?? 0} total | Bytes: in ${formatBytes(b.in)} / out ${formatBytes(b.out)} (total ${formatBytes(Number(b.in || 0) + Number(b.out || 0))})`,
      `Defense: ${defTone(`refused ${refSum}`)} (rate ${ref.connectionRate ?? 0}, lim ${ref.connectionLimit ?? 0}, rep ${ref.reputation ?? 0}) | blocked ${blkSum} (filter ${blk.filter ?? 0}, egress ${blk.egress ?? 0}) | throttled ${thrSum} | pauses ${qb.pauses ?? 0}`,
    ];
    sections.push(renderBox({ title: "Overall Runtime (since service start)", lines: rLines, width, theme, tone: "blue" }));
  }

  if (Array.isArray(data.sites) && data.sites.length > 0) {
    const sLines = data.sites.map((s) => {
      const badge = s.up ? theme.badge("UP", "ok") : theme.badge("DOWN", "error");
      return `${theme.bold(s.site)} (${s.city || "-"}, ${s.country || "-"}) ${badge} down=${theme.green(formatBps(s.downBps))} up=${theme.blue(formatBps(s.upBps))} sess=${s.sessionsActive ?? 0} streams=${s.streamsActive ?? 0}`;
    });
    sections.push(renderBox({ title: "Sites", lines: sLines, width, theme, tone: "cyan" }));
  }

  if (Array.isArray(data.domains) && data.domains.length > 0) {
    const dTotals = data.domainTotals || {};
    const items = data.domains.map((d, idx) => {
      const tot = dTotals[d.key]?.all?.bytes ?? dTotals[d.key]?.d30?.bytes ?? 0;
      const comb = Number(d.downBps || 0) + Number(d.upBps || 0);
      return {
        label: d.label || d.key,
        value: comb,
        valueLabel: formatBps(comb),
        colorFn: theme.seriesPalette[idx % theme.seriesPalette.length],
        extra: width >= 92 ? theme.gray(`sess=${d.sessionsActive ?? 0} tot=${formatBytes(tot)}`) : theme.gray(`s=${d.sessionsActive ?? 0}`),
      };
    });
    sections.push(
      renderBox({
        title: "Domains",
        lines: renderHorizontalBarChart({ items, width: width - 4, theme }),
        width,
        theme,
        tone: "magenta",
      }),
    );
  }

  return sections.join("\n");
}

export async function fetchWispStats({
  url = "https://wisp.baby/live",
  localPort = null,
  timeoutMs = 8000,
  width = null,
  color = null,
} = {}) {
  const targetUrl = localPort ? `http://127.0.0.1:${Number(localPort)}/stats` : url;
  const t0 = Date.now();
  try {
    const [resp, teleRes] = await Promise.all([
      fetch(targetUrl, { signal: AbortSignal.timeout(timeoutMs) }),
      localPort
        ? sampleLocalHostMetrics().catch(() => null)
        : fetchEdgeTelemetry({ wantProcs: false, wantPings: true, timeoutMs: 8000 }),
    ]);
    const raw = await resp.text();
    if (!resp.ok) {
      return { ok: false, url: targetUrl, status: resp.status, error: `HTTP ${resp.status}: ${raw.slice(0, 200)}` };
    }
    const data = JSON.parse(raw);
    let serverUptime = null;
    let serviceUptime = null;
    let system = null;
    let procStats = null;
    let runtime = !data.now && (data.connections || data.streams || data.bytes) ? data : null;
    let clientPingMs = null;
    let backupStatus = null;

    if (localPort && teleRes) {
      if (Number.isFinite(teleRes.uptimeSec)) {
        serverUptime = { seconds: teleRes.uptimeSec, formatted: formatDurationSeconds(teleRes.uptimeSec) };
      }
      system = teleRes.system || null;
      if (data.uptimeSeconds != null) {
        const sSec = Math.floor(Number(data.uptimeSeconds));
        if (Number.isFinite(sSec)) serviceUptime = { seconds: sSec, formatted: formatDurationSeconds(sSec) };
      }
    } else if (teleRes?.ok) {
      serverUptime = teleRes.serverUptime || null;
      system = teleRes.system || null;
      procStats = teleRes.process || null;
      clientPingMs = teleRes.clientPingMs ?? null;
      backupStatus = teleRes.backupStatus || null;
      if (teleRes.runtime) runtime = teleRes.runtime;
      const svcSec = procStats?.uptimeSec ?? runtime?.uptimeSeconds;
      if (Number.isFinite(svcSec)) {
        serviceUptime = { seconds: Math.floor(svcSec), formatted: formatDurationSeconds(svcSec) };
      }
    }

    const overall = buildOverallSummary(data, runtime);
    return {
      ok: true,
      url: targetUrl,
      latencyMs: Date.now() - t0,
      clientPingMs,
      serverUptime,
      serviceUptime,
      system,
      process: procStats,
      runtime,
      backupStatus,
      overall,
      data,
      formatted: renderStatsDashboard(data, {
        serverUptime,
        serviceUptime,
        system,
        process: procStats,
        runtime,
        clientPingMs,
        backupStatus,
        width,
        color,
      }),
    };
  } catch (err) {
    return {
      ok: false,
      url: targetUrl,
      latencyMs: Date.now() - t0,
      error: err?.message || String(err),
    };
  }
}

export async function edgeStatus({ includeSites = true, checkUrls = true } = {}) {
  const t0 = Date.now();
  const cmd = [
    "echo '===UNITS==='",
    ...CORE_EDGE_UNITS.map((u) => {
      if (u === "abulxt-edge-wisp.service") {
        return `if systemctl is-active --quiet abulxt-edge-wisp-green.service && ! systemctl is-active --quiet abulxt-edge-wisp.service; then echo "${u}:active"; else echo "${u}:$(systemctl is-active ${u} 2>/dev/null || true)"; fi`;
      }
      return `echo "${u}:$(systemctl is-active ${u} 2>/dev/null || true)"`;
    }),
    "echo '===VERSION==='",
    `${EDGE_HOLYWISP_BIN} --version 2>&1 || true`,
    ...(includeSites ? ["echo '===SITES==='", "ls -1 /etc/holywisp/sites-enabled/ 2>/dev/null || true"] : []),
  ].join("\n");

  const sshRes = await sshRun(EDGE_HOST, cmd, 10_000);
  const sshLatencyMs = Date.now() - t0;
  if (!sshRes.ok) {
    return formatFailureReport({
      stage: "edge-status",
      command: `ssh ${EDGE_HOST}`,
      exitCode: sshRes.exitCode,
      durationMs: sshLatencyMs,
      stdout: sshRes.stdout,
      stderr: sshRes.stderr,
      category: "deploy",
    });
  }

  const sections = {};
  let cur = null;
  for (const line of sshRes.stdout.split("\n")) {
    const m = /^===([A-Z]+)===$/.exec(line.trim());
    if (m) {
      cur = m[1];
      sections[cur] = [];
    } else if (cur && line.trim()) {
      sections[cur].push(line.trim());
    }
  }

  const units = {};
  for (const line of sections.UNITS || []) {
    const [u, st] = line.split(":");
    if (u) units[u] = st || "unknown";
  }

  const sites = (sections.SITES || []).sort();
  const version = (sections.VERSION || []).join(" ");
  let healthChecks = [];
  if (checkUrls) {
    healthChecks = await probeUrls([
      "https://wisp.baby/live",
      "https://holywisp.fracit.al/health",
      "https://fracit.al/",
      "https://stomp.fracit.al/",
      "https://vibeos.fracit.al/",
    ]);
  }

  return {
    ok: true,
    host: EDGE_HOST,
    sshLatencyMs,
    holywispVersion: version,
    units,
    enabledSites: sites,
    healthChecks,
  };
}

export async function serviceControl({ service, action = "status", validateFirst = true }) {
  const allowedActions = new Set(["status", "start", "stop", "restart", "reload"]);
  if (!allowedActions.has(action)) {
    throw new Error(`Invalid action '${action}'. Use: status, start, stop, restart, reload.`);
  }
  const unit = resolveUnitName(service);

  if (isRbacClientMode()) {
    if (unit !== "abulxt-edge-wisp.service" && unit !== "abulxt-edge-router.service") {
      return { ok: false, unit, action, error: `RBAC tenant mode only supports status/reload/restart for holywisp (not '${unit}').` };
    }
    if (action === "status") {
      return rbacStats();
    }
    if (action === "reload" || action === "restart") {
      return rbacSiteRestart();
    }
    return { ok: false, unit, action, error: `RBAC tenant mode does not allow '${action}' on holywisp.` };
  }

  if (unit === "abulxt-edge-wisp.service" && validateFirst && (action === "restart" || action === "reload")) {
    const check = await configTest({ target: "edge" });
    if (!check.ok) {
      return {
        ok: false,
        unit,
        action,
        abortedBeforeAction: true,
        error: "Edge config validation failed before reload/restart.",
        ...check,
      };
    }
  }

  let remoteCmd;
  if (action === "status") {
    remoteCmd =
      unit === "abulxt-edge-wisp.service"
        ? `TARGET=${shQuote(unit)}; if systemctl is-active --quiet abulxt-edge-wisp-green.service && ! systemctl is-active --quiet abulxt-edge-wisp.service; then TARGET="abulxt-edge-wisp-green.service"; fi; systemctl show "$TARGET" -p Id -p ActiveState -p SubState -p MainPID -p MemoryCurrent -p NRestarts`
        : `systemctl show ${shQuote(unit)} -p Id -p ActiveState -p SubState -p MainPID -p MemoryCurrent -p NRestarts`;
  } else if (action === "reload" && unit === "abulxt-edge-wisp.service") {
    remoteCmd = `TARGET=${shQuote(unit)}; if systemctl is-active --quiet abulxt-edge-wisp-green.service && ! systemctl is-active --quiet abulxt-edge-wisp.service; then TARGET="abulxt-edge-wisp-green.service"; fi; systemctl kill -s HUP "$TARGET" && systemctl show "$TARGET" -p Id -p ActiveState -p SubState -p MainPID -p MemoryCurrent -p NRestarts`;
  } else if (action === "restart" && unit === "abulxt-edge-wisp.service") {
    remoteCmd = buildBlueGreenReplaceCmd({});
  } else {
    remoteCmd = `systemctl ${action} ${shQuote(unit)} && systemctl show ${shQuote(unit)} -p Id -p ActiveState -p SubState -p MainPID -p MemoryCurrent -p NRestarts`;
  }

  const res = await sshRun(EDGE_HOST, remoteCmd, 45_000);
  if (!res.ok) {
    const logTailRes = await sshRun(EDGE_HOST, `journalctl -u ${shQuote(unit)} -n 25 --no-pager`, 8000);
    const fail = {
      ...formatFailureReport({
        stage: `service-${action}`,
        command: `systemctl ${action} ${unit}`,
        exitCode: res.exitCode,
        durationMs: res.durationMs,
        stdout: res.stdout,
        stderr: `${res.stderr}\n${logTailRes.stdout || ""}`,
        category: "systemd",
      }),
      unit,
      action,
      journalTail: tailLines(logTailRes.stdout, 25),
    };
    if (action !== "status") {
      await recordEdgeAudit({ action: `service_${action}`, target: unit, ok: false, summary: fail.summary });
    }
    return fail;
  }

  const props = {};
  for (const l of res.stdout.split("\n")) {
    const eq = l.indexOf("=");
    if (eq > 0) props[l.slice(0, eq)] = l.slice(eq + 1).trim();
  }

  if (action !== "status") {
    await recordEdgeAudit({
      action: `service_${action}`,
      target: unit,
      ok: true,
      summary: `${action} -> ${props.ActiveState}/${props.SubState} (pid=${props.MainPID || "-"})`,
    });
  }

  return {
    ok: true,
    host: EDGE_HOST,
    unit,
    action,
    durationMs: res.durationMs,
    activeState: props.ActiveState,
    subState: props.SubState,
    mainPid: Number.parseInt(props.MainPID, 10) || null,
    restarts: Number.parseInt(props.NRestarts, 10) || 0,
    memoryMb:
      Number.isFinite(Number(props.MemoryCurrent)) && Number(props.MemoryCurrent) < 1e14
        ? Number((Number(props.MemoryCurrent) / (1024 * 1024)).toFixed(1))
        : null,
  };
}

export async function configTest({ target = "edge", configPath } = {}) {
  const t0 = Date.now();
  if (target === "local") {
    const bin = fs.existsSync(HOLYWISP_RELEASE_BIN) ? HOLYWISP_RELEASE_BIN : "holywisp";
    // The repo ships two layouts: deploy/holywisp.conf is the server config (key = value),
    // deploy/etc/holywisp/holywisp.nginx.conf is the OpenResty-style edge layout. The nginx
    // one is the one that exists in the edge layout, so it is the default.
    const defaultCfg = fs.existsSync(path.join(HOLYWISP_REPO, "deploy/etc/holywisp/holywisp.nginx.conf"))
      ? path.join(HOLYWISP_REPO, "deploy/etc/holywisp/holywisp.nginx.conf")
      : path.join(HOLYWISP_REPO, "deploy/holywisp.conf");
    const cfg = configPath ? path.resolve(configPath) : defaultCfg;
    // A .conf ending does not say which parser it wants. The nginx layout is the one that
    // lives under an etc/holywisp path or carries "nginx" in its name.
    const isNginx = cfg.includes("nginx") || cfg.includes(`${path.sep}etc${path.sep}holywisp${path.sep}`);
    const args = isNginx ? ["-t", "--nginx-config", cfg] : ["-t", "--config", cfg];
    const res = await runCommand(bin, args, { timeoutMs: 15_000 });
    if (!res.ok) {
      return formatFailureReport({
        stage: "config-test",
        command: [bin, ...args],
        exitCode: res.exitCode,
        durationMs: res.durationMs,
        stdout: res.stdout,
        stderr: res.stderr,
        category: "config",
      });
    }
    return { ok: true, target, configPath: cfg, durationMs: res.durationMs, output: (res.stdout || res.stderr).trim() };
  }

  if (target === "infra") {
    const script = path.join(INFRA_REPO, "scripts/check-holywisp-configs.sh");
    const res = await runCommand(script, [], { cwd: INFRA_REPO, timeoutMs: 60_000 });
    if (!res.ok) {
      return formatFailureReport({
        stage: "config-test-infra",
        command: script,
        exitCode: res.exitCode,
        durationMs: res.durationMs,
        stdout: res.stdout,
        stderr: res.stderr,
        category: "config",
      });
    }
    return { ok: true, target, durationMs: res.durationMs, output: tailLines(res.stdout, 20).join("\n") };
  }

  const remoteCfg = configPath || EDGE_NGINX_CONF;
  const res = await sshRun(
    EDGE_HOST,
    `${LOAD_ENV_SH}; ${EDGE_HOLYWISP_BIN} -t --nginx-config ${shQuote(remoteCfg)}`,
    15_000,
  );
  if (!res.ok) {
    return formatFailureReport({
      stage: "config-test-edge",
      command: `${EDGE_HOLYWISP_BIN} -t --nginx-config ${remoteCfg}`,
      exitCode: res.exitCode,
      durationMs: res.durationMs,
      stdout: res.stdout,
      stderr: res.stderr,
      category: "config",
    });
  }
  return {
    ok: true,
    target: "edge",
    configPath: remoteCfg,
    durationMs: Date.now() - t0,
    output: tailLines(`${res.stdout}\n${res.stderr}`, 10).join("\n"),
  };
}

async function readEdgeConfigRaw({ file, _sshRun = sshRun } = {}) {
  if (file === EDGE_MAIN_CONF || file === "abulxt/holywisp.conf") {
    const res = await _sshRun(EDGE_HOST, `cat ${shQuote(EDGE_MAIN_CONF)}`, 8000);
    if (!res.ok) return { ok: false, error: res.stderr || `Failed to read ${EDGE_MAIN_CONF}` };
    return { ok: true, path: EDGE_MAIN_CONF, rel: null, isEnv: false, content: res.stdout };
  }
  const rel = validateEdgeRelPath(file);
  const full = `/etc/holywisp/${rel}`;
  const res = await _sshRun(EDGE_HOST, `cat ${shQuote(full)}`, 8000);
  if (!res.ok) {
    return { ok: false, path: full, error: res.stderr || `Failed to read ${full}` };
  }
  return { ok: true, path: full, rel, isEnv: rel.endsWith(".env"), content: res.stdout };
}

export async function configRead({ file, _sshRun = sshRun } = {}) {
  if (isRbacClientMode()) {
    if (!file) {
      return rbacSiteList();
    }
    const clean = validateEdgeRelPath(file);
    if (!clean.startsWith("sites-available/") || !clean.endsWith(".conf")) {
      return { ok: false, error: "RBAC tenant mode can only read sites-available/<site>.conf" };
    }
    return rbacSiteRead({ site: path.basename(clean, ".conf") });
  }
  if (!file) {
    const res = await _sshRun(
      EDGE_HOST,
      "find /etc/holywisp -maxdepth 3 \\( -type f -o -type l \\) | sort; echo '===MAIN==='; head -n 120 /etc/abulxt/holywisp.conf 2>/dev/null || true",
      10_000,
    );
    if (!res.ok) {
      return { ok: false, error: res.stderr || "Failed to list /etc/holywisp/" };
    }
    const [filesPart = "", mainPart = ""] = res.stdout.split("===MAIN===\n");
    const files = filesPart.split("\n").map((s) => s.trim()).filter(Boolean);
    return { ok: true, root: "/etc/holywisp", files, mainConfig: EDGE_MAIN_CONF, mainPreview: mainPart.trimEnd() };
  }

  const raw = await readEdgeConfigRaw({ file, _sshRun });
  if (!raw.ok) return raw;
  if (raw.isEnv) {
    const redacted = redactEnvContent(raw.content);
    return {
      ok: true,
      path: raw.path,
      content: redacted.content,
      redacted: redacted.redacted,
      redactedCount: redacted.redactedCount,
      redactedKeys: redacted.redactedKeys,
      redactionSummary: redacted.redactionSummary,
    };
  }
  return { ok: true, path: raw.path, content: raw.content };
}

export async function configApply({ file, content, dryRun = false, enable = null, reload = true, _sshRun = sshRun, _skipAudit = false } = {}) {
  if (typeof content !== "string" || !content.length) {
    throw new Error("`content` must be a non-empty config string.");
  }
  const rel = validateEdgeRelPath(file);
  const isEnv = rel.endsWith(".env");
  if (isRbacClientMode()) {
    if (!rel.startsWith("sites-available/") || !rel.endsWith(".conf")) {
      return { ok: false, error: "RBAC tenant mode can only modify sites-available/<site>.conf" };
    }
    return rbacSiteUpsert({
      site: path.basename(rel, ".conf"),
      content,
      dryRun,
      enable: enable ?? true,
      reload,
    });
  }
  if (isEnv) {
    const envCheck = validateEnvContent(content);
    if (!envCheck.ok) {
      return {
        ok: false,
        stage: dryRun ? "config-apply-dry-run" : "config-apply",
        category: "config",
        targetPath: `/etc/holywisp/${rel}`,
        summary: envCheck.error,
        error: envCheck.error,
      };
    }
  }
  const dest = `/etc/holywisp/${rel}`;

  if (dryRun) {
    const siteBase = rel.startsWith("sites-available/") && rel.endsWith(".conf") ? path.basename(rel, ".conf") : null;
    const enableCmd =
      enable === true && siteBase
        ? `ln -sfn "$STAGE/${rel}" "$STAGE/sites-enabled/${siteBase}.conf"`
        : enable === false && siteBase
          ? `rm -f "$STAGE/sites-enabled/${siteBase}.conf"`
          : "";
    const res = await _sshRun(
      EDGE_HOST,
      [
        "set -euo pipefail",
        "STAGE=$(mktemp -d)",
        "trap 'rm -rf \"$STAGE\"' EXIT",
        "cp -a /etc/holywisp/. \"$STAGE/\"",
        "for l in \"$STAGE/sites-enabled\"/*; do [ -L \"$l\" ] && ln -sfn \"$STAGE/sites-available/$(basename \"$l\")\" \"$l\"; done",
        `mkdir -p "$(dirname "$STAGE/${rel}")"`,
        `cat > "$STAGE/${rel}"`,
        enableCmd,
        `find "$STAGE" -type f -name '*.conf' -exec sed -i "s|/etc/holywisp/|$STAGE/|g" {} +`,
        buildLoadEnvSh('"$STAGE"', { failOnExportError: true }),
        `${EDGE_HOLYWISP_BIN} -t --nginx-config "$STAGE/holywisp.conf"`,
      ]
        .filter(Boolean)
        .join("\n"),
      20_000,
      { input: content },
    );
    if (!res.ok) {
      return formatFailureReport({
        stage: "config-apply-dry-run",
        command: `${EDGE_HOLYWISP_BIN} -t (staged ${rel})`,
        exitCode: res.exitCode,
        durationMs: res.durationMs,
        stdout: res.stdout,
        stderr: res.stderr,
        category: "config",
      });
    }
    return {
      ok: true,
      dryRun: true,
      targetPath: dest,
      validationOutput: tailLines(`${res.stdout}\n${res.stderr}`, 10).join("\n"),
    };
  }

  const siteBase = rel.startsWith("sites-available/") && rel.endsWith(".conf") ? path.basename(rel, ".conf") : null;
  const linkPath = siteBase ? `/etc/holywisp/sites-enabled/${siteBase}.conf` : "";
  let symlinkCmd = "";
  if (enable === true && siteBase) {
    symlinkCmd = `ln -sfn ${shQuote(dest)} ${shQuote(linkPath)}`;
  } else if (enable === false && siteBase) {
    symlinkCmd = `rm -f ${shQuote(linkPath)}`;
  }
  const defaultMode = isEnv ? "0600" : "0640";

  const applyScript = [
    "set -euo pipefail",
    `DEST=${shQuote(dest)}`,
    'PREV="${DEST}.prev"',
    'NEW="${DEST}.new"',
    `LINK=${shQuote(linkPath)}`,
    'HAD_PREV=0',
    'HAD_LINK=0',
    'if [ -f "$DEST" ]; then cp -a "$DEST" "$PREV"; HAD_PREV=1; fi',
    'if [ -n "$LINK" ] && [ -L "$LINK" ]; then HAD_LINK=1; fi',
    'mkdir -p "$(dirname "$DEST")"',
    'cat > "$NEW"',
    // The service reads these files as its own user, so the group has to stay the one the
    // previous file had. Copying the mode alone left a root written file as root:root, and
    // the service then could not read it: the config check failed with "Permission denied"
    // and the deploy rolled back.
    `if [ "$HAD_PREV" -eq 1 ]; then chmod --reference="$PREV" "$NEW" 2>/dev/null || chmod ${defaultMode} "$NEW" || true; chown --reference="$PREV" "$NEW" 2>/dev/null || true; else chmod ${defaultMode} "$NEW" || true; fi`,
    'mv "$NEW" "$DEST"',
    symlinkCmd,
    "set +e",
    `OUT=$({ ${buildLoadEnvSh("/etc/holywisp", { failOnExportError: true })} && ${EDGE_HOLYWISP_BIN} -t --nginx-config ${shQuote(EDGE_NGINX_CONF)}; } 2>&1)`,
    "RC=$?",
    "set -e",
    'if [ "$RC" -ne 0 ]; then',
    '  if [ "$HAD_PREV" -eq 1 ]; then mv "$PREV" "$DEST"; else rm -f "$DEST"; fi',
    '  if [ -n "$LINK" ]; then if [ "$HAD_LINK" -eq 1 ]; then ln -sfn "$DEST" "$LINK"; else rm -f "$LINK"; fi; fi',
    '  echo "$OUT" >&2',
    "  exit $RC",
    "fi",
    'echo "$OUT"',
    ...(reload ? buildActiveSlotReloadLines("abulxt-edge-wisp.service", "HUP") : []),
  ]
    .filter(Boolean)
    .join("\n");

  const res = await _sshRun(EDGE_HOST, applyScript, 20_000, { input: content });
  if (!res.ok) {
    const timedOut = Boolean(res.timedOut || /timed out/i.test(res.stderr || ""));
    const fail = {
      ...formatFailureReport({
        stage: "config-apply",
        command: `apply + validate ${dest}`,
        exitCode: res.exitCode,
        durationMs: res.durationMs,
        stdout: res.stdout,
        stderr: res.stderr,
        category: "config",
      }),
      targetPath: dest,
      rolledBack: !timedOut,
      ...(timedOut ? { timedOut: true } : {}),
    };
    if (!_skipAudit) {
      await recordEdgeAudit({ action: "config_apply", target: rel, ok: false, summary: fail.summary });
    }
    return fail;
  }

  if (!_skipAudit) {
    await recordEdgeAudit({
      action: "config_apply",
      target: rel,
      ok: true,
      summary: `Applied ${dest} (reloaded=${Boolean(reload)})`,
    });
  }

  return {
    ok: true,
    dryRun: false,
    targetPath: dest,
    reloaded: Boolean(reload),
    validationOutput: tailLines(`${res.stdout}\n${res.stderr}`, 10).join("\n"),
  };
}

const PROTECTED_CORE_CONFIGS = new Set([
  "holywisp.conf",
  "conf.d/redis-ssl.conf",
  "conf.d/security.conf",
  "conf.d/upstreams.conf",
]);

export async function configEdit({ file, edits = null, content = null, dryRun = false, enable = null, reload = true, _sshRun = sshRun, _skipAudit = false } = {}) {
  if (!file) throw new Error("`file` is required.");
  const isMainConf = file === EDGE_MAIN_CONF || file === "abulxt/holywisp.conf";

  if (isRbacClientMode()) {
    const clean = validateEdgeRelPath(file);
    if (!clean.startsWith("sites-available/") || !clean.endsWith(".conf")) {
      return { ok: false, error: "RBAC tenant mode can only modify sites-available/<site>.conf" };
    }
  }

  const current = await readEdgeConfigRaw({ file, _sshRun });
  if (!current.ok) return current;

  let nextContent = typeof content === "string" && content.length > 0 ? content : current.content;
  if (Array.isArray(edits) && edits.length > 0) {
    const edited = applyConfigEdits(nextContent, edits, { isEnv: current.isEnv, filePath: current.path });
    if (!edited.ok) return edited;
    nextContent = edited.content;
  } else if (typeof content !== "string" || !content.length) {
    throw new Error("Provide either `edits` array or full `content`.");
  }

  if (isMainConf) {
    if (dryRun) {
      const checkRes = await _sshRun(
        EDGE_HOST,
        `TMP=$(mktemp); trap 'rm -f "$TMP"' EXIT; cat > "$TMP"; ${EDGE_HOLYWISP_BIN} -t --config "$TMP"`,
        15_000,
        { input: nextContent },
      );
      if (!checkRes.ok) {
        return formatFailureReport({
          stage: "config-edit-dry-run",
          command: `${EDGE_HOLYWISP_BIN} -t --config ${EDGE_MAIN_CONF}`,
          exitCode: checkRes.exitCode,
          durationMs: checkRes.durationMs,
          stdout: checkRes.stdout,
          stderr: checkRes.stderr,
          category: "config",
        });
      }
      return { ok: true, dryRun: true, targetPath: EDGE_MAIN_CONF, content: nextContent };
    }

    const applyMain = [
      "set -euo pipefail",
      `DEST=${shQuote(EDGE_MAIN_CONF)}`,
      'PREV="${DEST}.prev"; NEW="${DEST}.new"',
      'cp -a "$DEST" "$PREV"',
      // The service reads the config as its own user, so the group of the previous file has
      // to be kept: chmod alone left a root written file as root:root, and the service could
      // not read it.
      'cat > "$NEW"; chmod --reference="$PREV" "$NEW" 2>/dev/null || chmod 0640 "$NEW" || true; chown --reference="$PREV" "$NEW" 2>/dev/null || true; mv "$NEW" "$DEST"',
      "set +e",
      `OUT=$(${EDGE_HOLYWISP_BIN} -t --config "$DEST" 2>&1)`,
      "RC=$?; set -e",
      'if [ "$RC" -ne 0 ]; then mv "$PREV" "$DEST"; echo "$OUT" >&2; exit $RC; fi',
      'echo "$OUT"',
      ...(reload ? ["systemctl kill -s HUP abulxt-edge-wisp.service", "systemctl is-active --quiet abulxt-edge-wisp.service"] : []),
    ].join("\n");

    const mainRes = await _sshRun(EDGE_HOST, applyMain, 20_000, { input: nextContent });
    if (!mainRes.ok) {
      const fail = {
        ...formatFailureReport({
          stage: "config-edit",
          command: `edit ${EDGE_MAIN_CONF}`,
          exitCode: mainRes.exitCode,
          durationMs: mainRes.durationMs,
          stdout: mainRes.stdout,
          stderr: mainRes.stderr,
          category: "config",
        }),
        targetPath: EDGE_MAIN_CONF,
        rolledBack: true,
      };
      if (!_skipAudit) {
        await recordEdgeAudit({ action: "config_edit", target: EDGE_MAIN_CONF, ok: false, summary: fail.summary });
      }
      return fail;
    }
    if (!_skipAudit) {
      await recordEdgeAudit({
        action: "config_edit",
        target: EDGE_MAIN_CONF,
        ok: true,
        summary: `Edited ${EDGE_MAIN_CONF} (reloaded=${Boolean(reload)})`,
      });
    }
    return {
      ok: true,
      dryRun: false,
      targetPath: EDGE_MAIN_CONF,
      reloaded: Boolean(reload),
      validationOutput: tailLines(`${mainRes.stdout}\n${mainRes.stderr}`, 10).join("\n"),
    };
  }

  const applied = await configApply({
    file,
    content: nextContent,
    dryRun,
    enable,
    reload,
    _sshRun,
    _skipAudit: true,
  });
  if (!dryRun && !_skipAudit) {
    await recordEdgeAudit({
      action: "config_edit",
      target: file,
      ok: applied.ok,
      summary: applied.ok ? `Edited /etc/holywisp/${validateEdgeRelPath(file)}` : applied.summary || "config_edit failed",
    });
  }
  return applied;
}

export async function configDelete({ file, force = false, purge = false, reload = true, _sshRun = sshRun, _skipAudit = false } = {}) {
  const rel = validateEdgeRelPath(file);
  if (isRbacClientMode()) {
    if (!rel.startsWith("sites-available/") || !rel.endsWith(".conf")) {
      return { ok: false, stage: "config-delete", targetPath: `/etc/holywisp/${rel}`, error: "RBAC tenant mode can only delete sites-available/<site>.conf." };
    }
    return rbacSiteDelete({ site: path.basename(rel, ".conf"), purge, reload });
  }
  if (PROTECTED_CORE_CONFIGS.has(rel) && !force) {
    return {
      ok: false,
      stage: "config-delete",
      targetPath: `/etc/holywisp/${rel}`,
      error: `Refusing to delete protected core config '${rel}' without force=true.`,
    };
  }
  if (rel.startsWith("sites-available/")) {
    const siteBase = path.basename(rel, ".conf");
    if (PROTECTED_CORE_SITES.has(siteBase) && !force) {
      return {
        ok: false,
        stage: "config-delete",
        targetPath: `/etc/holywisp/${rel}`,
        error: `Refusing to delete protected site '${siteBase}' without force=true.`,
      };
    }
  }

  const dest = `/etc/holywisp/${rel}`;
  const linkPath = rel.startsWith("sites-available/")
    ? `/etc/holywisp/sites-enabled/${path.basename(rel, ".conf")}.conf`
    : "";

  const script = [
    "set -euo pipefail",
    `DEST=${shQuote(dest)}`,
    `LINK=${shQuote(linkPath)}`,
    'if [ ! -e "$DEST" ]; then echo "Config does not exist: $DEST" >&2; exit 2; fi',
    'HAD_LINK=0',
    'if [ -n "$LINK" ] && [ -L "$LINK" ]; then HAD_LINK=1; rm -f "$LINK"; fi',
    'cp -a "$DEST" "${DEST}.prev"',
    'rm -f "$DEST"',
    "set +e",
    LOAD_ENV_SH,
    `OUT=$(${EDGE_HOLYWISP_BIN} -t --nginx-config ${shQuote(EDGE_NGINX_CONF)} 2>&1)`,
    "RC=$?",
    "set -e",
    'if [ "$RC" -ne 0 ]; then',
    '  mv "${DEST}.prev" "$DEST"',
    '  if [ "$HAD_LINK" -eq 1 ]; then ln -sfn "$DEST" "$LINK"; fi',
    '  echo "$OUT" >&2',
    "  exit $RC",
    "fi",
    ...(purge ? ['rm -f "${DEST}.prev"'] : []),
    ...(reload ? ["systemctl kill -s HUP abulxt-edge-wisp.service", "systemctl is-active --quiet abulxt-edge-wisp.service"] : []),
    'echo "$OUT"',
  ].join("\n");

  const res = await _sshRun(EDGE_HOST, script, 20_000);
  if (!res.ok) {
    const fail = {
      ...formatFailureReport({
        stage: "config-delete",
        command: `delete ${dest}`,
        exitCode: res.exitCode,
        durationMs: res.durationMs,
        stdout: res.stdout,
        stderr: res.stderr,
        category: "config",
      }),
      targetPath: dest,
      rolledBack: true,
    };
    if (!_skipAudit) {
      await recordEdgeAudit({ action: "config_delete", target: rel, ok: false, summary: fail.summary });
    }
    return fail;
  }

  if (!_skipAudit) {
    await recordEdgeAudit({
      action: "config_delete",
      target: rel,
      ok: true,
      summary: `Deleted ${dest} (purge=${Boolean(purge)}, reloaded=${Boolean(reload)})`,
    });
  }
  return {
    ok: true,
    targetPath: dest,
    deleted: true,
    purgedBackup: Boolean(purge),
    reloaded: Boolean(reload),
  };
}

export async function siteToggle({ site, enabled }) {
  if (isRbacClientMode()) {
    return rbacSiteToggle({ site, enabled });
  }
  const clean = String(site || "").replace(/\.conf$/, "");
  if (!clean || !SAFE_SITE_RE.test(clean)) {
    throw new Error(`Invalid site name '${site}'.`);
  }
  const avail = `/etc/holywisp/sites-available/${clean}.conf`;
  const link = `/etc/holywisp/sites-enabled/${clean}.conf`;
  const cmd = enabled
    ? `test -f ${shQuote(avail)} && ln -sfn ${shQuote(avail)} ${shQuote(link)} && ${EDGE_HOLYWISP_BIN} -t --nginx-config ${shQuote(EDGE_NGINX_CONF)} && systemctl kill -s HUP abulxt-edge-wisp.service`
    : `rm -f ${shQuote(link)} && ${EDGE_HOLYWISP_BIN} -t --nginx-config ${shQuote(EDGE_NGINX_CONF)} && systemctl kill -s HUP abulxt-edge-wisp.service`;

  const res = await sshRun(EDGE_HOST, cmd, 15_000);
  if (!res.ok) {
    if (enabled) {
      await sshRun(EDGE_HOST, `rm -f ${shQuote(link)}`, 5000);
    }
    const fail = formatFailureReport({
      stage: "site-toggle",
      command: `${enabled ? "enable" : "disable"} ${clean}`,
      exitCode: res.exitCode,
      durationMs: res.durationMs,
      stdout: res.stdout,
      stderr: res.stderr,
      category: "config",
    });
    await recordEdgeAudit({ action: "site_toggle", target: clean, ok: false, summary: fail.summary });
    return fail;
  }
  await recordEdgeAudit({ action: "site_toggle", target: clean, ok: true, summary: `enabled=${Boolean(enabled)}` });
  return { ok: true, site: clean, enabled: Boolean(enabled), reloaded: true };
}

export async function edgeReload({ action = "reload", validateFirst = true } = {}) {
  if (isRbacClientMode()) {
    if (action === "restart") {
      return rbacSiteRestart();
    }
    return rbacReload();
  }
  return serviceControl({
    service: "abulxt-edge-wisp.service",
    action: action === "restart" ? "restart" : "reload",
    validateFirst,
  });
}

export async function runProjectBuild({ project, repoPath, mode, offloadHost = null, progressCb = null }) {
  const proj = resolveProject(project || repoPath);
  const root = repoPath ? path.resolve(repoPath) : proj?.repo;
  if (!proj && !root) {
    throw new Error("Provide a known `project` or explicit `repoPath`.");
  }
  const buildMode = mode || proj?.defaultMode || "default";
  const spec = proj?.builds?.[buildMode];
  if (!spec) {
    throw new Error(
      `No build mode '${buildMode}' for '${proj?.name || root}'. Available: ${Object.keys(proj?.builds || {}).join(", ") || "none"}`,
    );
  }
  if (Array.isArray(spec.steps)) {
    const t0 = Date.now();
    const stepResults = [];
    let parsedWarnings = 0;
    for (const subMode of spec.steps) {
      const subRes = await runProjectBuild({ project: proj.name, repoPath: root, mode: subMode, offloadHost, progressCb });
      if (!subRes.ok) {
        return { ...subRes, mode: `${buildMode}:${subMode}`, completedSteps: stepResults };
      }
      parsedWarnings += subRes.parsedWarnings || 0;
      stepResults.push({ mode: subMode, durationMs: subRes.durationMs, artifact: subRes.artifact });
    }
    return {
      ok: true,
      project: proj.name,
      mode: buildMode,
      cwd: root,
      steps: stepResults,
      artifact: spec.artifact ? path.join(root, spec.artifact) : stepResults[stepResults.length - 1]?.artifact || root,
      durationMs: Date.now() - t0,
      parsedWarnings,
    };
  }
  const cwd = spec.cwdSubdir ? path.join(root, spec.cwdSubdir) : root;
  const [cmd, ...args] = spec.cmd;

  if (offloadHost) {
    if (!SAFE_SITE_RE.test(String(offloadHost))) {
      throw new Error(`Unsafe offloadHost '${offloadHost}'`);
    }
    const t0 = Date.now();
    const remoteBase = `hw-offload/${proj?.name || path.basename(root)}`;
    const remoteCwd = spec.cwdSubdir ? `${remoteBase}/${spec.cwdSubdir}` : remoteBase;
    await sshRun(offloadHost, `mkdir -p ${shQuote(remoteBase)}`, 10_000);
    const pushSync = await runCommand(
      "rsync",
      [
        "-a",
        "--delete",
        "--no-compress",
        "--exclude", ".git",
        "--exclude", "target",
        "--exclude", "dist",
        "--exclude", "dist-lite",
        "--exclude", "node_modules",
        `${root}/`,
        `${offloadHost}:${remoteBase}/`,
      ],
      { timeoutMs: 120_000 },
    );
    if (!pushSync.ok) {
      return formatFailureReport({
        stage: "offload-push",
        command: `rsync -> ${offloadHost}:${remoteBase}`,
        exitCode: pushSync.exitCode,
        durationMs: pushSync.durationMs,
        stdout: pushSync.stdout,
        stderr: pushSync.stderr,
      });
    }
    const quotedCmd = [cmd, ...args].map((a) => shQuote(a)).join(" ");
    const remoteScript = [
      "set -euo pipefail",
      'export PATH="$HOME/.cargo/bin:/usr/local/bin:$PATH"',
      "export CARGO_BUILD_JOBS=14",
      'export NODE_OPTIONS="--max-old-space-size=8192"',
      `cd "$HOME/${remoteCwd}"`,
      'if [ -f package.json ]; then LOCK_HASH=$(sha256sum package-lock.json 2>/dev/null | cut -d" " -f1 || echo none); CUR_HASH=$(cat node_modules/.hw-lock-hash 2>/dev/null || echo ""); if [ ! -d node_modules ] || [ "$LOCK_HASH" != "$CUR_HASH" ]; then npm ci --prefer-offline || npm install; mkdir -p node_modules && printf "%s" "$LOCK_HASH" > node_modules/.hw-lock-hash; fi; fi',
      quotedCmd,
    ].join("\n");
    const remRes = await sshRun(offloadHost, remoteScript, 600_000, {
      onLine: progressCb ? (line, stream) => progressCb(line, stream) : null,
    });
    if (!remRes.ok) {
      return formatFailureReport({
        stage: "build",
        command: `[${offloadHost}] ${cmd} ${args.join(" ")}`,
        exitCode: remRes.exitCode,
        signal: remRes.signal,
        durationMs: remRes.durationMs,
        stdout: remRes.stdout,
        stderr: remRes.stderr,
      });
    }
    if (spec.artifact) {
      const localArt = path.join(root, spec.artifact);
      fs.mkdirSync(path.dirname(localArt), { recursive: true });
      const pullArgs = fs.existsSync(localArt) && !fs.statSync(localArt).isDirectory()
        ? ["-a", "--no-compress", `${offloadHost}:${remoteBase}/${spec.artifact}`, localArt]
        : ["-a", "--delete", "--no-compress", `${offloadHost}:${remoteBase}/${spec.artifact}/`, `${localArt}/`];
      if (pullArgs[pullArgs.length - 1].endsWith("/")) {
        fs.mkdirSync(localArt, { recursive: true });
      }
      const pullRes = await runCommand("rsync", pullArgs, { timeoutMs: 120_000 });
      if (!pullRes.ok) {
        return formatFailureReport({
          stage: "offload-pull",
          command: ["rsync", ...pullArgs],
          exitCode: pullRes.exitCode,
          durationMs: pullRes.durationMs,
          stdout: pullRes.stdout,
          stderr: pullRes.stderr,
        });
      }
    }
    return {
      ok: true,
      project: proj.name,
      mode: buildMode,
      offloadHost,
      cwd,
      artifact: path.join(root, spec.artifact),
      durationMs: Date.now() - t0,
      parsedWarnings: parseDiagnostics(`${remRes.stdout}\n${remRes.stderr}`).warningCount,
      stdoutTail: tailLines(remRes.stdout, 15),
    };
  }
  const res = await runCommand(cmd, args, {
    cwd,
    timeoutMs: 600_000,
    onLine: progressCb ? (line, stream) => progressCb(line, stream) : null,
  });
  if (!res.ok) {
    return formatFailureReport({
      stage: "build",
      command: [cmd, ...args],
      exitCode: res.exitCode,
      signal: res.signal,
      durationMs: res.durationMs,
      stdout: res.stdout,
      stderr: res.stderr,
    });
  }
  return {
    ok: true,
    project: proj.name,
    mode: buildMode,
    cwd,
    artifact: path.join(root, spec.artifact),
    durationMs: res.durationMs,
    parsedWarnings: parseDiagnostics(`${res.stdout}\n${res.stderr}`).warningCount,
    stdoutTail: tailLines(res.stdout, 15),
  };
}

export async function runProjectTest({ project, repoPath, suite = "default", filter = null, progressCb = null }) {
  const proj = resolveProject(project || repoPath);
  const root = repoPath ? path.resolve(repoPath) : proj?.repo;
  if (!proj) throw new Error(`Unknown project '${project || repoPath}'.`);
  const cmdSpec = proj.tests?.[suite];
  if (!cmdSpec) {
    throw new Error(`No test suite '${suite}' for '${proj.name}'. Available: ${Object.keys(proj.tests || {}).join(", ") || "none"}`);
  }
  const [cmd, ...baseArgs] = cmdSpec;
  const args = [...baseArgs];
  if (filter) {
    if (cmd === "ctest") args.push("-R", filter);
    else args.push("--", filter);
  }
  const res = await runCommand(cmd, args, {
    cwd: root,
    timeoutMs: 600_000,
    onLine: progressCb ? (line, stream) => progressCb(line, stream) : null,
  });
  if (!res.ok) {
    return formatFailureReport({
      stage: "test",
      command: [cmd, ...args],
      exitCode: res.exitCode,
      signal: res.signal,
      durationMs: res.durationMs,
      stdout: res.stdout,
      stderr: res.stderr,
      category: "test",
    });
  }
  return {
    ok: true,
    project: proj.name,
    suite,
    cwd: root,
    durationMs: res.durationMs,
    stdoutTail: tailLines(res.stdout, 25),
  };
}

export function collectExtBundles(sourceDirs) {
  const byName = new Map();
  for (const dir of sourceDirs || []) {
    if (!dir || !fs.existsSync(dir)) continue;
    let entries;
    try {
      entries = fs.readdirSync(dir, { withFileTypes: true });
    } catch {
      continue;
    }
    for (const ent of entries) {
      if (ent.name.startsWith(".") || !ent.isDirectory()) continue;
      const subDir = path.join(dir, ent.name);
      const manifestPath = path.join(subDir, "manifest.json");
      try {
        fs.accessSync(manifestPath, fs.constants.R_OK);
      } catch {
        continue;
      }
      byName.set(ent.name, { name: ent.name, localDir: subDir, sourceDir: dir });
    }
  }
  return [...byName.values()].sort((a, b) => a.name.localeCompare(b.name));
}

async function deployModeStep({ stepSpec, sourceRoot, domain, dryRun }) {
  if (stepSpec.kind === "cf-worker") {
    const cfgPath = path.isAbsolute(stepSpec.configPath || "")
      ? stepSpec.configPath
      : path.resolve(sourceRoot, stepSpec.configPath || "wrangler.toml");
    const res = await deployWorker({
      configPath: cfgPath,
      accountId: stepSpec.accountId || null,
      dryRun,
    });
    return { kind: "cf-worker", ...res };
  }
  if (stepSpec.kind === "remote-binary") {
    const localFile = path.join(sourceRoot, stepSpec.localPath);
    if (!fs.existsSync(localFile)) {
      return {
        ok: false,
        stage: "backup-and-sync",
        category: "deploy",
        summary: `Missing built artifact: ${localFile}. Run hw_build or pass build=true.`,
      };
    }
    const staleBinaryErr = checkStaleBinaryArtifact(sourceRoot, localFile);
    if (staleBinaryErr) {
      return {
        ok: false,
        stage: "backup-and-sync",
        category: "deploy",
        summary: staleBinaryErr,
      };
    }
    const localSha256 = crypto.createHash("sha256").update(fs.readFileSync(localFile)).digest("hex");
    const remoteTmp = `${stepSpec.remotePath}.new.${localSha256.slice(0, 12)}`;
    const remotePrev = `${stepSpec.remotePath}.prev`;
    if (dryRun) {
      const st = fs.statSync(localFile);
      return {
        ok: true,
        dryRun: true,
        action: "remote-binary",
        localFile,
        sizeBytes: st.size,
        sha256: localSha256,
        remoteTmp,
        remotePath: stepSpec.remotePath,
        remotePrev,
        restartUnit: stepSpec.restartUnit,
      };
    }
    const scpRes = await runCommand("scp", ["-q", ...SSH_OPTS, localFile, `${stepSpec.host}:${remoteTmp}`], {
      timeoutMs: 60_000,
    });
    if (!scpRes.ok) {
      return formatFailureReport({
        stage: "scp",
        command: `scp ${localFile} ${stepSpec.host}:${remoteTmp}`,
        exitCode: scpRes.exitCode,
        durationMs: scpRes.durationMs,
        stdout: scpRes.stdout,
        stderr: scpRes.stderr,
        category: "deploy",
      });
    }
    const stageHashRes = await sshRun(
      stepSpec.host,
      `sha256sum ${shQuote(remoteTmp)} | awk '{print $1}'`,
      15_000,
    );
    const stagedSha256 = (stageHashRes.stdout || "").trim();
    if (!stageHashRes.ok || stagedSha256 !== localSha256) {
      await sshRun(stepSpec.host, `rm -f ${shQuote(remoteTmp)}`, 10_000);
      return {
        ok: false,
        stage: "verify-staged-sha256",
        category: "deploy",
        summary: `Staged artifact sha256 mismatch for ${remoteTmp}: expected ${localSha256}, got ${stagedSha256 || stageHashRes.stderr || "empty"}.`,
      };
    }
    const isEdgeWispUnit = stepSpec.restartUnit === "abulxt-edge-wisp.service";
    const swapCmd = isEdgeWispUnit
      ? buildBlueGreenReplaceCmd({
          remotePath: stepSpec.remotePath,
          remoteTmp,
          remotePrev,
          chmod: stepSpec.chmod || "0755",
          isBinary: stepSpec.remotePath === EDGE_HOLYWISP_BIN,
          isSo: stepSpec.remotePath.endsWith(".so"),
        })
      : [
          "set -euo pipefail",
          `if [ -f ${shQuote(stepSpec.remotePath)} ]; then cp -a ${shQuote(stepSpec.remotePath)} ${shQuote(remotePrev)}; fi`,
          `chmod ${stepSpec.chmod || "0755"} ${shQuote(remoteTmp)}`,
          `mv ${shQuote(remoteTmp)} ${shQuote(stepSpec.remotePath)}`,
          ...(stepSpec.restartUnit
            ? [
                `systemctl restart ${shQuote(stepSpec.restartUnit)}`,
                `systemctl is-active --quiet ${shQuote(stepSpec.restartUnit)}`,
              ]
            : []),
        ].join("\n");
    const swapRes = await sshRun(stepSpec.host, swapCmd, isEdgeWispUnit ? 90_000 : 30_000);
    if (!swapRes.ok) {
      return formatFailureReport({
        stage: "atomic-swap",
        command: `swap+restart ${stepSpec.remotePath}`,
        exitCode: swapRes.exitCode,
        durationMs: swapRes.durationMs,
        stdout: swapRes.stdout,
        stderr: swapRes.stderr,
        category: "deploy",
      });
    }
    const postCheckRes = await sshRun(
      stepSpec.host,
      `printf "%s %s\\n" "$(sha256sum ${shQuote(stepSpec.remotePath)} | awk '{print $1}')" "$([ -f ${shQuote(remotePrev)} ] && echo true || echo false)"`,
      15_000,
    );
    const [remoteSha256 = "", prevFlag = "false"] = (postCheckRes.stdout || "").trim().split(/\s+/);
    if (!postCheckRes.ok || remoteSha256 !== localSha256) {
      return {
        ok: false,
        stage: "verify-installed-sha256",
        category: "deploy",
        summary: `Installed artifact sha256 mismatch for ${stepSpec.remotePath}: expected ${localSha256}, got ${remoteSha256 || postCheckRes.stderr || "empty"}.`,
      };
    }
    return {
      ok: true,
      kind: "remote-binary",
      localFile,
      remoteTmp,
      remotePath: stepSpec.remotePath,
      remotePrev,
      hasPrevBackup: prevFlag === "true",
      sha256: localSha256,
      remoteSha256,
      restarted: Boolean(stepSpec.restartUnit),
      unit: stepSpec.restartUnit || null,
    };
  }

  if (stepSpec.kind === "rsync-release") {
    const localDir = path.join(sourceRoot, stepSpec.localDir);
    if (!fs.existsSync(localDir)) {
      return {
        ok: false,
        stage: "backup-and-sync",
        category: "deploy",
        summary: `Missing dist directory: ${localDir}. Run hw_build or pass build=true.`,
      };
    }
    if (!dryRun && stepSpec.optionalPreScript) {
      const preScriptPath = path.join(sourceRoot, stepSpec.optionalPreScript);
      if (fs.existsSync(preScriptPath)) {
        const preTarget = stepSpec.preScriptDir ? path.join(sourceRoot, stepSpec.preScriptDir) : localDir;
        const preRes = await runCommand("node", [preScriptPath, preTarget], { cwd: sourceRoot, timeoutMs: 120_000 });
        if (!preRes.ok) {
          return formatFailureReport({
            stage: "precompress",
            command: ["node", preScriptPath, preTarget],
            exitCode: preRes.exitCode,
            durationMs: preRes.durationMs,
            stdout: preRes.stdout,
            stderr: preRes.stderr,
            category: "deploy",
          });
        }
      }
    }
    if (dryRun) {
      const args = [...RSYNC_OPTS, "--dry-run", "--itemize-changes", `${localDir}/`, `${stepSpec.host}:${stepSpec.releaseBase}/current/`];
      const syncRes = await runCommand("rsync", args, { timeoutMs: 120_000 });
      if (!syncRes.ok) {
        return formatFailureReport({
          stage: "rsync-release-dry-run",
          command: ["rsync", ...args],
          exitCode: syncRes.exitCode,
          durationMs: syncRes.durationMs,
          stdout: syncRes.stdout,
          stderr: syncRes.stderr,
          category: "deploy",
        });
      }
      return {
        ok: true,
        kind: "rsync-release",
        dryRun: true,
        localDir,
        releaseBase: `${stepSpec.host}:${stepSpec.releaseBase}`,
        keepReleases: stepSpec.keepReleases || 3,
        reloaded: false,
        changesPreview: tailLines(syncRes.stdout, 30),
      };
    }

    const ts = new Date().toISOString().replace(/[:.]/g, "-");
    const releaseBase = stepSpec.releaseBase;
    const releaseDir = `${releaseBase}/releases/${ts}`;
    const keep = Math.max(2, Number(stepSpec.keepReleases || 3));
    const prepScript = [
      "set -euo pipefail",
      `BASE=${shQuote(releaseBase)}`,
      `TS=${shQuote(ts)}`,
      'mkdir -p "$BASE/releases"',
      'if [ -d "$BASE/current" ] && [ ! -L "$BASE/current" ]; then',
      '  PRE_TS="pre-${TS}"',
      '  mv "$BASE/current" "$BASE/releases/$PRE_TS"',
      '  ln -sfn "releases/$PRE_TS" "$BASE/current"',
      "fi",
      'mkdir -p "$BASE/releases/$TS"',
      'if [ -L "$BASE/current" ]; then readlink -f "$BASE/current"; fi',
    ].join("\n");
    const prepRes = await sshRun(stepSpec.host, prepScript, 15_000);
    if (!prepRes.ok) {
      return formatFailureReport({
        stage: "release-prep",
        command: `prepare ${releaseDir}`,
        exitCode: prepRes.exitCode,
        durationMs: prepRes.durationMs,
        stdout: prepRes.stdout,
        stderr: prepRes.stderr,
        category: "deploy",
      });
    }
    const prevTarget = prepRes.stdout.trim().split(/\r?\n/).pop() || "";
    const rsyncArgs = [
      ...RSYNC_OPTS,
      "--chmod=Du=rwx,Dgo=rx,Fu=rw,Fgo=r",
      ...(prevTarget ? [`--link-dest=${prevTarget}`] : []),
      `${localDir}/`,
      `${stepSpec.host}:${releaseDir}/`,
    ];
    const syncRes = await runCommand("rsync", rsyncArgs, { timeoutMs: 180_000 });
    if (!syncRes.ok) {
      await sshRun(stepSpec.host, `rm -rf ${shQuote(releaseDir)}`, 10_000);
      return formatFailureReport({
        stage: "rsync-release",
        command: ["rsync", ...rsyncArgs],
        exitCode: syncRes.exitCode,
        durationMs: syncRes.durationMs,
        stdout: syncRes.stdout,
        stderr: syncRes.stderr,
        category: "deploy",
      });
    }

    const swapScript = [
      "set -euo pipefail",
      `BASE=${shQuote(releaseBase)}`,
      `TS=${shQuote(ts)}`,
      `KEEP=${keep}`,
      'PREV_REL=""',
      'if [ -L "$BASE/current" ]; then PREV_REL=$(basename "$(readlink -f "$BASE/current")"); printf "%s" "$PREV_REL" > "$BASE/.prev_release"; fi',
      'ln -sfn "releases/$TS" "$BASE/current.new"',
      'mv -Tf "$BASE/current.new" "$BASE/current"',
      'CUR_REL=$(basename "$(readlink -f "$BASE/current")")',
      'if [ -d "$BASE/releases" ]; then',
      '  COUNT=0',
      '  for d in $(ls -1dt "$BASE/releases"/* 2>/dev/null || true); do',
      '    b=$(basename "$d")',
      '    if [ "$b" = "$CUR_REL" ] || [ "$b" = "$PREV_REL" ]; then COUNT=$((COUNT + 1)); continue; fi',
      '    COUNT=$((COUNT + 1))',
      '    if [ "$COUNT" -gt "$KEEP" ]; then rm -rf -- "$d"; fi',
      "  done",
      "fi",
      ...(stepSpec.reloadUnit
        ? buildActiveSlotReloadLines(stepSpec.reloadUnit, stepSpec.reloadSignal || "HUP")
        : stepSpec.host === EDGE_HOST
          ? [
              "if ! systemctl is-active --quiet abulxt-edge-wisp-green.service && ! systemctl is-active --quiet abulxt-edge-wisp.service; then",
              '  echo "ERROR: neither abulxt-edge-wisp.service nor abulxt-edge-wisp-green.service is active" >&2',
              "  exit 1",
              "fi",
            ]
          : []),
    ].join("\n");
    const swapRes = await sshRun(stepSpec.host, swapScript, 20_000);
    if (!swapRes.ok) {
      return formatFailureReport({
        stage: "release-swap",
        command: `swap ${releaseBase}/current -> releases/${ts}`,
        exitCode: swapRes.exitCode,
        durationMs: swapRes.durationMs,
        stdout: swapRes.stdout,
        stderr: swapRes.stderr,
        category: "deploy",
      });
    }
    return {
      ok: true,
      kind: "rsync-release",
      dryRun: false,
      localDir,
      releaseId: ts,
      remoteDir: `${stepSpec.host}:${releaseBase}/current`,
      releaseDir: `${stepSpec.host}:${releaseDir}`,
      reloaded: Boolean(stepSpec.reloadUnit),
    };
  }

  if (stepSpec.kind === "rsync" || stepSpec.kind === "rsync-domain" || stepSpec.kind === "holt-web") {
    let localRel = stepSpec.localDir;
    let remoteDir = stepSpec.remoteDir;
    if (stepSpec.kind === "rsync-domain") {
      if (!domain || !SAFE_SITE_RE.test(domain)) {
        throw new Error("`domain` is required for cloaks-fracital deploy.");
      }
      localRel = stepSpec.localPattern.replace("{domain}", domain);
      remoteDir = stepSpec.remotePattern.replace("{domain}", domain);
    }
    const localDir = path.join(sourceRoot, localRel);
    if (!fs.existsSync(localDir)) {
      if (stepSpec.optional) {
        return {
          ok: true,
          skipped: true,
          kind: "rsync",
          localDir,
          remoteDir,
          reason: stepSpec.missingHint || `Optional dist directory not present: ${localDir}`,
        };
      }
      return {
        ok: false,
        stage: "backup-and-sync",
        category: "deploy",
        summary: `Missing dist directory: ${localDir}. Run hw_build or pass build=true.`,
      };
    }

    if (!dryRun && stepSpec.optionalPreScript) {
      const preScriptPath = path.join(sourceRoot, stepSpec.optionalPreScript);
      if (fs.existsSync(preScriptPath)) {
        const preTarget = stepSpec.preScriptDir ? path.join(sourceRoot, stepSpec.preScriptDir) : localDir;
        const preRes = await runCommand("node", [preScriptPath, preTarget], { cwd: sourceRoot, timeoutMs: 120_000 });
        if (!preRes.ok) {
          return formatFailureReport({
            stage: "precompress",
            command: ["node", preScriptPath, preTarget],
            exitCode: preRes.exitCode,
            durationMs: preRes.durationMs,
            stdout: preRes.stdout,
            stderr: preRes.stderr,
            category: "deploy",
          });
        }
      }
    }

    if (stepSpec.mkdir && !dryRun) {
      const mkRes = await sshRun(stepSpec.host, `mkdir -p ${shQuote(remoteDir)}`, 10_000);
      if (!mkRes.ok) {
        return formatFailureReport({
          stage: "mkdir",
          command: `mkdir -p ${remoteDir}`,
          exitCode: mkRes.exitCode,
          durationMs: mkRes.durationMs,
          stdout: mkRes.stdout,
          stderr: mkRes.stderr,
          category: "deploy",
        });
      }
    }

    const args = [...RSYNC_OPTS];
    if (dryRun) args.push("--dry-run", "--itemize-changes");
    args.push(`${localDir}/`, `${stepSpec.host}:${remoteDir}/`);

    const syncRes = await runCommand("rsync", args, { timeoutMs: 120_000 });
    if (!syncRes.ok) {
      return formatFailureReport({
        stage: "rsync",
        command: ["rsync", ...args],
        exitCode: syncRes.exitCode,
        durationMs: syncRes.durationMs,
        stdout: syncRes.stdout,
        stderr: syncRes.stderr,
        category: "deploy",
      });
    }

    if (stepSpec.kind === "holt-web" && !dryRun) {
      const embedSrc = path.join(sourceRoot, stepSpec.embedLocal);
      const scpEmbed = await runCommand("scp", ["-q", ...SSH_OPTS, embedSrc, `${stepSpec.host}:${stepSpec.embedRemote}`], {
        timeoutMs: 15_000,
      });
      if (!scpEmbed.ok) {
        return formatFailureReport({
          stage: "scp-embed",
          command: `scp ${embedSrc}`,
          exitCode: scpEmbed.exitCode,
          durationMs: scpEmbed.durationMs,
          stdout: scpEmbed.stdout,
          stderr: scpEmbed.stderr,
          category: "deploy",
        });
      }
    }

    if (stepSpec.reloadUnit && !dryRun) {
      const sig = stepSpec.reloadSignal || "HUP";
      const reloadScript = ["set -euo pipefail", ...buildActiveSlotReloadLines(stepSpec.reloadUnit, sig)].join("\n");
      const relRes = await sshRun(stepSpec.host, reloadScript, 10_000);
      if (!relRes.ok) {
        return formatFailureReport({
          stage: "reload",
          command: `reload ${stepSpec.reloadUnit} (${sig})`,
          exitCode: relRes.exitCode,
          durationMs: relRes.durationMs,
          stdout: relRes.stdout,
          stderr: relRes.stderr,
          category: "systemd",
        });
      }
    }

    return {
      ok: true,
      kind: stepSpec.kind,
      dryRun: Boolean(dryRun),
      localDir,
      remoteDir: `${stepSpec.host}:${remoteDir}`,
      restarted: false,
      reloaded: Boolean(stepSpec.reloadUnit && !dryRun),
      changesPreview: dryRun ? tailLines(syncRes.stdout, 30) : undefined,
    };
  }

  if (stepSpec.kind === "rsync-ext-bundles") {
    const rawDirs = Array.isArray(stepSpec.localDirs)
      ? stepSpec.localDirs
      : stepSpec.localDir
        ? [stepSpec.localDir]
        : [];
    const localDirs = rawDirs.map((d) => (path.isAbsolute(d) ? d : path.join(sourceRoot, d)));
    const bundles = collectExtBundles(localDirs);
    if (bundles.length === 0) {
      return {
        ok: false,
        stage: "backup-and-sync",
        category: "deploy",
        summary: `No readable extension bundles (with manifest.json) found in: ${localDirs.join(", ")}`,
      };
    }

    const remoteDir = stepSpec.remoteDir;
    const chmodSpec = stepSpec.chmod || "Du=rwx,Dgo=rx,Fu=rw,Fgo=r";
    // Each source is a bundle directory without a trailing slash so --delete cleans
    // stale files inside each synced vendor directory without touching sibling paths
    // under /opt/holt/extensions or anything else under /opt/holt.
    const args = [
      ...RSYNC_OPTS,
      `--chmod=${chmodSpec}`,
      ...bundles.map((b) => b.localDir),
      `${stepSpec.host}:${remoteDir}/`,
    ];

    if (dryRun) {
      return {
        ok: true,
        kind: "rsync-ext-bundles",
        dryRun: true,
        localDirs,
        remoteDir: `${stepSpec.host}:${remoteDir}`,
        bundleCount: bundles.length,
        bundles,
        rsyncCommand: ["rsync", ...args],
        restarted: false,
        reloaded: false,
      };
    }

    if (stepSpec.mkdir) {
      const parentDir = path.dirname(remoteDir);
      const mkCmd = [
        "set -euo pipefail",
        `mkdir -p ${shQuote(remoteDir)}`,
        `chmod 0755 ${shQuote(parentDir)} ${shQuote(remoteDir)}`,
      ].join("\n");
      const mkRes = await sshRun(stepSpec.host, mkCmd, 10_000);
      if (!mkRes.ok) {
        return formatFailureReport({
          stage: "mkdir",
          command: `mkdir -p ${remoteDir}`,
          exitCode: mkRes.exitCode,
          durationMs: mkRes.durationMs,
          stdout: mkRes.stdout,
          stderr: mkRes.stderr,
          category: "deploy",
        });
      }
    }

    const syncRes = await runCommand("rsync", args, { timeoutMs: 300_000 });
    if (!syncRes.ok) {
      return formatFailureReport({
        stage: "rsync-ext-bundles",
        command: ["rsync", ...args],
        exitCode: syncRes.exitCode,
        durationMs: syncRes.durationMs,
        stdout: syncRes.stdout,
        stderr: syncRes.stderr,
        category: "deploy",
      });
    }

    if (stepSpec.reloadUnit) {
      const sig = stepSpec.reloadSignal || "HUP";
      const reloadScript = ["set -euo pipefail", ...buildActiveSlotReloadLines(stepSpec.reloadUnit, sig)].join("\n");
      const relRes = await sshRun(stepSpec.host, reloadScript, 10_000);
      if (!relRes.ok) {
        return formatFailureReport({
          stage: "reload",
          command: `reload ${stepSpec.reloadUnit} (${sig})`,
          exitCode: relRes.exitCode,
          durationMs: relRes.durationMs,
          stdout: relRes.stdout,
          stderr: relRes.stderr,
          category: "systemd",
        });
      }
    }

    return {
      ok: true,
      kind: "rsync-ext-bundles",
      dryRun: false,
      localDirs,
      remoteDir: `${stepSpec.host}:${remoteDir}`,
      bundleCount: bundles.length,
      bundles,
      restarted: false,
      reloaded: Boolean(stepSpec.reloadUnit),
    };
  }

  if (stepSpec.kind === "rsync-file") {
    const localPath = path.isAbsolute(stepSpec.localPath || "")
      ? stepSpec.localPath
      : path.join(sourceRoot, stepSpec.localPath || "");
    if (!fs.existsSync(localPath) || !fs.statSync(localPath).isFile()) {
      return {
        ok: false,
        stage: "backup-and-sync",
        category: "deploy",
        summary: `Missing file to sync: ${localPath}`,
      };
    }

    const stat = fs.statSync(localPath);
    const remotePath = stepSpec.remotePath;
    const remoteParent = path.dirname(remotePath);
    const chmodSpec = stepSpec.chmod || "Fu=rw,Fgo=r";
    const args = [
      "-a",
      "--inplace",
      "--no-compress",
      `--chmod=${chmodSpec}`,
      localPath,
      `${stepSpec.host}:${remotePath}`,
    ];

    if (dryRun) {
      return {
        ok: true,
        kind: "rsync-file",
        dryRun: true,
        localPath,
        remotePath: `${stepSpec.host}:${remotePath}`,
        bytes: stat.size,
        rsyncCommand: ["rsync", ...args],
        restarted: false,
        reloaded: false,
      };
    }

    if (stepSpec.mkdir) {
      const mkCmd = [
        "set -euo pipefail",
        "umask 022",
        `mkdir -p ${shQuote(remoteParent)}`,
      ].join("\n");
      const mkRes = await sshRun(stepSpec.host, mkCmd, 10_000);
      if (!mkRes.ok) {
        return formatFailureReport({
          stage: "mkdir",
          command: `mkdir -p ${remoteParent}`,
          exitCode: mkRes.exitCode,
          durationMs: mkRes.durationMs,
          stdout: mkRes.stdout,
          stderr: mkRes.stderr,
          category: "deploy",
        });
      }
    }

    const syncRes = await runCommand("rsync", args, { timeoutMs: 120_000 });
    if (!syncRes.ok) {
      return formatFailureReport({
        stage: "rsync-file",
        command: ["rsync", ...args],
        exitCode: syncRes.exitCode,
        durationMs: syncRes.durationMs,
        stdout: syncRes.stdout,
        stderr: syncRes.stderr,
        category: "deploy",
      });
    }

    if (stepSpec.reloadUnit) {
      const sig = stepSpec.reloadSignal || "HUP";
      const reloadScript = ["set -euo pipefail", ...buildActiveSlotReloadLines(stepSpec.reloadUnit, sig)].join("\n");
      const relRes = await sshRun(stepSpec.host, reloadScript, 10_000);
      if (!relRes.ok) {
        return formatFailureReport({
          stage: "reload",
          command: `reload ${stepSpec.reloadUnit} (${sig})`,
          exitCode: relRes.exitCode,
          durationMs: relRes.durationMs,
          stdout: relRes.stdout,
          stderr: relRes.stderr,
          category: "systemd",
        });
      }
    }

    return {
      ok: true,
      kind: "rsync-file",
      dryRun: false,
      localPath,
      remotePath: `${stepSpec.host}:${remotePath}`,
      bytes: stat.size,
      restarted: false,
      reloaded: Boolean(stepSpec.reloadUnit),
    };
  }

  if (stepSpec.kind === "scp-files") {
    const localFiles = stepSpec.files.map((f) => path.join(sourceRoot, f));
    for (const f of localFiles) {
      if (!fs.existsSync(f)) {
        return {
          ok: false,
          stage: "backup-and-sync",
          category: "deploy",
          summary: `Missing bundle file: ${f}`,
        };
      }
    }
    if (dryRun) {
      return { ok: true, dryRun: true, kind: "scp-files", files: localFiles, remoteDir: stepSpec.remoteDir };
    }
    const scpRes = await runCommand(
      "scp",
      ["-q", ...SSH_OPTS, ...localFiles, `${stepSpec.host}:${stepSpec.remoteDir}/`],
      { timeoutMs: 30_000 },
    );
    if (!scpRes.ok) {
      return formatFailureReport({
        stage: "scp-files",
        command: "scp bundles",
        exitCode: scpRes.exitCode,
        durationMs: scpRes.durationMs,
        stdout: scpRes.stdout,
        stderr: scpRes.stderr,
        category: "deploy",
      });
    }
    if (stepSpec.reloadUnit) {
      const sig = stepSpec.reloadSignal || "HUP";
      const reloadScript = ["set -euo pipefail", ...buildActiveSlotReloadLines(stepSpec.reloadUnit, sig)].join("\n");
      const relRes = await sshRun(stepSpec.host, reloadScript, 10_000);
      if (!relRes.ok) {
        return formatFailureReport({
          stage: "reload",
          command: `reload ${stepSpec.reloadUnit} (${sig})`,
          exitCode: relRes.exitCode,
          durationMs: relRes.durationMs,
          stdout: relRes.stdout,
          stderr: relRes.stderr,
          category: "systemd",
        });
      }
    }
    return {
      ok: true,
      kind: "scp-files",
      files: localFiles,
      remoteDir: `${stepSpec.host}:${stepSpec.remoteDir}`,
      reloaded: Boolean(stepSpec.reloadUnit),
    };
  }

  throw new Error(`Unsupported deploy step kind: ${stepSpec.kind}`);
}

export async function rollbackTarget({ target, mode }) {
  const proj = resolveProject(target);
  if (!proj) throw new Error(`Unknown project '${target}'.`);
  let dMode = mode || proj.deploy?.defaultMode;
  let spec = proj.deploy?.modes?.[dMode];
  if (spec?.kind === "multi") {
    const binStep = spec.steps.find((s) => proj.deploy?.modes?.[s]?.kind === "remote-binary");
    if (binStep) {
      dMode = binStep;
      spec = proj.deploy.modes[binStep];
    }
  }
  if (!spec || (spec.kind !== "remote-binary" && spec.kind !== "rsync-release")) {
    throw new Error(`Rollback is supported for remote-binary and rsync-release targets (e.g. holywisp, powermouse/so, vibeos/web).`);
  }
  if (spec.kind === "rsync-release") {
    const cmd = [
      "set -euo pipefail",
      `BASE=${shQuote(spec.releaseBase)}`,
      'test -f "$BASE/.prev_release"',
      'PREV_REL=$(cat "$BASE/.prev_release")',
      'test -n "$PREV_REL" && test -d "$BASE/releases/$PREV_REL"',
      'if [ -L "$BASE/current" ]; then basename "$(readlink -f "$BASE/current")" > "$BASE/.prev_release.next"; fi',
      'ln -sfn "releases/$PREV_REL" "$BASE/current.new"',
      'mv -Tf "$BASE/current.new" "$BASE/current"',
      'if [ -f "$BASE/.prev_release.next" ]; then mv "$BASE/.prev_release.next" "$BASE/.prev_release"; fi',
      ...(spec.reloadUnit
        ? [
            `systemctl kill -s ${spec.reloadSignal || "HUP"} ${shQuote(spec.reloadUnit)}`,
            `systemctl is-active --quiet ${shQuote(spec.reloadUnit)}`,
          ]
        : []),
      'printf "%s" "$PREV_REL"',
    ].join("\n");
    const res = await sshRun(spec.host, cmd, 25_000);
    if (!res.ok) {
      return formatFailureReport({
        stage: "rollback",
        command: `rollback ${spec.releaseBase}/current`,
        exitCode: res.exitCode,
        durationMs: res.durationMs,
        stdout: res.stdout,
        stderr: res.stderr,
        category: "deploy",
      });
    }
    const healthChecks = await probeUrls(spec.healthUrls || []);
    const verifyCheck = spec.verifyProfile
      ? await verifyDeployProfile(spec.verifyProfile, {
          baseUrl: spec.healthUrls?.[0] ? new URL(spec.healthUrls[0]).origin : "https://vibeos.fracit.al",
        })
      : null;
    return {
      ok: true,
      target: proj.name,
      mode: dMode,
      restoredFrom: `${spec.releaseBase}/releases/${res.stdout.trim()}`,
      healthChecks,
      verifyCheck,
    };
  }
  const isEdgeWispUnit = spec.restartUnit === "abulxt-edge-wisp.service";
  const cmd = isEdgeWispUnit
    ? buildBlueGreenReplaceCmd({
        remotePath: spec.remotePath,
        remotePrev: `${spec.remotePath}.prev`,
        swapOnly: true,
      })
    : [
        "set -euo pipefail",
        `PREV=${shQuote(`${spec.remotePath}.prev`)}`,
        `DEST=${shQuote(spec.remotePath)}`,
        'test -f "$PREV"',
        'mv "$PREV" "$DEST"',
        ...(spec.restartUnit
          ? [
              `systemctl restart ${shQuote(spec.restartUnit)}`,
              `systemctl is-active --quiet ${shQuote(spec.restartUnit)}`,
            ]
          : []),
      ].join("\n");
  const res = await sshRun(spec.host, cmd, isEdgeWispUnit ? 90_000 : 25_000);
  if (!res.ok) {
    return formatFailureReport({
      stage: "rollback",
      command: `rollback ${spec.remotePath}`,
      exitCode: res.exitCode,
      durationMs: res.durationMs,
      stdout: res.stdout,
      stderr: res.stderr,
      category: "deploy",
    });
  }
  const healthChecks = await probeUrls(spec.healthUrls || [], {
    retries: 15,
    retryDelayMs: 1000,
    acceptStatuses: spec.healthAcceptStatuses || proj.healthAcceptStatuses || null,
  });
  return { ok: true, target: proj.name, mode: dMode, restoredFrom: `${spec.remotePath}.prev`, healthChecks };
}

export async function deploySingleCall({
  target,
  mode,
  domain = null,
  worktreePath = null,
  build = true,
  test = false,
  testTier = "default",
  checkConfig = false,
  dryRun = false,
  autoRollback = true,
  offloadHost = null,
  callbackAgent = null,
  callbackUrl = null,
  callbackOnStage = false,
  asyncMode = false,
  waitMs = null,
  jobManager,
  progressToken = null,
}) {
  const proj = resolveProject(target);
  if (!proj || !proj.deploy) {
    throw new Error(`Unknown or non-deployable target '${target}'.`);
  }
  const deployMode = mode || proj.deploy.defaultMode;
  const spec = proj.deploy.modes?.[deployMode];
  if (!spec) {
    throw new Error(
      `Target '${proj.name}' has no deploy mode '${deployMode}'. Available: ${Object.keys(proj.deploy.modes || {}).join(", ")}`,
    );
  }

  let sourceRoot = worktreePath ? path.resolve(worktreePath) : proj.repo;
  if (!worktreePath && !fs.existsSync(sourceRoot) && proj.fallbackRepo && fs.existsSync(proj.fallbackRepo)) {
    sourceRoot = proj.fallbackRepo;
  }
  if (!fs.existsSync(sourceRoot)) {
    throw new Error(`Source directory does not exist: ${sourceRoot}`);
  }

  const job = jobManager.createJob({
    kind: dryRun ? "deploy-dry-run" : "deploy",
    target: proj.name,
    mode: deployMode,
    worktreePath: sourceRoot,
    callbackAgent,
    callbackUrl,
    callbackOnStage,
    progressToken,
  });

  const execute = async () => {
    try {
      await jobManager.updateStage(job.jobId, "preflight", 10, 100, `Resolved ${proj.name} (${deployMode}) at ${sourceRoot}`);

      if (build) {
        const buildMode =
          test && proj.name === "holywisp" && proj.builds?.["release-all"]
            ? "release-all"
            : proj.builds?.[deployMode]
              ? deployMode
              : proj.defaultMode || "default";
        if (proj.builds?.[buildMode]) {
        await jobManager.updateStage(job.jobId, "build", 20, 100, `Building ${proj.name} (${buildMode})`);
        const buildStart = Date.now();
        let buildStep = "";
        const buildHb = setInterval(() => {
          const sec = Math.round((Date.now() - buildStart) / 1000);
          void jobManager.updateStage(
            job.jobId,
            "build",
            30,
            100,
            `Building ${proj.name} (${buildMode}): ${buildStep || "compiling"} (${sec}s elapsed)`,
          );
        }, 12_000);
        if (buildHb.unref) buildHb.unref();
        let bRes;
        try {
          bRes = await runProjectBuild({
            project: proj.name,
            repoPath: sourceRoot,
            mode: buildMode,
            offloadHost,
            progressCb: (line, s) => {
              jobManager.appendLog(job.jobId, line, s);
              const m = /^\[(\d+\/\d+)\]\s+(.+)$/.exec(line.trim());
              if (m) buildStep = `${m[1]} ${m[2].slice(0, 60)}`;
            },
          });
        } finally {
          clearInterval(buildHb);
        }
        if (!bRes.ok) {
          await jobManager.finishJob(job.jobId, false, bRes);
          return { ...bRes, jobId: job.jobId };
        }
        }
      }

      if (test) {
        const resolvedSuite = proj.tests?.[testTier] ? testTier : "default";
        await jobManager.updateStage(job.jobId, "test", 40, 100, `Running ${resolvedSuite} tests for ${proj.name}`);
        const testStart = Date.now();
        let completedTests = 0;
        let totalTests = 0;
        let slowestName = "";
        let slowestSec = 0;
        const testHb = setInterval(() => {
          const sec = Math.round((Date.now() - testStart) / 1000);
          const pct = totalTests > 0 ? Math.min(58, 40 + Math.round((completedTests / totalTests) * 18)) : 48;
          const countStr = totalTests > 0 ? `${completedTests}/${totalTests} done` : `${completedTests} done`;
          const slowStr = slowestName ? `, slowest ${slowestName} (${slowestSec.toFixed(1)}s)` : "";
          void jobManager.updateStage(
            job.jobId,
            "test",
            pct,
            100,
            `Testing ${proj.name} (${resolvedSuite}): ${countStr}${slowStr} (${sec}s elapsed)`,
          );
        }, 12_000);
        if (testHb.unref) testHb.unref();
        let tRes;
        try {
          tRes = await runProjectTest({
            project: proj.name,
            repoPath: sourceRoot,
            suite: resolvedSuite,
            progressCb: (line, s) => {
              jobManager.appendLog(job.jobId, line, s);
              const m = /^\s*(\d+)\/(\d+)\s+Test\s+#\d+:\s+(\S+).*?([0-9.]+)\s+sec/.exec(line);
              if (m) {
                completedTests = Math.max(completedTests, Number(m[1]));
                totalTests = Math.max(totalTests, Number(m[2]));
                const dSec = Number(m[4]);
                if (Number.isFinite(dSec) && dSec >= slowestSec) {
                  slowestSec = dSec;
                  slowestName = m[3];
                }
              }
            },
          });
        } finally {
          clearInterval(testHb);
        }
        if (!tRes.ok) {
          await jobManager.finishJob(job.jobId, false, tRes);
          return { ...tRes, jobId: job.jobId };
        }
      }

      if (checkConfig || proj.deploy.configCheck === "edge") {
        await jobManager.updateStage(job.jobId, "config-check", 60, 100, "Validating edge holyWisp config");
        const cRes = await configTest({ target: "edge" });
        if (!cRes.ok) {
          await jobManager.finishJob(job.jobId, false, cRes);
          return { ...cRes, jobId: job.jobId };
        }
      }

      await jobManager.updateStage(job.jobId, "backup-and-sync", 75, 100, `${dryRun ? "Dry-run syncing" : "Deploying"} ${proj.name} (${deployMode})`);
      const staleBuildWarnings = [];
      if (!build) {
        const candidateSpecs =
          spec.kind === "multi"
            ? spec.steps.map((s) => proj.deploy.modes[s]).filter(Boolean)
            : [spec];
        for (const cs of candidateSpecs) {
          if (cs.localDir && (cs.kind === "rsync-release" || cs.kind === "rsync" || cs.kind === "holt-web")) {
            const warn = await checkStaleDistWarning(sourceRoot, path.join(sourceRoot, cs.localDir));
            if (warn) {
              staleBuildWarnings.push(warn);
              jobManager.appendLog(job.jobId, warn, "stderr");
            }
          }
        }
      }
      let syncOutcome;
      if (spec.kind === "multi") {
        const subResults = [];
        for (const stepName of spec.steps) {
          const stepRes = await deployModeStep({
            stepSpec: proj.deploy.modes[stepName],
            sourceRoot,
            domain,
            dryRun,
          });
          if (!stepRes.ok) {
            await jobManager.finishJob(job.jobId, false, stepRes);
            return { ...stepRes, jobId: job.jobId };
          }
          subResults.push(stepRes);
        }
        syncOutcome = { ok: true, kind: "multi", steps: subResults };
      } else {
        syncOutcome = await deployModeStep({ stepSpec: spec, sourceRoot, domain, dryRun });
        if (!syncOutcome.ok) {
          await jobManager.finishJob(job.jobId, false, syncOutcome);
          return { ...syncOutcome, jobId: job.jobId };
        }
      }

      let cfOutcome = null;
      const linkedCfConfig = spec.kind !== "cf-worker" ? (spec.cfWorker || proj.cfWorker || null) : null;
      if (linkedCfConfig) {
        const cfCfgPath = path.isAbsolute(linkedCfConfig)
          ? linkedCfConfig
          : path.resolve(sourceRoot, linkedCfConfig);
        if (fs.existsSync(cfCfgPath)) {
          await jobManager.updateStage(
            job.jobId,
            "cf-worker",
            85,
            100,
            `${dryRun ? "Dry-run deploying" : "Deploying"} linked Cloudflare Worker (${linkedCfConfig})`,
          );
          cfOutcome = await deployWorker({ configPath: cfCfgPath, dryRun });
          if (!cfOutcome.ok) {
            await jobManager.finishJob(job.jobId, false, { ...cfOutcome, sync: syncOutcome });
            return { ...cfOutcome, sync: syncOutcome, jobId: job.jobId };
          }
        }
      }

      let healthChecks = [];
      let verifyCheck = null;
      let rolledBack = false;
      const urls = spec.healthUrls || proj.healthUrls || [];
      if (!dryRun && (urls.length > 0 || spec.verifyProfile)) {
        await jobManager.updateStage(job.jobId, "verify", 90, 100, `Verifying ${urls.join(", ") || spec.verifyProfile}`);
        healthChecks =
          urls.length > 0
            ? await probeUrls(urls, {
                retries: 15,
                retryDelayMs: 1000,
                acceptStatuses: spec.healthAcceptStatuses || proj.healthAcceptStatuses || null,
              })
            : [];
        if (spec.verifyProfile) {
          const baseOrigin = urls[0] ? new URL(urls[0]).origin : proj.healthUrls?.[0] ? new URL(proj.healthUrls[0]).origin : "https://vibeos.fracit.al";
          verifyCheck = await verifyDeployProfile(spec.verifyProfile, { baseUrl: baseOrigin });
        }
        const failed = [
          ...healthChecks.filter((h) => !h.ok),
          ...(verifyCheck && !verifyCheck.ok ? verifyCheck.checks.filter((c) => !c.ok) : []),
        ];
        if (failed.length > 0) {
          const rollbackMode =
            spec.kind === "remote-binary" || spec.kind === "rsync-release"
              ? deployMode
              : spec.kind === "multi"
                ? spec.steps.find((s) => {
                    const sk = proj.deploy.modes?.[s]?.kind;
                    return sk === "remote-binary" || sk === "rsync-release";
                  }) || null
                : null;
          if (autoRollback && rollbackMode) {
            await jobManager.updateStage(job.jobId, "rollback", 95, 100, `Verification failed (${failed[0].url}); rolling back`);
            await rollbackTarget({ target: proj.name, mode: rollbackMode });
            rolledBack = true;
          }
          const errPayload = {
            ok: false,
            stage: "verify",
            category: "healthcheck",
            summary: `Health/verify failed for ${failed.map((f) => `${f.url} (${f.status || f.error})`).join(", ")}${rolledBack ? " (auto-rolled back)" : ""}`,
            healthChecks,
            verifyCheck,
            rolledBack,
            sync: syncOutcome,
          };
          await jobManager.finishJob(job.jobId, false, errPayload);
          return { ...errPayload, jobId: job.jobId };
        }
      }

      const primaryHealthUrl = urls[0] || syncOutcome?.liveUrls?.[0] || cfOutcome?.liveUrls?.[0] || null;
      const cfLiveUrl = cfOutcome?.liveUrls?.[0] || null;
      const internalSlug = String(proj.name || "").toLowerCase().replace(/[^a-z0-9-]+/g, "-").replace(/^-+|-+$/g, "");
      const internalUrl = internalSlug ? `https://${internalSlug}.${INT_WILDCARD_DOMAIN}/` : null;
      const liveExtras = [];
      if (cfLiveUrl && cfLiveUrl !== primaryHealthUrl) liveExtras.push(`cf: ${cfLiveUrl}`);
      if (internalUrl) liveExtras.push(`internal: ${internalUrl}`);
      const liveAt = primaryHealthUrl
        ? `live at: ${primaryHealthUrl}${liveExtras.length > 0 ? ` (${liveExtras.join(", ")})` : ""}`
        : internalUrl
          ? `live at: ${internalUrl} (private: wgop/divide only)`
          : null;
      const finalPayload = {
        ok: true,
        jobId: job.jobId,
        target: proj.name,
        mode: deployMode,
        dryRun: Boolean(dryRun),
        sourceRoot,
        sync: syncOutcome,
        ...(cfOutcome ? { cfWorker: cfOutcome } : {}),
        healthChecks,
        verifyCheck,
        rolledBack,
        liveAt,
        ...(staleBuildWarnings.length > 0 ? { staleBuildWarning: staleBuildWarnings.join("; ") } : {}),
        message: `${proj.name} (${deployMode}) ${dryRun ? "dry-run" : "deployed"} successfully${liveAt ? ` - ${liveAt}` : ""}${staleBuildWarnings.length > 0 ? ` [${staleBuildWarnings.join("; ")}]` : ""}`,
      };
      await jobManager.finishJob(job.jobId, true, finalPayload);
      if (!dryRun) {
        await recordEdgeAudit({
          action: "deploy",
          target: `${proj.name}:${deployMode}`,
          ok: true,
          summary: finalPayload.message,
        });
      }
      return { ...finalPayload, durationMs: Date.now() - Date.parse(job.startedAt) };
    } catch (err) {
      const errPayload = {
        ok: false,
        stage: job.stage,
        category: "deploy",
        summary: err?.message || String(err),
      };
      await jobManager.finishJob(job.jobId, false, errPayload);
      if (!dryRun) {
        await recordEdgeAudit({ action: "deploy", target: `${proj.name}:${deployMode}`, ok: false, summary: errPayload.summary });
      }
      return { ...errPayload, jobId: job.jobId };
    }
  };

  const execPromise = execute();

  if (asyncMode) {
    void execPromise;
    return {
      ok: true,
      accepted: true,
      jobId: job.jobId,
      target: proj.name,
      mode: deployMode,
      status: "running",
      logPath: job.logPath,
      message: "Deploy running asynchronously; poll hw_deploy_status or wait for callbacks.",
    };
  }

  const effectiveWaitMs =
    waitMs != null && Number.isFinite(Number(waitMs)) && Number(waitMs) >= 0
      ? Number(waitMs)
      : build || test
        ? 90_000
        : 0;

  if (effectiveWaitMs > 0) {
    const DETACHED = Symbol("detached");
    let detachTimer = null;
    const outcome = await Promise.race([
      execPromise.finally(() => {
        if (detachTimer) clearTimeout(detachTimer);
      }),
      new Promise((resolve) => {
        detachTimer = setTimeout(() => resolve(DETACHED), effectiveWaitMs);
        if (detachTimer.unref) detachTimer.unref();
      }),
    ]);
    if (outcome === DETACHED) {
      const snap = jobManager.getJob(job.jobId, 20);
      return {
        ok: true,
        accepted: true,
        detached: true,
        jobId: job.jobId,
        target: proj.name,
        mode: deployMode,
        status: snap?.status || "running",
        stage: snap?.stage || job.stage,
        progress: snap?.progress ?? job.progress,
        logPath: job.logPath,
        recentLog: snap?.recentLog || [],
        message: `Deploy still running after ${Math.round(effectiveWaitMs / 1000)}s; detached to avoid MCP timeout. Poll hw_deploy_status('${job.jobId}') or wait for callbacks.`,
      };
    }
    return outcome;
  }

  return execPromise;
}

export async function pullServiceLogs({
  service = "holywisp",
  lines = 80,
  since = null,
  until = null,
  priority = null,
  grep = null,
  parseErrors = true,
  devManager = null,
} = {}) {
  if (devManager) {
    const devMatch = devManager.logs({ id: service, lines, parseErrors });
    if (devMatch.ok) {
      return { source: "local-dev", ...devMatch };
    }
  }

  if (isRbacClientMode()) {
    return rbacLogs({ lines, since, until, priority, site: service });
  }

  const target = resolveServiceLogTarget(service);
  const clampedLines = Math.max(1, Math.min(2000, Number(lines) || 80));
  const jArgs = ["journalctl", "-u", target.unit, "-n", String(clampedLines), "--no-pager", "-o", "short-iso"];
  if (since) {
    if (!/^[a-zA-Z0-9 _.:+-]+$/.test(String(since))) throw new Error("Invalid `since` expression.");
    jArgs.push("--since", String(since));
  }
  if (until) {
    if (!/^[a-zA-Z0-9 _.:+-]+$/.test(String(until))) throw new Error("Invalid `until` expression.");
    jArgs.push("--until", String(until));
  }
  if (priority !== null && priority !== undefined) {
    if (!/^[0-7]|emerg|alert|crit|err|warning|notice|info|debug$/.test(String(priority))) {
      throw new Error("Invalid `priority` filter.");
    }
    jArgs.push("-p", String(priority));
  }

  const cmd = jArgs.map(shQuote).join(" ");
  const sshRes = await sshRun(target.host, cmd, 15_000);
  if (!sshRes.ok) {
    return formatFailureReport({
      stage: "logs",
      command: `ssh ${target.host} ${cmd}`,
      exitCode: sshRes.exitCode,
      durationMs: sshRes.durationMs,
      stdout: sshRes.stdout,
      stderr: sshRes.stderr,
      category: "deploy",
    });
  }

  let logLines = sshRes.stdout.split("\n").filter(Boolean);
  const activeGrep = grep || target.grep;
  if (activeGrep) {
    const re = new RegExp(activeGrep, "i");
    const filtered = logLines.filter((l) => re.test(l));
    if (filtered.length > 0 || grep) {
      logLines = filtered;
    }
  }

  const out = {
    ok: true,
    source: "systemd-journal",
    service: target.service,
    unit: target.unit,
    host: target.host,
    grepApplied: activeGrep || null,
    lineCount: logLines.length,
    lines: logLines,
  };
  if (parseErrors) {
    out.diagnostics = parseDiagnostics(logLines.join("\n"), { category: "holywisp" });
  }
  return out;
}

export async function queryRuntimeApi({ url = "http://127.0.0.1:6001/_hw/status", method = "GET", token = null, body = null } = {}) {
  const parsed = new URL(url);
  if (parsed.protocol !== "http:" && parsed.protocol !== "https:") {
    throw new Error("hw_runtime_api only supports http:// or https:// loopback URLs.");
  }
  const host = parsed.hostname.toLowerCase();
  if (host !== "127.0.0.1" && host !== "localhost" && host !== "::1" && host !== "[::1]") {
    throw new Error("hw_runtime_api only targets loopback URLs (127.0.0.1 / localhost).");
  }
  const headers = {};
  if (token) headers.authorization = `Bearer ${token}`;
  if (body) headers["content-type"] = "application/json";
  const resp = await fetch(parsed.href, {
    method,
    headers,
    redirect: "error",
    body: body ? (typeof body === "string" ? body : JSON.stringify(body)) : undefined,
    signal: AbortSignal.timeout(5000),
  });
  const text = await resp.text();
  let json = null;
  try {
    json = JSON.parse(text);
  } catch {}
  return { ok: resp.ok, status: resp.status, url, data: json ?? text };
}

const PROTECTED_CORE_SITES = new Set([
  "wisp.baby",
  "fracital",
  "krunk.io",
  "stomp",
  "vibeos",
  "vault",
  "edge-services",
  "abstract",
  "holyunblocker",
  "pages.eli.gift",
  "flyinggorilla",
  "kewl",
  "snootyrecords",
  "splash",
]);

const PROTECTED_CORE_UNITS = new Set([
  "abulxt-edge-wisp.service",
  "abulxt-edge-router.service",
  "cloudflared-divide-edge.service",
  "edge-mail.service",
  "kewl-tunnel.service",
  "kn-brain-coord.service",
  "kn-brain-finder.service",
  "kn-rentd.service",
]);

const NEVER_DELETE_SYSTEM_UNITS = new Set([
  "ssh.service",
  "sshd.service",
  "dbus.service",
  "cron.service",
  "systemd-journald.service",
  "systemd-logind.service",
  "systemd-networkd.service",
  "systemd-udevd.service",
]);

function assertNoControlChars(value, field) {
  if (value !== null && value !== undefined && /[\r\n\0]/.test(String(value))) {
    throw new Error(`Invalid newline or NUL byte in '${field}'.`);
  }
}

export const INT_WILDCARD_DOMAIN = "int.eli.gift";
export const INT_WILDCARD_PUBLIC_IP = "91.199.82.174";
export const INT_PRIVATE_ACL_LINES = [
  "allow 172.16.8.0/24;",
  "allow fd4a:67bb:666b::/64;",
  "allow 172.16.5.0/24;",
  "allow fd42:172:16:5::/64;",
  "allow 127.0.0.1/8;",
  "allow ::1/128;",
  "deny all;",
];

function isIntWildcardHost(host) {
  const h = String(host || "").toLowerCase().replace(/\.$/, "");
  return h === INT_WILDCARD_DOMAIN || h.endsWith(`.${INT_WILDCARD_DOMAIN}`);
}

export function buildSiteConfigTemplate({
  name,
  serverNames,
  root,
  proxyPass,
  preset = "auto",
  coopCoep = false,
  listenPort = 443,
  visibility = null,
}) {
  const names = (Array.isArray(serverNames) && serverNames.length > 0 ? serverNames : [`${name}.${INT_WILDCARD_DOMAIN}`])
    .map((s) => String(s).trim())
    .filter(Boolean);
  for (const s of names) assertNoControlChars(s, "serverNames");
  if (root) assertNoControlChars(root, "root");
  if (proxyPass) assertNoControlChars(proxyPass, "proxyPass");
  assertNoControlChars(preset, "preset");

  const hasIntHost = names.some((s) => isIntWildcardHost(s));
  const resolvedVisibility =
    visibility === "public" || visibility === "private"
      ? visibility
      : hasIntHost
        ? "private"
        : "public";

  const lines = [
    `# managed-by: holywisp-mcp (${name}) [${resolvedVisibility}]`,
    "server {",
    `    listen ${Number(listenPort) || 443};`,
    `    server_name ${names.join(" ")};`,
  ];
  if (resolvedVisibility === "private") {
    for (const acl of INT_PRIVATE_ACL_LINES) {
      lines.push(`    ${acl}`);
    }
  }
  if (coopCoep) {
    lines.push('    add_header Cross-Origin-Opener-Policy "same-origin" always;');
    lines.push('    add_header Cross-Origin-Embedder-Policy "require-corp" always;');
    lines.push('    add_header Cross-Origin-Resource-Policy "cross-origin" always;');
  }
  if (proxyPass) {
    lines.push("    location / {");
    lines.push(`        proxy_pass ${proxyPass};`);
    lines.push("    }");
  } else if (root) {
    lines.push(`    site ${root} {`);
    lines.push(`        preset ${preset};`);
    lines.push("    }");
    lines.push("    location / {");
    lines.push("        try_files $uri $uri.html $uri/ /index.html;");
    lines.push("    }");
  } else {
    throw new Error("For kind='site', provide rawConfig or at least one of root or proxyPass.");
  }
  lines.push("}", "");
  return lines.join("\n");
}

function buildSiteConfigFromOpts(opts) {
  return buildSiteConfigTemplate(opts);
}

export function parseSiteLinksFromConfigs(confEntries = []) {
  const byInternal = new Map();
  const publicOnly = [];
  const blockRe = /server\s*\{([\s\S]*?)\n\}/g;

  for (const entry of confEntries) {
    const file = entry?.file || "unknown.conf";
    const text = String(entry?.content || "");
    const blocks = [...text.matchAll(blockRe)].map((m) => m[1]);
    if (blocks.length === 0) continue;

    for (const body of blocks) {
      const snMatch = /^\s*server_name\s+([^;]+);/m.exec(body);
      if (!snMatch) continue;
      const names = snMatch[1]
        .trim()
        .split(/\s+/)
        .filter((n) => n && n !== "_");
      if (names.length === 0) continue;

      const isPrivate = /^\s*deny\s+all\s*;/m.test(body);
      const proxyMatch = /^\s*proxy_pass\s+([^;\s]+)\s*;/m.exec(body);
      const sslNameMatch = /^\s*proxy_ssl_name\s+([^;\s]+)\s*;/m.exec(body);
      const hostHdrMatch = /^\s*proxy_set_header\s+Host\s+([^;\s]+)\s*;/m.exec(body);
      const publicUrlOverride = /^\s*#\s*public-url:\s*(https?:\/\/\S+)/m.exec(body)?.[1] || null;
      const proxyTarget = proxyMatch ? proxyMatch[1] : null;
      const proxiedHost = sslNameMatch?.[1] || (hostHdrMatch?.[1] && hostHdrMatch[1] !== "$host" ? hostHdrMatch[1] : null);

      const intNames = names.filter((n) => isIntWildcardHost(n) && !n.startsWith("*."));
      const wildInt = names.find((n) => n === `*.${INT_WILDCARD_DOMAIN}`);
      if (intNames.length > 0) {
        const host = intNames[0];
        const isRootInt = host === INT_WILDCARD_DOMAIN;
        const sub = isRootInt ? "* (catch-all)" : host.slice(0, -(INT_WILDCARD_DOMAIN.length + 1));
        const internalUrl = `https://${host}/`;
        const isLoopbackProxy = proxyTarget && /^https?:\/\/(127\.0\.0\.1|localhost)(:\d+)?/.test(proxyTarget);
        const publicUrl = publicUrlOverride || (isLoopbackProxy && proxiedHost ? `https://${proxiedHost}/` : null);
        byInternal.set(isRootInt ? "*" : sub, {
          name: sub,
          internalUrl: isRootInt ? `https://*.${INT_WILDCARD_DOMAIN}/` : internalUrl,
          publicUrl,
          visibility: isPrivate ? "private" : "public",
          target: proxyTarget || (proxiedHost ? `https://${proxiedHost}` : "-"),
          siteFile: file,
        });
      } else if (wildInt) {
        byInternal.set("*", {
          name: "* (catch-all)",
          internalUrl: `https://*.${INT_WILDCARD_DOMAIN}/`,
          publicUrl: publicUrlOverride,
          visibility: isPrivate ? "private" : "public",
          target: proxyTarget || "-",
          siteFile: file,
        });
      } else {
        const primary = names.find((n) => !n.startsWith("*.")) || names[0];
        if (
          primary.startsWith("*.") ||
          primary.startsWith("www.") ||
          primary.startsWith("discord.") ||
          primary.endsWith(".internal") ||
          primary === "krunker.zip" ||
          primary === "fg.fracit.al"
        ) {
          continue;
        }
        publicOnly.push({
          name: file.replace(/\.conf$/, ""),
          internalUrl: null,
          publicUrl: publicUrlOverride || `https://${primary}/`,
          visibility: isPrivate ? "private" : "public",
          target: proxyTarget || "edge",
          siteFile: file,
        });
      }
    }
  }

  const out = [...byInternal.values()].sort((a, b) => {
    if (a.name.startsWith("*")) return 1;
    if (b.name.startsWith("*")) return -1;
    return a.name.localeCompare(b.name);
  });

  const knownPublic = new Set(out.map((r) => r.publicUrl).filter(Boolean));
  for (const p of publicOnly) {
    if (!knownPublic.has(p.publicUrl)) {
      knownPublic.add(p.publicUrl);
      out.push(p);
    }
  }
  return out;
}

export function renderSiteLinksTable(links = [], opts = {}) {
  const width = getTermWidth(opts.width ?? null);
  const theme = createTheme(shouldUseColor({ color: opts.color ?? null }));
  const rows = Array.isArray(links) ? links : [];
  const privCount = rows.filter((r) => r.visibility === "private").length;
  const pubCount = rows.length - privCount;

  const headerLines = [
    `Wildcard: ${theme.cyan(`*.${INT_WILDCARD_DOMAIN}`)} -> ${theme.white(INT_WILDCARD_PUBLIC_IP)} ${theme.gray("(DNS-only / grey cloud)")}`,
    `Totals:   ${theme.white(rows.length)} links (${theme.yellow(`${privCount} private`)}, ${theme.green(`${pubCount} public`)}) ${theme.gray("| private = wgop/divide only, blocked from Wisp")}`,
  ];
  if (opts.wildcardDns) {
    const wd = opts.wildcardDns;
    if (wd.ok && Array.isArray(wd.ips) && wd.ips.includes(INT_WILDCARD_PUBLIC_IP)) {
      headerLines.push(`DNS:      ${theme.badge("OK", "ok")} ${theme.green(`*.${INT_WILDCARD_DOMAIN} -> ${wd.ips.join(", ")}`)}`);
    } else if (wd.ok && Array.isArray(wd.ips) && wd.ips.length > 0) {
      headerLines.push(
        `DNS:      ${theme.badge("WARN", "warn")} ${theme.yellow(`*.${INT_WILDCARD_DOMAIN} resolved to ${wd.ips.join(", ")} (expected ${INT_WILDCARD_PUBLIC_IP})`)}`,
      );
    } else {
      headerLines.push(
        `DNS:      ${theme.badge("MISSING", "warn")} ${theme.yellow(`add '*.int' A ${INT_WILDCARD_PUBLIC_IP} (DNS-only) in Cloudflare (eli.gift)`)}`,
      );
    }
  }
  const header = renderBox({
    title: "holyWisp Edge Links",
    subtitle: `*.${INT_WILDCARD_DOMAIN}`,
    lines: headerLines,
    width,
    theme,
    tone: "cyan",
  });

  if (rows.length === 0) {
    return `${header}\n${theme.gray("(no matching links)")}`;
  }

  const columns = [
    {
      key: "name",
      title: "service",
      align: "left",
      priority: 1,
      format: (v, _r, t) => t.cyan(v),
    },
    {
      key: "visibility",
      title: "vis",
      align: "left",
      priority: 1,
      format: (v, _r, t) => (v === "private" ? t.badge("PRIVATE", "warn") : t.badge("PUBLIC", "ok")),
    },
    {
      key: "internalUrl",
      title: "internal",
      align: "left",
      priority: 1,
      format: (v, _r, t) => (v && v !== "-" ? t.white(v) : t.gray("-")),
    },
    {
      key: "publicUrl",
      title: "public",
      align: "left",
      priority: 2,
      format: (v, _r, t) => (v && v !== "-" ? t.green(v) : t.gray("-")),
    },
    {
      key: "target",
      title: "target",
      align: "left",
      priority: 3,
      format: (v, _r, t) => t.gray(v || "-"),
    },
  ];

  const tableRows = rows.map((r) => ({
    ...r,
    internalUrl: r.internalUrl || "-",
    publicUrl: r.publicUrl || "-",
    target: r.target || "-",
  }));
  const tableStr = renderResponsiveTable({ columns, rows: tableRows, width, theme });
  return `${header}\n${tableStr}`;
}

export async function fetchEdgeSiteLinks({ width = null, color = null, filter = null, visibility = null } = {}) {
  const py = [
    "import glob, json, os",
    "items = []",
    'for p in sorted(glob.glob("/etc/holywisp/sites-enabled/*.conf")):',
    "    try:",
    "        with open(p, 'r', encoding='utf-8', errors='replace') as f:",
    "            items.append({'file': os.path.basename(p), 'content': f.read()})",
    "    except Exception:",
    "        pass",
    "print(json.dumps(items))",
  ].join("\n");
  const [sshRes, wildcardDns] = await Promise.all([
    sshRun(EDGE_HOST, `python3 -c ${shQuote(py)}`, 10_000),
    Promise.race([
      dns
        .resolve4(`probe.${INT_WILDCARD_DOMAIN}`)
        .then((ips) => ({ ok: ips.length > 0, ips, expected: INT_WILDCARD_PUBLIC_IP }))
        .catch((err) => ({ ok: false, ips: [], expected: INT_WILDCARD_PUBLIC_IP, error: err?.code || String(err) })),
      new Promise((resolve) =>
        setTimeout(() => resolve({ ok: false, ips: [], expected: INT_WILDCARD_PUBLIC_IP, error: "TIMEOUT" }), 1500).unref(),
      ),
    ]),
  ]);
  if (!sshRes.ok) {
    return {
      ok: false,
      error: sshRes.stderr || sshRes.stdout || "Failed to read edge site configs",
    };
  }
  let entries = [];
  try {
    entries = JSON.parse(sshRes.stdout.trim() || "[]");
  } catch (err) {
    return { ok: false, error: `Invalid site config JSON: ${err.message}` };
  }
  let links = parseSiteLinksFromConfigs(entries);
  if (visibility === "private" || visibility === "public") {
    links = links.filter((r) => r.visibility === visibility);
  }
  if (filter) {
    const q = String(filter).trim().toLowerCase();
    links = links.filter(
      (r) =>
        r.name.toLowerCase().includes(q) ||
        (r.internalUrl || "").toLowerCase().includes(q) ||
        (r.publicUrl || "").toLowerCase().includes(q) ||
        (r.target || "").toLowerCase().includes(q),
    );
  }
  return {
    ok: true,
    wildcardDomain: INT_WILDCARD_DOMAIN,
    wildcardIp: INT_WILDCARD_PUBLIC_IP,
    wildcardDns,
    count: links.length,
    links,
    formatted: renderSiteLinksTable(links, { width, color, wildcardDns }),
  };
}

function buildSystemdUnitFromOpts({
  name,
  description,
  execStart,
  workingDirectory = null,
  user = null,
  environment = {},
  restart = "always",
  after = "network-online.target",
}) {
  assertNoControlChars(description, "description");
  assertNoControlChars(execStart, "execStart");
  if (!execStart || !String(execStart).trim()) {
    throw new Error("For kind='systemd', provide unitContent or execStart.");
  }
  assertNoControlChars(workingDirectory, "workingDirectory");
  assertNoControlChars(user, "user");
  assertNoControlChars(restart, "restart");
  assertNoControlChars(after, "after");

  const lines = [
    "# managed-by: holywisp-mcp",
    "[Unit]",
    `Description=${description || `holyWisp managed service (${name})`}`,
    `After=${after}`,
    "",
    "[Service]",
    "Type=simple",
    `ExecStart=${execStart}`,
  ];
  if (workingDirectory) lines.push(`WorkingDirectory=${workingDirectory}`);
  if (user) lines.push(`User=${user}`);
  if (environment && typeof environment === "object") {
    for (const [k, v] of Object.entries(environment)) {
      if (!/^[A-Za-z_][A-Za-z0-9_]*$/.test(k)) {
        throw new Error(`Invalid environment variable name: '${k}'`);
      }
      assertNoControlChars(v, `environment.${k}`);
      lines.push(`Environment="${k}=${String(v).replace(/["\\]/g, "\\$&")}"`);
    }
  }
  lines.push(`Restart=${restart}`, "RestartSec=1", "", "[Install]", "WantedBy=multi-user.target", "");
  return lines.join("\n");
}

export async function serviceAdd(opts = {}) {
  const kind = opts.kind || "site";
  const name = String(opts.name || "").trim();
  if (!name) throw new Error("`name` is required.");

  if (kind === "registry") {
    if (!SAFE_SITE_RE.test(name)) {
      throw new Error(`Invalid service name '${name}'.`);
    }
    const saved = saveCustomService({
      name,
      aliases: opts.aliases || [],
      repo: opts.repo || null,
      description: opts.description || `Custom service ${name}`,
      site: opts.site || null,
      unit: opts.unit || null,
      builds: opts.builds || {},
      tests: opts.tests || {},
      dev: opts.dev || {},
      deploy: opts.deploy || null,
      healthUrls: opts.healthUrls || [],
    });
    return { ok: true, kind: "registry", name, service: saved };
  }

  if (kind === "site") {
    const clean = name.replace(/\.conf$/, "");
    if (!SAFE_SITE_RE.test(clean)) {
      throw new Error(`Invalid site name '${name}'.`);
    }
    if (isRbacClientMode()) {
      return rbacSiteUpsert({
        site: clean,
        content: opts.rawConfig ? String(opts.rawConfig) : null,
        serverNames: opts.serverNames || null,
        proxyPass: opts.proxyPass || null,
        root: opts.root || null,
        preset: opts.preset || "auto",
        dryRun: Boolean(opts.dryRun),
        enable: opts.enable ?? true,
        reload: opts.reload ?? true,
      });
    }
    const resolvedNames = (
      Array.isArray(opts.serverNames) && opts.serverNames.length > 0
        ? opts.serverNames
        : [`${clean}.${INT_WILDCARD_DOMAIN}`]
    )
      .map((s) => String(s).trim())
      .filter(Boolean);
    const hasIntHost = resolvedNames.some((s) => isIntWildcardHost(s));
    const resolvedVisibility =
      opts.visibility === "public" || opts.visibility === "private"
        ? opts.visibility
        : hasIntHost
          ? "private"
          : "public";
    const primaryHost = resolvedNames[0] || `${clean}.${INT_WILDCARD_DOMAIN}`;
    const liveUrl = `https://${primaryHost}/`;
    const liveAt =
      resolvedVisibility === "private"
        ? `live at: ${liveUrl} (private: wgop/divide only)`
        : `live at: ${liveUrl} (public)`;

    const content = opts.rawConfig
      ? String(opts.rawConfig)
      : buildSiteConfigFromOpts({
          name: clean,
          serverNames: resolvedNames,
          root: opts.root,
          proxyPass: opts.proxyPass,
          preset: opts.preset,
          coopCoep: Boolean(opts.coopCoep),
          listenPort: opts.listenPort,
          visibility: resolvedVisibility,
        });

    if (opts.mkdirRoot && opts.root && !opts.dryRun) {
      assertNoControlChars(opts.root, "root");
      const mk = await sshRun(EDGE_HOST, `mkdir -p ${shQuote(opts.root)}`, 10_000);
      if (!mk.ok) {
        return formatFailureReport({
          stage: "site-add-mkdir",
          command: `mkdir -p ${opts.root}`,
          exitCode: mk.exitCode,
          durationMs: mk.durationMs,
          stdout: mk.stdout,
          stderr: mk.stderr,
          category: "deploy",
        });
      }
    }

    const rel = `sites-available/${clean}.conf`;
    const applied = await configApply({
      file: rel,
      content,
      dryRun: Boolean(opts.dryRun),
      enable: opts.enable ?? true,
      reload: opts.reload ?? true,
      _skipAudit: true,
    });
    if (!opts.dryRun) {
      await recordEdgeAudit({
        action: "service_add",
        target: `site:${clean}`,
        ok: applied.ok,
        summary: applied.ok ? `Added site ${clean}` : applied.summary || "site add failed",
      });
    }
    return {
      ...applied,
      kind: "site",
      site: clean,
      visibility: resolvedVisibility,
      liveUrl,
      liveAt,
      renderedConfig: opts.dryRun ? content : undefined,
    };
  }

  if (kind === "systemd") {
    const base = name.endsWith(".service") ? name : `${name}.service`;
    if (!SAFE_UNIT_RE.test(base) || NEVER_DELETE_SYSTEM_UNITS.has(base)) {
      throw new Error(`Invalid or protected systemd unit name '${base}'.`);
    }
    const unitContent = opts.unitContent
      ? `${opts.unitContent.includes("# managed-by: holywisp-mcp") ? "" : "# managed-by: holywisp-mcp\n"}${opts.unitContent}`
      : buildSystemdUnitFromOpts({
          name: base,
          description: opts.description,
          execStart: opts.execStart,
          workingDirectory: opts.workingDirectory,
          user: opts.user,
          environment: opts.environment,
          restart: opts.restart,
          after: opts.after,
        });

    if (opts.dryRun) {
      return { ok: true, kind: "systemd", dryRun: true, unit: base, unitPath: `/etc/systemd/system/${base}`, unitContent };
    }

    const unitPath = `/etc/systemd/system/${base}`;
    const enableFlag = opts.enable ?? true;
    const startFlag = opts.start ?? true;
    const overwriteFlag = Boolean(opts.overwrite);

    const script = [
      "set -euo pipefail",
      `DEST=${shQuote(unitPath)}`,
      ...(overwriteFlag ? [] : ['if [ -e "$DEST" ]; then echo "Unit already exists: $DEST (pass overwrite=true)" >&2; exit 2; fi']),
      'NEW="${DEST}.new"',
      'cat > "$NEW"',
      'chmod 0644 "$NEW"',
      'mv "$NEW" "$DEST"',
      "systemctl daemon-reload",
      ...(enableFlag ? [`systemctl enable ${shQuote(base)}`] : []),
      ...(startFlag ? [`systemctl restart ${shQuote(base)}`] : []),
      `systemctl show ${shQuote(base)} --no-pager -p Id -p ActiveState -p SubState -p MainPID -p UnitFileState`,
    ].join("\n");

    const res = await sshRun(EDGE_HOST, script, 25_000, { input: unitContent });
    if (!res.ok) {
      const logTail = await sshRun(EDGE_HOST, `journalctl -u ${shQuote(base)} -n 25 --no-pager 2>/dev/null || true`, 5000);
      const fail = {
        ...formatFailureReport({
          stage: "systemd-add",
          command: `install+start ${base}`,
          exitCode: res.exitCode,
          durationMs: res.durationMs,
          stdout: res.stdout,
          stderr: `${res.stderr}\n${logTail.stdout || ""}`,
          category: "systemd",
        }),
        unit: base,
      };
      await recordEdgeAudit({ action: "service_add", target: `systemd:${base}`, ok: false, summary: fail.summary });
      return fail;
    }

    const props = {};
    for (const l of res.stdout.split("\n")) {
      const eq = l.indexOf("=");
      if (eq > 0) props[l.slice(0, eq).trim()] = l.slice(eq + 1).trim();
    }

    await recordEdgeAudit({
      action: "service_add",
      target: `systemd:${base}`,
      ok: true,
      summary: `Installed systemd ${base} (${props.ActiveState}/${props.SubState}, pid=${props.MainPID || "-"})`,
    });

    return {
      ok: true,
      kind: "systemd",
      host: EDGE_HOST,
      unit: base,
      unitPath,
      activeState: props.ActiveState || null,
      subState: props.SubState || null,
      unitFileState: props.UnitFileState || null,
      mainPid: Number.parseInt(props.MainPID, 10) || null,
    };
  }

  throw new Error(`Invalid service kind '${kind}'. Use: site, systemd, registry.`);
}

export async function serviceDelete(opts = {}) {
  const kind = opts.kind || "site";
  const name = String(opts.name || "").trim();
  const force = Boolean(opts.force);
  const purge = Boolean(opts.purge);
  if (!name) throw new Error("`name` is required.");

  if (kind === "registry") {
    const res = deleteCustomService(name);
    if (!res.existed) {
      return { ok: false, kind: "registry", name, error: `No custom service '${name}' found in registry.` };
    }
    return { ok: true, kind: "registry", name, deleted: true };
  }

  if (kind === "site") {
    const clean = name.replace(/\.conf$/, "");
    if (!SAFE_SITE_RE.test(clean)) {
      throw new Error(`Invalid site name '${name}'.`);
    }
    if (isRbacClientMode()) {
      return rbacSiteDelete({ site: clean, purge, reload: opts.reload ?? true });
    }
    if (PROTECTED_CORE_SITES.has(clean) && !force) {
      return {
        ok: false,
        kind: "site",
        site: clean,
        error: `Refusing to delete core site '${clean}' without force=true (use hw_site_toggle to disable instead).`,
      };
    }

    const avail = `/etc/holywisp/sites-available/${clean}.conf`;
    const enabled = `/etc/holywisp/sites-enabled/${clean}.conf`;
    const reload = opts.reload ?? true;

    const script = [
      "set -euo pipefail",
      `AVAIL=${shQuote(avail)}`,
      `ENABLED=${shQuote(enabled)}`,
      'if [ ! -e "$AVAIL" ] && [ ! -L "$ENABLED" ]; then echo "Site does not exist: $AVAIL" >&2; exit 2; fi',
      'HAD_AVAIL=0; HAD_ENABLED=0',
      'if [ -L "$ENABLED" ]; then HAD_ENABLED=1; rm -f "$ENABLED"; fi',
      `if [ -f "$AVAIL" ]; then HAD_AVAIL=1; cp -a "$AVAIL" "\${AVAIL}.prev"; rm -f "$AVAIL"; fi`,
      "set +e",
      LOAD_ENV_SH,
      `OUT=$(${EDGE_HOLYWISP_BIN} -t --nginx-config ${shQuote(EDGE_NGINX_CONF)} 2>&1)`,
      "RC=$?",
      "set -e",
      'if [ "$RC" -ne 0 ]; then',
      '  if [ "$HAD_AVAIL" -eq 1 ]; then mv "${AVAIL}.prev" "$AVAIL"; fi',
      '  if [ "$HAD_ENABLED" -eq 1 ]; then ln -sfn "$AVAIL" "$ENABLED"; fi',
      '  echo "$OUT" >&2',
      "  exit $RC",
      "fi",
      ...(purge ? ['rm -f "${AVAIL}.prev"'] : []),
      ...(reload
        ? [
            "systemctl kill -s HUP abulxt-edge-wisp.service",
            "systemctl is-active --quiet abulxt-edge-wisp.service",
          ]
        : []),
      'echo "$OUT"',
    ].join("\n");

    const res = await sshRun(EDGE_HOST, script, 20_000);
    if (!res.ok) {
      const fail = formatFailureReport({
        stage: "site-delete",
        command: `delete site ${clean}`,
        exitCode: res.exitCode,
        durationMs: res.durationMs,
        stdout: res.stdout,
        stderr: res.stderr,
        category: "config",
      });
      await recordEdgeAudit({ action: "service_delete", target: `site:${clean}`, ok: false, summary: fail.summary });
      return fail;
    }
    await recordEdgeAudit({ action: "service_delete", target: `site:${clean}`, ok: true, summary: `Deleted site ${clean}` });
    return {
      ok: true,
      kind: "site",
      site: clean,
      deleted: true,
      purgedBackup: purge,
      reloaded: Boolean(reload),
    };
  }

  if (kind === "systemd") {
    const base = name.endsWith(".service") ? name : `${name}.service`;
    if (!SAFE_UNIT_RE.test(base)) {
      throw new Error(`Invalid systemd unit name '${base}'.`);
    }
    if (NEVER_DELETE_SYSTEM_UNITS.has(base) || base.startsWith("systemd-")) {
      return { ok: false, kind: "systemd", unit: base, error: `System unit '${base}' cannot be deleted.` };
    }
    if ((PROTECTED_CORE_UNITS.has(base) || base.startsWith("kn-")) && !force) {
      return {
        ok: false,
        kind: "systemd",
        unit: base,
        error: `Refusing to delete core edge unit '${base}' without force=true.`,
      };
    }

    const unitPath = `/etc/systemd/system/${base}`;
    const script = [
      "set -euo pipefail",
      `UNIT=${shQuote(base)}`,
      `DEST=${shQuote(unitPath)}`,
      'if [ ! -e "$DEST" ]; then echo "Unit file not found: $DEST" >&2; exit 2; fi',
      'systemctl stop "$UNIT" 2>/dev/null || true',
      'systemctl disable "$UNIT" 2>/dev/null || true',
      'rm -f "$DEST"',
      "systemctl daemon-reload",
      'systemctl reset-failed "$UNIT" 2>/dev/null || true',
    ].join("\n");

    const res = await sshRun(EDGE_HOST, script, 25_000);
    if (!res.ok) {
      const fail = formatFailureReport({
        stage: "systemd-delete",
        command: `delete unit ${base}`,
        exitCode: res.exitCode,
        durationMs: res.durationMs,
        stdout: res.stdout,
        stderr: res.stderr,
        category: "systemd",
      });
      await recordEdgeAudit({ action: "service_delete", target: `systemd:${base}`, ok: false, summary: fail.summary });
      return fail;
    }
    await recordEdgeAudit({ action: "service_delete", target: `systemd:${base}`, ok: true, summary: `Deleted systemd ${base}` });
    return {
      ok: true,
      kind: "systemd",
      host: EDGE_HOST,
      unit: base,
      deleted: true,
    };
  }

  throw new Error(`Invalid service kind '${kind}'. Use: site, systemd, registry.`);
}
