/**
 * Public Holt filter REST API client and colorful responsive formatters.
 * Endpoints live at https://fracit.al/_holt/api/filter/{vendors,check,bulkcheck,extensions}.
 * For full Discord API v10 and Holt admin/extension mutation tools, use holt-mcp.
 */
import { createTheme, getTermWidth, renderBox, renderResponsiveTable, shouldUseColor } from "./tui.mjs";

export const DEFAULT_FILTER_API_BASE = "https://fracit.al/_holt/api/filter";

export const FILTER_VENDOR_SLUGS = Object.freeze([
  "goguardian",
  "lightspeed",
  "securly",
  "contentkeeper",
  "linewize",
  "cisco",
  "iboss",
  "fortiguard",
  "lanschool",
  "palo",
  "blocksi",
  "blocksiai",
  "aristotlek12",
  "senso",
  "gaggle",
  "dnsfilter",
  "symantec",
  "smoothwall",
  "sophos",
  "deledao",
  "drewcotech-horizon",
  "zscaler",
]);

function baseOf(baseUrl) {
  return String(baseUrl || DEFAULT_FILTER_API_BASE).replace(/\/+$/, "");
}

async function fetchFilterJson(url, { method = "GET", body = null, timeoutMs = 15_000 } = {}) {
  const t0 = Date.now();
  try {
    const opts = {
      method,
      headers: { Accept: "application/json" },
      signal: AbortSignal.timeout(timeoutMs),
    };
    if (body !== null) {
      opts.headers["Content-Type"] = "application/json";
      opts.body = JSON.stringify(body);
    }
    const resp = await fetch(url, opts);
    const text = await resp.text();
    let data = null;
    try {
      data = JSON.parse(text);
    } catch {}
    if (!resp.ok) {
      return {
        ok: false,
        url,
        status: resp.status,
        latencyMs: Date.now() - t0,
        error: data?.error || `HTTP ${resp.status}: ${text.slice(0, 200)}`,
      };
    }
    return {
      ok: true,
      url,
      status: resp.status,
      latencyMs: Date.now() - t0,
      data,
    };
  } catch (err) {
    return {
      ok: false,
      url,
      status: 0,
      latencyMs: Date.now() - t0,
      error: err?.message || String(err),
    };
  }
}

export async function fetchFilterVendors({ baseUrl = DEFAULT_FILTER_API_BASE, timeoutMs = 10_000 } = {}) {
  return fetchFilterJson(`${baseOf(baseUrl)}/vendors`, { timeoutMs });
}

export async function fetchFilterExtensions({ baseUrl = DEFAULT_FILTER_API_BASE, timeoutMs = 10_000 } = {}) {
  return fetchFilterJson(`${baseOf(baseUrl)}/extensions`, { timeoutMs });
}

export async function checkFilterUrl({
  url,
  vendor = "all",
  nocache = false,
  showms = true,
  expanded = false,
  hidden = false,
  format = "json",
  baseUrl = DEFAULT_FILTER_API_BASE,
  timeoutMs = 20_000,
} = {}) {
  if (!url || !String(url).trim()) {
    throw new Error("`url` is required for filter check.");
  }
  return fetchFilterJson(`${baseOf(baseUrl)}/check`, {
    method: "POST",
    body: {
      url: String(url).trim(),
      vendor: String(vendor || "all").trim().toLowerCase(),
      nocache: Boolean(nocache),
      showms: Boolean(showms),
      expanded: Boolean(expanded),
      hidden: Boolean(hidden),
      format: String(format || "json"),
    },
    timeoutMs,
  });
}

export async function bulkCheckFilterUrls({
  urls,
  page = 1,
  pageSize = 5,
  nocache = false,
  showms = true,
  expanded = false,
  format = "json",
  messageId = "0",
  baseUrl = DEFAULT_FILTER_API_BASE,
  timeoutMs = 30_000,
} = {}) {
  const joined = Array.isArray(urls) ? urls.join(",") : String(urls || "").trim();
  if (!joined) {
    throw new Error("`urls` is required for filter bulkcheck.");
  }
  return fetchFilterJson(`${baseOf(baseUrl)}/bulkcheck`, {
    method: "POST",
    body: {
      urls: joined,
      page: Math.max(1, Number(page) || 1),
      pageSize: Math.max(1, Number(pageSize) || 5),
      nocache: Boolean(nocache),
      showms: Boolean(showms),
      expanded: Boolean(expanded),
      format: String(format || "json"),
      messageId: String(messageId || "0"),
    },
    timeoutMs,
  });
}

function classTone(cls) {
  const c = String(cls || "").toLowerCase();
  if (c === "green") return "ok";
  if (c === "blocked" || c === "red") return "crit";
  if (c === "yellow" || c === "avoid_newreg") return "warn";
  return "info";
}

function verdictTone(v) {
  const s = String(v || "").toLowerCase();
  if (s === "allow" || s === "unblocked") return "green";
  if (s === "block" || s === "blocked") return "red";
  if (s === "warn" || s === "error") return "yellow";
  return "gray";
}

