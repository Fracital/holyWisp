/**
 * Edge & backbone deployment, systemd service control, config inspection/validation/application,
 * service logs, pm2-style backbone listing, and wisp.baby stats dashboard.
 */
import crypto from "node:crypto";
import fs from "node:fs";
import net from "node:net";
import os from "node:os";
import path from "node:path";
import tls from "node:tls";
import { recordEdgeAudit } from "./audit.mjs";
import { formatFailureReport, parseDiagnostics, tailLines } from "./diagnostics.mjs";
import { runCommand } from "./exec.mjs";
import {
  isRbacClientMode,
  rbacLogs,
  rbacReload,
  rbacSiteDelete,
  rbacSiteList,
  rbacSiteRead,
  rbacSiteToggle,
  rbacSiteUpsert,
} from "./rbac.mjs";
import {
  AMPH_HOST,
  CORE_EDGE_UNITS,
  deleteCustomService,
  EDGE_HOST,
  getMergedProjects,
  HOLYWISP_RELEASE_BIN,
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
const LOAD_ENV_SH =
  "for f in /etc/holywisp/*.env; do [ -f \"$f\" ] || continue; while IFS= read -r line || [ -n \"$line\" ]; do case \"$line\" in ''|'#'*) continue;; *=*) k=${line%%=*}; v=${line#*=}; v=${v%$'\\r'}; export \"$k=$v\";; esac; done < \"$f\"; done";

const SAFE_SITE_RE = /^[a-zA-Z0-9._-]+$/;
const SAFE_UNIT_RE = /^[a-zA-Z0-9@._-]+\.service$/;
const SAFE_CONF_REL_RE = /^[a-zA-Z0-9._/-]+$/;

function sshRun(host, remoteCmd, timeoutMs = 15_000, extra = {}) {
  return runCommand("ssh", [...SSH_OPTS, host, remoteCmd], { timeoutMs, ...extra });
}

function shQuote(s) {
  return `'${String(s).replace(/'/g, `'\\''`)}'`;
}

function validateEdgeRelPath(rel) {
  const clean = String(rel || "").replace(/^\/+/, "");
  if (!clean || clean.includes("..") || !SAFE_CONF_REL_RE.test(clean)) {
    throw new Error(`Invalid relative config path under /etc/holywisp/: '${rel}'`);
  }
  if (!clean.endsWith(".conf") && !clean.endsWith(".toml")) {
    throw new Error(`Config path must end with .conf or .toml: '${rel}'`);
  }
  return clean;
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

export async function probeUrls(urls = [], { retries = 6, retryDelayMs = 500 } = {}) {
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
        const ok = resp.status >= 200 && resp.status < 400;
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

export function renderPm2Table(rows) {
  const cols = [
    { key: "id", title: "id", align: "right" },
    { key: "name", title: "name", align: "left" },
    { key: "scope", title: "scope", align: "left" },
    { key: "mode", title: "mode", align: "left" },
    { key: "pid", title: "pid", align: "right" },
    { key: "uptime", title: "uptime", align: "left" },
    { key: "restarts", title: "↺", align: "right" },
    { key: "status", title: "status", align: "left" },
    { key: "cpuStr", title: "cpu", align: "right" },
    { key: "memStr", title: "mem", align: "right" },
    { key: "endpoint", title: "target", align: "left" },
  ];

  const fmtMem = (mb) => {
    const val = Number(mb);
    if (!Number.isFinite(val)) return "-";
    return val >= 1024 ? `${(val / 1024).toFixed(2)} GB` : `${val.toFixed(1)} MB`;
  };

  const shaped = rows.map((r, idx) => ({
    id: String(r.id ?? idx),
    name: r.name || "-",
    scope: r.scope || "-",
    mode: r.mode || "-",
    pid: r.pid ? String(r.pid) : "-",
    uptime: r.uptime || "-",
    restarts: r.restarts != null ? String(r.restarts) : "0",
    status: r.status || "unknown",
    cpuStr: r.cpuPct != null ? `${Number(r.cpuPct).toFixed(1)}%` : "-",
    memStr: r.memMb != null ? fmtMem(r.memMb) : "-",
    endpoint: r.endpoint || "-",
  }));

  let totalRow = null;
  if (rows.length > 0) {
    const totalCpu = rows.reduce((acc, r) => acc + (Number(r.cpuPct) || 0), 0);
    const totalMemMb = rows.reduce((acc, r) => acc + (Number(r.memMb) || 0), 0);
    const totalRestarts = rows.reduce((acc, r) => acc + (Number(r.restarts) || 0), 0);
    const onlineCount = rows.filter((r) => r.status === "online").length;
    const scopes = [...new Set(rows.map((r) => r.scope).filter(Boolean))];
    totalRow = {
      id: "Σ",
      name: `TOTAL (${rows.length} svc)`,
      scope: scopes.length === 1 ? scopes[0] : "all",
      mode: "-",
      pid: "-",
      uptime: "-",
      restarts: String(totalRestarts),
      status: `${onlineCount}/${rows.length}`,
      cpuStr: `${totalCpu.toFixed(1)}%`,
      memStr: fmtMem(totalMemMb),
      endpoint: "-",
    };
  }

  const allRows = totalRow ? [...shaped, totalRow] : shaped;
  const widths = cols.map((c) => Math.max(c.title.length, ...allRows.map((r) => String(r[c.key]).length)));
  const hLine = (l, m, r) => `${l}${widths.map((w) => "─".repeat(w + 2)).join(m)}${r}`;
  const fmtRow = (obj) => `│${cols.map((c, i) => ` ${padCell(obj[c.key], widths[i], c.align)} `).join("│")}│`;

  const headerObj = Object.fromEntries(cols.map((c) => [c.key, c.title]));
  return [
    hLine("┌", "┬", "┐"),
    fmtRow(headerObj),
    hLine("├", "┼", "┤"),
    ...shaped.map(fmtRow),
    ...(totalRow ? [hLine("├", "┼", "┤"), fmtRow(totalRow)] : []),
    hLine("└", "┴", "┘"),
  ].join("\n");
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

const EDGE_HOST_USAGE_PY = `
import json, os, time
def read_cpu():
    with open("/proc/stat") as f:
        p = [int(x) for x in f.readline().split()[1:]]
    idle = p[3] + (p[4] if len(p) > 4 else 0)
    return idle, sum(p)
i1, t1 = read_cpu()
time.sleep(0.12)
i2, t2 = read_cpu()
dt = t2 - t1
cpu_pct = round(((dt - (i2 - i1)) / dt) * 100.0, 1) if dt > 0 else 0.0
mi = {}
with open("/proc/meminfo") as f:
    for line in f:
        k, v = line.split(":", 1)
        mi[k] = int(v.strip().split()[0]) * 1024
mem_total = mi.get("MemTotal", 0)
mem_avail = mi.get("MemAvailable", mi.get("MemFree", 0))
mem_used = max(0, mem_total - mem_avail)
mem_pct = round((mem_used / mem_total) * 100.0, 1) if mem_total > 0 else 0.0
sv = os.statvfs("/")
d_total = sv.f_blocks * sv.f_frsize
d_used = max(0, (sv.f_blocks - sv.f_bavail) * sv.f_frsize)
d_pct = round((d_used / d_total) * 100.0, 1) if d_total > 0 else 0.0
print(json.dumps({
    "cpuPct": cpu_pct,
    "cores": os.cpu_count() or 1,
    "loadAvg": [round(x, 2) for x in os.getloadavg()],
    "memTotalBytes": mem_total,
    "memUsedBytes": mem_used,
    "memPct": mem_pct,
    "diskTotalBytes": d_total,
    "diskUsedBytes": d_used,
    "diskPct": d_pct,
}))
`.trim();

export async function listBackboneServices({ includeLocal = true, includeRemote = true, devManager = null } = {}) {
  const rows = [];
  let rowId = 0;
  const localUptimeSec = Math.floor(os.uptime());
  let edgeUptimeSec = null;
  let edgeHost = null;
  const localHostPromise = includeLocal ? sampleLocalHostMetrics().catch(() => null) : Promise.resolve(null);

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

          if (!seenPids.has(pid) && comm === "holywisp" && !cmdline.includes(" list") && !cmdline.includes(" stats") && !cmdline.includes(" mcp")) {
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
              endpoint: portMatch ? `127.0.0.1:${portMatch[1]}` : "local",
            });
          }
        }
      }
    }

    for (const d of devList) {
      const p = d.pid ? procByPid.get(Number(d.pid)) : null;
      rows.push({
        id: rowId++,
        name: d.id,
        scope: "local",
        mode: d.mode || "dev",
        pid: d.running ? d.pid : null,
        uptime: p?.uptime || (d.running ? "0s" : "-"),
        restarts: 0,
        status: d.running ? "online" : "stopped",
        cpuPct: p ? Number(p.cpuPct.toFixed(1)) : 0,
        memMb: p ? Number(p.memMb.toFixed(1)) : 0,
        endpoint: d.url || `127.0.0.1:${d.port}`,
        project: d.project,
        cwd: d.cwd,
      });
    }
  }

  let remoteError = null;
  if (includeRemote) {
    const customUnits = Object.values(getMergedProjects())
      .map((p) => p.unit)
      .filter((u) => u && SAFE_UNIT_RE.test(u));
    const extraUnitsArg = customUnits.map(shQuote).join(" ");
    const remoteScript = [
      "MANAGED=$(grep -l '^# managed-by: holywisp-mcp$' /etc/systemd/system/*.service 2>/dev/null | xargs -r -n1 basename || true)",
      `UNITS=$( (systemctl list-units --type=service --all --no-legend --no-pager 'abulxt-*' 'cloudflared-*' 'edge-mail*' 'kewl-*' 'kn-*' 'hw-*' ${extraUnitsArg} | awk '{print $1}'; printf '%s\\n' $MANAGED) | awk 'NF && !seen[$0]++' )`,
      "for u in $UNITS; do",
      "  systemctl show \"$u\" --no-pager -p Id -p ActiveState -p SubState -p MainPID -p MemoryCurrent -p NRestarts",
      "  echo '---UNIT---'",
      "done",
      "echo '===PS==='",
      "ps -eo pid=,pcpu=,rss=,etime=",
      "echo '===UPTIME==='",
      "awk '{print int($1)}' /proc/uptime",
      "echo '===HOST==='",
      `python3 -c ${shQuote(EDGE_HOST_USAGE_PY)} 2>/dev/null || true`,
    ].join("\n");

    const sshRes = await sshRun(EDGE_HOST, remoteScript, 10_000);
    if (!sshRes.ok) {
      remoteError = sshRes.stderr || sshRes.stdout || "Failed to query edge units over SSH";
    } else {
      const [unitPart = "", psAndUp = ""] = sshRes.stdout.split("===PS===\n");
      const [psLines = "", upAndHost = ""] = psAndUp.split("===UPTIME===\n");
      const [upPart = "", hostPart = ""] = upAndHost.split("===HOST===\n");
      const parsedUp = Number.parseInt(upPart.trim(), 10);
      if (Number.isFinite(parsedUp)) edgeUptimeSec = parsedUp;
      if (hostPart.trim()) {
        try {
          edgeHost = JSON.parse(hostPart.trim());
        } catch {}
      }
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
        let memMb = proc ? proc.memMb : 0;
        const memCur = Number(props.MemoryCurrent);
        if (!memMb && Number.isFinite(memCur) && memCur > 0 && memCur < 1e14) {
          memMb = memCur / (1024 * 1024);
        }
        const status = activeState === "active" ? (subState === "running" ? "online" : subState) : activeState || "stopped";
        rows.push({
          id: rowId++,
          name: unitId.replace(/\.service$/, ""),
          unit: unitId,
          scope: EDGE_HOST,
          mode: "systemd",
          pid: mainPid > 0 ? mainPid : null,
          uptime: proc?.etime || (activeState === "active" ? "up" : "-"),
          restarts: Number.parseInt(props.NRestarts, 10) || 0,
          status,
          cpuPct: proc ? Number(proc.cpuPct.toFixed(1)) : 0,
          memMb: Number(memMb.toFixed(1)),
          endpoint: EDGE_HOST,
        });
      }
    }
  }

  const localHostMetrics = await localHostPromise;
  const localHost = localHostMetrics?.system || null;
  const serverUptime = {
    local: { seconds: localUptimeSec, formatted: formatDurationSeconds(localUptimeSec) },
    edge: edgeUptimeSec !== null ? { seconds: edgeUptimeSec, formatted: formatDurationSeconds(edgeUptimeSec) } : null,
  };
  const onlineCount = rows.filter((r) => r.status === "online").length;
  const byScope = {};
  for (const r of rows) {
    const sc = r.scope || "unknown";
    if (!byScope[sc]) byScope[sc] = { services: 0, online: 0, cpuPct: 0, memMb: 0, restarts: 0 };
    byScope[sc].services += 1;
    if (r.status === "online") byScope[sc].online += 1;
    byScope[sc].cpuPct = Number((byScope[sc].cpuPct + (Number(r.cpuPct) || 0)).toFixed(1));
    byScope[sc].memMb = Number((byScope[sc].memMb + (Number(r.memMb) || 0)).toFixed(1));
    byScope[sc].restarts += Number(r.restarts) || 0;
  }
  const totals = {
    services: rows.length,
    online: onlineCount,
    stopped: rows.length - onlineCount,
    cpuPct: Number(rows.reduce((acc, r) => acc + (Number(r.cpuPct) || 0), 0).toFixed(1)),
    memMb: Number(rows.reduce((acc, r) => acc + (Number(r.memMb) || 0), 0).toFixed(1)),
    restarts: rows.reduce((acc, r) => acc + (Number(r.restarts) || 0), 0),
    byScope,
  };
  const hostUsage = { edge: edgeHost, local: localHost };
  const bannerLines = [`Server Uptime: edge ${serverUptime.edge?.formatted || "n/a"} | local ${serverUptime.local.formatted}`];
  const fmtHostLine = (label, h) => {
    const loadStr = Array.isArray(h.loadAvg) ? h.loadAvg.map((v) => Number(v).toFixed(2)).join("/") : "n/a";
    let line = `${label} CPU ${Number(h.cpuPct ?? 0).toFixed(1)}% (${h.cores ?? "?"} cores, load ${loadStr}) | Mem ${formatBytes(h.memUsedBytes)} / ${formatBytes(h.memTotalBytes)} (${Number(h.memPct ?? 0).toFixed(1)}%)`;
    if (h.diskTotalBytes > 0) {
      line += ` | Disk /: ${formatBytes(h.diskUsedBytes)} / ${formatBytes(h.diskTotalBytes)} (${Number(h.diskPct ?? 0).toFixed(1)}%)`;
    }
    return line;
  };
  if (edgeHost) bannerLines.push(fmtHostLine("Edge Host:    ", edgeHost));
  if (localHost) bannerLines.push(fmtHostLine("Local Host:   ", localHost));

  return {
    ok: !remoteError || rows.length > 0,
    count: rows.length,
    remoteError,
    serverUptime,
    hostUsage,
    totals,
    rows,
    table: `${bannerLines.join("\n")}\n${renderPm2Table(rows)}`,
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
  const now = data.now || {};
  const peak = data.peak24h || {};
  const totals = data.totals || {};
  const clients = data.clients || {};
  const sys = meta.system || null;
  const proc = meta.process || null;
  const rt = meta.runtime || (data.connections || data.streams || data.bytes ? data : null);
  const lines = [
    "holyWisp Backbone Telemetry (wisp.baby parity)",
    "─".repeat(68),
  ];
  if (meta.serverUptime || meta.serviceUptime) {
    lines.push(
      `Server Uptime: ${meta.serverUptime?.formatted || "n/a"} | holyWisp Service Uptime: ${meta.serviceUptime?.formatted || "n/a"}`,
    );
  }
  if (sys || proc) {
    if (sys) {
      const loadStr = Array.isArray(sys.loadAvg) ? sys.loadAvg.map((v) => Number(v).toFixed(2)).join("/") : "n/a";
      let cpuLine = `Host CPU:  ${Number(sys.cpuPct ?? 0).toFixed(1)}% (${sys.cores ?? "?"} cores, load ${loadStr})`;
      if (sys.psi) {
        cpuLine += ` | PSI cpu=${Number(sys.psi.cpu ?? 0).toFixed(2)} io=${Number(sys.psi.io ?? 0).toFixed(2)} mem=${Number(sys.psi.memory ?? 0).toFixed(2)}`;
      }
      lines.push(cpuLine);

      let memLine = `Host Mem:  ${formatBytes(sys.memUsedBytes)} / ${formatBytes(sys.memTotalBytes)} (${Number(sys.memPct ?? 0).toFixed(1)}%)`;
      if (sys.swapTotalBytes > 0) {
        memLine += ` | Swap ${formatBytes(sys.swapUsedBytes)}/${formatBytes(sys.swapTotalBytes)}`;
      }
      if (sys.diskTotalBytes > 0) {
        memLine += ` | Disk /: ${formatBytes(sys.diskUsedBytes)}/${formatBytes(sys.diskTotalBytes)} (${Number(sys.diskPct ?? 0).toFixed(1)}%)`;
      }
      lines.push(memLine);
    }
    if (proc) {
      const memParts = [];
      if (proc.rssBytes != null) memParts.push(`${formatBytes(proc.rssBytes)} RSS`);
      if (proc.cgroupBytes != null) memParts.push(`${formatBytes(proc.cgroupBytes)} cgroup`);
      const memStr = memParts.length > 0 ? memParts.join(" / ") : "n/a";
      const extras = [];
      if (proc.threads != null) extras.push(`Threads ${proc.threads}`);
      if (proc.fds != null) extras.push(`FDs ${proc.fds}`);
      lines.push(
        `holyWisp:  CPU ${Number(proc.cpuPct ?? 0).toFixed(1)}% | Mem ${memStr}${extras.length ? ` | ${extras.join(" | ")}` : ""}`,
      );
    }
  }

  if (data.now || data.totals) {
    const combinedBps = Number(now.downBps || 0) + Number(now.upBps || 0);
    const speedtestBytes = data.speedtest?.all ?? data.speedtestBytes ?? 0;
    lines.push("");
    lines.push("Overall Traffic:");
    lines.push(
      `  Down: ${formatBps(now.downBps)} | Up: ${formatBps(now.upBps)} | Combined: ${formatBps(combinedBps)} | Sessions: ${now.sessionsActive ?? 0} | Streams: ${now.streamsActive ?? 0}`,
      `  24h Peak: ${formatBps(peak.bps)} | BYOD Domains: ${data.byodDomains ?? 0} | Clients (today/30d): ${clients.today ?? 0}/${clients.d30 ?? 0} | Speedtest: ${formatBytes(speedtestBytes)}`,
      `  Totals: 5h ${formatBytes(totals.h5?.bytes)} (${totals.h5?.sessions ?? 0} sess) | 7d ${formatBytes(totals.d7?.bytes)} (${totals.d7?.sessions ?? 0} sess) | 30d ${formatBytes(totals.d30?.bytes)} (${totals.d30?.sessions ?? 0} sess) | All ${formatBytes(totals.all?.bytes)} (${totals.all?.sessions ?? 0} sess)`,
    );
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
    lines.push("");
    lines.push("Overall Runtime (since service start):");
    lines.push(
      `  Conns:   ${c.active ?? 0} active / ${c.total ?? 0} total (WS ${ws.active ?? 0}/${ws.total ?? 0}, WT ${wt.active ?? 0}/${wt.total ?? 0}) | HTTP Replies: ${c.httpReplies ?? 0}`,
      `  Streams: ${st.active ?? 0} active / ${st.total ?? 0} total | Bytes: in ${formatBytes(b.in)} / out ${formatBytes(b.out)} (total ${formatBytes(Number(b.in || 0) + Number(b.out || 0))})`,
      `  Defense: refused ${refSum} (rate ${ref.connectionRate ?? 0}, lim ${ref.connectionLimit ?? 0}, rep ${ref.reputation ?? 0}) | blocked ${blkSum} (filter ${blk.filter ?? 0}, egress ${blk.egress ?? 0}) | throttled ${thrSum} | pauses ${qb.pauses ?? 0}`,
    );
  }

  if (Array.isArray(data.sites) && data.sites.length > 0) {
    lines.push("");
    lines.push("Sites:");
    for (const s of data.sites) {
      lines.push(
        `  ${s.site} (${s.city || "-"}, ${s.country || "-"}) [${s.up ? "UP" : "DOWN"}] down=${formatBps(s.downBps)} up=${formatBps(s.upBps)} sess=${s.sessionsActive ?? 0} streams=${s.streamsActive ?? 0}`,
      );
    }
  }

  if (Array.isArray(data.domains) && data.domains.length > 0) {
    lines.push("");
    lines.push("Domains:");
    const dTotals = data.domainTotals || {};
    for (const d of data.domains) {
      const tot = dTotals[d.key]?.all?.bytes ?? dTotals[d.key]?.d30?.bytes ?? 0;
      lines.push(
        `  ${padCell(d.label || d.key, 16)} sess=${padCell(String(d.sessionsActive ?? 0), 4, "right")} down=${padCell(formatBps(d.downBps), 12, "right")} up=${padCell(formatBps(d.upBps), 12, "right")} total=${formatBytes(tot)}`,
      );
    }
  }

  return lines.join("\n");
}

const EDGE_TELEMETRY_PY = `
import json, os, subprocess, time, urllib.request
def read_cpu():
    with open("/proc/stat") as f:
        p = [int(x) for x in f.readline().split()[1:]]
    idle = p[3] + (p[4] if len(p) > 4 else 0)
    return idle, sum(p)
def read_psi(kind):
    try:
        with open("/proc/pressure/" + kind) as f:
            for line in f:
                if line.startswith("some "):
                    for tok in line.split():
                        if tok.startswith("avg10="):
                            return float(tok.split("=", 1)[1])
    except Exception:
        return None
    return None
i1, t1 = read_cpu()
time.sleep(0.15)
i2, t2 = read_cpu()
dt = t2 - t1
cpu_pct = round(((dt - (i2 - i1)) / dt) * 100.0, 1) if dt > 0 else 0.0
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
proc_info = None
try:
    sc = subprocess.check_output(["systemctl", "show", "abulxt-edge-wisp.service", "-p", "MainPID", "-p", "MemoryCurrent", "--value"], text=True).strip().splitlines()
    mpid = int(sc[0]) if len(sc) > 0 and sc[0].isdigit() else 0
    cg_mem = int(sc[1]) if len(sc) > 1 and sc[1].isdigit() and int(sc[1]) < (1 << 60) else None
    if mpid > 0:
        ps_out = subprocess.check_output(["ps", "-o", "etimes=,pcpu=,rss=,nlwp=", "-p", str(mpid)], text=True).strip().split()
        fds = None
        try:
            fds = len(os.listdir("/proc/" + str(mpid) + "/fd"))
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
        }
except Exception:
    pass
runtime = None
try:
    with urllib.request.urlopen("http://127.0.0.1:6001/stats", timeout=2) as r:
        runtime = json.loads(r.read().decode("utf-8"))
except Exception:
    pass
print(json.dumps({
    "serverUptimeSec": up_sec,
    "system": {
        "cpuPct": cpu_pct,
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
        "psi": {"cpu": read_psi("cpu"), "io": read_psi("io"), "memory": read_psi("memory")},
    },
    "process": proc_info,
    "runtime": runtime,
}))
`.trim();

export async function fetchWispStats({ url = "https://wisp.baby/live", localPort = null, timeoutMs = 8000 } = {}) {
  const targetUrl = localPort ? `http://127.0.0.1:${Number(localPort)}/stats` : url;
  const t0 = Date.now();
  try {
    const [resp, teleRes] = await Promise.all([
      fetch(targetUrl, { signal: AbortSignal.timeout(timeoutMs) }),
      localPort
        ? sampleLocalHostMetrics().catch(() => null)
        : sshRun(EDGE_HOST, `python3 -c ${shQuote(EDGE_TELEMETRY_PY)}`, 6000).catch(() => ({ ok: false })),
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

    if (localPort && teleRes) {
      if (Number.isFinite(teleRes.uptimeSec)) {
        serverUptime = { seconds: teleRes.uptimeSec, formatted: formatDurationSeconds(teleRes.uptimeSec) };
      }
      system = teleRes.system || null;
      if (data.uptimeSeconds != null) {
        const sSec = Math.floor(Number(data.uptimeSeconds));
        if (Number.isFinite(sSec)) serviceUptime = { seconds: sSec, formatted: formatDurationSeconds(sSec) };
      }
    } else if (teleRes?.ok && teleRes.stdout?.trim()) {
      try {
        const parsed = JSON.parse(teleRes.stdout.trim());
        if (Number.isFinite(parsed.serverUptimeSec)) {
          serverUptime = { seconds: parsed.serverUptimeSec, formatted: formatDurationSeconds(parsed.serverUptimeSec) };
        }
        system = parsed.system || null;
        procStats = parsed.process || null;
        if (parsed.runtime) runtime = parsed.runtime;
        const svcSec = procStats?.uptimeSec ?? runtime?.uptimeSeconds;
        if (Number.isFinite(svcSec)) {
          serviceUptime = { seconds: Math.floor(svcSec), formatted: formatDurationSeconds(svcSec) };
        }
      } catch {}
    }

    const overall = buildOverallSummary(data, runtime);
    return {
      ok: true,
      url: targetUrl,
      latencyMs: Date.now() - t0,
      serverUptime,
      serviceUptime,
      system,
      process: procStats,
      runtime,
      overall,
      data,
      formatted: renderStatsDashboard(data, {
        serverUptime,
        serviceUptime,
        system,
        process: procStats,
        runtime,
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
    ...CORE_EDGE_UNITS.map((u) => `echo "${u}:$(systemctl is-active ${u} 2>/dev/null || true)"`),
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
    remoteCmd = `systemctl show ${shQuote(unit)} -p Id -p ActiveState -p SubState -p MainPID -p MemoryCurrent -p NRestarts`;
  } else if (action === "reload" && unit === "abulxt-edge-wisp.service") {
    remoteCmd = `systemctl kill -s HUP ${shQuote(unit)} && systemctl show ${shQuote(unit)} -p Id -p ActiveState -p SubState -p MainPID -p MemoryCurrent -p NRestarts`;
  } else {
    remoteCmd = `systemctl ${action} ${shQuote(unit)} && systemctl show ${shQuote(unit)} -p Id -p ActiveState -p SubState -p MainPID -p MemoryCurrent -p NRestarts`;
  }

  const res = await sshRun(EDGE_HOST, remoteCmd, 20_000);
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
    const cfg = configPath ? path.resolve(configPath) : "/home/dev/src/holyWisp/deploy/etc/holywisp/holywisp.conf";
    const args = cfg.includes("nginx") || cfg.includes("/etc/holywisp/") || cfg.endsWith(".conf")
      ? ["-t", "--nginx-config", cfg]
      : ["-t", "--config", cfg];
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

export async function configRead({ file } = {}) {
  if (isRbacClientMode()) {
    if (!file) {
      return rbacSiteList();
    }
    const clean = validateEdgeRelPath(file);
    if (!clean.startsWith("sites-available/")) {
      return { ok: false, error: "RBAC tenant mode can only read sites-available/<site>.conf" };
    }
    return rbacSiteRead({ site: path.basename(clean, ".conf") });
  }
  if (!file) {
    const res = await sshRun(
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

  if (file === EDGE_MAIN_CONF || file === "abulxt/holywisp.conf") {
    const res = await sshRun(EDGE_HOST, `cat ${shQuote(EDGE_MAIN_CONF)}`, 8000);
    if (!res.ok) return { ok: false, error: res.stderr || `Failed to read ${EDGE_MAIN_CONF}` };
    return { ok: true, path: EDGE_MAIN_CONF, content: res.stdout };
  }

  const rel = validateEdgeRelPath(file);
  const full = `/etc/holywisp/${rel}`;
  const res = await sshRun(EDGE_HOST, `cat ${shQuote(full)}`, 8000);
  if (!res.ok) {
    return { ok: false, path: full, error: res.stderr || `Failed to read ${full}` };
  }
  return { ok: true, path: full, content: res.stdout };
}

export async function configApply({ file, content, dryRun = false, enable = null, reload = true } = {}) {
  if (typeof content !== "string" || !content.length) {
    throw new Error("`content` must be a non-empty config string.");
  }
  const rel = validateEdgeRelPath(file);
  if (isRbacClientMode()) {
    if (!rel.startsWith("sites-available/")) {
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
  const dest = `/etc/holywisp/${rel}`;

  if (dryRun) {
    const siteBase = rel.startsWith("sites-available/") ? path.basename(rel, ".conf") : null;
    const enableCmd =
      enable === true && siteBase
        ? `ln -sfn "$STAGE/${rel}" "$STAGE/sites-enabled/${siteBase}.conf"`
        : enable === false && siteBase
          ? `rm -f "$STAGE/sites-enabled/${siteBase}.conf"`
          : "";
    const res = await sshRun(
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
        LOAD_ENV_SH,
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

  const siteBase = rel.startsWith("sites-available/") ? path.basename(rel, ".conf") : null;
  const linkPath = siteBase ? `/etc/holywisp/sites-enabled/${siteBase}.conf` : "";
  let symlinkCmd = "";
  if (enable === true && siteBase) {
    symlinkCmd = `ln -sfn ${shQuote(dest)} ${shQuote(linkPath)}`;
  } else if (enable === false && siteBase) {
    symlinkCmd = `rm -f ${shQuote(linkPath)}`;
  }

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
    'chmod 0640 "$NEW" || true',
    'mv "$NEW" "$DEST"',
    symlinkCmd,
    "set +e",
    LOAD_ENV_SH,
    `OUT=$(${EDGE_HOLYWISP_BIN} -t --nginx-config ${shQuote(EDGE_NGINX_CONF)} 2>&1)`,
    "RC=$?",
    "set -e",
    'if [ "$RC" -ne 0 ]; then',
    '  if [ "$HAD_PREV" -eq 1 ]; then mv "$PREV" "$DEST"; else rm -f "$DEST"; fi',
    '  if [ -n "$LINK" ]; then if [ "$HAD_LINK" -eq 1 ]; then ln -sfn "$DEST" "$LINK"; else rm -f "$LINK"; fi; fi',
    '  echo "$OUT" >&2',
    "  exit $RC",
    "fi",
    'echo "$OUT"',
    ...(reload
      ? [
          "systemctl kill -s HUP abulxt-edge-wisp.service",
          "systemctl is-active --quiet abulxt-edge-wisp.service",
        ]
      : []),
  ]
    .filter(Boolean)
    .join("\n");

  const res = await sshRun(EDGE_HOST, applyScript, 20_000, { input: content });
  if (!res.ok) {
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
      rolledBack: true,
    };
    if (!arguments[0]?._skipAudit) {
      await recordEdgeAudit({ action: "config_apply", target: rel, ok: false, summary: fail.summary });
    }
    return fail;
  }

  if (!arguments[0]?._skipAudit) {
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

export async function configEdit({ file, edits = null, content = null, dryRun = false, enable = null, reload = true } = {}) {
  if (!file) throw new Error("`file` is required.");
  const isMainConf = file === EDGE_MAIN_CONF || file === "abulxt/holywisp.conf";

  const current = await configRead({ file });
  if (!current.ok) return current;

  let nextContent = typeof content === "string" && content.length > 0 ? content : current.content;
  if (Array.isArray(edits) && edits.length > 0) {
    for (let i = 0; i < edits.length; i++) {
      const { target, replacement } = edits[i] || {};
      if (typeof target !== "string" || !target.length || typeof replacement !== "string") {
        throw new Error(`Invalid edit at index ${i}: target and replacement strings are required.`);
      }
      if (!nextContent.includes(target)) {
        return {
          ok: false,
          stage: "config-edit",
          category: "config",
          file: current.path,
          summary: `Target text not found in ${current.path} for edit[${i}]: ${target.slice(0, 80)}`,
        };
      }
      nextContent = nextContent.replaceAll(target, replacement);
    }
  } else if (typeof content !== "string" || !content.length) {
    throw new Error("Provide either `edits` array or full `content`.");
  }

  if (isMainConf) {
    if (dryRun) {
      const checkRes = await sshRun(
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
      'cat > "$NEW"; chmod 0640 "$NEW" || true; mv "$NEW" "$DEST"',
      "set +e",
      `OUT=$(${EDGE_HOLYWISP_BIN} -t --config "$DEST" 2>&1)`,
      "RC=$?; set -e",
      'if [ "$RC" -ne 0 ]; then mv "$PREV" "$DEST"; echo "$OUT" >&2; exit $RC; fi',
      'echo "$OUT"',
      ...(reload ? ["systemctl kill -s HUP abulxt-edge-wisp.service", "systemctl is-active --quiet abulxt-edge-wisp.service"] : []),
    ].join("\n");

    const mainRes = await sshRun(EDGE_HOST, applyMain, 20_000, { input: nextContent });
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
      await recordEdgeAudit({ action: "config_edit", target: EDGE_MAIN_CONF, ok: false, summary: fail.summary });
      return fail;
    }
    await recordEdgeAudit({
      action: "config_edit",
      target: EDGE_MAIN_CONF,
      ok: true,
      summary: `Edited ${EDGE_MAIN_CONF} (reloaded=${Boolean(reload)})`,
    });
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
    _skipAudit: true,
  });
  if (!dryRun) {
    await recordEdgeAudit({
      action: "config_edit",
      target: file,
      ok: applied.ok,
      summary: applied.ok ? `Edited /etc/holywisp/${validateEdgeRelPath(file)}` : applied.summary || "config_edit failed",
    });
  }
  return applied;
}

export async function configDelete({ file, force = false, purge = false, reload = true } = {}) {
  const rel = validateEdgeRelPath(file);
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

  const res = await sshRun(EDGE_HOST, script, 20_000);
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
    await recordEdgeAudit({ action: "config_delete", target: rel, ok: false, summary: fail.summary });
    return fail;
  }

  await recordEdgeAudit({
    action: "config_delete",
    target: rel,
    ok: true,
    summary: `Deleted ${dest} (purge=${Boolean(purge)}, reloaded=${Boolean(reload)})`,
  });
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
    if (action !== "reload") {
      return { ok: false, action, error: "RBAC tenant mode only allows edge reload (not restart)." };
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

export async function runProjectTest({ project, repoPath, suite = "default", filter = null }) {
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
  const res = await runCommand(cmd, args, { cwd: root, timeoutMs: 600_000 });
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

async function deployModeStep({ stepSpec, sourceRoot, domain, dryRun }) {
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
    if (dryRun) {
      const st = fs.statSync(localFile);
      return {
        ok: true,
        dryRun: true,
        action: "remote-binary",
        localFile,
        sizeBytes: st.size,
        remotePath: stepSpec.remotePath,
        restartUnit: stepSpec.restartUnit,
      };
    }
    const remoteTmp = `${stepSpec.remotePath}.new`;
    const remotePrev = `${stepSpec.remotePath}.prev`;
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
    const swapCmd = [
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
    const swapRes = await sshRun(stepSpec.host, swapCmd, 30_000);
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
    return {
      ok: true,
      kind: "remote-binary",
      localFile,
      remotePath: stepSpec.remotePath,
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
        ? [
            `systemctl kill -s ${stepSpec.reloadSignal || "HUP"} ${shQuote(stepSpec.reloadUnit)}`,
            `systemctl is-active --quiet ${shQuote(stepSpec.reloadUnit)}`,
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
      const relRes = await sshRun(stepSpec.host, `systemctl kill -s ${sig} ${shQuote(stepSpec.reloadUnit)}`, 10_000);
      if (!relRes.ok) {
        return formatFailureReport({
          stage: "reload",
          command: `systemctl kill -s ${sig} ${stepSpec.reloadUnit}`,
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
      await sshRun(stepSpec.host, `systemctl kill -s ${stepSpec.reloadSignal || "HUP"} ${shQuote(stepSpec.reloadUnit)}`, 10_000);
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
  const cmd = [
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
  const res = await sshRun(spec.host, cmd, 25_000);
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
  const healthChecks = await probeUrls(spec.healthUrls || []);
  return { ok: true, target: proj.name, mode: dMode, restoredFrom: `${spec.remotePath}.prev`, healthChecks };
}

export async function deploySingleCall({
  target,
  mode,
  domain = null,
  worktreePath = null,
  build = false,
  test = false,
  checkConfig = false,
  dryRun = false,
  autoRollback = true,
  offloadHost = null,
  callbackAgent = null,
  callbackUrl = null,
  callbackOnStage = false,
  asyncMode = false,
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
        await jobManager.updateStage(job.jobId, "build", 25, 100, `Building ${proj.name} (${deployMode})`);
        const buildMode = proj.builds?.[deployMode] ? deployMode : proj.defaultMode || "default";
        const bRes = await runProjectBuild({
          project: proj.name,
          repoPath: sourceRoot,
          mode: buildMode,
          offloadHost,
          progressCb: (line, s) => jobManager.appendLog(job.jobId, line, s),
        });
        if (!bRes.ok) {
          await jobManager.finishJob(job.jobId, false, bRes);
          return { ...bRes, jobId: job.jobId };
        }
      }

      if (test) {
        await jobManager.updateStage(job.jobId, "test", 45, 100, `Running tests for ${proj.name}`);
        const tRes = await runProjectTest({ project: proj.name, repoPath: sourceRoot });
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

      let healthChecks = [];
      let verifyCheck = null;
      let rolledBack = false;
      const urls = spec.healthUrls || proj.healthUrls || [];
      if (!dryRun && (urls.length > 0 || spec.verifyProfile)) {
        await jobManager.updateStage(job.jobId, "verify", 90, 100, `Verifying ${urls.join(", ") || spec.verifyProfile}`);
        healthChecks = urls.length > 0 ? await probeUrls(urls) : [];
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

      const finalPayload = {
        ok: true,
        jobId: job.jobId,
        target: proj.name,
        mode: deployMode,
        dryRun: Boolean(dryRun),
        sourceRoot,
        sync: syncOutcome,
        healthChecks,
        verifyCheck,
        rolledBack,
        message: `${proj.name} (${deployMode}) ${dryRun ? "dry-run" : "deployed"} successfully`,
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

  if (asyncMode) {
    void execute();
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

  return execute();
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
  if (parsed.hostname !== "127.0.0.1" && parsed.hostname !== "localhost" && parsed.hostname !== "::1") {
    throw new Error("hw_runtime_api only targets loopback URLs (127.0.0.1 / localhost).");
  }
  const headers = {};
  if (token) headers.authorization = `Bearer ${token}`;
  if (body) headers["content-type"] = "application/json";
  const resp = await fetch(url, {
    method,
    headers,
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

function buildSiteConfigFromOpts({
  name,
  serverNames,
  root,
  proxyPass,
  preset = "auto",
  coopCoep = false,
  listenPort = 443,
}) {
  const names = (Array.isArray(serverNames) && serverNames.length > 0 ? serverNames : [`${name}.internal`])
    .map((s) => String(s).trim())
    .filter(Boolean);
  for (const s of names) assertNoControlChars(s, "serverNames");
  if (root) assertNoControlChars(root, "root");
  if (proxyPass) assertNoControlChars(proxyPass, "proxyPass");
  assertNoControlChars(preset, "preset");

  const lines = [
    `# managed-by: holywisp-mcp (${name})`,
    "server {",
    `    listen ${Number(listenPort) || 443};`,
    `    server_name ${names.join(" ")};`,
  ];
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
    const content = opts.rawConfig
      ? String(opts.rawConfig)
      : buildSiteConfigFromOpts({
          name: clean,
          serverNames: opts.serverNames,
          root: opts.root,
          proxyPass: opts.proxyPass,
          preset: opts.preset,
          coopCoep: Boolean(opts.coopCoep),
          listenPort: opts.listenPort,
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
