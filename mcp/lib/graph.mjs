/**
 * Live and historical ASCII/Braille graphing engine for holyWisp (`holywisp graph` / `hw_graph`).
 * Fetches wisp.baby /live + /live/history and edge/divide system telemetry, then renders
 * colorized, terminal-width-aware charts.
 */
import { fetchEdgeTelemetry, formatBackupSummaryLine } from "./edge.mjs";
import {
  createTheme,
  getTermHeight,
  getTermWidth,
  padVisible,
  renderBar,
  renderBox,
  renderBrailleChart,
  renderHorizontalBarChart,
  renderSparkline,
  shouldUseColor,
} from "./tui.mjs";

const WINDOW_MAP = {
  "10m": { key: "m10", label: "10m", xLabels: ["-10m", "-5m", "now"] },
  "24h": { key: "h24", label: "24h", xLabels: ["-24h", "-12h", "now"] },
  "7d": { key: "d7", label: "7d", xLabels: ["-7d", "-3.5d", "now"] },
};

function normalizeWindow(win) {
  const k = String(win || "10m").toLowerCase();
  if (k === "24h" || k === "h24" || k === "1d") return "24h";
  if (k === "7d" || k === "d7" || k === "1w") return "7d";
  return "10m";
}

function normalizeMode(mode) {
  const k = String(mode || "all").toLowerCase();
  if (k === "traffic" || k === "domains" || k === "system" || k === "all") return k;
  return "all";
}

function deriveHistoryUrl(liveUrl, explicit) {
  if (explicit) return explicit;
  try {
    const u = new URL(liveUrl);
    u.pathname = u.pathname.replace(/\/+$/, "") === "/live" ? "/live/history" : "/live/history";
    u.search = "";
    return u.toString();
  } catch {
    return "https://wisp.baby/live/history";
  }
}

function fmtMbpsAxis(mbps) {
  const n = Number(mbps || 0);
  if (!Number.isFinite(n) || n <= 0) return "0";
  if (n >= 1000) return `${(n / 1000).toFixed(1)}G`;
  if (n >= 100) return `${n.toFixed(0)}M`;
  if (n >= 10) return `${n.toFixed(1)}M`;
  return `${n.toFixed(2)}M`;
}

function fmtPctAxis(v) {
  const n = Number(v || 0);
  return `${n >= 100 ? n.toFixed(0) : n.toFixed(1)}%`;
}

function summarizeSeries(values) {
  const nums = (Array.isArray(values) ? values : [])
    .map((v) => Number(v) || 0)
    .filter((v) => Number.isFinite(v) && v >= 0);
  if (!nums.length) {
    return { now: 0, avg: 0, p95: 0, max: 0, min: 0, count: 0 };
  }
  const sorted = [...nums].sort((a, b) => a - b);
  const sum = nums.reduce((a, b) => a + b, 0);
  const p95Idx = Math.min(sorted.length - 1, Math.floor(sorted.length * 0.95));
  return {
    now: nums[nums.length - 1],
    avg: sum / nums.length,
    p95: sorted[p95Idx],
    max: sorted[sorted.length - 1],
    min: sorted[0],
    count: nums.length,
  };
}

function extractEdgeSeries(bucket) {
  if (!bucket || typeof bucket !== "object") return [];
  const sites = bucket.sites || {};
  const edgeEntry = sites.edge || Object.values(sites)[0];
  if (Array.isArray(edgeEntry)) return edgeEntry.map((v) => (Number(v) || 0) / 1e6);
  if (edgeEntry && Array.isArray(edgeEntry.bps)) return edgeEntry.bps.map((v) => (Number(v) || 0) / 1e6);
  if (edgeEntry && Array.isArray(edgeEntry.downBps)) return edgeEntry.downBps.map((v) => (Number(v) || 0) / 1e6);
  return [];
}

