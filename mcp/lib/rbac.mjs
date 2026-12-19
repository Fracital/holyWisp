/**
 * Zero-config client for the server-side tiered RBAC gate (/usr/local/sbin/holywisp-rbac-exec) on edge.
 * Automatically discovers SSH keys in ./, ~/.ssh/, and ~/Desktop/ and probes `edge`, `root@172.16.5.10`,
 * and `holywisp@172.16.5.10` (OpenSSH ExposeAuthInfo), caching the working profile in ~/.holywisp/auth.json.
 */
import { spawn } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { getClientIdentity } from "./audit.mjs";
import { runCommand } from "./exec.mjs";
import { EDGE_HOST } from "./registry.mjs";

const SSH_OPTS = [
  "-o",
  "BatchMode=yes",
  "-o",
  "ConnectTimeout=3",
  "-o",
  "StrictHostKeyChecking=accept-new",
  "-o",
  "PreferredAuthentications=publickey",
];
const SAFE_PRINCIPAL_RE = /^[a-z][a-z0-9_-]{0,47}$/;
const SAFE_SITE_NAME_RE = /^[a-zA-Z0-9][a-zA-Z0-9._-]*$/;

export function getAuthCachePath() {
  const homeDir = process.env.HOLYWISP_HOME || path.join(os.homedir(), ".holywisp");
  return path.join(homeDir, "auth.json");
}

export function readAuthCache(cachePath = getAuthCachePath()) {
  try {
    if (!fs.existsSync(cachePath)) return null;
    const raw = JSON.parse(fs.readFileSync(cachePath, "utf8"));
    if (!raw || typeof raw !== "object" || !raw.host) return null;
    if (raw.identityFile && !fs.existsSync(raw.identityFile)) return null;
    return raw;
  } catch {
    return null;
  }
}

export function writeAuthCache(profile, cachePath = getAuthCachePath()) {
  try {
    fs.mkdirSync(path.dirname(cachePath), { recursive: true, mode: 0o700 });
    fs.writeFileSync(cachePath, `${JSON.stringify(profile, null, 2)}\n`, { mode: 0o600 });
  } catch {}
}

export function clearAuthCache(cachePath = getAuthCachePath()) {
  try {
    if (fs.existsSync(cachePath)) fs.unlinkSync(cachePath);
  } catch {}
}

export function expandHome(filePath, homeDir = os.homedir()) {
  const raw = String(filePath || "").trim();
  if (!raw) return raw;
  if (raw === "~") return homeDir;
  if (raw.startsWith("~/") || raw.startsWith("~\\")) {
    return path.join(homeDir, raw.slice(2));
  }
  return raw;
}

export function isRbacUserName(user) {
  const name = String(user || "").trim();
  if (!name) return false;
  return name === "holywisp" || name.startsWith("deploy-") || name.startsWith("hw-");
}

export function parseSshConfigOutput(output) {
  const info = { user: null, hostname: null, identityFiles: [] };
  for (const line of String(output || "").split(/\r?\n/)) {
    const sp = line.search(/\s/);
    if (sp <= 0) continue;
    const key = line.slice(0, sp).toLowerCase();
    const val = line.slice(sp).trim();
    if (!val) continue;
    if (key === "user" && !info.user) info.user = val;
    else if (key === "hostname" && !info.hostname) info.hostname = val;
    else if (key === "identityfile") info.identityFiles.push(expandHome(val));
  }
  return info;
}

const sshConfigCache = new Map();

export async function resolveSshConfig(host) {
  const target = String(host || "").trim();
  if (!target || target.includes("@")) return { user: null, hostname: null, identityFiles: [] };
  if (sshConfigCache.has(target)) return sshConfigCache.get(target);
  const res = await runCommand("ssh", ["-G", target], { timeoutMs: 2000 });
  const parsed = res.ok
    ? parseSshConfigOutput(res.stdout)
    : { user: null, hostname: null, identityFiles: [] };
  sshConfigCache.set(target, parsed);
  return parsed;
}