export function renderFilterCheck(data, opts = {}) {
  const width = getTermWidth(opts.width ?? null);
  const theme = createTheme(shouldUseColor({ color: opts.color ?? null }));
  const cls = String(data?.classification || "unknown");
  const blocked = Number(data?.blocked ?? 0);
  const total = Number(data?.total ?? (data?.results?.length || 0));
  const summaryLines = [
    `${theme.gray("URL:")} ${theme.white(data?.canonicalUrl || data?.inputUrl || "-")}  ${theme.darkGray("|")}  ${theme.gray("Host:")} ${theme.cyan(data?.host || "-")}`,
    `${theme.gray("Result:")} ${theme.badge(cls.toUpperCase(), classTone(cls))}  ${blocked}/${total} blocked  ${theme.darkGray("|")}  score ${data?.roleScore ?? 0}/${data?.maxRoleScore ?? 0}  ${theme.darkGray("|")}  cached=${data?.cached ? "yes" : "no"}`,
  ];
  const header = renderBox({
    title: "Holt Filter Check",
    subtitle: `${blocked}/${total}`,
    lines: summaryLines,
    width,
    theme,
    tone: classTone(cls),
  });

  const rows = (data?.results || []).map((r) => ({
    vendor: r.displayName || r.vendor,
    slug: r.vendor,
    verdict: r.verdict || "unknown",
    category: r.category || "-",
    ms: r.elapsedMs != null ? `${r.elapsedMs}ms` : "-",
    source: r.source || "-",
    weight: r.roleWeight != null ? String(r.roleWeight) : "-",
  }));

  const columns = [
    { key: "vendor", title: "vendor", priority: 1, format: (v, _r, t) => t.cyan(v) },
    {
      key: "verdict",
      title: "verdict",
      priority: 1,
      format: (v, _r, t) => t.byTone(verdictTone(v))(v),
    },
    { key: "category", title: "category", priority: 1, maxWidth: 30 },
    { key: "ms", title: "time", align: "right", priority: 2 },
    { key: "source", title: "source", priority: 3 },
    { key: "weight", title: "wt", align: "right", priority: 3 },
  ];

  const tbl = rows.length ? renderResponsiveTable({ columns, rows, width, theme }) : theme.gray("(no vendor results)");
  return `${header}\n${tbl}`;
}

export function renderFilterBulkCheck(data, opts = {}) {
  const width = getTermWidth(opts.width ?? null);
  const theme = createTheme(shouldUseColor({ color: opts.color ?? null }));
  const items = Array.isArray(data?.items) ? data.items : [];
  const head = theme.bold(
    `Holt Bulk Filter Check (page ${data?.page ?? 1}/${data?.totalPages ?? 1}, totalUrls=${data?.totalUrls ?? items.length})`,
  );
  const rendered = items.map((it) => renderFilterCheck(it, { width, color: opts.color ?? null }));
  return [head, ...rendered].join("\n\n");
}

export function renderFilterVendors(data, opts = {}) {
  const width = getTermWidth(opts.width ?? null);
  const theme = createTheme(shouldUseColor({ color: opts.color ?? null }));
  const rows = (data?.vendors || []).map((v) => ({
    slug: v.slug,
    name: v.displayName || v.slug,
    weight: String(v.roleWeight ?? 0),
    enabled: v.defaultEnabled ? "yes" : "no",
    desc: v.description || "-",
  }));
  const columns = [
    { key: "slug", title: "slug", priority: 1, format: (v, _r, t) => t.cyan(v) },
    { key: "name", title: "display_name", priority: 1 },
    { key: "weight", title: "weight", align: "right", priority: 2 },
    {
      key: "enabled",
      title: "default",
      priority: 2,
      format: (v, _r, t) => (v === "yes" ? t.green(v) : t.gray(v)),
    },
    { key: "desc", title: "description", priority: 3, maxWidth: 40 },
  ];
  return `${theme.bold(`Holt Filter Vendors (${data?.count ?? rows.length})`)}\n${renderResponsiveTable({ columns, rows, width, theme })}`;
}

export function renderFilterExtensions(data, opts = {}) {
  const width = getTermWidth(opts.width ?? null);
  const theme = createTheme(shouldUseColor({ color: opts.color ?? null }));
  const exts = Array.isArray(data?.extensions) ? data.extensions : [];
  if (!exts.length) {
    return renderBox({
      title: "Holt Chrome Extension Runtime",
      subtitle: "0 loaded",
      lines: [theme.gray("No extensions currently loaded. Manage extensions via holt-mcp.")],
      width,
      theme,
      tone: "cyan",
    });
  }
  const rows = exts.map((e) => ({
    id: e.id || "-",
    name: e.name || "-",
    version: e.version || "-",
    enabled: e.enabled === false ? "no" : "yes",
  }));
  const columns = [
    { key: "id", title: "id", priority: 1, format: (v, _r, t) => t.cyan(v) },
    { key: "name", title: "name", priority: 1 },
    { key: "version", title: "ver", priority: 2 },
    { key: "enabled", title: "enabled", priority: 2, format: (v, _r, t) => (v === "yes" ? t.green(v) : t.gray(v)) },
  ];
  return `${theme.bold(`Holt Chrome Extensions (${data?.count ?? exts.length})`)}\n${renderResponsiveTable({ columns, rows, width, theme })}`;
}
