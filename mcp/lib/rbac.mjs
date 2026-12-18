/**
 * Client for the server-side tiered RBAC gate (/usr/local/sbin/holywisp-rbac-exec) on edge.
 * Root SSH sessions execute `--principal root` directly; tenant/delegated principals connect as
 * `deploy-<name>@<edge>` where root-owned authorized_keys forces `holywisp-rbac-exec`.
 */
import { spawn } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { getClientIdentity } from "./audit.mjs";
import { runCommand } from "./exec.mjs";
import { EDGE_HOST } from "./registry.mjs";

const SSH_OPTS = ["-o", "BatchMode=yes", "-o", "ConnectTimeout=5"];
const SAFE_PRINCIPAL_RE = /^[a-z][a-z0-9_-]{0,47}$/;
const SAFE_SITE_NAME_RE = /^[a-zA-Z0-9._-]+$/;

export function resolveRbacHost(host = null) {
  return String(host || process.env.HOLYWISP_EDGE_HOST || EDGE_HOST).trim();
}

export function isRbacClientMode(host = null) {
  if (process.env.HOLYWISP_RBAC_MODE === "1") return true;
  if (process.env.HOLYWISP_RBAC_USER && process.env.HOLYWISP_RBAC_USER.trim()) return true;
  const resolved = resolveRbacHost(host);
  const at = resolved.indexOf("@");
  if (at > 0) {
    const user = resolved.slice(0, at).trim();
    return user !== "root";
  }
  return /^(deploy-|hw-)/.test(resolved);
}

export function buildRbacSshArgs({
  host = null,
  identityFile = null,
  command = "rbac-rpc",
} = {}) {
  const targetHost = resolveRbacHost(host);
  const keyPath = identityFile || process.env.HOLYWISP_SSH_KEY || null;
  const args = [...SSH_OPTS];
  if (keyPath) {
    args.push("-i", String(keyPath));
  }
  const at = targetHost.indexOf("@");
  const explicitUser = at > 0 ? targetHost.slice(0, at).trim() : null;
  const isNonRootUser =
    Boolean(process.env.HOLYWISP_RBAC_USER) ||
    (explicitUser !== null && explicitUser !== "root") ||
    /^(deploy-|hw-)/.test(targetHost);

  args.push(targetHost);
  if (command === "rbac-rpc") {
    if (isNonRootUser) {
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

export async function rbacCall(action, params = {}, opts = {}) {
  const host = resolveRbacHost(opts.host || null);
  const payload = buildRbacPayload(action, params);
  const sshArgs = buildRbacSshArgs({
    host,
    identityFile: opts.identityFile || null,
    command: "rbac-rpc",
  });

  const res = await runCommand("ssh", sshArgs, {
    timeoutMs: opts.timeoutMs || 25_000,
    input: `${JSON.stringify(payload)}\n`,
  });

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
    host,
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

  const targetHost = resolveRbacHost(host);
  const sshArgs = buildRbacSshArgs({
    host: targetHost,
    identityFile,
    command: `deploy-tarball ${clean}`,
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
        host: targetHost,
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