export async function resolveEffectiveNonRoot(host) {
  if (process.env.HOLYWISP_RBAC_USER && process.env.HOLYWISP_RBAC_USER.trim()) return true;
  const target = String(host || "").trim();
  if (!target) return false;
  if (isNonRootSshUser(target)) return true;
  if (target.includes("@")) return false;
  const cfg = await resolveSshConfig(target);
  return isRbacUserName(cfg.user);
}

export function isNonRootSshUser(host) {
  const target = String(host || "").trim();
  if (!target) return false;
  const at = target.indexOf("@");
  if (at > 0) {
    return target.slice(0, at).trim() !== "root";
  }
  return isRbacUserName(target);
}

export function resolveRbacHost(host = null) {
  if (host) return String(host).trim();
  if (process.env.HOLYWISP_EDGE_HOST) return String(process.env.HOLYWISP_EDGE_HOST).trim();
  const cached = readAuthCache();
  if (cached?.host) return String(cached.host).trim();
  return EDGE_HOST;
}

export function isRbacClientMode(host = null) {
  if (process.env.HOLYWISP_RBAC_MODE === "1") return true;
  if (process.env.HOLYWISP_RBAC_USER && process.env.HOLYWISP_RBAC_USER.trim()) return true;
  if (host || process.env.HOLYWISP_EDGE_HOST) {
    return isNonRootSshUser(host || process.env.HOLYWISP_EDGE_HOST);
  }
  const cached = readAuthCache();
  if (cached?.mode === "rbac") return true;
  if (cached?.host && isNonRootSshUser(cached.host)) return true;
  return isNonRootSshUser(EDGE_HOST);
}

export function isPrivateKeyFile(filePath) {
  try {
    const st = fs.statSync(filePath);
    if (!st.isFile() || st.size === 0 || st.size > 32768) return false;
    const head = fs.readFileSync(filePath, { encoding: "utf8" }).slice(0, 256);
    return head.includes("-----BEGIN") && head.includes("PRIVATE KEY-----");
  } catch {
    return false;
  }
}

export function discoverCandidatePrivateKeys({
  cwd = process.cwd(),
  homeDir = os.homedir(),
  envKey = process.env.HOLYWISP_SSH_KEY || null,
} = {}) {
  const candidates = [];
  const seen = new Set();
  const addFile = (p) => {
    if (!p) return;
    const resolved = path.resolve(expandHome(p, homeDir));
    if (seen.has(resolved) || resolved.endsWith(".pub")) return;
    if (isPrivateKeyFile(resolved)) {
      seen.add(resolved);
      candidates.push(resolved);
    }
  };

  if (envKey) addFile(envKey);

  const scanDir = (dir, nameRegex = null, maxEntries = 64) => {
    try {
      if (!fs.existsSync(dir)) return;
      const entries = fs.readdirSync(dir, { withFileTypes: true }).slice(0, maxEntries);
      for (const ent of entries) {
        if (!ent.isFile() || ent.name.endsWith(".pub")) continue;
        if (nameRegex && !nameRegex.test(ent.name)) continue;
        addFile(path.join(dir, ent.name));
      }
    } catch {}
  };

  const prioritySsh = [
    path.join(homeDir, ".ssh", "id_ed25519_infra"),
    path.join(homeDir, ".ssh", "id_ed25519"),
    path.join(homeDir, ".ssh", "carbon-achroma-ed25519"),
    path.join(homeDir, ".ssh", "id_rsa"),
    path.join(homeDir, ".ssh", "id_ecdsa"),
  ];
  for (const p of prioritySsh) addFile(p);

  scanDir(cwd, /(?:achroma|splash|holywisp|ed25519|^id_)/i);
  scanDir(path.join(homeDir, ".ssh"));
  scanDir(path.join(homeDir, "Desktop"), /(?:achroma|splash|holywisp|ed25519)/i);

  return candidates;
}

