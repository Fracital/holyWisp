/**
 * Backbone attack/error log scanner, wisp.baby influx & inconsistency detector,
 * and resource bog / slow I/O connectivity monitor.
 */
import { recordEdgeAudit } from "./audit.mjs";
import { runCommand } from "./exec.mjs";
import { EDGE_HOST } from "./registry.mjs";
import { createTheme, getTermWidth, renderBox, shouldUseColor, wrapPlain } from "./tui.mjs";

const SSH_OPTS = ["-o", "BatchMode=yes", "-o", "ConnectTimeout=5"];

const RE_ATTACK =
  /(flood|syn[-_ ]?flood|rate[-_ ]?limit|reputation|violation|429 Too Many|blocked dial|egress deny|portscan|ddos|brute)/i;
const RE_AUTH_TLS = /(tls|handshake|certificate|auth fail|unauthorized|1002|1009|ECONNRESET)/i;
const RE_ERROR = /(\[error\]|fatal|panic|segfault|out of memory|oom|502 Bad|503 Service|504 Gateway|timed out|refused)/i;

function median(nums) {
  if (!nums.length) return 0;
  const sorted = [...nums].sort((a, b) => a - b);
  const mid = Math.floor(sorted.length / 2);
  return sorted.length % 2 === 1 ? sorted[mid] : (sorted[mid - 1] + sorted[mid]) / 2;
}

export function classifyLogLines(lines = []) {
  const attacks = [];
  const authTls = [];
  const errors = [];
  for (const line of lines) {
    if (!line) continue;
    if (!/\bedge-router\b.*\bINFO connect\b.*\bfailed:/i.test(line) && RE_ATTACK.test(line)) attacks.push(line);
    else if (RE_AUTH_TLS.test(line)) authTls.push(line);
    else if (RE_ERROR.test(line)) errors.push(line);
  }
  return {
    totalScanned: lines.length,
    attackCount: attacks.length,
    authTlsCount: authTls.length,
    errorCount: errors.length,
    attackSamples: attacks.slice(-10),
    authTlsSamples: authTls.slice(-10),
    errorSamples: errors.slice(-10),
  };
}

