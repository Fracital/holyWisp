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
export const NPMJS_REGISTRY = "https://registry.npmjs.org";

export function resolveRegistryAlias(registry) {
  const raw = String(registry || "").trim();
  if (!raw) return DEFAULT_NPM_REGISTRY;
  const low = raw.toLowerCase();
  if (low === "pm" || low === "pm.eli.gift") return DEFAULT_NPM_REGISTRY;
  if (low === "npmjs" || low === "npmjs.org" || low === "registry.npmjs.org") return NPMJS_REGISTRY;
  return raw;
}

export function parsePackageRegistrySpec(spec, defaultRegistry = DEFAULT_NPM_REGISTRY) {
  const raw = String(spec || "").trim();
  if (!raw) return { name: "", version: null, registry: normalizeRegistryUrl(defaultRegistry), explicitRegistry: false };
  const suffixes = [
    ["@npmjs.org", NPMJS_REGISTRY],
    ["@registry.npmjs.org", NPMJS_REGISTRY],
    ["@npmjs", NPMJS_REGISTRY],
    ["@pm.eli.gift", DEFAULT_NPM_REGISTRY],
  ];
  let rest = raw;
  let registry = normalizeRegistryUrl(defaultRegistry);
  let explicitRegistry = false;
  const low = raw.toLowerCase();
  for (const [suf, reg] of suffixes) {
    if (low.endsWith(suf) && raw.length > suf.length) {
      rest = raw.slice(0, raw.length - suf.length);
      registry = reg;
      explicitRegistry = true;
      break;
    }
  }
  let name = rest;
  let version = null;
  if (rest.startsWith("@")) {
    const slash = rest.indexOf("/");
    const atAfterSlash = slash !== -1 ? rest.indexOf("@", slash + 1) : -1;
    if (atAfterSlash !== -1) {
      version = rest.slice(atAfterSlash + 1).trim() || null;
      name = rest.slice(0, atAfterSlash);
    }
  } else {
    const atIdx = rest.indexOf("@");
    if (atIdx > 0) {
      version = rest.slice(atIdx + 1).trim() || null;
      name = rest.slice(0, atIdx);
    }
  }
  return { name, version, registry, explicitRegistry };
}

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
  const raw = resolveRegistryAlias(registry || process.env.HW_NPM_REGISTRY || DEFAULT_NPM_REGISTRY).trim();
  return raw.replace(/\/+$/, "");
}

function registryHostKey(registry) {
  try {
    const u = new URL(normalizeRegistryUrl(registry));
    const p = u.pathname.replace(/\/+$/, "");
    return `//${u.host.toLowerCase()}${p}/`;
  } catch {
    return null;
  }
}

function expandEnvVars(value, env = process.env) {
  return String(value || "").replace(/\$\{([A-Za-z_][A-Za-z0-9_]*)\}/g, (_, k) =>
    env && env[k] !== undefined ? String(env[k]) : "",
  );
}