export function buildRbacSshArgs({
  host = null,
  identityFile = null,
  command = "rbac-rpc",
  nonRoot = undefined,
} = {}) {
  const targetHost = resolveRbacHost(host);
  const rawKey = identityFile || process.env.HOLYWISP_SSH_KEY || null;
  const keyPath = rawKey ? expandHome(rawKey) : null;
  const args = [...SSH_OPTS];
  if (keyPath) {
    args.push("-i", String(keyPath), "-o", "IdentitiesOnly=yes");
  }
  const useNonRoot =
    typeof nonRoot === "boolean"
      ? nonRoot
      : Boolean(process.env.HOLYWISP_RBAC_USER) || isNonRootSshUser(targetHost);

  args.push(targetHost);
  if (command === "rbac-rpc") {
    if (useNonRoot) {
      args.push("rbac-rpc");
    } else {
      args.push("/usr/local/sbin/holywisp-rbac-exec --principal root");
    }
  } else {
    args.push(command);
  }
  return args;
}

export function buildRbacPayload(action, params = {}) {
  if (!action || typeof action !== "string") {
    throw new Error("RBAC action is required.");
  }
  return {
    action: action.trim(),
    params: params && typeof params === "object" ? params : {},
    client: getClientIdentity(),
  };
}

async function probeTarget({ host, identityFile = null, nonRoot = undefined }) {
  const payload = `${JSON.stringify(buildRbacPayload("whoami", {}))}\n`;
  const sshArgs = buildRbacSshArgs({ host, identityFile, command: "rbac-rpc", nonRoot });
  const res = await runCommand("ssh", sshArgs, { timeoutMs: 4000, input: payload });
  if (!res.ok) {
    return {
      ok: false,
      exitCode: res.exitCode,
      stderr: String(res.stderr || "").trim(),
      stdout: String(res.stdout || "").trim(),
    };
  }
  try {
    const parsed = JSON.parse(String(res.stdout || "").trim());
    if (parsed?.ok && parsed?.principal?.principal) {
      return { ok: true, data: parsed };
    }
  } catch {}
  return {
    ok: false,
    exitCode: res.exitCode,
    stderr: String(res.stderr || "").trim(),
    stdout: String(res.stdout || "").trim(),
  };
}