export function analyzeWispData(data, latencyMs = 0) {
  const findings = [];
  if (!data || typeof data !== "object") {
    findings.push({ kind: "wisp_data_missing", severity: "critical", message: "wisp.baby/live returned empty or invalid payload" });
    return { findings, metrics: {} };
  }

  const now = data.now || {};
  const peak = data.peak24h || {};
  const totals = data.totals || {};
  const nowTotalBps = Number(now.downBps || 0) + Number(now.upBps || 0);
  const sessionsActive = Number(now.sessionsActive || 0);
  const streamsActive = Number(now.streamsActive || 0);

  if (data.stale === true) {
    findings.push({ kind: "wisp_stale_sample", severity: "warning", message: "wisp.baby/live flagged stale=true" });
  }
  if (data.ts && Date.now() - Number(data.ts) > 30_000) {
    const lagS = Math.round((Date.now() - Number(data.ts)) / 1000);
    findings.push({
      kind: "wisp_timestamp_lag",
      severity: lagS > 120 ? "critical" : "warning",
      message: `wisp.baby sample lag is ${lagS}s`,
    });
  }
  if (latencyMs > 1500) {
    findings.push({
      kind: "slow_connectivity",
      severity: latencyMs > 4000 ? "critical" : "warning",
      message: `Slow wisp.baby/live fetch latency (${latencyMs}ms)`,
    });
  }

  for (const s of data.sites || []) {
    if (s && s.up === false) {
      findings.push({ kind: "site_down", severity: "critical", message: `Site ${s.site} reported up=false` });
    }
  }

  const tailSamples = data.tail?.sites?.edge || [];
  const baselineBps = median(tailSamples.map(Number).filter((n) => Number.isFinite(n) && n >= 0));
  if (baselineBps > 0 && nowTotalBps > 50_000_000 && nowTotalBps >= baselineBps * 3) {
    const ratio = (nowTotalBps / baselineBps).toFixed(1);
    findings.push({
      kind: "traffic_influx",
      severity: nowTotalBps >= baselineBps * 6 ? "critical" : "warning",
      message: `Massive traffic influx: ${(nowTotalBps / 1e6).toFixed(1)} Mbps is ${ratio}x trailing median (${(baselineBps / 1e6).toFixed(1)} Mbps)`,
    });
  }
  if (peak.bps > 200_000_000 && nowTotalBps >= Number(peak.bps) * 0.85) {
    findings.push({
      kind: "near_24h_peak",
      severity: "info",
      message: `Throughput ${(nowTotalBps / 1e6).toFixed(1)} Mbps is near 24h peak (${(Number(peak.bps) / 1e6).toFixed(1)} Mbps)`,
    });
  }

  const streamsPerSess = streamsActive / Math.max(1, sessionsActive);
  if (sessionsActive >= 500 || streamsPerSess >= 25) {
    findings.push({
      kind: "session_stream_influx",
      severity: sessionsActive >= 1000 || streamsPerSess >= 50 ? "critical" : "warning",
      message: `High concurrency: ${sessionsActive} sessions, ${streamsActive} streams (${streamsPerSess.toFixed(1)} streams/session)`,
    });
  }

  const domains = Array.isArray(data.domains) ? data.domains : [];
  if (domains.length > 0 && now.downBps !== undefined) {
    const domainDownSum = domains.reduce((acc, d) => acc + Number(d.downBps || 0), 0);
    const domainSessSum = domains.reduce((acc, d) => acc + Number(d.sessionsActive || 0), 0);
    const downDiff = Math.abs(domainDownSum - Number(now.downBps || 0));
    if (downDiff > 5_000_000 && downDiff > Number(now.downBps || 1) * 0.25) {
      findings.push({
        kind: "wisp_data_inconsistency",
        severity: "warning",
        message: `Domain downBps sum (${(domainDownSum / 1e6).toFixed(1)} Mbps) diverges from now.downBps (${(Number(now.downBps) / 1e6).toFixed(1)} Mbps)`,
      });
    }
    if (Math.abs(domainSessSum - sessionsActive) > 10) {
      findings.push({
        kind: "wisp_data_inconsistency",
        severity: "warning",
        message: `Domain session sum (${domainSessSum}) diverges from now.sessionsActive (${sessionsActive})`,
      });
    }
  }

  if (totals.h5?.bytes > totals.d7?.bytes || totals.d7?.bytes > totals.d30?.bytes) {
    findings.push({
      kind: "wisp_totals_inconsistency",
      severity: "warning",
      message: "Monotonic totals mismatch across 5h/7d/30d windows",
    });
  }

  return {
    findings,
    metrics: {
      nowTotalMbps: Number((nowTotalBps / 1e6).toFixed(2)),
      trailingMedianMbps: Number((baselineBps / 1e6).toFixed(2)),
      sessionsActive,
      streamsActive,
      latencyMs,
      stale: Boolean(data.stale),
    },
  };
}

function parsePsiAvg10(text) {
  const m = /some\s+avg10=([0-9.]+)/.exec(text || "");
  return m ? Number(m[1]) : null;
}