function extractDomainSeries(bucket, liveDomains, domainLabels) {
  const domMap = bucket?.domains || {};
  const labelMap = new Map();
  if (Array.isArray(domainLabels)) {
    for (const d of domainLabels) {
      if (d?.key) labelMap.set(d.key, d.label || d.key);
    }
  }
  if (Array.isArray(liveDomains)) {
    for (const d of liveDomains) {
      if (d?.key) labelMap.set(d.key, d.label || d.key);
    }
  }

  const liveByKey = new Map();
  if (Array.isArray(liveDomains)) {
    for (const d of liveDomains) liveByKey.set(d.key, d);
  }

  const keys = [...new Set([...Object.keys(domMap), ...liveByKey.keys()])];
  const entries = keys.map((key) => {
    const rawArr = Array.isArray(domMap[key]) ? domMap[key] : [];
    const seriesMbps = rawArr.map((v) => (Number(v) || 0) / 1e6);
    const live = liveByKey.get(key) || {};
    const liveMbps = (Number(live.downBps || 0) + Number(live.upBps || 0)) / 1e6;
    const stats = summarizeSeries(seriesMbps);
    return {
      key,
      label: labelMap.get(key) || key,
      liveMbps,
      sessionsActive: Number(live.sessionsActive || 0),
      avgMbps: stats.avg,
      peakMbps: stats.max,
      seriesMbps,
    };
  });

  const totalLive = entries.reduce((a, b) => a + b.liveMbps, 0);
  const totalAvg = entries.reduce((a, b) => a + b.avgMbps, 0);
  for (const e of entries) {
    e.sharePct = totalLive > 0 ? (e.liveMbps / totalLive) * 100 : totalAvg > 0 ? (e.avgMbps / totalAvg) * 100 : 0;
  }
  entries.sort((a, b) => b.liveMbps - a.liveMbps || b.avgMbps - a.avgMbps || b.peakMbps - a.peakMbps);
  return entries;
}

export async function fetchGraphData({
  mode = "all",
  window = "10m",
  url = "https://wisp.baby/live",
  historyUrl = null,
  includeSystem = true,
  timeoutMs = 8000,
} = {}) {
  const normMode = normalizeMode(mode);
  const normWin = normalizeWindow(window);
  const winMeta = WINDOW_MAP[normWin];
  const histUrl = deriveHistoryUrl(url, historyUrl);
  const needTraffic = normMode === "all" || normMode === "traffic" || normMode === "domains";
  const needSystem = includeSystem && (normMode === "all" || normMode === "system");

  const t0 = Date.now();
  const [liveRes, histRes, teleRes] = await Promise.all([
    needTraffic
      ? fetch(url, { signal: AbortSignal.timeout(timeoutMs) })
          .then(async (r) => (r.ok ? { ok: true, data: await r.json() } : { ok: false, error: `HTTP ${r.status}` }))
          .catch((e) => ({ ok: false, error: e?.message || String(e) }))
      : Promise.resolve({ ok: false, skipped: true }),
    needTraffic
      ? fetch(histUrl, { signal: AbortSignal.timeout(timeoutMs) })
          .then(async (r) => (r.ok ? { ok: true, data: await r.json() } : { ok: false, error: `HTTP ${r.status}` }))
          .catch((e) => ({ ok: false, error: e?.message || String(e) }))
      : Promise.resolve({ ok: false, skipped: true }),
    needSystem
      ? fetchEdgeTelemetry({ wantProcs: false, wantPings: true, timeoutMs }).catch((e) => ({
          ok: false,
          error: e?.message || String(e),
        }))
      : Promise.resolve({ ok: false, skipped: true }),
  ]);

  const live = liveRes.ok ? liveRes.data : null;
  const history = histRes.ok ? histRes.data : null;
  const bucket = history?.[winMeta.key] || live?.tail || null;
  const edgeMbps = extractEdgeSeries(bucket);
  const liveNowMbps = live?.now ? (Number(live.now.downBps || 0) + Number(live.now.upBps || 0)) / 1e6 : null;
  const trafficSummary = summarizeSeries(edgeMbps);
  if (liveNowMbps != null && trafficSummary.count === 0) trafficSummary.now = liveNowMbps;
  const domains = extractDomainSeries(bucket, live?.domains, history?.domainLabels);

  const ok = Boolean(live || history || (needSystem && teleRes.ok));
  return {
    ok,
    mode: normMode,
    window: normWin,
    xLabels: winMeta.xLabels,
    latencyMs: Date.now() - t0,
    liveUrl: url,
    historyUrl: histUrl,
    liveError: !liveRes.ok && !liveRes.skipped ? liveRes.error : null,
    historyError: !histRes.ok && !histRes.skipped ? histRes.error : null,
    systemError: !teleRes.ok && !teleRes.skipped ? teleRes.error : null,
    traffic: {
      seriesMbps: edgeMbps,
      liveNowMbps: liveNowMbps ?? trafficSummary.now,
      summary: trafficSummary,
      sessionsActive: live?.now?.sessionsActive ?? teleRes?.runtime?.connections?.active ?? 0,
      streamsActive: live?.now?.streamsActive ?? teleRes?.runtime?.streams?.active ?? 0,
      peak24hMbps: live?.peak24h?.bps ? Number(live.peak24h.bps) / 1e6 : trafficSummary.max,
    },
    domains,
    system: teleRes.ok
      ? {
          serverUptime: teleRes.serverUptime || null,
          clientPingMs: teleRes.clientPingMs ?? null,
          host: teleRes.system || null,
          process: teleRes.process || null,
          ctMetrics: teleRes.ctMetrics || null,
          backupStatus: teleRes.backupStatus || null,
        }
      : null,
  };
}