export async function autoDetectAuth({
  force = false,
  host = null,
  identityFile = null,
  verifyExplicit = false,
} = {}) {
  const explicitHost = host || process.env.HOLYWISP_EDGE_HOST || null;
  const rawExplicitKey = identityFile || process.env.HOLYWISP_SSH_KEY || null;
  let explicitKey = null;
  if (rawExplicitKey) {
    explicitKey = path.resolve(expandHome(rawExplicitKey));
    if (!fs.existsSync(explicitKey)) {
      return {
        ok: false,
        error: `SSH private key not found: ${explicitKey}`,
      };
    }
  }

  const cachePath = getAuthCachePath();

  if (explicitHost) {
    const trimmedHost = String(explicitHost).trim();
    const nonRoot = await resolveEffectiveNonRoot(trimmedHost);
    if (!verifyExplicit) {
      return {
        ok: true,
        host: trimmedHost,
        identityFile: explicitKey,
        mode: nonRoot ? "rbac" : "root",
        nonRoot,
        source: "explicit",
      };
    }
    const explicitProbes = [];
    if (explicitKey) {
      explicitProbes.push({ host: trimmedHost, identityFile: explicitKey, nonRoot });
    } else {
      explicitProbes.push({ host: trimmedHost, identityFile: null, nonRoot });
      for (const keyPath of discoverCandidatePrivateKeys()) {
        explicitProbes.push({ host: trimmedHost, identityFile: keyPath, nonRoot });
      }
    }
    let lastErr = "";
    for (const cand of explicitProbes) {
      const probe = await probeTarget(cand);
      if (probe.ok) {
        const resp = probe.data;
        const profile = {
          host: cand.host,
          identityFile: cand.identityFile || null,
          mode: resp.principal.role === "admin" ? "root" : "rbac",
          nonRoot: cand.nonRoot,
          principal: resp.principal.principal,
          role: resp.principal.role,
          ownedSites: resp.principal.ownedSites || [],
          detectedAt: new Date().toISOString(),
        };
        writeAuthCache(profile, cachePath);
        return { ok: true, ...profile, whoami: resp.principal, source: "probed" };
      }
      lastErr = probe.stderr || probe.stdout || lastErr;
    }
    return {
      ok: false,
      host: trimmedHost,
      error: lastErr || `SSH authentication failed for ${trimmedHost}.`,
    };
  }

  if (!force && !explicitKey) {
    const cached = readAuthCache(cachePath);
    if (cached) {
      return { ok: true, ...cached, source: "cache" };
    }
  }

  const probes = [];
  const seenProbe = new Set();
  const addProbe = (p) => {
    const key = `${p.host}\0${p.identityFile || ""}\0${p.nonRoot ? "1" : "0"}`;
    if (seenProbe.has(key)) return;
    seenProbe.add(key);
    probes.push(p);
  };

  if (explicitKey) {
    addProbe({ host: "holywisp@172.16.5.10", identityFile: explicitKey, nonRoot: true });
    addProbe({ host: "root@172.16.5.10", identityFile: explicitKey, nonRoot: false });
    if (EDGE_HOST !== "holywisp@172.16.5.10" && EDGE_HOST !== "root@172.16.5.10") {
      const edgeNonRoot = await resolveEffectiveNonRoot(EDGE_HOST);
      addProbe({ host: EDGE_HOST, identityFile: explicitKey, nonRoot: edgeNonRoot });
    }
  } else {
    const edgeNonRoot = await resolveEffectiveNonRoot(EDGE_HOST);
    addProbe({ host: EDGE_HOST, identityFile: null, nonRoot: edgeNonRoot });
    if (EDGE_HOST !== "root@172.16.5.10") {
      addProbe({ host: "root@172.16.5.10", identityFile: null, nonRoot: false });
    }
    addProbe({ host: "holywisp@172.16.5.10", identityFile: null, nonRoot: true });
    for (const keyPath of discoverCandidatePrivateKeys()) {
      addProbe({ host: "holywisp@172.16.5.10", identityFile: keyPath, nonRoot: true });
      addProbe({ host: "root@172.16.5.10", identityFile: keyPath, nonRoot: false });
    }
  }

  let sawPermissionDenied = false;
  let sawUnreachable = false;
  const triedKeys = new Set();

  for (const cand of probes) {
    if (cand.identityFile) triedKeys.add(cand.identityFile);
    const probe = await probeTarget(cand);
    if (probe.ok) {
      const resp = probe.data;
      const profile = {
        host: cand.host,
        identityFile: cand.identityFile || null,
        mode: resp.principal.role === "admin" ? "root" : "rbac",
        nonRoot: cand.nonRoot,
        principal: resp.principal.principal,
        role: resp.principal.role,
        ownedSites: resp.principal.ownedSites || [],
        detectedAt: new Date().toISOString(),
      };
      writeAuthCache(profile, cachePath);
      return { ok: true, ...profile, whoami: resp.principal, source: "probed" };
    }
    const errText = `${probe.stderr} ${probe.stdout}`;
    if (/permission denied/i.test(errText)) sawPermissionDenied = true;
    if (/timed out|no route|unreachable|connection refused|could not resolve/i.test(errText)) {
      sawUnreachable = true;
    }
  }

  if (sawPermissionDenied) {
    return {
      ok: false,
      error: `Edge (172.16.5.10) is reachable, but SSH authentication failed (tried ${triedKeys.size} key file(s)). Confirm your key is registered in /etc/holywisp/rbac.json or pass -i <key_path>.`,
    };
  }
  if (sawUnreachable) {
    return {
      ok: false,
      error:
        "Could not reach edge (172.16.5.10:22). Connect WireGuard and verify access to 172.16.5.10.",
    };
  }
  return {
    ok: false,
    error:
      "Could not auto-detect SSH credentials for edge (172.16.5.10). Connect WireGuard and place your SSH private key in ~/.ssh/ or ./.",
  };
}