export async function scanBackboneAnomalies({ since = "15 min ago", persistAudit = false } = {}) {
  const findings = [];
  if (!/^[a-zA-Z0-9 _.:+-]+$/.test(String(since))) {
    throw new Error("Invalid `since` filter expression.");
  }

  const sshT0 = Date.now();
  const remotePy = `python3 - <<'PY'
import glob, json, os, subprocess

def readf(p):
    try:
        return open(p, "r", encoding="utf-8", errors="replace").read()
    except Exception:
        return ""

df_out = subprocess.run(["df", "-P", "/", "/var/log"], text=True, capture_output=True).stdout
j_wisp = subprocess.run(["journalctl", "-u", "abulxt-edge-wisp.service", "--since", ${JSON.stringify(since)}, "-n", "400", "--no-pager", "-o", "short-iso"], text=True, capture_output=True).stdout
j_router = subprocess.run(["journalctl", "-u", "abulxt-edge-router.service", "--since", ${JSON.stringify(since)}, "-n", "400", "--no-pager", "-o", "short-iso"], text=True, capture_output=True).stdout
evt_files = sorted(glob.glob("/var/log/holywisp/attacks-errors-*.log"))
evt_tail = readf(evt_files[-1]).splitlines()[-200:] if evt_files else []

print(json.dumps({
    "loadavg": readf("/proc/loadavg").strip(),
    "nproc": os.cpu_count() or 1,
    "psi_io": readf("/proc/pressure/io"),
    "psi_cpu": readf("/proc/pressure/cpu"),
    "psi_mem": readf("/proc/pressure/memory"),
    "meminfo": readf("/proc/meminfo"),
    "df": df_out,
    "journal": (j_wisp.splitlines() + j_router.splitlines())[-500:],
    "event_log_lines": evt_tail,
}))
PY`;

  const sshRes = await runCommand("ssh", [...SSH_OPTS, EDGE_HOST, remotePy], { timeoutMs: 15_000 });
  const sshLatencyMs = Date.now() - sshT0;

  let sysMetrics = { sshLatencyMs };
  let logSummary = null;

  if (!sshRes.ok) {
    findings.push({
      kind: "edge_unreachable",
      severity: "critical",
      message: `SSH telemetry query failed: ${sshRes.stderr || sshRes.stdout}`,
    });
  } else {
    if (sshLatencyMs > 1000) {
      findings.push({
        kind: "slow_connectivity",
        severity: sshLatencyMs > 3000 ? "critical" : "warning",
        message: `Slow SSH round-trip to edge (${sshLatencyMs}ms)`,
      });
    }
    const edgeData = JSON.parse(sshRes.stdout);
    const load1 = Number((edgeData.loadavg || "").split(/\s+/)[0] || 0);
    const nproc = Number(edgeData.nproc || 1);
    const ioPsi = parsePsiAvg10(edgeData.psi_io);
    const cpuPsi = parsePsiAvg10(edgeData.psi_cpu);
    const memPsi = parsePsiAvg10(edgeData.psi_mem);

    const memTotalM = /MemTotal:\s+(\d+)/.exec(edgeData.meminfo || "");
    const memAvailM = /MemAvailable:\s+(\d+)/.exec(edgeData.meminfo || "");
    const memAvailPct =
      memTotalM && memAvailM ? Number(((Number(memAvailM[1]) / Number(memTotalM[1])) * 100).toFixed(1)) : null;

    let maxDiskPct = 0;
    for (const line of String(edgeData.df || "").split("\n").slice(1)) {
      const m = /\s(\d+)%\s+/.exec(line);
      if (m) maxDiskPct = Math.max(maxDiskPct, Number(m[1]));
    }

    sysMetrics = {
      sshLatencyMs,
      load1,
      nproc,
      ioPsiAvg10: ioPsi,
      cpuPsiAvg10: cpuPsi,
      memPsiAvg10: memPsi,
      memAvailPct,
      maxDiskPct,
    };

    if (ioPsi !== null && ioPsi >= 10) {
      findings.push({ kind: "io_bog", severity: ioPsi >= 25 ? "critical" : "warning", message: `High I/O PSI stall (avg10=${ioPsi})` });
    }
    if (cpuPsi !== null && cpuPsi >= 15) {
      findings.push({ kind: "cpu_bog", severity: cpuPsi >= 35 ? "critical" : "warning", message: `High CPU PSI pressure (avg10=${cpuPsi})` });
    }
    if (load1 > nproc * 2) {
      findings.push({ kind: "cpu_load_bog", severity: load1 > nproc * 4 ? "critical" : "warning", message: `Loadavg ${load1} exceeds 2x cores (${nproc})` });
    }
    if (memPsi !== null && memPsi >= 15) {
      findings.push({ kind: "mem_bog", severity: "critical", message: `High memory PSI stall (avg10=${memPsi})` });
    }
    if (memAvailPct !== null && memAvailPct < 15) {
      findings.push({ kind: "low_memory", severity: memAvailPct < 7 ? "critical" : "warning", message: `Low edge available RAM (${memAvailPct}%)` });
    }
    if (maxDiskPct >= 85) {
      findings.push({ kind: "disk_high", severity: maxDiskPct >= 93 ? "critical" : "warning", message: `Edge disk usage at ${maxDiskPct}%` });
    }

    const combinedLines = [...(edgeData.journal || []), ...(edgeData.event_log_lines || [])];
    logSummary = classifyLogLines(combinedLines);
    if (logSummary.attackCount >= 20) {
      findings.push({
        kind: "attack_spike",
        severity: logSummary.attackCount >= 100 ? "critical" : "warning",
        message: `${logSummary.attackCount} attack/flood/blocked hits in window '${since}'`,
      });
    }
    if (logSummary.errorCount >= 10) {
      findings.push({
        kind: "error_spike",
        severity: logSummary.errorCount >= 50 ? "critical" : "warning",
        message: `${logSummary.errorCount} error/timeout hits in window '${since}'`,
      });
    }
  }

  // Probe live wisp.baby telemetry
  let wispAnalysis = { findings: [], metrics: {} };
  const wT0 = Date.now();
  try {
    const resp = await fetch("https://wisp.baby/live", { signal: AbortSignal.timeout(6000) });
    const latencyMs = Date.now() - wT0;
    if (!resp.ok) {
      wispAnalysis.findings.push({
        kind: "wisp_http_error",
        severity: "critical",
        message: `https://wisp.baby/live returned HTTP ${resp.status}`,
      });
    } else {
      const json = await resp.json();
      wispAnalysis = analyzeWispData(json, latencyMs);
    }
  } catch (err) {
    wispAnalysis.findings.push({
      kind: "wisp_unreachable",
      severity: "critical",
      message: `https://wisp.baby/live fetch failed: ${err?.message || String(err)}`,
    });
  }
  findings.push(...wispAnalysis.findings);

  const hasCrit = findings.some((f) => f.severity === "critical");
  const hasWarn = findings.some((f) => f.severity === "warning");
  const severity = hasCrit ? "critical" : hasWarn ? "warning" : "ok";
  const summary =
    findings.length === 0
      ? `Healthy: 0 anomalies across wisp.baby (${wispAnalysis.metrics.nowTotalMbps ?? 0} Mbps), edge IO/CPU/mem, and logs (${logSummary?.totalScanned ?? 0} lines)`
      : `${findings.length} finding(s) [${severity}]: ${findings.map((f) => f.message).slice(0, 3).join("; ")}`;

  const report = {
    ok: true,
    severity,
    summary,
    since,
    findings,
    system: sysMetrics,
    wispBaby: wispAnalysis.metrics,
    logs: logSummary,
  };
  report.formatted = renderAnomaliesReport(report);

  if (persistAudit && findings.length > 0) {
    await recordEdgeAudit({
      action: "anomaly_report",
      target: "edge",
      ok: severity !== "critical",
      summary,
      details: { severity, counts: findings.length, findings: findings.slice(0, 10) },
    });
  }

  return report;
}

