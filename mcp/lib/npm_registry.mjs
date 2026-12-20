/**
 * Client, TUI renderer, nightly publisher, consumer sync scanner, and prune
 * helper for the holyWisp npm registry (default: https://pm.eli.gift).
 */
import { execFileSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { formatBytes } from "./backup.mjs";
import { createTheme, padVisible, truncateVisible } from "./tui.mjs";

export const DEFAULT_NPM_REGISTRY = "https://pm.eli.gift";

export const DEFAULT_CONSUMER_ROOTS = [
  "/home/dev/src/Fracital",
  "/home/dev/src/powermouse",
  "/home/dev/src/SystemYA",
  "/home/dev/src/abstract",
  "/home/dev/src/abstractv2",
  "/home/dev/src/holyWisp",
  "/home/dev/src/vibeos",
  "/home/dev/src/holt",
  "/home/dev/src/estrogen",
  "/home/dev/src/kewl",
];

function normalizeRegistryUrl(registry) {
  const raw = String(registry || process.env.HW_NPM_REGISTRY || DEFAULT_NPM_REGISTRY).trim();
  return raw.replace(/\/+$/, "");
}

function encodePackageName(name) {
  const s = String(name || "").trim();
  if (!s) throw new Error("Package name is required");
  if (s.startsWith("@")) {
    const slash = s.indexOf("/");
    if (slash === -1) return encodeURIComponent(s);
    return `@${encodeURIComponent(s.slice(1, slash))}%2F${encodeURIComponent(s.slice(slash + 1))}`;
  }
  return encodeURIComponent(s);
}

function parseRcFileForToken(content, hostPathPrefix) {
  const lines = String(content || "").split(/\r?\n/);
  let fallback = null;
  for (const rawLine of lines) {
    const line = rawLine.trim();
    if (!line || line.startsWith("#") || line.startsWith(";")) continue;

    // Scoped registry line: //pm.eli.gift/:_authToken=TOKEN
    if (hostPathPrefix && line.toLowerCase().startsWith(hostPathPrefix.toLowerCase())) {
      const idx = line.indexOf(":_authToken=");
      if (idx !== -1) {
        const val = line.slice(idx + ":_authToken=".length).trim().replace(/^["']|["']$/g, "");
        if (val) return val;
      }
    }

    // Generic fallback lines: _authToken=TOKEN or token=TOKEN
    if (line.startsWith("_authToken=")) {
      const val = line.slice("_authToken=".length).trim().replace(/^["']|["']$/g, "");
      if (val && !fallback) fallback = val;
    } else if (line.startsWith("token=")) {
      const val = line.slice("token=".length).trim().replace(/^["']|["']$/g, "");
      if (val && !fallback) fallback = val;
    } else if (line.includes(":_authToken=") && !fallback) {
      const idx = line.indexOf(":_authToken=");
      const val = line.slice(idx + ":_authToken=".length).trim().replace(/^["']|["']$/g, "");
      if (val) fallback = val;
    }
  }
  return fallback;
}

export function readNpmAuthToken({
  env = process.env,
  homeDir = os.homedir(),
  registry = DEFAULT_NPM_REGISTRY,
} = {}) {
  if (env?.HW_NPM_TOKEN && String(env.HW_NPM_TOKEN).trim()) {
    return String(env.HW_NPM_TOKEN).trim();
  }

  let hostPathPrefix = null;
  try {
    const u = new URL(normalizeRegistryUrl(registry));
    hostPathPrefix = `//${u.host}${u.pathname.replace(/\/+$/, "")}/`;
  } catch {
    hostPathPrefix = null;
  }

  const candidates = [
    path.join(homeDir, ".npmrc"),
    path.join(homeDir, ".hnpmrc"),
  ];

  for (const rcPath of candidates) {
    try {
      if (!fs.existsSync(rcPath)) continue;
      const content = fs.readFileSync(rcPath, "utf8");
      const token = parseRcFileForToken(content, hostPathPrefix);
      if (token) return token;
    } catch {}
  }

  return null;
}

function buildAuthHeaders(token, extra = {}) {
  const headers = { Accept: "application/json", ...extra };
  if (token) {
    headers.Authorization = `Bearer ${token}`;
  }
  return headers;
}

async function fetchJson(url, { method = "GET", headers = {}, body = undefined, fetchImpl = globalThis.fetch } = {}) {
  if (typeof fetchImpl !== "function") {
    throw new Error("fetch implementation is unavailable");
  }
  const init = { method, headers };
  if (body !== undefined) init.body = body;
  const resp = await fetchImpl(url, init);
  const text = await resp.text();
  let data = null;
  try {
    data = text ? JSON.parse(text) : null;
  } catch {
    data = { raw: text };
  }
  if (!resp.ok) {
    const msg = data?.error || data?.message || `HTTP ${resp.status}`;
    return { ok: false, status: resp.status, error: String(msg), data };
  }
  return { ok: true, status: resp.status, data };
}

export async function fetchRegistryCatalog({
  registry = DEFAULT_NPM_REGISTRY,
  token = undefined,
  fetchImpl = globalThis.fetch,
} = {}) {
  const base = normalizeRegistryUrl(registry);
  const authToken = token === undefined ? readNpmAuthToken({ registry: base }) : token;
  const res = await fetchJson(`${base}/-/v1/catalog`, {
    headers: buildAuthHeaders(authToken),
    fetchImpl,
  });
  if (!res.ok) return { ok: false, registry: base, status: res.status, error: res.error, packages: [] };
  const packages = Array.isArray(res.data?.packages)
    ? res.data.packages
    : Array.isArray(res.data)
      ? res.data
      : [];
  return {
    ok: true,
    registry: base,
    total: res.data?.total ?? packages.length,
    deployedAt: res.data?.deployedAt ?? null,
    updated: res.data?.updated ?? res.data?.deployedAt ?? null,
    packages,
  };
}

function formatUpdatedDate(val) {
  if (!val) return "-";
  const d = new Date(val);
  if (Number.isNaN(d.getTime())) return String(val).slice(0, 10);
  const diffSec = Math.max(0, Math.floor((Date.now() - d.getTime()) / 1000));
  if (diffSec < 60) return `${diffSec}s ago`;
  if (diffSec < 3600) return `${Math.floor(diffSec / 60)}m ago`;
  if (diffSec < 86400) return `${Math.floor(diffSec / 3600)}h ${Math.floor((diffSec % 3600) / 60)}m`;
  if (diffSec < 7 * 86400) return `${Math.floor(diffSec / 86400)}d ${Math.floor((diffSec % 86400) / 3600)}h`;
  return d.toISOString().slice(0, 10);
}

export function renderRegistryBrowseTable(catalog, { width = 100, color = false } = {}) {
  const theme = createTheme(color);
  const pkgs = Array.isArray(catalog?.packages)
    ? catalog.packages
    : Array.isArray(catalog)
      ? catalog
      : [];

  if (!pkgs.length) {
    return `${theme.dim("No packages found in registry.")}`;
  }

  const maxW = Math.max(60, Math.floor(Number(width) || 100));
  const showUpdated = maxW >= 84;
  const showSize = maxW >= 72;

  const colBadge = 10;
  const colLatest = 14;
  const colNightly = 22;
  const colSize = showSize ? 9 : 0;
  const colUpdated = showUpdated ? 10 : 0;
  const fixedCols =
    colBadge + colLatest + colNightly + colSize + colUpdated + (2 * (3 + (showSize ? 1 : 0) + (showUpdated ? 1 : 0)));
  const colPkg = Math.max(16, Math.min(36, maxW - fixedCols));

  const sep = "  ";
  const headerParts = [
    padVisible("PACKAGE", colPkg),
    padVisible("LATEST", colLatest),
    padVisible("NIGHTLY", colNightly),
    padVisible("STATUS", colBadge),
  ];
  if (showSize) headerParts.push(padVisible("SIZE", colSize, "right"));
  if (showUpdated) headerParts.push(padVisible("UPDATED", colUpdated));

  const headerLine = theme.bold(headerParts.join(sep));
  const ruleLine = theme.dim("-".repeat(Math.min(maxW, headerParts.join(sep).length)));

  const rows = [headerLine, ruleLine];
  for (const p of pkgs) {
    const name = truncateVisible(p.name || "-", colPkg);
    const latest = truncateVisible(p.latest || p["dist-tags"]?.latest || "-", colLatest);
    const nightly = truncateVisible(p.nightly || p["dist-tags"]?.nightly || "-", colNightly);
    const badgeRaw = p.verified ? "[VERIFIED]" : "-";
    const badgeCell = padVisible(badgeRaw, colBadge);
    const badge = p.verified ? theme.green(badgeCell) : theme.dim(badgeCell);

    const parts = [
      padVisible(name, colPkg),
      padVisible(latest, colLatest),
      padVisible(nightly, colNightly),
      badge,
    ];
    if (showSize) {
      const sizeStr = typeof p.size === "number" ? formatBytes(p.size) : p.size ? String(p.size) : "-";
      parts.push(padVisible(sizeStr, colSize, "right"));
    }
    if (showUpdated) {
      parts.push(padVisible(formatUpdatedDate(p.publishedAt || p.updated || p.time?.modified), colUpdated));
    }
    rows.push(parts.join(sep));
  }

  return rows.join("\n");
}

export async function fetchPackageInfo(
  pkgName,
  { registry = DEFAULT_NPM_REGISTRY, token = undefined, fetchImpl = globalThis.fetch } = {},
) {
  const base = normalizeRegistryUrl(registry);
  const authToken = token === undefined ? readNpmAuthToken({ registry: base }) : token;
  const encoded = encodePackageName(pkgName);
  const res = await fetchJson(`${base}/${encoded}`, {
    headers: buildAuthHeaders(authToken),
    fetchImpl,
  });
  if (!res.ok) return { ok: false, registry: base, name: pkgName, status: res.status, error: res.error };
  return { ok: true, registry: base, name: pkgName, package: res.data };
}

export async function searchRegistry(
  query,
  { registry = DEFAULT_NPM_REGISTRY, token = undefined, size = 20, fetchImpl = globalThis.fetch } = {},
) {
  const base = normalizeRegistryUrl(registry);
  const authToken = token === undefined ? readNpmAuthToken({ registry: base }) : token;
  const params = new URLSearchParams({
    text: String(query || ""),
    size: String(Math.max(1, Math.min(100, Number(size) || 20))),
  });
  const res = await fetchJson(`${base}/-/v1/search?${params.toString()}`, {
    headers: buildAuthHeaders(authToken),
    fetchImpl,
  });
  if (!res.ok) return { ok: false, registry: base, query, status: res.status, error: res.error, objects: [] };
  const objects = Array.isArray(res.data?.objects) ? res.data.objects : [];
  return {
    ok: true,
    registry: base,
    query,
    total: res.data?.total ?? objects.length,
    objects,
  };
}

export function formatNightlyVersion(baseVersion, { date = new Date(), sha = "local" } = {}) {
  const cleaned = String(baseVersion || "0.0.0").trim().replace(/-nightly\..*$/, "");
  const pad = (n) => String(n).padStart(2, "0");
  const stamp = [
    date.getUTCFullYear(),
    pad(date.getUTCMonth() + 1),
    pad(date.getUTCDate()),
    pad(date.getUTCHours()),
    pad(date.getUTCMinutes()),
  ].join("");
  const shortSha = String(sha || "local").trim().replace(/[^0-9a-zA-Z]/g, "").slice(0, 8) || "local";
  return `${cleaned}-nightly.${stamp}.g${shortSha}`;
}

function getGitShortSha(dir, execFn = execFileSync) {
  try {
    const out = execFn("git", ["rev-parse", "--short=7", "HEAD"], {
      cwd: dir,
      encoding: "utf8",
      stdio: ["ignore", "pipe", "ignore"],
    });
    return String(out || "").trim() || "local";
  } catch {
    return "local";
  }
}

export async function publishPackage({
  dir = process.cwd(),
  registry = DEFAULT_NPM_REGISTRY,
  token = undefined,
  tag = "nightly",
  nightly = true,
  dryRun = false,
  date = new Date(),
  fetchImpl = globalThis.fetch,
  execFn = execFileSync,
} = {}) {
  const pkgDir = path.resolve(dir);
  const pkgJsonPath = path.join(pkgDir, "package.json");
  if (!fs.existsSync(pkgJsonPath)) {
    return { ok: false, error: `package.json not found in ${pkgDir}` };
  }

  const pkg = JSON.parse(fs.readFileSync(pkgJsonPath, "utf8"));
  if (!pkg.name || !pkg.version) {
    return { ok: false, error: "package.json must contain name and version" };
  }

  const base = normalizeRegistryUrl(registry);
  const sha = getGitShortSha(pkgDir, execFn);
  const targetVersion = nightly ? formatNightlyVersion(pkg.version, { date, sha }) : pkg.version;
  const distTag = tag || (nightly ? "nightly" : "latest");
  const url = `${base}/${encodePackageName(pkg.name)}`;

  if (dryRun) {
    return {
      ok: true,
      dryRun: true,
      registry: base,
      name: pkg.name,
      baseVersion: pkg.version,
      version: targetVersion,
      tag: distTag,
      url,
    };
  }

  const authToken = token === undefined ? readNpmAuthToken({ registry: base }) : token;
  if (!authToken) {
    return { ok: false, error: "No auth token found (set HW_NPM_TOKEN or ~/.npmrc / ~/.hnpmrc)" };
  }

  const manifest = {
    ...pkg,
    version: targetVersion,
  };
  const payload = {
    name: pkg.name,
    "dist-tags": { [distTag]: targetVersion },
    versions: { [targetVersion]: manifest },
  };

  const res = await fetchJson(url, {
    method: "PUT",
    headers: buildAuthHeaders(authToken, { "Content-Type": "application/json" }),
    body: JSON.stringify(payload),
    fetchImpl,
  });

  if (!res.ok) {
    return {
      ok: false,
      registry: base,
      name: pkg.name,
      version: targetVersion,
      tag: distTag,
      status: res.status,
      error: res.error,
    };
  }

  return {
    ok: true,
    registry: base,
    name: pkg.name,
    baseVersion: pkg.version,
    version: targetVersion,
    tag: distTag,
    url,
    response: res.data,
  };
}

const DEP_SECTIONS = ["dependencies", "devDependencies", "peerDependencies", "optionalDependencies"];

export async function syncConsumers({
  registry = DEFAULT_NPM_REGISTRY,
  token = undefined,
  roots = DEFAULT_CONSUMER_ROOTS,
  channel = "latest",
  dryRun = true,
  apply = false,
  fetchImpl = globalThis.fetch,
} = {}) {
  const catalogRes = await fetchRegistryCatalog({ registry, token, fetchImpl });
  if (!catalogRes.ok) {
    return { ok: false, registry: catalogRes.registry, error: catalogRes.error, projects: [] };
  }

  const catalogByName = new Map();
  for (const p of catalogRes.packages) {
    if (p?.name) catalogByName.set(p.name, p);
  }

  const shouldWrite = Boolean(apply) && !dryRun;
  const projects = [];
  let totalUpdates = 0;

  for (const rootDir of roots) {
    const pkgPath = path.join(rootDir, "package.json");
    if (!fs.existsSync(pkgPath)) {
      projects.push({ root: rootDir, exists: false, updates: [] });
      continue;
    }

    let pkg;
    try {
      pkg = JSON.parse(fs.readFileSync(pkgPath, "utf8"));
    } catch (err) {
      projects.push({ root: rootDir, exists: true, error: err?.message || String(err), updates: [] });
      continue;
    }

    const updates = [];
    let modified = false;

    for (const section of DEP_SECTIONS) {
      const deps = pkg[section];
      if (!deps || typeof deps !== "object") continue;
      for (const [depName, currentSpec] of Object.entries(deps)) {
        const entry = catalogByName.get(depName);
        if (!entry) continue;
        const targetVer =
          channel === "nightly"
            ? entry.nightly || entry["dist-tags"]?.nightly || entry.latest || entry["dist-tags"]?.latest
            : entry.latest || entry["dist-tags"]?.latest || entry.nightly || entry["dist-tags"]?.nightly;
        if (!targetVer) continue;
        const cleanCurrent = String(currentSpec || "").replace(/^[\^~]/, "");
        if (cleanCurrent !== targetVer) {
          updates.push({
            section,
            package: depName,
            from: currentSpec,
            to: targetVer,
            applied: shouldWrite,
          });
          totalUpdates += 1;
          if (shouldWrite) {
            deps[depName] = targetVer;
            modified = true;
          }
        }
      }
    }

    if (shouldWrite && modified) {
      fs.writeFileSync(pkgPath, `${JSON.stringify(pkg, null, 2)}\n`, "utf8");
    }

    projects.push({
      root: rootDir,
      name: pkg.name || path.basename(rootDir),
      exists: true,
      updates,
    });
  }

  return {
    ok: true,
    registry: catalogRes.registry,
    channel,
    dryRun: !shouldWrite,
    totalUpdates,
    projects,
  };
}

export async function pruneRegistry({
  registry = DEFAULT_NPM_REGISTRY,
  token = undefined,
  packageName = null,
  keep = 5,
  dryRun = true,
  fetchImpl = globalThis.fetch,
} = {}) {
  const base = normalizeRegistryUrl(registry);
  const authToken = token === undefined ? readNpmAuthToken({ registry: base }) : token;
  const body = {
    keep: Math.max(1, Number(keep) || 5),
    dryRun: Boolean(dryRun),
  };
  if (packageName) body.package = packageName;

  const res = await fetchJson(`${base}/-/v1/prune`, {
    method: "POST",
    headers: buildAuthHeaders(authToken, { "Content-Type": "application/json" }),
    body: JSON.stringify(body),
    fetchImpl,
  });

  if (!res.ok) {
    return { ok: false, registry: base, status: res.status, error: res.error };
  }
  return { ok: true, registry: base, dryRun: Boolean(dryRun), result: res.data };
}