export async function rbacCall(action, params = {}, opts = {}) {
  const payload = `${JSON.stringify(buildRbacPayload(action, params))}\n`;

  let auth = await autoDetectAuth({
    force: Boolean(opts.forceAuth),
    host: opts.host || null,
    identityFile: opts.identityFile || null,
  });
  if (!auth.ok) {
    return { ok: false, action, error: auth.error };
  }

  const execOnce = async (targetAuth) => {
    const nonRoot =
      typeof targetAuth.nonRoot === "boolean"
        ? targetAuth.nonRoot
        : await resolveEffectiveNonRoot(targetAuth.host);
    const sshArgs = buildRbacSshArgs({
      host: targetAuth.host,
      identityFile: targetAuth.identityFile,
      command: "rbac-rpc",
      nonRoot,
    });
    return runCommand("ssh", sshArgs, {
      timeoutMs: opts.timeoutMs || 25_000,
      input: payload,
    });
  };

  let res = await execOnce(auth);
  if (!res.ok && res.exitCode === 255 && auth.source === "cache") {
    const refreshed = await autoDetectAuth({ force: true });
    if (refreshed.ok) {
      auth = refreshed;
      res = await execOnce(auth);
    }
  } else if (!res.ok && res.exitCode === 255 && auth.source === "explicit" && !auth.identityFile) {
    for (const keyPath of discoverCandidatePrivateKeys()) {
      const retry = await execOnce({ ...auth, identityFile: keyPath });
      if (retry.exitCode !== 255) {
        res = retry;
        break;
      }
    }
  }

  const stdout = String(res.stdout || "").trim();
  if (stdout) {
    try {
      const parsed = JSON.parse(stdout);
      if (parsed && typeof parsed === "object") {
        return parsed;
      }
    } catch {}
  }

  return {
    ok: false,
    action,
    host: auth.host,
    exitCode: res.exitCode,
    error: String(res.stderr || res.stdout || "RBAC RPC call failed").trim(),
  };
}

export async function rbacWhoami(opts = {}) {
  return rbacCall("whoami", {}, opts);
}

export async function rbacSiteList(opts = {}) {
  return rbacCall("site.list", {}, opts);
}

export async function rbacSiteRead({ site, ...opts } = {}) {
  const clean = String(site || "").replace(/\.conf$/, "");
  if (!clean || !SAFE_SITE_NAME_RE.test(clean)) {
    throw new Error(`Invalid site name '${site || ""}'.`);
  }
  return rbacCall("site.read", { site: clean }, opts);
}

export async function rbacSiteUpsert({
  site,
  content = null,
  serverNames = null,
  proxyPass = null,
  root = null,
  preset = "auto",
  wisp = true,
  enable = true,
  reload = true,
  dryRun = false,
  ...opts
} = {}) {
  const clean = String(site || "").replace(/\.conf$/, "");
  if (!clean || !SAFE_SITE_NAME_RE.test(clean)) {
    throw new Error(`Invalid site name '${site || ""}'.`);
  }
  return rbacCall(
    "site.upsert",
    {
      site: clean,
      content,
      serverNames,
      proxyPass,
      root,
      preset,
      wisp,
      enable,
      reload,
      dryRun: Boolean(dryRun),
    },
    opts,
  );
}

export async function rbacSiteDelete({ site, purge = false, reload = true, ...opts } = {}) {
  const clean = String(site || "").replace(/\.conf$/, "");
  if (!clean || !SAFE_SITE_NAME_RE.test(clean)) {
    throw new Error(`Invalid site name '${site || ""}'.`);
  }
  return rbacCall("site.delete", { site: clean, purge: Boolean(purge), reload: Boolean(reload) }, opts);
}

export async function rbacSiteToggle({ site, enabled, reload = true, ...opts } = {}) {
  const clean = String(site || "").replace(/\.conf$/, "");
  if (!clean || !SAFE_SITE_NAME_RE.test(clean)) {
    throw new Error(`Invalid site name '${site || ""}'.`);
  }
  return rbacCall("site.toggle", { site: clean, enabled: Boolean(enabled), reload: Boolean(reload) }, opts);
}

export async function rbacSiteEdit({
  site,
  edits = [],
  reload = true,
  dryRun = false,
  ...opts
} = {}) {
  const clean = String(site || "").replace(/\.conf$/, "");
  if (!clean || !SAFE_SITE_NAME_RE.test(clean)) {
    throw new Error(`Invalid site name '${site || ""}'.`);
  }
  if (!Array.isArray(edits) || edits.length === 0) {
    throw new Error("Provide a non-empty `edits` array of { target, replacement } objects.");
  }
  return rbacCall(
    "site.edit",
    {
      site: clean,
      edits,
      reload: Boolean(reload),
      dryRun: Boolean(dryRun),
    },
    opts,
  );
}

