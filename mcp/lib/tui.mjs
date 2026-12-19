/**
 * Zero-dependency ANSI color, responsive layout, Unicode table, sparkline,
 * horizontal bar, and Braille chart renderer for holyWisp CLI commands.
 */

// eslint-disable-next-line no-control-regex
const ANSI_RE = /\x1b\[[0-9;]*[A-Za-z]/g;
const SPARK_CHARS = ["▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"];
const BRAILLE_BASE = 0x2800;
const BRAILLE_DOTS = [
  [0x01, 0x08],
  [0x02, 0x10],
  [0x04, 0x20],
  [0x40, 0x80],
];

export function stripAnsi(str) {
  return String(str ?? "").replace(ANSI_RE, "");
}

export function visibleWidth(str) {
  return stripAnsi(str).length;
}

export function truncateVisible(str, maxWidth) {
  const s = String(str ?? "");
  const limit = Math.max(0, Math.floor(Number(maxWidth) || 0));
  if (limit === 0) return "";
  if (visibleWidth(s) <= limit) return s;

  const hasAnsi = s.includes("\x1b[");
  const target = limit > 1 ? limit - 1 : limit;
  let vis = 0;
  let out = "";
  let i = 0;
  while (i < s.length && vis < target) {
    if (s[i] === "\x1b" && s[i + 1] === "[") {
      const end = s.slice(i).search(/[A-Za-z]/);
      if (end !== -1) {
        out += s.slice(i, i + end + 1);
        i += end + 1;
        continue;
      }
    }
    out += s[i];
    vis += 1;
    i += 1;
  }
  return `${out}${limit > 1 ? "~" : ""}${hasAnsi ? "\x1b[0m" : ""}`;
}

export function padVisible(str, width, align = "left") {
  const s = String(str ?? "");
  const w = Math.max(0, Math.floor(Number(width) || 0));
  const v = visibleWidth(s);
  if (v > w) return truncateVisible(s, w);
  const gap = w - v;
  if (align === "right") return " ".repeat(gap) + s;
  if (align === "center") {
    const left = Math.floor(gap / 2);
    return " ".repeat(left) + s + " ".repeat(gap - left);
  }
  return s + " ".repeat(gap);
}

export function wrapPlain(str, maxWidth) {
  const text = String(str ?? "");
  const limit = Math.max(12, Math.floor(Number(maxWidth) || 80));
  if (visibleWidth(text) <= limit) return [text];
  const words = text.split(/\s+/);
  const lines = [];
  let cur = "";
  for (const w of words) {
    if (!cur) {
      cur = w;
    } else if (visibleWidth(cur) + 1 + visibleWidth(w) <= limit) {
      cur += ` ${w}`;
    } else {
      lines.push(cur);
      cur = w;
    }
  }
  if (cur) lines.push(cur);
  return lines.length ? lines : [""];
}

export function shouldUseColor({ color = null, argv = process.argv, env = process.env, isTTY = process.stdout?.isTTY } = {}) {
  if (typeof color === "boolean") return color;
  if (Array.isArray(argv)) {
    if (argv.includes("--no-color")) return false;
    if (argv.includes("--color")) return true;
  }
  if (env.NO_COLOR != null && env.NO_COLOR !== "") return false;
  if (env.FORCE_COLOR != null && env.FORCE_COLOR !== "" && env.FORCE_COLOR !== "0") return true;
  if (env.CLICOLOR_FORCE != null && env.CLICOLOR_FORCE !== "" && env.CLICOLOR_FORCE !== "0") return true;
  return Boolean(isTTY);
}

export function getTermWidth(overrideWidth = null) {
  if (overrideWidth != null && Number.isFinite(Number(overrideWidth)) && Number(overrideWidth) > 0) {
    return Math.max(48, Math.floor(Number(overrideWidth)));
  }
  const cols = Number(process.stdout?.columns);
  if (Number.isFinite(cols) && cols > 0) {
    return Math.max(48, Math.floor(cols));
  }
  const envCols = Number(process.env.COLUMNS);
  if (Number.isFinite(envCols) && envCols > 0) {
    return Math.max(48, Math.floor(envCols));
  }
  return process.stdout?.isTTY ? 100 : 140;
}

export function getTermHeight(overrideHeight = null) {
  if (overrideHeight != null && Number.isFinite(Number(overrideHeight)) && Number(overrideHeight) > 0) {
    return Math.max(18, Math.floor(Number(overrideHeight)));
  }
  const rows = Number(process.stdout?.rows);
  if (Number.isFinite(rows) && rows > 0) {
    return Math.max(18, Math.floor(rows));
  }
  const envRows = Number(process.env.LINES);
  if (Number.isFinite(envRows) && envRows > 0) {
    return Math.max(18, Math.floor(envRows));
  }
  return 32;
}

export function createTheme(useColor = false) {
  const wrap = (code) => (s) => (useColor ? `\x1b[${code}m${String(s ?? "")}\x1b[0m` : String(s ?? ""));
  const bold = wrap("1");
  const dim = wrap("2");
  const cyan = wrap("38;5;45");
  const blue = wrap("38;5;75");
  const green = wrap("38;5;84");
  const yellow = wrap("38;5;221");
  const orange = wrap("38;5;208");
  const red = wrap("38;5;203");
  const magenta = wrap("38;5;177");
  const gray = wrap("38;5;245");
  const darkGray = wrap("38;5;240");
  const white = wrap("38;5;255");
  const accent = wrap("1;38;5;51");

  const toneMap = {
    cyan,
    blue,
    green,
    yellow,
    orange,
    red,
    magenta,
    gray,
    white,
    ok: green,
    good: green,
    warn: yellow,
    warning: yellow,
    crit: red,
    critical: red,
    error: red,
    info: cyan,
    neutral: gray,
  };

  const badge = (text, tone = "info") => {
    const label = String(text ?? "");
    if (!useColor) return `[${label}]`;
    const bgMap = {
      ok: "1;30;48;5;84",
      good: "1;30;48;5;84",
      green: "1;30;48;5;84",
      warn: "1;30;48;5;221",
      warning: "1;30;48;5;221",
      yellow: "1;30;48;5;221",
      crit: "1;97;48;5;196",
      critical: "1;97;48;5;196",
      error: "1;97;48;5;196",
      red: "1;97;48;5;196",
      info: "1;30;48;5;45",
      cyan: "1;30;48;5;45",
      magenta: "1;30;48;5;177",
      blue: "1;97;48;5;69",
      gray: "38;5;252;48;5;238",
      neutral: "38;5;252;48;5;238",
    };
    const code = bgMap[tone] || bgMap.info;
    return `\x1b[${code}m ${label} \x1b[0m`;
  };

  const pctColor = (pct, warn = 70, crit = 90) => {
    const n = Number(pct);
    if (!Number.isFinite(n)) return gray;
    if (n >= crit) return red;
    if (n >= warn) return yellow;
    return green;
  };

  const rttColor = (ms) => {
    const n = Number(ms);
    if (!Number.isFinite(n)) return gray;
    if (n >= 120) return red;
    if (n >= 40) return yellow;
    return green;
  };

  const byTone = (tone) => toneMap[tone] || white;

  return {
    enabled: Boolean(useColor),
    bold,
    dim,
    cyan,
    blue,
    green,
    yellow,
    orange,
    red,
    magenta,
    gray,
    darkGray,
    white,
    accent,
    badge,
    pctColor,
    rttColor,
    byTone,
    seriesPalette: [cyan, magenta, green, yellow, blue, orange, red],
  };
}

export function renderBar(pct, barWidth = 14, theme = createTheme(false), { warn = 70, crit = 90, tone = null } = {}) {
  const w = Math.max(4, Math.floor(Number(barWidth) || 14));
  const clamped = Math.max(0, Math.min(100, Number(pct) || 0));
  const filled = Math.round((clamped / 100) * w);
  const empty = Math.max(0, w - filled);
  const colorFn = tone ? theme.byTone(tone) : theme.pctColor(clamped, warn, crit);
  const fullStr = "█".repeat(filled);
  const emptyStr = "░".repeat(empty);
  return `${colorFn(fullStr)}${theme.darkGray(emptyStr)}`;
}

export function resampleSeries(values, targetLen) {
  const len = Math.max(1, Math.floor(Number(targetLen) || 1));
  if (!Array.isArray(values) || values.length === 0) return new Array(len).fill(0);
  const nums = values.map((v) => (Number.isFinite(Number(v)) ? Number(v) : 0));
  if (nums.length === len) return nums;
  const out = new Array(len);
  for (let i = 0; i < len; i++) {
    const start = Math.floor((i * nums.length) / len);
    const end = Math.max(start + 1, Math.floor(((i + 1) * nums.length) / len));
    let peak = nums[start];
    let sum = 0;
    let cnt = 0;
    for (let j = start; j < Math.min(end, nums.length); j++) {
      sum += nums[j];
      cnt += 1;
      if (nums[j] > peak) peak = nums[j];
    }
    // Preserve spikes while keeping smooth averages when downsampling heavily.
    out[i] = nums.length > len * 2 ? peak * 0.4 + (sum / Math.max(1, cnt)) * 0.6 : sum / Math.max(1, cnt);
  }
  return out;
}

export function renderSparkline(values, width = 20, theme = createTheme(false), { colorFn = null, maxVal = null } = {}) {
  const w = Math.max(4, Math.floor(Number(width) || 20));
  const samples = resampleSeries(values, w);
  const hi = maxVal != null && Number(maxVal) > 0 ? Number(maxVal) : Math.max(1, ...samples);
  const paint = colorFn || theme.cyan;
  const glyphs = samples.map((v) => {
    const norm = Math.max(0, Math.min(1, v / hi));
    const idx = Math.min(SPARK_CHARS.length - 1, Math.round(norm * (SPARK_CHARS.length - 1)));
    return SPARK_CHARS[idx];
  });
  return paint(glyphs.join(""));
}

export function renderBox({ title = "", subtitle = "", lines = [], width = 80, theme = createTheme(false), tone = "cyan" } = {}) {
  const boxW = Math.max(36, Math.floor(Number(width) || 80));
  const innerW = boxW - 4;
  const border = theme.byTone(tone);
  const headParts = [];
  if (title) headParts.push(` ${theme.bold(theme.byTone(tone)(title))} `);
  const headText = headParts.join("");
  const subText = subtitle ? ` ${theme.dim(subtitle)} ` : "";
  const headVis = visibleWidth(headText);
  const subVis = visibleWidth(subText);
  const fillTotal = Math.max(2, boxW - 2 - headVis - (subVis > 0 && boxW - 2 - headVis - subVis >= 2 ? subVis : 0));
  const showSub = subVis > 0 && boxW - 2 - headVis - subVis >= 2;
  const topLine = showSub
    ? `${border("╭─")}${headText}${border("─".repeat(Math.max(0, fillTotal - 1)))}${subText}${border("╮")}`
    : `${border("╭─")}${headText}${border("─".repeat(Math.max(0, boxW - 3 - headVis)))}${border("╮")}`;

  const body = [];
  for (const rawLine of lines) {
    const clipped = visibleWidth(rawLine) > innerW ? truncateVisible(rawLine, innerW) : rawLine;
    body.push(`${border("│")} ${padVisible(clipped, innerW, "left")} ${border("│")}`);
  }
  const bottomLine = `${border("╰")}${border("─".repeat(boxW - 2))}${border("╯")}`;
  return [topLine, ...body, bottomLine].join("\n");
}

function computeTableWidth(widths) {
  return widths.reduce((sum, w) => sum + w + 3, 1);
}

export function renderResponsiveTable({ columns = [], rows = [], totalRow = null, width = 120, theme = createTheme(false), borderTone = "darkGray" } = {}) {
  const maxW = Math.max(44, Math.floor(Number(width) || 120));
  let activeCols = [...columns];

  const getCell = (col, row, isTotal) => {
    const raw = row[col.key];
    if (isTotal && typeof col.formatTotal === "function") return String(col.formatTotal(raw, row, theme));
    if (typeof col.format === "function") return String(col.format(raw, row, theme));
    return String(raw ?? "-");
  };

  const measureCols = (cols) => {
    const all = totalRow ? [...rows, totalRow] : rows;
    return cols.map((c) => {
      const cells = all.map((r, idx) => visibleWidth(getCell(c, r, Boolean(totalRow && idx === all.length - 1))));
      const nat = Math.max(visibleWidth(c.title), ...cells, c.minWidth || 1);
      return c.maxWidth ? Math.min(nat, c.maxWidth) : nat;
    });
  };

  let widths = measureCols(activeCols);
  // Drop lowest-priority columns first until the table fits cleanly in maxW.
  for (const dropPrio of [4, 3, 2]) {
    while (computeTableWidth(widths) > maxW && activeCols.some((c) => (c.priority ?? 1) === dropPrio)) {
      let dropIdx = -1;
      for (let i = activeCols.length - 1; i >= 0; i--) {
        if ((activeCols[i].priority ?? 1) === dropPrio) {
          dropIdx = i;
          break;
        }
      }
      if (dropIdx === -1) break;
      activeCols.splice(dropIdx, 1);
      widths = measureCols(activeCols);
    }
  }

  // If still slightly wider than maxW, shrink the widest flexible column(s).
  while (computeTableWidth(widths) > maxW) {
    let widestIdx = -1;
    let widestVal = 4;
    for (let i = 0; i < widths.length; i++) {
      const minAllow = activeCols[i].minWidth || Math.min(4, visibleWidth(activeCols[i].title));
      if (widths[i] > minAllow && widths[i] > widestVal) {
        widestVal = widths[i];
        widestIdx = i;
      }
    }
    if (widestIdx === -1) break;
    widths[widestIdx] -= 1;
  }

  const b = theme.byTone(borderTone);
  const hLine = (l, m, r) => b(`${l}${widths.map((w) => "─".repeat(w + 2)).join(m)}${r}`);
  const fmtHeader = () =>
    `${b("│")}${activeCols.map((c, i) => ` ${theme.bold(theme.white(padVisible(c.title, widths[i], c.align || "left")))} `).join(b("│"))}${b("│")}`;
  const fmtRow = (row, isTotal = false) =>
    `${b("│")}${activeCols
      .map((c, i) => {
        const txt = getCell(c, row, isTotal);
        const fitted = padVisible(txt, widths[i], c.align || "left");
        return ` ${isTotal ? theme.bold(fitted) : fitted} `;
      })
      .join(b("│"))}${b("│")}`;

  return [
    hLine("┌", "┬", "┐"),
    fmtHeader(),
    hLine("├", "┼", "┤"),
    ...rows.map((r) => fmtRow(r, false)),
    ...(totalRow ? [hLine("├", "┼", "┤"), fmtRow(totalRow, true)] : []),
    hLine("└", "┴", "┘"),
  ].join("\n");
}

export function renderBrailleChart({
  series = [],
  width = 80,
  height = 8,
  yFormat = (v) => v.toFixed(1),
  xLabels = [],
  theme = createTheme(false),
  maxY = null,
  minY = 0,
  fillPrimary = true,
} = {}) {
  const validSeries = series.filter((s) => Array.isArray(s.values) && s.values.length > 0);
  const rows = Math.max(4, Math.floor(Number(height) || 8));
  const yLabelSamples = [0, 0.5, 1];
  const rawMax =
    maxY != null && Number(maxY) > 0
      ? Number(maxY)
      : Math.max(1e-6, ...validSeries.flatMap((s) => s.values.map((v) => Number(v) || 0)));
  const niceMax = rawMax <= 1e-5 ? 1 : rawMax * 1.08;
  const lo = Number.isFinite(Number(minY)) ? Number(minY) : 0;
  const yTicks = yLabelSamples.map((f) => yFormat(lo + (niceMax - lo) * f));
  const yAxisW = Math.max(5, ...yTicks.map((t) => visibleWidth(t))) + 1;
  const plotCols = Math.max(16, Math.floor(Number(width) || 80) - yAxisW - 2);
  const subW = plotCols * 2;
  const subH = rows * 4;

  const gridBits = Array.from({ length: rows }, () => new Uint8Array(plotCols));
  const gridColor = Array.from({ length: rows }, () => new Int8Array(plotCols).fill(-1));

  const setDot = (px, py, sIdx, isFill = false) => {
    if (px < 0 || px >= subW || py < 0 || py >= subH) return;
    const cellX = px >> 1;
    const cellY = py >> 2;
    gridBits[cellY][cellX] |= BRAILLE_DOTS[py & 3][px & 1];
    if (!isFill || gridColor[cellY][cellX] === -1) {
      gridColor[cellY][cellX] = sIdx;
    }
  };

  for (let sIdx = 0; sIdx < validSeries.length; sIdx++) {
    const s = validSeries[sIdx];
    const samples = resampleSeries(s.values, subW);
    let prevY = null;
    for (let px = 0; px < subW; px++) {
      const val = Math.max(lo, Math.min(niceMax, samples[px]));
      const norm = (val - lo) / Math.max(1e-9, niceMax - lo);
      const py = subH - 1 - Math.round(norm * (subH - 1));
      setDot(px, py, sIdx, false);
      if (prevY != null && Math.abs(py - prevY) > 1) {
        const step = py > prevY ? 1 : -1;
        for (let yy = prevY + step; yy !== py; yy += step) {
          setDot(px, yy, sIdx, false);
        }
      }
      if (fillPrimary && validSeries.length === 1 && sIdx === 0 && py < subH - 1) {
        // Subtle vertical fill dots for single-series charts so peaks read clearly.
        for (let yy = py + 2; yy < subH; yy += 2) {
          setDot(px, yy, sIdx, true);
        }
      }
      prevY = py;
    }
  }

  const out = [];
  for (let r = 0; r < rows; r++) {
    let label = "";
    if (r === 0) label = yFormat(niceMax);
    else if (r === Math.floor((rows - 1) / 2)) label = yFormat(lo + (niceMax - lo) * 0.5);
    else if (r === rows - 1) label = yFormat(lo);
    const axisPrefix = `${theme.gray(padVisible(label, yAxisW - 1, "right"))} ${theme.darkGray("│")}`;

    let line = "";
    for (let c = 0; c < plotCols; c++) {
      const bits = gridBits[r][c];
      if (!bits) {
        line += r === rows - 1 ? theme.darkGray("·") : " ";
      } else {
        const ch = String.fromCharCode(BRAILLE_BASE + bits);
        const sIdx = gridColor[r][c];
        const colorFn = validSeries[sIdx]?.colorFn || theme.seriesPalette[sIdx % theme.seriesPalette.length];
        line += colorFn(ch);
      }
    }
    out.push(`${axisPrefix}${line}`);
  }

  const xAxis = `${" ".repeat(yAxisW)}${theme.darkGray("└")}${theme.darkGray("─".repeat(plotCols))}`;
  out.push(xAxis);

  if (Array.isArray(xLabels) && xLabels.length >= 2) {
    const first = String(xLabels[0]);
    const last = String(xLabels[xLabels.length - 1]);
    const mid = xLabels.length >= 3 ? String(xLabels[1]) : "";
    let lblLine = "";
    if (mid && plotCols >= first.length + mid.length + last.length + 4) {
      const leftPad = Math.max(1, Math.floor((plotCols - mid.length) / 2) - first.length);
      const rightPad = Math.max(1, plotCols - first.length - leftPad - mid.length - last.length);
      lblLine = `${first}${" ".repeat(leftPad)}${mid}${" ".repeat(rightPad)}${last}`;
    } else {
      const gap = Math.max(1, plotCols - first.length - last.length);
      lblLine = `${first}${" ".repeat(gap)}${last}`;
    }
    out.push(`${" ".repeat(yAxisW + 1)}${theme.gray(truncateVisible(lblLine, plotCols))}`);
  }

  if (validSeries.length > 0) {
    const legend = validSeries
      .map((s, idx) => {
        const fn = s.colorFn || theme.seriesPalette[idx % theme.seriesPalette.length];
        return `${fn("●")} ${theme.white(s.label || `series ${idx + 1}`)}`;
      })
      .join("   ");
    out.push(`${" ".repeat(yAxisW + 1)}${legend}`);
  }

  return out;
}

export function renderHorizontalBarChart({
  items = [],
  width = 80,
  theme = createTheme(false),
  valueFormat = (v) => String(v),
} = {}) {
  if (!items.length) return [theme.gray("(no data)")];
  const maxVal = Math.max(1e-9, ...items.map((it) => Number(it.value) || 0));
  const labelW = Math.min(20, Math.max(8, ...items.map((it) => visibleWidth(it.label))));
  const valStrs = items.map((it) => (it.valueLabel != null ? String(it.valueLabel) : valueFormat(it.value)));
  const valW = Math.max(6, ...valStrs.map((s) => visibleWidth(s)));
  const extraW = Math.max(0, ...items.map((it) => (it.extra ? visibleWidth(it.extra) + 2 : 0)));
  const barW = Math.max(8, Math.floor(Number(width) || 80) - labelW - valW - extraW - 4);

  return items.map((it, idx) => {
    const v = Math.max(0, Number(it.value) || 0);
    const fill = Math.round((v / maxVal) * barW);
    const empty = Math.max(0, barW - fill);
    const fn = it.colorFn || theme.seriesPalette[idx % theme.seriesPalette.length];
    const bar = `${fn("█".repeat(fill))}${theme.darkGray("░".repeat(empty))}`;
    const extra = it.extra ? `  ${it.extra}` : "";
    return `${padVisible(it.label, labelW)} ${bar} ${padVisible(valStrs[idx], valW, "right")}${extra}`;
  });
}
