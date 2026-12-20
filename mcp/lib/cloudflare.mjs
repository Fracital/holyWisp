/**
 * Native Cloudflare REST & OAuth2 API client (zero external dependencies).
 * Replaces wrangler for Worker deployments, R2 bucket provisioning, DNS upserts,
 * .cfargotunnel.com -> direct edge A-record cutovers, and credential syncing.
 */
import { execFileSync } from "node:child_process";
import fs from "node:fs";
import { stripTypeScriptTypes } from "node:module";
import os from "node:os";
import path from "node:path";
import { runCommand } from "./exec.mjs";
import { EDGE_HOST } from "./registry.mjs";

export const DEFAULT_EDGE_IP = "91.199.82.174";
export const DEFAULT_CF_API_BASE = "https://api.cloudflare.com/client/v4";
export const DEFAULT_CF_OAUTH_TOKEN_URL = "https://dash.cloudflare.com/oauth2/token";
export const DEFAULT_CF_CLIENT_ID = "54d11594-84e4-41aa-b438-e81b8fa78ee7";
export const DEFAULT_CF_EDGE_CONFIG = "/etc/holywisp/cloudflare.toml";
export const DEFAULT_WRANGLER_CONFIG = path.join(os.homedir(), ".config", ".wrangler", "config", "default.toml");
const OAUTH_REFRESH_MARGIN_MS = 5 * 60 * 1000;
const SSH_OPTS = ["-o", "BatchMode=yes", "-o", "ConnectTimeout=5"];