export async function rbacSiteRollback({ site, reload = true, ...opts } = {}) {
  const clean = String(site || "").replace(/\.conf$/, "");
  if (!clean || !SAFE_SITE_NAME_RE.test(clean)) {
    throw new Error(`Invalid site name '${site || ""}'.`);
  }
  return rbacCall("site.rollback", { site: clean, reload: Boolean(reload) }, opts);
}

export async function rbacSiteRestart({ site = null, ...opts } = {}) {
  const clean = site ? String(site).replace(/\.conf$/, "").trim() : null;
  if (clean && !SAFE_SITE_NAME_RE.test(clean)) {
    throw new Error(`Invalid site name '${site}'.`);
  }
  return rbacCall("site.restart", clean ? { site: clean } : {}, opts);
}

export async function rbacLogs({ lines = 80, since = null, until = null, priority = null, site = null, ...opts } = {}) {
  return rbacCall("logs.read", { lines, since, until, priority, site }, opts);
}

export async function rbacReload(opts = {}) {
  return rbacCall("edge.reload", {}, opts);
}

export async function rbacStats(opts = {}) {
  return rbacCall("stats.read", {}, opts);
}

export async function rbacUserList(opts = {}) {
  return rbacCall("user.list", {}, opts);
}

export async function rbacUserGrant({
  principal,
  role = "tenant",
  sites = [],
  sitePrefixes = [],
  maxSites = null,
  allowedUpstreams = [],
  allowedStaticRoots = [],
  allowedDomains = [],
  allowCustomDomains = false,
  permissions = null,
  pubkey = null,
  ...opts
} = {}) {
  const name = String(principal || "").trim().toLowerCase();
  if (!SAFE_PRINCIPAL_RE.test(name)) {
    throw new Error(`Invalid principal name '${principal || ""}'.`);
  }
  return rbacCall(
    "user.grant",
    {
      principal: name,
      role,
      sites,
      sitePrefixes,
      maxSites,
      allowedUpstreams,
      allowedStaticRoots,
      allowedDomains,
      allowCustomDomains: Boolean(allowCustomDomains),
      permissions,
      pubkey,
    },
    opts,
  );
}

export async function rbacUserRevoke({ principal, ...opts } = {}) {
  const name = String(principal || "").trim().toLowerCase();
  if (!SAFE_PRINCIPAL_RE.test(name)) {
    throw new Error(`Invalid principal name '${principal || ""}'.`);
  }
  return rbacCall("user.revoke", { principal: name }, opts);
}

export async function rbacKeyAdd({ principal = null, pubkey, keyId = null, ...opts } = {}) {
  return rbacCall("key.add", { principal, pubkey, keyId }, opts);
}

export async function rbacKeyRemove({ principal = null, keyId, ...opts } = {}) {
  return rbacCall("key.remove", { principal, keyId }, opts);
}

export async function rbacDomainList(opts = {}) {
  return rbacCall("domain.list", {}, opts);
}

export async function rbacDomainAdd({
  domain,
  site = null,
  proxyPass = null,
  root = null,
  preset = "auto",
  byod = false,
  reload = true,
  dryRun = false,
  ...opts
} = {}) {
  return rbacCall(
    "domain.add",
    {
      domain: String(domain || "").trim().toLowerCase(),
      site: site ? String(site).replace(/\.conf$/, "").trim() : null,
      proxyPass,
      root,
      preset,
      byod: Boolean(byod),
      reload: Boolean(reload),
      dryRun: Boolean(dryRun),
    },
    opts,
  );
}

export async function rbacDomainRemove({ domain, site = null, reload = true, ...opts } = {}) {
  return rbacCall(
    "domain.remove",
    {
      domain: String(domain || "").trim().toLowerCase(),
      site: site ? String(site).replace(/\.conf$/, "").trim() : null,
      reload: Boolean(reload),
    },
    opts,
  );
}