function unquoteRcValue(val, env = process.env) {
  const trimmed = String(val || "").trim().replace(/^["']|["']$/g, "");
  return expandEnvVars(trimmed, env);
}

export function parseNpmrc(content, env = process.env) {
  const result = {
    defaultRegistry: null,
    scopedRegistries: {},
    hostAuth: {},
    bare: { authToken: null, auth: null, username: null, passwordB64: null, alwaysAuth: null },
  };
  const lines = String(content || "").split(/\r?\n/);
  for (const rawLine of lines) {
    const line = rawLine.trim();
    if (!line || line.startsWith("#") || line.startsWith(";")) continue;
    const eqIdx = line.indexOf("=");
    if (eqIdx === -1) continue;
    const key = line.slice(0, eqIdx).trim();
    const val = unquoteRcValue(line.slice(eqIdx + 1), env);

    if (key.startsWith("//")) {
      const colonIdx = key.indexOf(":");
      if (colonIdx === -1) continue;
      let hostKey = key.slice(0, colonIdx).toLowerCase();
      if (!hostKey.endsWith("/")) hostKey += "/";
      const field = key.slice(colonIdx + 1).trim();
      if (!result.hostAuth[hostKey]) result.hostAuth[hostKey] = {};
      const entry = result.hostAuth[hostKey];
      if (field === "_authToken" && val) entry.authToken = val;
      else if (field === "_auth" && val) entry.auth = val;
      else if (field === "username" && val) entry.username = val;
      else if (field === "_password" && val) entry.passwordB64 = val;
      else if (field === "always-auth") entry.alwaysAuth = val.toLowerCase() === "true";
      continue;
    }

    if (key.startsWith("@") && key.endsWith(":registry") && val) {
      const scope = key.slice(0, -":registry".length).toLowerCase();
      result.scopedRegistries[scope] = normalizeRegistryUrl(val);
      continue;
    }

    if (key === "registry" && val) {
      result.defaultRegistry = normalizeRegistryUrl(val);
    } else if (key === "_authToken" && val && !result.bare.authToken) {
      result.bare.authToken = val;
    } else if (key === "token" && val && !result.bare.authToken) {
      result.bare.authToken = val;
    } else if (key === "_auth" && val && !result.bare.auth) {
      result.bare.auth = val;
    } else if (key === "username" && val && !result.bare.username) {
      result.bare.username = val;
    } else if (key === "_password" && val && !result.bare.passwordB64) {
      result.bare.passwordB64 = val;
    } else if (key === "always-auth") {
      result.bare.alwaysAuth = val.toLowerCase() === "true";
    }
  }
  return result;
}

function authFromHostEntry(entry, source) {
  if (!entry) return null;
  if (entry.authToken) {
    return {
      authType: "bearer",
      token: entry.authToken,
      headerValue: `Bearer ${entry.authToken}`,
      alwaysAuth: Boolean(entry.alwaysAuth),
      source,
    };
  }
  if (entry.auth) {
    return {
      authType: "basic",
      token: entry.auth,
      headerValue: `Basic ${entry.auth}`,
      alwaysAuth: Boolean(entry.alwaysAuth),
      source,
    };
  }
  if (entry.username && entry.passwordB64) {
    const rawPass = Buffer.from(entry.passwordB64, "base64").toString("utf8");
    const encoded = Buffer.from(`${entry.username}:${rawPass}`, "utf8").toString("base64");
    return {
      authType: "basic",
      token: encoded,
      headerValue: `Basic ${encoded}`,
      alwaysAuth: Boolean(entry.alwaysAuth),
      source,
    };
  }
  return null;
}

export function getUserNpmrcPath(env = process.env, homeDir = os.homedir()) {
  const override = env?.NPM_CONFIG_USERCONFIG || env?.npm_config_userconfig;
  if (override && String(override).trim()) return String(override).trim();
  return path.join(homeDir, ".npmrc");
}

export function resolveNpmAuth({
  env = process.env,
  homeDir = os.homedir(),
  cwd = null,
  registry = undefined,
  packageName = null,
} = {}) {
  const explicitRegistry = registry !== undefined && registry !== null && String(registry).trim() !== "";
  let targetRegistry = normalizeRegistryUrl(explicitRegistry ? registry : DEFAULT_NPM_REGISTRY);
  const rcFiles = [];
  if (cwd) {
    rcFiles.push({ path: path.join(cwd, ".npmrc"), label: ".npmrc" });
  }
  const userRcPath = getUserNpmrcPath(env, homeDir);
  const userRcLabel =
    env?.NPM_CONFIG_USERCONFIG || env?.npm_config_userconfig ? "NPM_CONFIG_USERCONFIG" : "~/.npmrc";
  rcFiles.push({ path: userRcPath, label: userRcLabel });
  rcFiles.push({ path: path.join(homeDir, ".hnpmrc"), label: "~/.hnpmrc" });

  const parsedFiles = [];
  for (const rc of rcFiles) {
    try {
      if (!fs.existsSync(rc.path)) continue;
      parsedFiles.push({ label: rc.label, parsed: parseNpmrc(fs.readFileSync(rc.path, "utf8"), env) });
    } catch {}
  }

  // Per-scope registry override from .npmrc when caller did not force a specific registry.
  if (!explicitRegistry && packageName && String(packageName).startsWith("@")) {
    const slash = String(packageName).indexOf("/");
    if (slash > 1) {
      const scope = String(packageName).slice(0, slash).toLowerCase();
      for (const pf of parsedFiles) {
        if (pf.parsed.scopedRegistries[scope]) {
          targetRegistry = pf.parsed.scopedRegistries[scope];
          break;
        }
      }
    }
  }

  const hostKey = registryHostKey(targetRegistry);
  const isNpmjs = hostKey === "//registry.npmjs.org/";
  const isPm = hostKey === "//pm.eli.gift/";

  // Registry-specific env tokens take priority without leaking across registries.
  if (isPm && env?.HW_NPM_TOKEN && String(env.HW_NPM_TOKEN).trim()) {
    const tok = String(env.HW_NPM_TOKEN).trim();
    return { registry: targetRegistry, authType: "bearer", token: tok, headerValue: `Bearer ${tok}`, alwaysAuth: false, source: "env:HW_NPM_TOKEN" };
  }
  if (isNpmjs) {
    const envTok = (env?.NPM_TOKEN || env?.NODE_AUTH_TOKEN || "").trim();
    if (envTok) {
      const src = env?.NPM_TOKEN ? "env:NPM_TOKEN" : "env:NODE_AUTH_TOKEN";
      return { registry: targetRegistry, authType: "bearer", token: envTok, headerValue: `Bearer ${envTok}`, alwaysAuth: false, source: src };
    }
    if (env?.ACTIONS_ID_TOKEN_REQUEST_URL && env?.ACTIONS_ID_TOKEN_REQUEST_TOKEN) {
      return { registry: targetRegistry, authType: "oidc", token: null, headerValue: null, alwaysAuth: false, source: "oidc:github-actions" };
    }
  } else if (!isPm && env?.HW_NPM_TOKEN && String(env.HW_NPM_TOKEN).trim()) {
    const tok = String(env.HW_NPM_TOKEN).trim();
    return { registry: targetRegistry, authType: "bearer", token: tok, headerValue: `Bearer ${tok}`, alwaysAuth: false, source: "env:HW_NPM_TOKEN" };
  }

  // 1. Exact scoped host match in ~/.npmrc then ~/.hnpmrc.
  if (hostKey) {
    for (const pf of parsedFiles) {
      const hit = authFromHostEntry(pf.parsed.hostAuth[hostKey], `${pf.label}:${hostKey}`);
      if (hit) return { registry: targetRegistry, ...hit };
    }
  }

  // 2. Bare fallback only for non-npmjs or when ~/.npmrc has bare auth (never leak another host's scoped token).
  for (const pf of parsedFiles) {
    if (isNpmjs && pf.label === "~/.hnpmrc") continue;
    const hit = authFromHostEntry(pf.parsed.bare, `${pf.label}:bare`);
    if (hit) return { registry: targetRegistry, ...hit };
  }

  return { registry: targetRegistry, authType: "none", token: null, headerValue: null, alwaysAuth: false, source: null };
}

export function readNpmAuthToken({
  env = process.env,
  homeDir = os.homedir(),
  registry = DEFAULT_NPM_REGISTRY,
} = {}) {
  const auth = resolveNpmAuth({ env, homeDir, registry });
  return auth.token || null;
}

export function writeNpmrcAuth({
  registry = NPMJS_REGISTRY,
  token,
  env = process.env,
  homeDir = os.homedir(),
} = {}) {
  if (!token || !String(token).trim()) throw new Error("token is required");
  const hostKey = registryHostKey(registry);
  if (!hostKey) throw new Error(`invalid registry URL: ${registry}`);
  const rcPath = getUserNpmrcPath(env, homeDir);
  const cleanTok = String(token).trim().replace(/[\r\n]/g, "");
  const keyPrefix = `${hostKey}:_authToken=`;
  let lines = [];
  if (fs.existsSync(rcPath)) {
    lines = fs.readFileSync(rcPath, "utf8").split(/\r?\n/);
    if (lines.length && lines[lines.length - 1] === "") lines.pop();
  }
  let replaced = false;
  const out = lines.map((line) => {
    if (line.trim().toLowerCase().startsWith(keyPrefix.toLowerCase())) {
      replaced = true;
      return `${keyPrefix}${cleanTok}`;
    }
    return line;
  });
  if (!replaced) out.push(`${keyPrefix}${cleanTok}`);
  const tmpPath = `${rcPath}.tmp.${process.pid}`;
  fs.writeFileSync(tmpPath, `${out.join("\n")}\n`, { mode: 0o600 });
  fs.chmodSync(tmpPath, 0o600);
  fs.renameSync(tmpPath, rcPath);
  return { ok: true, path: rcPath, hostKey };
}

export function removeNpmrcAuth({
  registry = NPMJS_REGISTRY,
  env = process.env,
  homeDir = os.homedir(),
} = {}) {
  const hostKey = registryHostKey(registry);
  if (!hostKey) throw new Error(`invalid registry URL: ${registry}`);
  const rcPath = getUserNpmrcPath(env, homeDir);
  if (!fs.existsSync(rcPath)) return { ok: true, path: rcPath, removed: 0 };
  const lines = fs.readFileSync(rcPath, "utf8").split(/\r?\n/);
  let removed = 0;
  const kept = lines.filter((line) => {
    const low = line.trim().toLowerCase();
    if (
      low.startsWith(`${hostKey}:_authtoken=`) ||
      low.startsWith(`${hostKey}:_auth=`) ||
      low.startsWith(`${hostKey}:username=`) ||
      low.startsWith(`${hostKey}:_password=`)
    ) {
      removed += 1;
      return false;
    }
    return true;
  });
  const tmpPath = `${rcPath}.tmp.${process.pid}`;
  fs.writeFileSync(tmpPath, `${kept.filter((l, i) => !(i === kept.length - 1 && l === "")).join("\n")}\n`, { mode: 0o600 });
  fs.chmodSync(tmpPath, 0o600);
  fs.renameSync(tmpPath, rcPath);
  return { ok: true, path: rcPath, removed };
}

function buildAuthHeaders(authOrToken, extra = {}, otp = null) {
  const headers = { Accept: "application/json", ...extra };
  if (typeof authOrToken === "string" && authOrToken) {
    headers.Authorization = authOrToken.includes(" ") ? authOrToken : `Bearer ${authOrToken}`;
  } else if (authOrToken && authOrToken.headerValue) {
    headers.Authorization = authOrToken.headerValue;
  }
  if (otp && String(otp).trim()) {
    headers["npm-otp"] = String(otp).trim();
  }
  return headers;
}

export async function npmWhoami({
  registry = NPMJS_REGISTRY,
  token = undefined,
  env = process.env,
  homeDir = os.homedir(),
  fetchImpl = globalThis.fetch,
} = {}) {
  const base = normalizeRegistryUrl(registry);
  const auth = token !== undefined
    ? { registry: base, authType: token ? "bearer" : "none", token, headerValue: token ? `Bearer ${token}` : null, source: "arg" }
    : resolveNpmAuth({ env, homeDir, registry: base });
  if (!auth.headerValue) {
    return { ok: false, registry: base, authType: auth.authType, authSource: auth.source, status: 401, error: `No credentials found for ${base}` };
  }
  const res = await fetchJson(`${base}/-/whoami`, {
    headers: buildAuthHeaders(auth),
    fetchImpl,
  });
  if (!res.ok) {
    return { ok: false, registry: base, authType: auth.authType, authSource: auth.source, status: res.status, error: res.error };
  }
  return {
    ok: true,
    registry: base,
    username: res.data?.username || null,
    authType: auth.authType,
    authSource: auth.source,
    status: res.status,
  };
}

export async function npmLogin({
  registry = NPMJS_REGISTRY,
  token = null,
  username = null,
  password = null,
  otp = null,
  persist = true,
  homeDir = os.homedir(),
  fetchImpl = globalThis.fetch,
} = {}) {
  const base = normalizeRegistryUrl(registry);

  if (token) {
    const check = await npmWhoami({ registry: base, token, fetchImpl });
    if (!check.ok) {
      return { ok: false, mode: "token", registry: base, status: check.status, error: check.error };
    }
    if (persist) writeNpmrcAuth({ registry: base, token, homeDir });
    return { ok: true, mode: "token", registry: base, username: check.username, persisted: Boolean(persist) };
  }

  if (username && password) {
    const url = `${base}/-/user/org.couchdb.user:${encodeURIComponent(username)}`;
    const res = await fetchJson(url, {
      method: "PUT",
      headers: buildAuthHeaders(null, { "Content-Type": "application/json" }, otp),
      body: JSON.stringify({
        _id: `org.couchdb.user:${username}`,
        name: username,
        password,
        type: "user",
        roles: [],
        date: new Date().toISOString(),
      }),
      fetchImpl,
    });
    if (!res.ok || !res.data?.token) {
      return {
        ok: false,
        mode: "couchdb",
        registry: base,
        status: res.status,
        error: res.error || "registry login did not return a token",
        otpRequired: Boolean(res.otpRequired),
        wwwAuthenticate: res.wwwAuthenticate,
      };
    }
    if (persist) writeNpmrcAuth({ registry: base, token: res.data.token, homeDir });
    return { ok: true, mode: "couchdb", registry: base, username, persisted: Boolean(persist) };
  }

  // Official npm v9/v10 web-login session initiation (supports 2FA / passkeys in browser).
  const webRes = await fetchJson(`${base}/-/v1/login`, {
    method: "POST",
    headers: { Accept: "application/json", "Content-Type": "application/json" },
    body: JSON.stringify({ hostname: os.hostname() }),
    fetchImpl,
  });
  if (!webRes.ok || !webRes.data?.loginUrl) {
    return {
      ok: false,
      mode: "web",
      registry: base,
      status: webRes.status,
      error:
        webRes.error ||
        "registry does not support /-/v1/login web auth (and www.npmjs.com/login is gated by Cloudflare challenge); supply --token instead",
    };
  }
  return {
    ok: true,
    mode: "web",
    registry: base,
    loginUrl: webRes.data.loginUrl,
    doneUrl: webRes.data.doneUrl || null,
  };
}

export async function npmLogout({
  registry = NPMJS_REGISTRY,
  env = process.env,
  homeDir = os.homedir(),
  fetchImpl = globalThis.fetch,
} = {}) {
  const base = normalizeRegistryUrl(registry);
  const auth = resolveNpmAuth({ env, homeDir, registry: base });
  let remoteRevoked = false;
  if (auth.authType === "bearer" && auth.token && typeof fetchImpl === "function") {
    const res = await fetchJson(`${base}/-/user/token/${encodeURIComponent(auth.token)}`, {
      method: "DELETE",
      headers: buildAuthHeaders(auth),
      fetchImpl,
    });
    remoteRevoked = res.ok;
  }
  const rm = removeNpmrcAuth({ registry: base, env, homeDir });
  return { ok: true, registry: base, remoteRevoked, removed: rm.removed, path: rm.path };
}

async function fetchJson(url, { method = "GET", headers = {}, body = undefined, fetchImpl = globalThis.fetch } = {}) {
  if (typeof fetchImpl !== "function") {
    throw new Error("fetch implementation is unavailable");
  }
  const init = { method, headers };
  if (body !== undefined) init.body = body;
  const resp = await fetchImpl(url, init);
  const text = await resp.text();
  const wwwAuth = resp.headers?.get?.("www-authenticate") || "";
  const npmNotice = resp.headers?.get?.("npm-notice") || "";
  let data = null;
  try {
    data = text ? JSON.parse(text) : null;
  } catch {
    data = { raw: text };
  }
  if (!resp.ok) {
    const msg = data?.error || data?.message || `HTTP ${resp.status}`;
    const otpRequired = resp.status === 401 && (/otp/i.test(wwwAuth) || /otp|one-time password/i.test(String(msg)));
    return {
      ok: false,
      status: resp.status,
      error: String(msg),
      data,
      wwwAuthenticate: wwwAuth || undefined,
      npmNotice: npmNotice || undefined,
      otpRequired,
    };
  }
  return { ok: true, status: resp.status, data, npmNotice: npmNotice || undefined };
}

export async function fetchRegistryCatalog({
  registry = DEFAULT_NPM_REGISTRY,
  token = undefined,
  env = process.env,
  homeDir = os.homedir(),
  fetchImpl = globalThis.fetch,
} = {}) {
  const base = normalizeRegistryUrl(registry);
  const auth = token !== undefined
    ? { headerValue: token ? `Bearer ${token}` : null }
    : resolveNpmAuth({ env, homeDir, registry: base });
  const res = await fetchJson(`${base}/-/v1/catalog`, {
    headers: buildAuthHeaders(auth),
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

export async function fetchPackageInfo(
  pkgName,
  {
    registry = undefined,
    version = undefined,
    token = undefined,
    env = process.env,
    homeDir = os.homedir(),
    fetchImpl = globalThis.fetch,
  } = {},
) {
  const spec = parsePackageRegistrySpec(pkgName, registry || DEFAULT_NPM_REGISTRY);
  const requestedVersion =
    version !== undefined && version !== null && String(version).trim()
      ? String(version).trim()
      : spec.version;
  const base = normalizeRegistryUrl(spec.explicitRegistry ? spec.registry : registry || spec.registry);
  const auth = token !== undefined
    ? { headerValue: token ? `Bearer ${token}` : null }
    : resolveNpmAuth({ env, homeDir, registry: base, packageName: spec.name });
  const encoded = encodePackageName(spec.name);
  const res = await fetchJson(`${base}/${encoded}`, {
    headers: buildAuthHeaders(auth),
    fetchImpl,
  });
  if (!res.ok) {
    return {
      ok: false,
      registry: base,
      name: spec.name,
      ...(requestedVersion ? { version: requestedVersion } : {}),
      status: res.status,
      error: res.error,
    };
  }
  if (requestedVersion) {
    const distTags =
      res.data?.["dist-tags"] && typeof res.data["dist-tags"] === "object" ? res.data["dist-tags"] : {};
    const versions =
      res.data?.versions && typeof res.data.versions === "object" ? res.data.versions : {};
    const resolvedVersion = Object.prototype.hasOwnProperty.call(versions, requestedVersion)
      ? requestedVersion
      : typeof distTags[requestedVersion] === "string" &&
          Object.prototype.hasOwnProperty.call(versions, distTags[requestedVersion])
        ? distTags[requestedVersion]
        : null;
    if (!resolvedVersion) {
      return {
        ok: false,
        registry: base,
        name: spec.name,
        version: requestedVersion,
        status: 404,
        error: `Version ${requestedVersion} not found for package ${spec.name}`,
      };
    }
    return {
      ok: true,
      registry: base,
      name: spec.name,
      version: resolvedVersion,
      versionInfo: versions[resolvedVersion],
      package: res.data,
    };
  }
  return { ok: true, registry: base, name: spec.name, package: res.data };
}

export async function searchRegistry(
  query,
  { registry = DEFAULT_NPM_REGISTRY, token = undefined, env = process.env, homeDir = os.homedir(), size = 20, fetchImpl = globalThis.fetch } = {},
) {
  const base = normalizeRegistryUrl(registry);
  const auth = token !== undefined
    ? { headerValue: token ? `Bearer ${token}` : null }
    : resolveNpmAuth({ env, homeDir, registry: base });
  const params = new URLSearchParams({
    text: String(query || ""),
    size: String(Math.max(1, Math.min(100, Number(size) || 20))),
  });
  const res = await fetchJson(`${base}/-/v1/search?${params.toString()}`, {
    headers: buildAuthHeaders(auth),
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

function resolveTargetRegistries({ registry, registries, alsoNpmjs }) {
  if (Array.isArray(registries) && registries.length > 0) {
    return [...new Set(registries.map((r) => normalizeRegistryUrl(r)))];
  }
  const raw = String(registry || "").trim().toLowerCase();
  if (raw === "both") {
    return [DEFAULT_NPM_REGISTRY, NPMJS_REGISTRY];
  }
  const primary = normalizeRegistryUrl(registry || DEFAULT_NPM_REGISTRY);
  if (alsoNpmjs && primary !== NPMJS_REGISTRY) {
    return [primary, NPMJS_REGISTRY];
  }
  return [primary];
}

function findNativeHolywispBinForPublish() {
  const candidates = [
    process.env.HOLYWISP_BIN,
    path.resolve(path.dirname(new URL(import.meta.url).pathname), "../../build/release/holywisp"),
    path.join(os.homedir(), ".local/bin/holywisp"),
    "/usr/local/bin/holywisp",
  ].filter(Boolean);
  for (const bin of candidates) {
    try {
      fs.accessSync(bin, fs.constants.X_OK);
      return bin;
    } catch {}
  }
  return null;
}

export async function publishPackage({
  dir = process.cwd(),
  registry = DEFAULT_NPM_REGISTRY,
  registries = undefined,
  alsoNpmjs = false,
  token = undefined,
  otp = null,
  access = null,
  tag = "nightly",
  nightly = true,
  dryRun = false,
  date = new Date(),
  env = process.env,
  homeDir = os.homedir(),
  fetchImpl = globalThis.fetch,
  execFn = execFileSync,
  nativeBin = undefined,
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

  const targets = resolveTargetRegistries({ registry, registries, alsoNpmjs });
  const sha = getGitShortSha(pkgDir, execFn);
  const targetVersion = nightly ? formatNightlyVersion(pkg.version, { date, sha }) : pkg.version;
  const distTag = tag || (nightly ? "nightly" : "latest");
  const pkgAccess = access || (pkg.private ? "restricted" : "public");
  const encodedName = encodePackageName(pkg.name);

  // Delegate tarball packing and publish to the native C11 binary when running
  // against the real network (not mocked fetchImpl) so there is one tarball
  // implementation and one credential path, including explicit-token publishes.
  const bin =
    nativeBin !== undefined
      ? nativeBin
      : fetchImpl === globalThis.fetch
        ? findNativeHolywispBinForPublish()
        : null;
  if (bin) {
    if (token !== undefined && targets.length > 1) {
      return {
        ok: false,
        engine: "c11",
        registry: targets[0],
        registries: targets,
        name: pkg.name,
        baseVersion: pkg.version,
        version: targetVersion,
        tag: distTag,
        access: pkgAccess,
        error:
          "explicit token cannot be shared across multiple registries; configure scoped ~/.npmrc or per-registry env vars (HW_NPM_TOKEN / NPM_TOKEN)",
        results: [],
      };
    }
    const childEnv = { ...env, HOME: homeDir };
    if (token !== undefined) {
      if (targets[0] === NPMJS_REGISTRY) {
        childEnv.NPM_TOKEN = String(token || "");
        delete childEnv.HW_NPM_TOKEN;
      } else {
        childEnv.HW_NPM_TOKEN = String(token || "");
        delete childEnv.NPM_TOKEN;
      }
    }
    const argv = ["publish", pkgDir, "--json", "--tag", distTag, "--access", pkgAccess];
    for (const t of targets) {
      argv.push("--registry", t);
    }
    if (otp) argv.push("--otp", String(otp));
    if (dryRun) argv.push("--dry-run");
    let rawOut = "";
    try {
      rawOut = String(
        execFn(bin, argv, {
          cwd: pkgDir,
          env: childEnv,
          encoding: "utf8",
          stdio: ["ignore", "pipe", "pipe"],
        }) || "",
      );
    } catch (err) {
      rawOut = String(err?.stdout || "");
      if (!rawOut.trim()) {
        return {
          ok: false,
          engine: "c11",
          registry: targets[0],
          registries: targets,
          name: pkg.name,
          baseVersion: pkg.version,
          version: pkg.version,
          tag: distTag,
          access: pkgAccess,
          error: String(err?.stderr || err?.message || "native publish failed").trim(),
          results: [],
        };
      }
    }
    const lastLine = rawOut.trim().split(/\r?\n/).filter(Boolean).pop() || "";
    try {
      const parsed = JSON.parse(lastLine);
      const first = parsed.results?.[0] || {};
      return {
        ...parsed,
        engine: "c11",
        registry: targets[0],
        registries: targets,
        baseVersion: pkg.version,
        url: first.url || `${targets[0]}/${encodedName}`,
        status: first.status,
      };
    } catch {
      return {
        ok: false,
        engine: "c11",
        registry: targets[0],
        registries: targets,
        name: pkg.name,
        baseVersion: pkg.version,
        version: pkg.version,
        tag: distTag,
        access: pkgAccess,
        error: `invalid JSON from native publish: ${lastLine.slice(0, 200)}`,
        results: [],
      };
    }
  }

  if (dryRun) {
    const results = targets.map((base) => {
      const auth = token !== undefined
        ? { authType: token ? "bearer" : "none", source: "arg" }
        : resolveNpmAuth({ env, homeDir, registry: base, packageName: pkg.name });
      return {
        ok: true,
        dryRun: true,
        registry: base,
        url: `${base}/${encodedName}`,
        authType: auth.authType,
        authSource: auth.source,
      };
    });
    return {
      ok: true,
      dryRun: true,
      registry: targets[0],
      registries: targets,
      name: pkg.name,
      baseVersion: pkg.version,
      version: targetVersion,
      tag: distTag,
      access: pkgAccess,
      url: results[0].url,
      results,
    };
  }

  const manifest = {
    ...pkg,
    _id: `${pkg.name}@${targetVersion}`,
    version: targetVersion,
  };
  const payload = {
    _id: pkg.name,
    name: pkg.name,
    access: pkgAccess,
    "dist-tags": { [distTag]: targetVersion },
    versions: { [targetVersion]: manifest },
  };
  const bodyJson = JSON.stringify(payload);
  const results = [];

  for (const base of targets) {
    const url = `${base}/${encodedName}`;
    const auth = token !== undefined
      ? { authType: token ? "bearer" : "none", headerValue: token ? `Bearer ${token}` : null, source: "arg" }
      : resolveNpmAuth({ env, homeDir, registry: base, packageName: pkg.name });

    if (auth.authType === "oidc") {
      results.push({
        ok: false,
        registry: base,
        url,
        authType: "oidc",
        authSource: auth.source,
        status: 0,
        error: "OIDC trusted publishing detected (ACTIONS_ID_TOKEN_REQUEST_URL); run via GitHub Actions npm publish --provenance or supply a token in ~/.npmrc",
      });
      continue;
    }
    if (!auth.headerValue) {
      results.push({
        ok: false,
        registry: base,
        url,
        authType: "none",
        authSource: null,
        status: 401,
        error: `No auth token found for ${base} (set ${base === NPMJS_REGISTRY ? "NPM_TOKEN" : "HW_NPM_TOKEN"} or ~/.npmrc)`,
      });
      continue;
    }

    const res = await fetchJson(url, {
      method: "PUT",
      headers: buildAuthHeaders(auth, { "Content-Type": "application/json" }, otp || env?.NPM_CONFIG_OTP || null),
      body: bodyJson,
      fetchImpl,
    });

    if (!res.ok) {
      results.push({
        ok: false,
        registry: base,
        url,
        authType: auth.authType,
        authSource: auth.source,
        status: res.status,
        error: res.error,
        otpRequired: Boolean(res.otpRequired),
        wwwAuthenticate: res.wwwAuthenticate,
      });
    } else {
      results.push({
        ok: true,
        registry: base,
        url,
        authType: auth.authType,
        authSource: auth.source,
        status: res.status,
        response: res.data,
      });
    }
  }

  const allOk = results.every((r) => r.ok);
  const first = results[0];
  return {
    ok: allOk,
    registry: targets[0],
    registries: targets,
    name: pkg.name,
    baseVersion: pkg.version,
    version: targetVersion,
    tag: distTag,
    access: pkgAccess,
    url: first.url,
    status: first.status,
    error: allOk ? undefined : results.filter((r) => !r.ok).map((r) => `${r.registry}: ${r.error}`).join("; "),
    response: first.response,
    results,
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