function bottleneckTone(label) {
  const s = String(label || "healthy").toLowerCase();
  if (s === "healthy" || s === "ok") return "green";
  if (s === "io-psi" || s === "mem-high" || s === "disk-full") return "red";
  return "yellow";
}

export function renderGraphDashboard(graphData, opts = {}) {
  const mode = normalizeMode(opts.mode || graphData?.mode || "all");
  const win = normalizeWindow(opts.window || graphData?.window || "10m");
  const width = getTermWidth(opts.width ?? null);
  const height = getTermHeight(opts.height ?? null);
  const theme = createTheme(shouldUseColor({ color: opts.color ?? null }));
  const historyBuffer = opts.historyBuffer || null;
  const xLabels = graphData?.xLabels || WINDOW_MAP[win].xLabels;
  const sections = [];

  const innerW = Math.max(40, width - 4);
  const primaryChartH = mode === "traffic" ? Math.max(8, Math.min(18, height - 10)) : Math.max(6, Math.min(10, Math.floor((height - 14) / 2)));

  if (mode === "all" || mode === "traffic") {
    const tr = graphData?.traffic || {};
    const sum = tr.summary || { now: 0, avg: 0, p95: 0, max: 0 };
    const domainPalette = [theme.magenta, theme.green, theme.yellow, theme.orange, theme.blue, theme.white];
    const activeDomains = (graphData?.domains || [])
      .filter((d) => d.seriesMbps && d.seriesMbps.some((v) => v > 0))
      .slice(0, 6);
    const series = [
      { label: `edge total (${win})`, values: tr.seriesMbps || [], colorFn: theme.cyan },
      ...activeDomains.map((d, idx) => ({
        label: d.label,
        values: d.seriesMbps,
        colorFn: domainPalette[idx % domainPalette.length],
      })),
    ];

    const headerStats =
      `now ${theme.bold(theme.green(fmtMbpsAxis(tr.liveNowMbps ?? sum.now)))}  ` +
      `avg ${theme.cyan(fmtMbpsAxis(sum.avg))}  ` +
      `p95 ${theme.yellow(fmtMbpsAxis(sum.p95))}  ` +
      `peak ${theme.magenta(fmtMbpsAxis(sum.max))}  ` +
      theme.gray(`sess=${tr.sessionsActive ?? 0} streams=${tr.streamsActive ?? 0}`);

    const chartLines =
      Array.isArray(tr.seriesMbps) && tr.seriesMbps.length >= 2
        ? renderBrailleChart({
            series,
            width: innerW,
            height: primaryChartH,
            yFormat: fmtMbpsAxis,
            xLabels,
            theme,
          })
        : [theme.yellow("(waiting for traffic history series)")];

    sections.push(
      renderBox({
        title: `holyWisp Throughput Graph  [${win}]`,
        subtitle: tr.peak24hMbps ? `24h peak ${fmtMbpsAxis(tr.peak24hMbps)}` : "",
        lines: [headerStats, ...chartLines],
        width,
        theme,
        tone: "cyan",
      }),
    );
  }

  if (mode === "all" || mode === "domains") {
    const doms = graphData?.domains || [];
    const sparkW = width >= 115 ? 20 : width >= 88 ? 12 : 0;
    const barItems = doms.map((d, idx) => {
      const fn = theme.seriesPalette[idx % theme.seriesPalette.length];
      const val = d.liveMbps > 0 ? d.liveMbps : d.avgMbps;
      const parts = [];
      if (sparkW > 0 && d.seriesMbps?.length >= 2) {
        parts.push(renderSparkline(d.seriesMbps, sparkW, theme, { colorFn: fn }));
      }
      parts.push(theme.gray(`${d.sharePct.toFixed(0)}% s=${d.sessionsActive}`));
      return {
        label: d.label,
        value: val,
        valueLabel: fmtMbpsAxis(val),
        colorFn: fn,
        extra: parts.join(" "),
      };
    });
    const dLines = renderHorizontalBarChart({ items: barItems, width: innerW, theme });
    sections.push(
      renderBox({
        title: `Domain Traffic Breakdown  [${win}]`,
        subtitle: `${doms.length} domains`,
        lines: dLines,
        width,
        theme,
        tone: "magenta",
      }),
    );
  }

  if ((mode === "all" || mode === "system") && graphData?.system?.host) {
    const sys = graphData.system;
    const h = sys.host;
    const barW = width >= 110 ? 18 : width >= 84 ? 12 : 8;
    const sLines = [];

    const cpuPct = Number(h.cpuPct ?? 0);
    const memPct = Number(h.memPct ?? 0);
    const diskPct = Number(h.diskPct ?? 0);
    const loadStr = Array.isArray(h.loadAvg) ? h.loadAvg.map((v) => Number(v).toFixed(2)).join("/") : "n/a";
    sLines.push(
      `CPU  ${renderBar(cpuPct, barW, theme)} ${padVisible(theme.pctColor(cpuPct)(`${cpuPct.toFixed(1)}%`), 6, "right")}  ${theme.gray(`iowait ${Number(h.iowaitPct ?? 0).toFixed(1)}%  load ${loadStr}`)}`,
    );
    sLines.push(
      `MEM  ${renderBar(memPct, barW, theme)} ${padVisible(theme.pctColor(memPct)(`${memPct.toFixed(1)}%`), 6, "right")}  ${theme.gray(`${(Number(h.memUsedBytes || 0) / 1024 ** 3).toFixed(1)}/${(Number(h.memTotalBytes || 0) / 1024 ** 3).toFixed(1)} GB`)}`,
    );
    if (h.diskTotalBytes > 0) {
      sLines.push(
        `DISK ${renderBar(diskPct, barW, theme)} ${padVisible(theme.pctColor(diskPct)(`${diskPct.toFixed(1)}%`), 6, "right")}  ${theme.gray(`${(Number(h.diskUsedBytes || 0) / 1024 ** 3).toFixed(1)}/${(Number(h.diskTotalBytes || 0) / 1024 ** 3).toFixed(1)} GB`)}`,
      );
    }

    const net = h.net || {};
    const dio = h.diskIo || {};
    const psi = h.psi || {};
    sLines.push(
      `NET  ↓${theme.green(`${Number(net.rxMbps ?? 0).toFixed(1)}`)} ↑${theme.blue(`${Number(net.txMbps ?? 0).toFixed(1)}`)} Mbps` +
        `   ${theme.gray("│")}   IO R${Number(dio.readMBs ?? 0).toFixed(2)} W${Number(dio.writeMBs ?? 0).toFixed(2)} MB/s (${Math.round(Number(dio.iops ?? 0))} IOPS, ${Number(dio.busyPct ?? 0).toFixed(0)}% busy)`,
    );
    sLines.push(
      `PSI  cpu=${Number(psi.cpu ?? 0).toFixed(2)}  io=${Number(psi.io ?? 0).toFixed(2)}  mem=${Number(psi.memory ?? 0).toFixed(2)}   ${theme.gray("│")}   ${theme.badge(h.bottleneck || "HEALTHY", bottleneckTone(h.bottleneck))}`,
    );
    if (sys.backupStatus) {
      sLines.push(formatBackupSummaryLine(sys.backupStatus, theme, { width: innerW, compact: true, nowMs: opts.nowMs ?? Date.now() }));
    }

    const pingItems = [];
    const p = h.ping || {};
    if (sys.clientPingMs != null) pingItems.push({ label: "client->edge", value: sys.clientPingMs, valueLabel: `${sys.clientPingMs.toFixed(1)}ms`, colorFn: theme.rttColor(sys.clientPingMs) });
    if (p.dbMs != null) pingItems.push({ label: "edge->terp.db", value: p.dbMs, valueLabel: `${p.dbMs.toFixed(2)}ms`, colorFn: theme.rttColor(p.dbMs) });
    if (p.amphMs != null) pingItems.push({ label: "edge->amph", value: p.amphMs, valueLabel: `${p.amphMs.toFixed(2)}ms`, colorFn: theme.rttColor(p.amphMs) });
    if (p.wanMs != null) pingItems.push({ label: "edge->1.1.1.1", value: p.wanMs, valueLabel: `${p.wanMs.toFixed(2)}ms`, colorFn: theme.rttColor(p.wanMs) });
    if (pingItems.length > 0) {
      sLines.push(theme.gray("Ping RTT:"));
      sLines.push(...renderHorizontalBarChart({ items: pingItems, width: innerW, theme }));
    }

    if (historyBuffer && Array.isArray(historyBuffer.cpu) && historyBuffer.cpu.length >= 2) {
      const liveH = Math.max(4, Math.min(7, height - 22));
      sLines.push("");
      sLines.push(
        ...renderBrailleChart({
          series: [
            { label: "CPU %", values: historyBuffer.cpu, colorFn: theme.green },
            { label: "Mem %", values: historyBuffer.mem || [], colorFn: theme.magenta },
            { label: "IO PSI*10", values: (historyBuffer.ioPsi || []).map((v) => v * 10), colorFn: theme.yellow },
          ],
          width: innerW,
          height: liveH,
          yFormat: fmtPctAxis,
          maxY: 100,
          xLabels: [`-${historyBuffer.cpu.length} ticks`, "live"],
          theme,
        }),
      );
      if (Array.isArray(historyBuffer.netMbps) && historyBuffer.netMbps.length >= 2) {
        sLines.push(
          ...renderBrailleChart({
            series: [{ label: "Edge Net Mbps", values: historyBuffer.netMbps, colorFn: theme.cyan }],
            width: innerW,
            height: 4,
            yFormat: fmtMbpsAxis,
            xLabels: [`-${historyBuffer.netMbps.length} ticks`, "live"],
            theme,
          }),
        );
      }
    }

    if (sys.ctMetrics?.containerList?.length > 0) {
      sLines.push("");
      sLines.push(theme.gray("Divide CTs (Mem %):"));
      const ctItems = sys.ctMetrics.containerList.slice(0, 8).map((ct, idx) => {
        const pct = ct.memMaxMB > 0 ? (Number(ct.memUsedMB || 0) / Number(ct.memMaxMB)) * 100 : 0;
        return {
          label: `${ct.vmid} ${ct.name}`,
          value: pct,
          valueLabel: `${pct.toFixed(0)}%`,
          colorFn: pct >= 85 ? theme.red : pct >= 70 ? theme.yellow : theme.seriesPalette[idx % theme.seriesPalette.length],
          extra: theme.gray(`${(Number(ct.memUsedMB || 0) / 1024).toFixed(1)}G dsk ${Number(ct.diskUsedGB || 0).toFixed(0)}/${Number(ct.diskMaxGB || 0).toFixed(0)}G`),
        };
      });
      sLines.push(...renderHorizontalBarChart({ items: ctItems, width: innerW, theme }));
    }

    sections.push(
      renderBox({
        title: "Edge System, Disk IO, Ping & Divide CTs",
        subtitle: sys.serverUptime?.formatted ? `uptime ${sys.serverUptime.formatted}` : "",
        lines: sLines,
        width,
        theme,
        tone: bottleneckTone(h.bottleneck),
      }),
    );
  } else if ((mode === "all" || mode === "system") && !graphData?.system?.host) {
    sections.push(
      renderBox({
        title: "Edge System",
        lines: [theme.red(graphData?.systemError || "Unable to fetch edge system telemetry")],
        width,
        theme,
        tone: "red",
      }),
    );
  }

  return sections.join("\n");
}