export async function rbacDomainSwitch({
  domain = null,
  site = null,
  proxyPass = null,
  root = null,
  preset = "auto",
  reload = true,
  dryRun = false,
  ...opts
} = {}) {
  return rbacCall(
    "domain.switch",
    {
      domain: domain ? String(domain).trim().toLowerCase() : null,
      site: site ? String(site).replace(/\.conf$/, "").trim() : null,
      proxyPass,
      root,
      preset,
      reload: Boolean(reload),
      dryRun: Boolean(dryRun),
    },
    opts,
  );
}

export async function rbacDomainVerify({ domain, ...opts } = {}) {
  return rbacCall("domain.verify", { domain: String(domain || "").trim().toLowerCase() }, opts);
}

export async function rbacDomainTransfer({ domain, toPrincipal, ...opts } = {}) {
  return rbacCall(
    "domain.transfer",
    {
      domain: String(domain || "").trim().toLowerCase(),
      toPrincipal: String(toPrincipal || "").trim().toLowerCase(),
    },
    opts,
  );
}

export async function rbacDeployStatic({ site, dir, host = null, identityFile = null } = {}) {
  const clean = String(site || "").replace(/\.conf$/, "");
  if (!clean || !SAFE_SITE_NAME_RE.test(clean)) {
    throw new Error(`Invalid site name '${site || ""}'.`);
  }
  const resolvedDir = path.resolve(String(dir || ""));
  if (!fs.existsSync(resolvedDir) || !fs.statSync(resolvedDir).isDirectory()) {
    throw new Error(`Static deploy directory does not exist: ${resolvedDir}`);
  }
  if (!fs.existsSync(path.join(resolvedDir, "index.html"))) {
    throw new Error(`Directory missing index.html at root: ${resolvedDir}`);
  }

  const auth = await autoDetectAuth({ host, identityFile });
  if (!auth.ok) {
    return { ok: false, site: clean, error: auth.error };
  }

  const nonRoot =
    typeof auth.nonRoot === "boolean" ? auth.nonRoot : await resolveEffectiveNonRoot(auth.host);
  const sshArgs = buildRbacSshArgs({
    host: auth.host,
    identityFile: auth.identityFile,
    command: `deploy-tarball ${clean}`,
    nonRoot,
  });

  return new Promise((resolve) => {
    const tarProc = spawn("tar", ["-czf", "-", "-C", resolvedDir, "."], {
      stdio: ["ignore", "pipe", "pipe"],
      windowsHide: true,
    });
    const sshProc = spawn("ssh", sshArgs, {
      stdio: ["pipe", "pipe", "pipe"],
      windowsHide: true,
    });

    tarProc.stdout.pipe(sshProc.stdin);

    let tarErr = "";
    let sshOut = "";
    let sshErr = "";
    let tarCode = null;
    let sshCode = null;
    let settled = false;

    tarProc.stderr.on("data", (d) => {
      tarErr += d.toString("utf8");
    });
    sshProc.stdout.on("data", (d) => {
      sshOut += d.toString("utf8");
    });
    sshProc.stderr.on("data", (d) => {
      sshErr += d.toString("utf8");
    });

    const maybeFinish = () => {
      if (settled || tarCode === null || sshCode === null) return;
      settled = true;
      const ok = tarCode === 0 && sshCode === 0;
      resolve({
        ok,
        site: clean,
        dir: resolvedDir,
        host: auth.host,
        output: sshOut.trim(),
        error: ok ? undefined : `${tarErr}\n${sshErr}`.trim() || `exit tar=${tarCode} ssh=${sshCode}`,
      });
    };

    tarProc.on("close", (code) => {
      tarCode = code ?? 1;
      if (tarCode !== 0) {
        try {
          sshProc.stdin.destroy();
        } catch {}
      }
      maybeFinish();
    });

    sshProc.on("close", (code) => {
      sshCode = code ?? 1;
      maybeFinish();
    });

    tarProc.on("error", (err) => {
      tarCode = 1;
      tarErr += err.message;
      maybeFinish();
    });

    sshProc.on("error", (err) => {
      sshCode = 1;
      sshErr += err.message;
      maybeFinish();
    });
  });
}