export function renderAnomaliesReport(report, opts = {}) {
  const width = getTermWidth(opts.width ?? null);
  const theme = createTheme(shouldUseColor({ color: opts.color ?? null }));
  const sys = report.system || {};
  const wb = report.wispBaby || {};
  const lg = report.logs || {};
  const sev = String(report.severity || "ok").toUpperCase();
  const sevTone = sev === "CRITICAL" ? "critical" : sev === "WARNING" || sev === "WARN" ? "warn" : "ok";
  const innerW = Math.max(36, width - 4);
  const lines = [
    ...wrapPlain(`Summary: ${report.summary}`, innerW).map((l) => theme.white(l)),
    `Edge System: ssh=${theme.rttColor(sys.sshLatencyMs)(`${sys.sshLatencyMs ?? "-"}ms`)} | load1=${sys.load1 ?? "-"} (${sys.nproc ?? "?"}c) | PSI io=${sys.ioPsiAvg10 ?? "-"} cpu=${sys.cpuPsiAvg10 ?? "-"} mem=${sys.memPsiAvg10 ?? "-"} | availRAM=${sys.memAvailPct ?? "-"}% | maxDisk=${sys.maxDiskPct ?? "-"}%`,
    `wisp.baby:   now=${theme.cyan(`${wb.nowTotalMbps ?? 0} Mbps`)} (med=${wb.trailingMedianMbps ?? 0} Mbps) | sess=${wb.sessionsActive ?? 0} | streams=${wb.streamsActive ?? 0} | fetch=${wb.latencyMs ?? "-"}ms | stale=${wb.stale ? theme.yellow("true") : theme.green("false")}`,
    `Logs (${report.since}): scanned=${lg.totalScanned ?? 0} | attacks=${Number(lg.attackCount || 0) > 0 ? theme.red(lg.attackCount) : theme.green(0)} | auth/tls=${Number(lg.authTlsCount || 0) > 0 ? theme.yellow(lg.authTlsCount) : 0} | errors=${Number(lg.errorCount || 0) > 0 ? theme.red(lg.errorCount) : theme.green(0)}`,
  ];
  if (report.findings?.length > 0) {
    lines.push("", theme.bold("Findings:"));
    for (const f of report.findings) {
      const fTone = String(f.severity || "").toLowerCase() === "critical" ? "crit" : String(f.severity || "").toLowerCase().startsWith("warn") ? "warn" : "info";
      lines.push(`  ${theme.badge(String(f.severity || "info").toUpperCase(), fTone)} ${theme.bold(f.kind)}: ${f.message}`);
    }
  }
  return renderBox({
    title: "holyWisp Anomaly & Health Scan",
    subtitle: sev,
    lines,
    width,
    theme,
    tone: sevTone,
  });
}