function unquoteTomlString(raw) {
  const s = raw.trim();
  if ((s.startsWith('"') && s.endsWith('"')) || (s.startsWith("'") && s.endsWith("'"))) {
    const inner = s.slice(1, -1);
    if (s.startsWith('"')) {
      return inner.replace(/\\"/g, '"').replace(/\\\\/g, "\\");
    }
    return inner;
  }
  return s;
}

function stripTomlComment(line) {
  let inSingle = false;
  let inDouble = false;
  for (let i = 0; i < line.length; i++) {
    const ch = line[i];
    if (ch === "\\" && inDouble) {
      i++;
      continue;
    }
    if (ch === "'" && !inDouble) inSingle = !inSingle;
    else if (ch === '"' && !inSingle) inDouble = !inDouble;
    else if (ch === "#" && !inSingle && !inDouble) return line.slice(0, i);
  }
  return line;
}

function parseTomlValue(raw) {
  const s = raw.trim();
  if (s === "true") return true;
  if (s === "false") return false;
  if (/^-?\d+$/.test(s)) return Number.parseInt(s, 10);
  if ((s.startsWith('"') && s.endsWith('"')) || (s.startsWith("'") && s.endsWith("'"))) {
    return unquoteTomlString(s);
  }
  return s;
}

export function parseSimpleToml(text) {
  const out = {};
  for (const rawLine of String(text || "").split(/\r?\n/)) {
    const line = stripTomlComment(rawLine).trim();
    if (!line || line.startsWith("[")) continue;
    const eq = line.indexOf("=");
    if (eq === -1) continue;
    const key = line.slice(0, eq).trim();
    const val = line.slice(eq + 1).trim();
    if (!key) continue;
    out[key] = parseTomlValue(val);
  }
  return out;
}

export function serializeSimpleToml(obj) {
  const lines = [];
  for (const [k, v] of Object.entries(obj)) {
    if (v === undefined || v === null || v === "") continue;
    if (typeof v === "boolean" || typeof v === "number") {
      lines.push(`${k} = ${v}`);
    } else {
      const escaped = String(v).replace(/\\/g, "\\\\").replace(/"/g, '\\"');
      lines.push(`${k} = "${escaped}"`);
    }
  }
  return `${lines.join("\n")}\n`;
}

function parseInlineTable(str) {
  const inner = str.trim().replace(/^\{/, "").replace(/\}$/, "").trim();
  const obj = {};
  if (!inner) return obj;

  const parts = [];
  let cur = "";
  let inSingle = false;
  let inDouble = false;
  for (let i = 0; i < inner.length; i++) {
    const ch = inner[i];
    if (ch === "\\" && inDouble) {
      cur += ch + (inner[i + 1] ?? "");
      i++;
      continue;
    }
    if (ch === "'" && !inDouble) inSingle = !inSingle;
    else if (ch === '"' && !inSingle) inDouble = !inDouble;
    if (ch === "," && !inSingle && !inDouble) {
      parts.push(cur);
      cur = "";
    } else {
      cur += ch;
    }
  }
  if (cur.trim()) parts.push(cur);

  for (const part of parts) {
    const eq = part.indexOf("=");
    if (eq === -1) continue;
    const key = part.slice(0, eq).trim();
    const val = part.slice(eq + 1).trim();
    if (key) obj[key] = parseTomlValue(val);
  }
  return obj;
}

export function parseWranglerToml(filePathOrText) {
  let content = filePathOrText;
  let resolvedPath = null;
  if (typeof filePathOrText === "string" && !filePathOrText.includes("\n") && fs.existsSync(filePathOrText)) {
    resolvedPath = path.resolve(filePathOrText);
    content = fs.readFileSync(resolvedPath, "utf8");
  }

  const config = {
    name: null,
    main: null,
    compatibility_date: null,
    account_id: null,
    routes: [],
    r2_buckets: [],
    vars: {},
    sourcePath: resolvedPath,
  };

  const lines = String(content || "").split(/\r?\n/);
  let section = "root";
  let currentR2 = null;
  let currentRoute = null;
  let inRoutesArray = false;
  let routesArrayBuf = "";

  const flushRouteArray = (rawBuf) => {
    const inner = rawBuf.trim().replace(/^\[/, "").replace(/\]$/, "").trim();
    if (!inner) return;
    let i = 0;
    while (i < inner.length) {
      while (i < inner.length && /[\s,]/.test(inner[i])) i++;
      if (i >= inner.length) break;
      if (inner[i] === "{") {
        let depth = 0;
        let inS = false;
        let inD = false;
        const start = i;
        while (i < inner.length) {
          const ch = inner[i];
          if (ch === "\\" && inD) {
            i += 2;
            continue;
          }
          if (ch === "'" && !inD) inS = !inS;
          else if (ch === '"' && !inS) inD = !inD;
          else if (!inS && !inD) {
            if (ch === "{") depth++;
            else if (ch === "}") {
              depth--;
              if (depth === 0) {
                i++;
                break;
              }
            }
          }
          i++;
        }
        config.routes.push(parseInlineTable(inner.slice(start, i)));
      } else if (inner[i] === '"' || inner[i] === "'") {
        const quote = inner[i++];
        const start = i;
        while (i < inner.length && inner[i] !== quote) {
          if (inner[i] === "\\" && quote === '"') i++;
          i++;
        }
        config.routes.push({ pattern: inner.slice(start, i) });
        i++;
      } else {
        i++;
      }
    }
  };

  for (const rawLine of lines) {
    const line = stripTomlComment(rawLine).trim();
    if (!line) continue;

    if (inRoutesArray) {
      routesArrayBuf += ` ${line}`;
      if (line.includes("]")) {
        inRoutesArray = false;
        flushRouteArray(routesArrayBuf);
        routesArrayBuf = "";
      }
      continue;
    }

    if (line === "[[r2_buckets]]") {
      section = "r2_buckets";
      currentR2 = {};
      config.r2_buckets.push(currentR2);
      currentRoute = null;
      continue;
    }
    if (line === "[[routes]]") {
      section = "routes";
      currentRoute = {};
      config.routes.push(currentRoute);
      currentR2 = null;
      continue;
    }
    if (line === "[vars]") {
      section = "vars";
      currentR2 = null;
      currentRoute = null;
      continue;
    }
    if (line.startsWith("[")) {
      section = "other";
      currentR2 = null;
      currentRoute = null;
      continue;
    }

    const eq = line.indexOf("=");
    if (eq === -1) continue;
    const key = line.slice(0, eq).trim();
    const rawVal = line.slice(eq + 1).trim();

    if (section === "root") {
      if (key === "routes" && rawVal.startsWith("[")) {
        if (rawVal.includes("]")) {
          flushRouteArray(rawVal);
        } else {
          inRoutesArray = true;
          routesArrayBuf = rawVal;
        }
      } else if (key === "name" || key === "main" || key === "compatibility_date" || key === "account_id") {
        config[key] = String(parseTomlValue(rawVal));
      }
    } else if (section === "r2_buckets" && currentR2) {
      currentR2[key] = parseTomlValue(rawVal);
    } else if (section === "routes" && currentRoute) {
      currentRoute[key] = parseTomlValue(rawVal);
    } else if (section === "vars") {
      config.vars[key] = String(parseTomlValue(rawVal));
    }
  }

  return config;
}

function writeTomlAtomic(filePath, data, mode = 0o600) {
  const dir = path.dirname(filePath);
  fs.mkdirSync(dir, { recursive: true });
  const tmpPath = `${filePath}.tmp.${process.pid}.${Date.now()}`;
  fs.writeFileSync(tmpPath, serializeSimpleToml(data), { encoding: "utf8", mode });
  fs.chmodSync(tmpPath, mode);
  fs.renameSync(tmpPath, filePath);
}

function isTokenExpiringSoon(expirationTime, nowMs = Date.now()) {
  if (!expirationTime) return false;
  const expMs = Date.parse(String(expirationTime));
  if (!Number.isFinite(expMs)) return false;
  return expMs - nowMs <= OAUTH_REFRESH_MARGIN_MS;
}

export async function refreshOAuthToken(creds, opts = {}) {
  const fetchImpl = opts.fetchImpl || globalThis.fetch;
  const tokenUrl = opts.tokenUrl || DEFAULT_CF_OAUTH_TOKEN_URL;
  const clientId = opts.clientId || DEFAULT_CF_CLIENT_ID;
  const nowMs = opts.nowMs ?? Date.now();
  const sourcePath = opts.sourcePath || creds?.sourcePath || null;

  if (!creds?.refresh_token) {
    throw new Error("Cannot refresh Cloudflare OAuth token: missing refresh_token");
  }

  const body = new URLSearchParams({
    grant_type: "refresh_token",
    refresh_token: creds.refresh_token,
    client_id: clientId,
  });

  const resp = await fetchImpl(tokenUrl, {
    method: "POST",
    headers: { "Content-Type": "application/x-www-form-urlencoded" },
    body: body.toString(),
  });
  const text = await resp.text();
  let json = null;
  try {
    json = JSON.parse(text);
  } catch {}
  if (!resp.ok || !json?.access_token) {
    throw new Error(`Cloudflare OAuth refresh failed (HTTP ${resp.status}): ${json?.error_description || json?.error || text.slice(0, 200)}`);
  }

  const expiresInSec = Number(json.expires_in) || 3600;
  const updated = {
    oauth_token: String(json.access_token),
    refresh_token: String(json.refresh_token || creds.refresh_token),
    expiration_time: new Date(nowMs + expiresInSec * 1000).toISOString(),
    ...(creds.account_id ? { account_id: creds.account_id } : {}),
  };

  if (sourcePath && opts.persist !== false) {
    try {
      const existing = fs.existsSync(sourcePath) ? parseSimpleToml(fs.readFileSync(sourcePath, "utf8")) : {};
      writeTomlAtomic(sourcePath, { ...existing, ...updated }, 0o600);
    } catch {
      // Non-fatal if source file is read-only (e.g. root-owned).
    }
  }

  return {
    ...creds,
    ...updated,
    token: updated.oauth_token,
    authType: "oauth",
    refreshed: true,
    sourcePath,
  };
}

export async function resolveCloudflareCreds(opts = {}) {
  const env = opts.env || process.env;
  const nowMs = opts.nowMs ?? Date.now();
  const fetchImpl = opts.fetchImpl || globalThis.fetch;
  const configPaths = opts.configPaths || [DEFAULT_CF_EDGE_CONFIG, DEFAULT_WRANGLER_CONFIG];

  if (env.CLOUDFLARE_API_TOKEN) {
    return {
      authType: "api_token",
      token: String(env.CLOUDFLARE_API_TOKEN).trim(),
      api_token: String(env.CLOUDFLARE_API_TOKEN).trim(),
      account_id: env.CLOUDFLARE_ACCOUNT_ID ? String(env.CLOUDFLARE_ACCOUNT_ID).trim() : null,
      source: "env:CLOUDFLARE_API_TOKEN",
      sourcePath: null,
      refreshed: false,
    };
  }

  for (const cfgPath of configPaths) {
    if (!cfgPath || !fs.existsSync(cfgPath)) continue;
    let parsed;
    try {
      parsed = parseSimpleToml(fs.readFileSync(cfgPath, "utf8"));
    } catch {
      continue;
    }

    if (parsed.api_token) {
      return {
        authType: "api_token",
        token: String(parsed.api_token),
        api_token: String(parsed.api_token),
        account_id: parsed.account_id ? String(parsed.account_id) : (env.CLOUDFLARE_ACCOUNT_ID || null),
        source: cfgPath,
        sourcePath: cfgPath,
        refreshed: false,
      };
    }

    if (parsed.oauth_token) {
      const creds = {
        authType: "oauth",
        token: String(parsed.oauth_token),
        oauth_token: String(parsed.oauth_token),
        refresh_token: parsed.refresh_token ? String(parsed.refresh_token) : null,
        expiration_time: parsed.expiration_time ? String(parsed.expiration_time) : null,
        account_id: parsed.account_id ? String(parsed.account_id) : (env.CLOUDFLARE_ACCOUNT_ID || null),
        source: cfgPath,
        sourcePath: cfgPath,
        refreshed: false,
      };

      if (creds.refresh_token && isTokenExpiringSoon(creds.expiration_time, nowMs)) {
        return refreshOAuthToken(creds, {
          fetchImpl,
          sourcePath: cfgPath,
          nowMs,
          persist: opts.persistRefresh !== false,
        });
      }
      return creds;
    }
  }

  throw new Error(
    `No Cloudflare credentials found (checked CLOUDFLARE_API_TOKEN env, ${configPaths.join(", ")})`,
  );
}

async function cfRequest(method, apiPath, { creds, body, fetchImpl = globalThis.fetch, apiBase = DEFAULT_CF_API_BASE, rawBody = false, headers: extraHeaders = {} } = {}) {
  const resolved = creds || (await resolveCloudflareCreds({ fetchImpl }));
  const url = `${apiBase.replace(/\/+$/, "")}${apiPath}`;
  const headers = {
    Authorization: `Bearer ${resolved.token}`,
    ...extraHeaders,
  };
  let payload;
  if (rawBody) {
    payload = body;
  } else if (body !== undefined) {
    headers["Content-Type"] = "application/json";
    payload = JSON.stringify(body);
  }

  const resp = await fetchImpl(url, {
    method,
    headers,
    ...(payload !== undefined ? { body: payload } : {}),
  });
  const text = await resp.text();
  let json = null;
  try {
    json = JSON.parse(text);
  } catch {}
  return { ok: resp.ok && (json ? json.success !== false : true), status: resp.status, json, text, creds: resolved };
}

async function resolveAccountId(creds, { accountId = null, fetchImpl = globalThis.fetch } = {}) {
  if (accountId) return String(accountId);
  if (creds?.account_id) return String(creds.account_id);
  const res = await cfRequest("GET", "/accounts?per_page=10", { creds, fetchImpl });
  if (!res.ok || !Array.isArray(res.json?.result) || res.json.result.length === 0) {
    throw new Error(`Unable to discover Cloudflare account_id (HTTP ${res.status}): ${res.json?.errors?.[0]?.message || res.text.slice(0, 200)}`);
  }
  return String(res.json.result[0].id);
}

function findLocalEsbuild() {
  const candidates = [
    path.join(process.cwd(), "node_modules", ".bin", "esbuild"),
    "/home/dev/src/holyWisp/node_modules/.bin/esbuild",
  ];
  for (const c of candidates) {
    if (fs.existsSync(c)) return c;
  }
  return null;
}

export function stripTypeScript(code, filePath = "worker.ts") {
  const esbuild = findLocalEsbuild();
  if (esbuild) {
    try {
      return execFileSync(esbuild, ["--bundle", "--format=esm", "--platform=browser", "--loader=ts", filePath], {
        encoding: "utf8",
        stdio: ["ignore", "pipe", "pipe"],
      });
    } catch {
      // Fall through to Node's built-in stripTypeScriptTypes.
    }
  }
  if (typeof stripTypeScriptTypes === "function") {
    return stripTypeScriptTypes(code, { mode: "strip" });
  }
  throw new Error("No TypeScript stripper available (install esbuild or use Node >= 22.18 with stripTypeScriptTypes)");
}

export async function ensureR2Bucket(accountId, bucketName, { creds, fetchImpl = globalThis.fetch } = {}) {
  const res = await cfRequest("POST", `/accounts/${accountId}/r2/buckets`, {
    creds,
    fetchImpl,
    body: { name: bucketName },
  });
  if (res.ok) {
    return { ok: true, bucket: bucketName, created: true };
  }
  const codes = Array.isArray(res.json?.errors) ? res.json.errors.map((e) => Number(e.code)) : [];
  if (res.status === 409 || codes.includes(10004)) {
    return { ok: true, bucket: bucketName, created: false, existed: true };
  }
  throw new Error(
    `Failed to ensure R2 bucket '${bucketName}' (HTTP ${res.status}): ${res.json?.errors?.[0]?.message || res.text.slice(0, 200)}`,
  );
}

export async function listZones({ fetchImpl = globalThis.fetch, creds } = {}) {
  const resolved = creds || (await resolveCloudflareCreds({ fetchImpl }));
  const res = await cfRequest("GET", "/zones?per_page=50", { creds: resolved, fetchImpl });
  if (!res.ok) {
    return {
      ok: false,
      status: res.status,
      error: res.json?.errors?.[0]?.message || res.text.slice(0, 200),
      zones: [],
    };
  }
  return { ok: true, zones: Array.isArray(res.json?.result) ? res.json.result : [] };
}

export async function findZoneForHostname(hostname, { fetchImpl = globalThis.fetch, creds } = {}) {
  const host = String(hostname || "").toLowerCase().replace(/\.$/, "");
  const zRes = await listZones({ fetchImpl, creds });
  if (!zRes.ok) throw new Error(`Failed to list Cloudflare zones: ${zRes.error}`);
  const sorted = [...zRes.zones].sort((a, b) => String(b.name).length - String(a.name).length);
  const match = sorted.find((z) => {
    const zn = String(z.name).toLowerCase();
    return host === zn || host.endsWith(`.${zn}`);
  });
  if (!match) {
    throw new Error(`No Cloudflare zone found matching hostname '${hostname}'`);
  }
  return match;
}

export async function listDnsRecords(zoneId, { type = null, name = null, fetchImpl = globalThis.fetch, creds } = {}) {
  const resolved = creds || (await resolveCloudflareCreds({ fetchImpl }));
  const params = new URLSearchParams({ per_page: "100" });
  if (type) params.set("type", type);
  if (name) params.set("name", name);
  const res = await cfRequest("GET", `/zones/${zoneId}/dns_records?${params.toString()}`, {
    creds: resolved,
    fetchImpl,
  });
  if (!res.ok) {
    return {
      ok: false,
      status: res.status,
      error: res.json?.errors?.[0]?.message || res.text.slice(0, 200),
      records: [],
    };
  }
  return { ok: true, records: Array.isArray(res.json?.result) ? res.json.result : [] };
}

export async function upsertDnsRecord(zoneId, record, { fetchImpl = globalThis.fetch, creds } = {}) {
  const resolved = creds || (await resolveCloudflareCreds({ fetchImpl }));
  const type = String(record.type || "A").toUpperCase();
  const name = String(record.name).replace(/\.$/, "");
  const body = {
    type,
    name,
    content: String(record.content),
    proxied: record.proxied !== undefined ? Boolean(record.proxied) : true,
    ttl: Number(record.ttl) || 1,
    ...(record.comment ? { comment: record.comment } : {}),
  };

  const existing = await listDnsRecords(zoneId, { type, name, fetchImpl, creds: resolved });
  if (!existing.ok) {
    return { ok: false, error: existing.error };
  }
  const exact = existing.records.find((r) => r.name === name && r.type === type);
  if (exact) {
    const upd = await cfRequest("PATCH", `/zones/${zoneId}/dns_records/${exact.id}`, {
      creds: resolved,
      fetchImpl,
      body,
    });
    if (!upd.ok) {
      return { ok: false, status: upd.status, error: upd.json?.errors?.[0]?.message || upd.text.slice(0, 200) };
    }
    return { ok: true, action: "updated", record: upd.json?.result || exact };
  }

  const created = await cfRequest("POST", `/zones/${zoneId}/dns_records`, {
    creds: resolved,
    fetchImpl,
    body,
  });
  if (!created.ok) {
    return { ok: false, status: created.status, error: created.json?.errors?.[0]?.message || created.text.slice(0, 200) };
  }
  return { ok: true, action: "created", record: created.json?.result };
}

export async function listTunnelDnsRecords({ fetchImpl = globalThis.fetch, creds } = {}) {
  const resolved = creds || (await resolveCloudflareCreds({ fetchImpl }));
  const zRes = await listZones({ fetchImpl, creds: resolved });
  if (!zRes.ok) return { ok: false, error: zRes.error, records: [] };

  const tunnelRecords = [];
  for (const zone of zRes.zones) {
    const rRes = await listDnsRecords(zone.id, { type: "CNAME", fetchImpl, creds: resolved });
    if (!rRes.ok) continue;
    for (const rec of rRes.records) {
      if (String(rec.content || "").toLowerCase().endsWith(".cfargotunnel.com")) {
        tunnelRecords.push({
          zoneId: zone.id,
          zoneName: zone.name,
          id: rec.id,
          name: rec.name,
          type: rec.type,
          content: rec.content,
          proxied: Boolean(rec.proxied),
        });
      }
    }
  }
  return { ok: true, records: tunnelRecords };
}

export async function cutoverTunnelToDirectEdge({
  hostname,
  edgeIp = DEFAULT_EDGE_IP,
  proxied = true,
  dryRun = false,
  fetchImpl = globalThis.fetch,
  creds,
} = {}) {
  if (!hostname) throw new Error("cutoverTunnelToDirectEdge requires hostname");
  const cleanHost = String(hostname).toLowerCase().replace(/\.$/, "");
  const resolved = creds || (await resolveCloudflareCreds({ fetchImpl }));
  const zone = await findZoneForHostname(cleanHost, { fetchImpl, creds: resolved });
  const rRes = await listDnsRecords(zone.id, { name: cleanHost, fetchImpl, creds: resolved });
  if (!rRes.ok) return { ok: false, error: rRes.error };

  const tunnelCnames = rRes.records.filter(
    (r) => r.type === "CNAME" && r.name === cleanHost && String(r.content || "").toLowerCase().endsWith(".cfargotunnel.com"),
  );

  if (dryRun) {
    return {
      ok: true,
      dryRun: true,
      hostname: cleanHost,
      zoneId: zone.id,
      zoneName: zone.name,
      edgeIp,
      proxied,
      tunnelCnamesToDelete: tunnelCnames.map((r) => ({ id: r.id, name: r.name, content: r.content })),
      plannedAction: "upsert A record -> delete tunnel CNAME(s)",
    };
  }

  // Create/update the direct A record FIRST so the hostname never disappears.
  const upsertRes = await upsertDnsRecord(
    zone.id,
    { type: "A", name: cleanHost, content: edgeIp, proxied, ttl: 1 },
    { fetchImpl, creds: resolved },
  );
  if (!upsertRes.ok) {
    return { ok: false, stage: "upsert-a-record", hostname: cleanHost, error: upsertRes.error };
  }

  const deletedCnames = [];
  for (const cname of tunnelCnames) {
    const delRes = await cfRequest("DELETE", `/zones/${zone.id}/dns_records/${cname.id}`, {
      creds: resolved,
      fetchImpl,
    });
    deletedCnames.push({
      id: cname.id,
      content: cname.content,
      ok: delRes.ok,
      status: delRes.status,
      ...(delRes.ok ? {} : { error: delRes.json?.errors?.[0]?.message || delRes.text.slice(0, 200) }),
    });
  }

  return {
    ok: deletedCnames.every((d) => d.ok),
    dryRun: false,
    hostname: cleanHost,
    zoneId: zone.id,
    zoneName: zone.name,
    edgeIp,
    proxied,
    aRecord: upsertRes.record,
    aRecordAction: upsertRes.action,
    deletedCnames,
  };
}

export async function deployWorker({
  configPath = null,
  dir = null,
  accountId = null,
  dryRun = false,
  fetchImpl = globalThis.fetch,
  creds,
} = {}) {
  const cfgFile = configPath
    ? path.resolve(configPath)
    : dir
      ? path.resolve(dir, "wrangler.toml")
      : path.resolve("edge/pm-cdn/wrangler.toml");

  if (!fs.existsSync(cfgFile)) {
    throw new Error(`wrangler.toml not found: ${cfgFile}`);
  }
  const config = parseWranglerToml(cfgFile);
  if (!config.name) throw new Error(`Missing 'name' in ${cfgFile}`);
  if (!config.main) throw new Error(`Missing 'main' in ${cfgFile}`);

  const baseDir = path.dirname(cfgFile);
  const entryPath = path.resolve(baseDir, config.main);
  if (!fs.existsSync(entryPath)) {
    throw new Error(`Worker entrypoint not found: ${entryPath}`);
  }

  let scriptSource = fs.readFileSync(entryPath, "utf8");
  const isTs = entryPath.endsWith(".ts") || entryPath.endsWith(".mts");
  if (isTs) {
    scriptSource = stripTypeScript(scriptSource, entryPath);
  }
  const mainModule = isTs ? path.basename(entryPath).replace(/\.m?ts$/, ".mjs") : path.basename(entryPath);

  const bindings = [];
  for (const r2 of config.r2_buckets || []) {
    if (r2.binding && r2.bucket_name) {
      bindings.push({
        type: "r2_bucket",
        name: String(r2.binding),
        bucket_name: String(r2.bucket_name),
      });
    }
  }
  for (const [k, v] of Object.entries(config.vars || {})) {
    bindings.push({
      type: "plain_text",
      name: k,
      text: String(v),
    });
  }

  const metadata = {
    main_module: mainModule,
    compatibility_date: config.compatibility_date || "2025-12-01",
    bindings,
  };

  const customDomains = (config.routes || []).filter((r) => r.custom_domain && r.pattern);
  const zoneRoutes = (config.routes || []).filter((r) => !r.custom_domain && r.pattern);
  const liveUrls = customDomains.map((d) => `https://${String(d.pattern).replace(/\/+$/, "")}/`);

  if (dryRun) {
    return {
      ok: true,
      dryRun: true,
      name: config.name,
      configPath: cfgFile,
      mainModule,
      bytes: Buffer.byteLength(scriptSource, "utf8"),
      metadata,
      r2Buckets: (config.r2_buckets || []).map((r) => r.bucket_name).filter(Boolean),
      customDomains: customDomains.map((d) => d.pattern),
      routes: zoneRoutes.map((r) => r.pattern),
      liveUrls,
      liveAt: liveUrls.length > 0 ? liveUrls.join(", ") : null,
    };
  }

  const resolved = creds || (await resolveCloudflareCreds({ fetchImpl }));
  const acctId = await resolveAccountId(resolved, { accountId: accountId || config.account_id, fetchImpl });

  const r2Results = [];
  for (const r2 of config.r2_buckets || []) {
    if (r2.bucket_name) {
      r2Results.push(await ensureR2Bucket(acctId, String(r2.bucket_name), { creds: resolved, fetchImpl }));
    }
  }

  const form = new FormData();
  form.append(
    "metadata",
    new Blob([JSON.stringify(metadata)], { type: "application/json" }),
    "metadata.json",
  );
  form.append(
    mainModule,
    new Blob([scriptSource], { type: "application/javascript+module" }),
    mainModule,
  );

  const uploadRes = await cfRequest("PUT", `/accounts/${acctId}/workers/scripts/${encodeURIComponent(config.name)}`, {
    creds: resolved,
    fetchImpl,
    rawBody: true,
    body: form,
  });
  if (!uploadRes.ok) {
    return {
      ok: false,
      stage: "upload-worker",
      status: uploadRes.status,
      name: config.name,
      error: uploadRes.json?.errors?.[0]?.message || uploadRes.text.slice(0, 300),
    };
  }

  const domainResults = [];
  for (const dom of customDomains) {
    const hostname = String(dom.pattern).replace(/^https?:\/\//, "").replace(/\/.*$/, "");
    let zoneId = dom.zone_id || null;
    if (!zoneId) {
      const z = await findZoneForHostname(hostname, { fetchImpl, creds: resolved });
      zoneId = z.id;
    }
    const domRes = await cfRequest("PUT", `/accounts/${acctId}/workers/domains`, {
      creds: resolved,
      fetchImpl,
      body: {
        environment: "production",
        hostname,
        service: config.name,
        zone_id: zoneId,
      },
    });
    domainResults.push({
      hostname,
      zoneId,
      ok: domRes.ok,
      status: domRes.status,
      ...(domRes.ok ? {} : { error: domRes.json?.errors?.[0]?.message || domRes.text.slice(0, 200) }),
    });
  }

  const routeResults = [];
  for (const rt of zoneRoutes) {
    const pattern = String(rt.pattern);
    const hostPart = pattern.replace(/^https?:\/\//, "").split("/")[0].replace(/^\*\./, "");
    const zone = rt.zone_id ? { id: rt.zone_id } : await findZoneForHostname(hostPart, { fetchImpl, creds: resolved });
    const rtRes = await cfRequest("POST", `/zones/${zone.id}/workers/routes`, {
      creds: resolved,
      fetchImpl,
      body: { pattern, script: config.name },
    });
    const rtErr = rtRes.json?.errors?.[0]?.message || rtRes.text.slice(0, 200);
    const sameWorkerExists =
      rtRes.status === 409 &&
      /already exists/i.test(rtErr) &&
      rtErr.includes(config.name);
    routeResults.push({
      pattern,
      zoneId: zone.id,
      ok: rtRes.ok || sameWorkerExists,
      status: rtRes.status,
      ...(sameWorkerExists ? { existed: true } : {}),
      ...(rtRes.ok || sameWorkerExists ? {} : { error: rtErr }),
    });
  }

  const allOk = domainResults.every((d) => d.ok) && routeResults.every((r) => r.ok);
  return {
    ok: allOk,
    dryRun: false,
    name: config.name,
    accountId: acctId,
    mainModule,
    bytes: Buffer.byteLength(scriptSource, "utf8"),
    r2Buckets: r2Results,
    domains: domainResults,
    routes: routeResults,
    liveUrls,
    liveAt: liveUrls.length > 0 ? liveUrls.join(", ") : null,
  };
}

export async function syncCredsToEdge({
  dryRun = false,
  host = EDGE_HOST,
  remotePath = DEFAULT_CF_EDGE_CONFIG,
  fetchImpl = globalThis.fetch,
  env = process.env,
  configPaths,
} = {}) {
  const creds = await resolveCloudflareCreds({ env, fetchImpl, configPaths });
  const outObj =
    creds.authType === "api_token"
      ? {
          api_token: creds.api_token,
          ...(creds.account_id ? { account_id: creds.account_id } : {}),
        }
      : {
          oauth_token: creds.oauth_token,
          ...(creds.refresh_token ? { refresh_token: creds.refresh_token } : {}),
          ...(creds.expiration_time ? { expiration_time: creds.expiration_time } : {}),
          ...(creds.account_id ? { account_id: creds.account_id } : {}),
        };
  const toml = serializeSimpleToml(outObj);

  if (dryRun) {
    return {
      ok: true,
      dryRun: true,
      host,
      remotePath,
      authType: creds.authType,
      source: creds.source,
      refreshed: Boolean(creds.refreshed),
      keys: Object.keys(outObj),
    };
  }

  const remoteCmd = `umask 077 && cat > '${remotePath}.tmp' && chown root:abulxt-wisp '${remotePath}.tmp' && chmod 0640 '${remotePath}.tmp' && mv '${remotePath}.tmp' '${remotePath}'`;
  const res = await runCommand("ssh", [...SSH_OPTS, host, remoteCmd], {
    input: toml,
    timeoutMs: 15_000,
  });
  if (!res.ok) {
    return {
      ok: false,
      host,
      remotePath,
      authType: creds.authType,
      error: (res.stderr || res.stdout || `ssh exited ${res.exitCode}`).trim(),
    };
  }
  return {
    ok: true,
    dryRun: false,
    host,
    remotePath,
    authType: creds.authType,
    source: creds.source,
    refreshed: Boolean(creds.refreshed),
    mode: "0640",
    owner: "root:abulxt-wisp",
  };
}

export async function getCloudflareStatus({ fetchImpl = globalThis.fetch, env = process.env, configPaths } = {}) {
  const creds = await resolveCloudflareCreds({ env, fetchImpl, configPaths });
  const zonesRes = await listZones({ fetchImpl, creds });
  const tunnelsRes = zonesRes.ok ? await listTunnelDnsRecords({ fetchImpl, creds }) : { ok: false, records: [] };
  return {
    ok: zonesRes.ok,
    authType: creds.authType,
    source: creds.source,
    refreshed: Boolean(creds.refreshed),
    expirationTime: creds.expiration_time || null,
    accountId: creds.account_id || null,
    zoneCount: zonesRes.zones.length,
    zones: zonesRes.zones.map((z) => ({ id: z.id, name: z.name, status: z.status })),
    tunnelRecords: tunnelsRes.records,
    ...(zonesRes.ok ? {} : { error: zonesRes.error }),
  };
}

// ---- Pure-JS BLAKE3 + Zero-Wrangler Cloudflare Pages Direct Upload ----------------

const B3_IV = new Uint32Array([
  0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
  0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
]);
const B3_MSG_PERM = [2, 6, 3, 10, 7, 0, 4, 13, 1, 11, 12, 5, 9, 14, 15, 8];
const B3_CHUNK_START = 1;
const B3_CHUNK_END = 2;
const B3_PARENT = 4;
const B3_ROOT = 8;

function b3G(s, a, b, c, d, mx, my) {
  s[a] = (s[a] + s[b] + mx) >>> 0;
  let t = (s[d] ^ s[a]) >>> 0;
  s[d] = ((t >>> 16) | (t << 16)) >>> 0;
  s[c] = (s[c] + s[d]) >>> 0;
  t = (s[b] ^ s[c]) >>> 0;
  s[b] = ((t >>> 12) | (t << 20)) >>> 0;
  s[a] = (s[a] + s[b] + my) >>> 0;
  t = (s[d] ^ s[a]) >>> 0;
  s[d] = ((t >>> 8) | (t << 24)) >>> 0;
  s[c] = (s[c] + s[d]) >>> 0;
  t = (s[b] ^ s[c]) >>> 0;
  s[b] = ((t >>> 7) | (t << 25)) >>> 0;
}

function b3Compress(cv, blockWords, blockLen, counterLo, counterHi, flags) {
  const m = new Uint32Array(blockWords);
  const s = new Uint32Array([
    cv[0], cv[1], cv[2], cv[3], cv[4], cv[5], cv[6], cv[7],
    B3_IV[0], B3_IV[1], B3_IV[2], B3_IV[3],
    counterLo >>> 0, counterHi >>> 0, blockLen >>> 0, flags >>> 0,
  ]);
  for (let r = 0; r < 7; r++) {
    b3G(s, 0, 4, 8, 12, m[0], m[1]);
    b3G(s, 1, 5, 9, 13, m[2], m[3]);
    b3G(s, 2, 6, 10, 14, m[4], m[5]);
    b3G(s, 3, 7, 11, 15, m[6], m[7]);
    b3G(s, 0, 5, 10, 15, m[8], m[9]);
    b3G(s, 1, 6, 11, 12, m[10], m[11]);
    b3G(s, 2, 7, 8, 13, m[12], m[13]);
    b3G(s, 3, 4, 9, 14, m[14], m[15]);
    if (r < 6) {
      const next = new Uint32Array(16);
      for (let i = 0; i < 16; i++) next[i] = m[B3_MSG_PERM[i]];
      m.set(next);
    }
  }
  for (let i = 0; i < 8; i++) {
    s[i] = (s[i] ^ s[i + 8]) >>> 0;
    s[i + 8] = (s[i + 8] ^ cv[i]) >>> 0;
  }
  return s;
}

function b3WordsFromBytes(bytes, offset, len) {
  const w = new Uint32Array(16);
  for (let i = 0; i < len; i++) {
    w[i >>> 2] |= (bytes[offset + i] << ((i & 3) * 8)) >>> 0;
  }
  return w;
}

export function blake3Hex32(input) {
  const bytes = Buffer.isBuffer(input) ? input : Buffer.from(input);
  const stack = [];
  let offset = 0;
  let chunkIndex = 0;
  const totalLen = bytes.length;

  function pushCv(cv, totalChunks) {
    while ((totalChunks & 1) === 0 && stack.length > 0) {
      const left = stack.pop();
      const parentBlock = new Uint32Array(16);
      parentBlock.set(left, 0);
      parentBlock.set(cv, 8);
      const out = b3Compress(B3_IV, parentBlock, 64, 0, 0, B3_PARENT);
      cv = out.subarray(0, 8);
      totalChunks >>>= 1;
    }
    stack.push(cv);
  }

  let outputCv = B3_IV;
  let outputBlock = new Uint32Array(16);
  let outputBlockLen = 0;
  let outputCounterLo = 0;
  let outputCounterHi = 0;
  let outputFlags = B3_ROOT;

  if (totalLen === 0) {
    outputCv = B3_IV;
    outputBlock = new Uint32Array(16);
    outputBlockLen = 0;
    outputCounterLo = 0;
    outputCounterHi = 0;
    outputFlags = B3_CHUNK_START | B3_CHUNK_END | B3_ROOT;
  } else {
    while (offset < totalLen) {
      const chunkLen = Math.min(1024, totalLen - offset);
      const isLastChunk = offset + chunkLen >= totalLen;
      let cv = new Uint32Array(B3_IV);
      let cOff = 0;
      const cLo = chunkIndex >>> 0;
      const cHi = Math.floor(chunkIndex / 0x100000000) >>> 0;

      while (cOff < chunkLen || (chunkLen === 0 && cOff === 0)) {
        const bLen = Math.min(64, chunkLen - cOff);
        const words = b3WordsFromBytes(bytes, offset + cOff, bLen);
        let flags = 0;
        if (cOff === 0) flags |= B3_CHUNK_START;
        const isLastBlock = cOff + bLen >= chunkLen;
        if (isLastBlock) flags |= B3_CHUNK_END;

        if (isLastChunk && isLastBlock) {
          if (stack.length === 0) {
            outputCv = cv;
            outputBlock = words;
            outputBlockLen = bLen;
            outputCounterLo = cLo;
            outputCounterHi = cHi;
            outputFlags = flags | B3_ROOT;
          } else {
            const leafCv = b3Compress(cv, words, bLen, cLo, cHi, flags).subarray(0, 8);
            let cur = leafCv;
            while (stack.length > 0) {
              const left = stack.pop();
              const parentBlock = new Uint32Array(16);
              parentBlock.set(left, 0);
              parentBlock.set(cur, 8);
              if (stack.length === 0) {
                outputCv = B3_IV;
                outputBlock = parentBlock;
                outputBlockLen = 64;
                outputCounterLo = 0;
                outputCounterHi = 0;
                outputFlags = B3_PARENT | B3_ROOT;
              } else {
                cur = b3Compress(B3_IV, parentBlock, 64, 0, 0, B3_PARENT).subarray(0, 8);
              }
            }
          }
          break;
        }
        cv = b3Compress(cv, words, bLen, cLo, cHi, flags).subarray(0, 8);
        cOff += bLen;
      }
      if (!isLastChunk) {
        chunkIndex++;
        pushCv(cv, chunkIndex);
      }
      offset += chunkLen;
    }
  }

  const finalState = b3Compress(outputCv, outputBlock, outputBlockLen, outputCounterLo, outputCounterHi, outputFlags);
  const out = Buffer.alloc(16);
  for (let i = 0; i < 4; i++) out.writeUInt32LE(finalState[i], i * 4);
  return out.toString("hex");
}

function guessPagesContentType(relPath) {
  const lower = relPath.toLowerCase();
  if (lower.endsWith(".tgz") || lower.endsWith(".gz")) return "application/gzip";
  if (lower.endsWith(".html") || lower.endsWith(".htm")) return "text/html; charset=utf-8";
  if (lower.endsWith(".json")) return "application/json; charset=utf-8";
  if (lower.endsWith(".js") || lower.endsWith(".mjs")) return "application/javascript; charset=utf-8";
  if (lower.endsWith(".css")) return "text/css; charset=utf-8";
  if (lower.endsWith(".svg")) return "image/svg+xml";
  if (lower.endsWith(".png")) return "image/png";
  if (lower.endsWith(".txt") || lower.endsWith("_headers") || lower.endsWith("_redirects")) {
    return "text/plain; charset=utf-8";
  }
  return "application/json; charset=utf-8";
}

function walkPagesDir(rootDir, rel = "", out = []) {
  const fullDir = rel ? path.join(rootDir, rel) : rootDir;
  for (const entry of fs.readdirSync(fullDir, { withFileTypes: true })) {
    const childRel = rel ? `${rel}/${entry.name}` : entry.name;
    if (entry.isDirectory()) {
      walkPagesDir(rootDir, childRel, out);
    } else if (entry.isFile()) {
      out.push(childRel);
    }
  }
  return out;
}

export async function deployPages({
  dir,
  projectName,
  accountId = null,
  customDomain = null,
  branch = "main",
  dryRun = false,
  fetchImpl = globalThis.fetch,
  creds = null,
  env = process.env,
  configPaths,
} = {}) {
  if (!dir || !projectName) throw new Error("deployPages requires dir and projectName");
  const absDir = path.resolve(dir);
  const files = walkPagesDir(absDir).sort();
  const manifest = {};
  const assetsByHash = new Map();

  for (const rel of files) {
    const full = path.join(absDir, rel);
    const buf = fs.readFileSync(full);
    const b64 = buf.toString("base64");
    const ext = path.extname(rel).slice(1);
    const hash = blake3Hex32(Buffer.from(b64 + ext, "utf8"));
    const webPath = `/${rel.replace(/\\/g, "/")}`;
    manifest[webPath] = hash;
    if (!assetsByHash.has(hash)) {
      assetsByHash.set(hash, {
        key: hash,
        value: b64,
        contentType: guessPagesContentType(rel),
        size: buf.length,
        rel,
      });
    }
  }

  if (dryRun) {
    return {
      ok: true,
      dryRun: true,
      projectName,
      fileCount: files.length,
      uniqueAssets: assetsByHash.size,
      customDomain,
      liveAt: customDomain ? `https://${customDomain}/` : `https://${projectName}.pages.dev/`,
    };
  }

  const resolved = creds || (await resolveCloudflareCreds({ env, fetchImpl, configPaths }));
  const acct = accountId || resolved.account_id || (await resolveAccountId({ fetchImpl, creds: resolved }));

  // 1. Ensure Pages project exists.
  const projRes = await cfRequest("POST", `/accounts/${acct}/pages/projects`, {
    creds: resolved,
    fetchImpl,
    body: { name: projectName, production_branch: branch },
  });
  const projExisted = projRes.status === 409 || projRes.json?.errors?.[0]?.code === 8000002;
  if (!projRes.ok && !projExisted) {
    throw new Error(`Failed to create Pages project '${projectName}' (HTTP ${projRes.status}): ${projRes.json?.errors?.[0]?.message || projRes.text.slice(0, 200)}`);
  }

  // 2. Fetch upload JWT.
  const tokRes = await cfRequest("GET", `/accounts/${acct}/pages/projects/${projectName}/upload-token`, {
    creds: resolved,
    fetchImpl,
  });
  const jwt = tokRes.json?.result?.jwt;
  if (!tokRes.ok || !jwt) {
    throw new Error(`Failed to fetch Pages upload-token (HTTP ${tokRes.status}): ${tokRes.json?.errors?.[0]?.message || tokRes.text.slice(0, 200)}`);
  }

  const allHashes = Array.from(assetsByHash.keys());
  const jwtHeaders = { Authorization: `Bearer ${jwt}`, "Content-Type": "application/json" };

  // 3. Check missing hashes.
  const missResp = await fetchImpl(`${DEFAULT_CF_API_BASE}/pages/assets/check-missing`, {
    method: "POST",
    headers: jwtHeaders,
    body: JSON.stringify({ hashes: allHashes }),
  });
  const missJson = await missResp.json();
  if (!missResp.ok || !missJson?.success) {
    throw new Error(`Pages check-missing failed (HTTP ${missResp.status}): ${JSON.stringify(missJson?.errors || missJson)}`);
  }
  const missingHashes = Array.isArray(missJson.result) ? missJson.result : [];

  // 4. Upload missing assets in <= 18MB base64 batches.
  const MAX_BATCH_BYTES = 18 * 1024 * 1024;
  let batch = [];
  let batchBytes = 0;
  let uploadedCount = 0;

  async function flushBatch() {
    if (batch.length === 0) return;
    const upResp = await fetchImpl(`${DEFAULT_CF_API_BASE}/pages/assets/upload`, {
      method: "POST",
      headers: jwtHeaders,
      body: JSON.stringify(batch),
    });
    const upJson = await upResp.json();
    if (!upResp.ok || !upJson?.success) {
      throw new Error(`Pages assets/upload failed (HTTP ${upResp.status}): ${JSON.stringify(upJson?.errors || upJson)}`);
    }
    uploadedCount += batch.length;
    batch = [];
    batchBytes = 0;
  }

  for (const h of missingHashes) {
    const item = assetsByHash.get(h);
    if (!item) continue;
    const entryLen = item.value.length + 256;
    if (batch.length > 0 && batchBytes + entryLen > MAX_BATCH_BYTES) {
      await flushBatch();
    }
    batch.push({
      key: item.key,
      value: item.value,
      metadata: { contentType: item.contentType },
      base64: true,
    });
    batchBytes += entryLen;
  }
  await flushBatch();

  // 5. Upsert hashes.
  const upsResp = await fetchImpl(`${DEFAULT_CF_API_BASE}/pages/assets/upsert-hashes`, {
    method: "POST",
    headers: jwtHeaders,
    body: JSON.stringify({ hashes: allHashes }),
  });
  const upsJson = await upsResp.json();
  if (!upsResp.ok || !upsJson?.success) {
    throw new Error(`Pages upsert-hashes failed (HTTP ${upsResp.status}): ${JSON.stringify(upsJson?.errors || upsJson)}`);
  }

  // 6. Create deployment.
  const form = new FormData();
  form.set("manifest", JSON.stringify(manifest));
  form.set("branch", branch);
  const depResp = await fetchImpl(`${DEFAULT_CF_API_BASE}/accounts/${acct}/pages/projects/${projectName}/deployments`, {
    method: "POST",
    headers: { Authorization: `Bearer ${resolved.token}` },
    body: form,
  });
  const depJson = await depResp.json();
  if (!depResp.ok || !depJson?.success) {
    throw new Error(`Pages deployment failed (HTTP ${depResp.status}): ${JSON.stringify(depJson?.errors || depJson)}`);
  }

  // 7. Attach optional custom domain.
  let domainResult = null;
  if (customDomain) {
    const domRes = await cfRequest("POST", `/accounts/${acct}/pages/projects/${projectName}/domains`, {
      creds: resolved,
      fetchImpl,
      body: { name: customDomain },
    });
    const domExisted = domRes.status === 409 || domRes.json?.errors?.[0]?.code === 8000018;
    domainResult = {
      name: customDomain,
      ok: domRes.ok || domExisted,
      status: domRes.status,
      ...(domExisted ? { existed: true } : {}),
      ...(domRes.ok || domExisted ? {} : { error: domRes.json?.errors?.[0]?.message || domRes.text.slice(0, 200) }),
    };
  }

  const deploymentUrl = depJson.result?.url || `https://${projectName}.pages.dev/`;
  return {
    ok: true,
    dryRun: false,
    projectName,
    accountId: acct,
    fileCount: files.length,
    uploadedAssets: uploadedCount,
    deploymentId: depJson.result?.id || null,
    deploymentUrl,
    domain: domainResult,
    liveAt: customDomain ? `https://${customDomain}/` : deploymentUrl,
  };
}
